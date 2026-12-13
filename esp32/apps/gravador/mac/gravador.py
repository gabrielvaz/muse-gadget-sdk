#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = ["sherpa-onnx>=1.12", "numpy", "scipy", "pyserial"]
# ///
"""Gravador do Watcher, lado do Mac Mini: recebe as gravações, transcreve e separa quem falou.

As gravações chegam de três jeitos (todos levam a ~/Gravador/entrada/):
    gravador.py receber            servidor HTTP que o Watcher usa pelo Wi-Fi (o launchd o mantém de pé)
    gravador.py cartao [PASTA]     copia do microSD posto no Mac (o launchd roda ao montar um volume)
    gravador.py usb [--port P]     puxa pelo cabo USB (comandos rec.* do firmware)

E saem em ~/Library/Mobile Documents/com~apple~CloudDocs/Watcher/Reuniões/AAAA-MM-DD HHhMM/:
    transcricao.md     o texto por pessoa ("Pessoa 1", "Pessoa 2"...), com horários
    transcricao.srt    legendas com a pessoa em cada fala
    transcricao.json   os trechos, para outros programas
    audio.m4a          o áudio, para ouvir

Transcrição: whisper.cpp (whisper-cli, modelo large-v3-turbo) em português, local.
Quem falou, local e sem token do Hugging Face (modelos ONNX pelo sherpa-onnx), de dois jeitos
("diarizacao" em ~/Gravador/config.json):
    "trechos" (padrão)  uma assinatura de voz (WeSpeaker ResNet34) por trecho transcrito, agrupadas
                        por semelhança ("limiar", 0.4; ou "pessoas": N fixo). Cerca de 2 min por hora.
    "pyannote"          a segmentação do pyannote 3.0 em janelas deslizantes, com as mesmas
                        assinaturas. Nos testes errou mais e levou de 0,5 a 1x a duração do áudio.
Anarlog: o áudio também vai para o Anarlog do MacBook (anarlog meetings import), que faz a sua
própria transcrição; se o MacBook estiver fora, tenta de novo depois (gravador.py anarlog).

Outros comandos:
    gravador.py processar [ARQUIVO.wav ...]   processa o que está na entrada (ou esses arquivos)
    gravador.py instalar                      cria a configuração e os serviços do launchd
    gravador.py watcher [--port P]            grava /files/gravador.cfg no Watcher (URL e token)
    gravador.py modelos                       baixa os modelos de quem falou, se faltarem
"""
import argparse
import base64
import fcntl
import hashlib
import json
import os
import re
import secrets
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import wave
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

HOME = Path.home()
BASE = Path(os.environ.get("GRAVADOR_DIR", HOME / "Gravador"))
ENTRADA = BASE / "entrada"        # chegaram, esperando a vez
TRABALHO = BASE / "trabalho"      # em processamento (um por vez)
RECEBIDAS = BASE / "recebidas"    # os WAV originais, guardados depois de processados
CONFIG = BASE / "config.json"
FILA_ANARLOG = BASE / "anarlog-pendentes.json"
LOG = BASE / "gravador.log"
SAIDA_PADRAO = HOME / "Library/Mobile Documents/com~apple~CloudDocs/Watcher/Reuniões"

MODELOS = HOME / "models"
WHISPER = MODELOS / "whisper/ggml-large-v3-turbo-q5_0.bin"
SEGMENTACAO = MODELOS / "diarizacao/sherpa-onnx-pyannote-segmentation-3-0/model.onnx"
VOZES = MODELOS / "diarizacao/wespeaker_en_voxceleb_resnet34_LM.onnx"
URL_SEGMENTACAO = ("https://github.com/k2-fsa/sherpa-onnx/releases/download/speaker-segmentation-models/"
                   "sherpa-onnx-pyannote-segmentation-3-0.tar.bz2")
URL_VOZES = ("https://github.com/k2-fsa/sherpa-onnx/releases/download/speaker-recongition-models/"
             "wespeaker_en_voxceleb_resnet34_LM.onnx")

FFMPEG = shutil.which("ffmpeg") or "/opt/homebrew/bin/ffmpeg"
WHISPER_CLI = shutil.which("whisper-cli") or "/opt/homebrew/bin/whisper-cli"
AQUI = Path(__file__).resolve().parent
ESP32 = AQUI.parents[2]           # esp32/, onde fica tools/muse
NOME_OK = re.compile(r"^[A-Za-z0-9_.-]{5,40}\.wav$")
PORTA = 8787

TRAVA = threading.Lock()          # um processamento por vez neste processo


def log(msg):
    linha = f"{datetime.now():%Y-%m-%d %H:%M:%S} {msg}"
    print(linha, flush=True)
    BASE.mkdir(parents=True, exist_ok=True)
    with open(LOG, "a", encoding="utf-8") as f:
        f.write(linha + "\n")


def config():
    padrao = {"token": "", "porta": PORTA, "saida": str(SAIDA_PADRAO), "idioma": "pt",
              "anarlog": "gabrielvaz@macbook-pro-de-gabriel", "anarlog_pasta": "Watcher",
              "diarizacao": "trechos", "limiar": 0.4, "pessoas": 0}
    if CONFIG.exists():
        padrao.update(json.loads(CONFIG.read_text()))
    return padrao


def avisar(titulo, texto):
    """Notificação do macOS (não falha se não der)."""
    script = f'display notification {json.dumps(texto)} with title {json.dumps(titulo)}'
    subprocess.run(["osascript", "-e", script], capture_output=True)


# ------------------------------------------------------------------ o WAV do Watcher

def reparar(caminho):
    """Uma gravação cortada (bateria, cartão) pode ter o cabeçalho velho: acerta pelo tamanho."""
    dados = bytearray(caminho.read_bytes()[:64])
    if len(dados) < 60 or dados[:4] != b"RIFF" or dados[8:12] != b"WAVE":
        return
    fmt, align, spb = struct.unpack_from("<H", dados, 20)[0], struct.unpack_from("<H", dados, 32)[0], \
        struct.unpack_from("<H", dados, 38)[0]
    if fmt != 0x11 or dados[52:56] != b"data" or not align:
        return
    tamanho = caminho.stat().st_size
    blocos = (tamanho - 60) // align
    if struct.unpack_from("<I", dados, 56)[0] == blocos * align:
        return
    with open(caminho, "r+b") as f:
        f.seek(4)
        f.write(struct.pack("<I", 52 + blocos * align))
        f.seek(48)
        f.write(struct.pack("<I", blocos * spb))
        f.seek(56)
        f.write(struct.pack("<I", blocos * align))
        f.truncate(60 + blocos * align)
    log(f"{caminho.name}: cabeçalho reparado ({blocos * spb / 16000:.0f} s)")


def quando(nome):
    """A data da gravação pelo nome (AAAAMMDD-HHMMSS.wav); sem relógio no Watcher, a hora de chegada."""
    m = re.match(r"(\d{8}-\d{6})", nome)
    if m:
        try:
            return datetime.strptime(m.group(1), "%Y%m%d-%H%M%S")
        except ValueError:
            pass
    return datetime.now()


# ------------------------------------------------------------------ transcrever e separar

def transcrever(audio16k, pasta, idioma):
    saida = pasta / "whisper"
    subprocess.run([WHISPER_CLI, "-m", str(WHISPER), "-l", idioma, "-f", str(audio16k), "-oj", "-of", str(saida),
                    "-ml", "120", "-sow", "-sns", "-t", str(max(4, (os.cpu_count() or 8) - 2)), "-np"],
                   check=True, capture_output=True)
    dados = json.loads((saida.with_suffix(".json")).read_text(encoding="utf-8", errors="replace"))
    trechos = []
    for t in dados.get("transcription", []):
        texto = t.get("text", "").strip()
        if texto:
            trechos.append({"inicio": t["offsets"]["from"] / 1000, "fim": t["offsets"]["to"] / 1000, "texto": texto})
    return trechos


def separar_trechos(audio16k, trechos, limiar=0.4, pessoas=0):
    """Uma assinatura de voz por trecho (pelo menos 1,5 s em volta do meio), agrupadas por semelhança."""
    import numpy as np
    import sherpa_onnx
    from scipy.cluster.hierarchy import fcluster, linkage

    with wave.open(str(audio16k)) as w:
        taxa = w.getframerate()
        amostras = np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16).astype(np.float32) / 32768
    extrator = sherpa_onnx.SpeakerEmbeddingExtractor(
        sherpa_onnx.SpeakerEmbeddingExtractorConfig(model=str(VOZES), num_threads=4))
    assinaturas = []
    for t in trechos:
        meio, meia = (t["inicio"] + t["fim"]) / 2, max((t["fim"] - t["inicio"]) / 2, 0.75)
        pedaco = amostras[int(max(0, meio - meia) * taxa):int((meio + meia) * taxa)]
        fluxo = extrator.create_stream()
        fluxo.accept_waveform(taxa, pedaco)
        fluxo.input_finished()
        assinaturas.append(np.array(extrator.compute(fluxo)))
    if len(assinaturas) < 2:
        return [0] * len(assinaturas)
    a = np.array(assinaturas)
    a /= np.linalg.norm(a, axis=1, keepdims=True) + 1e-9
    arvore = linkage(a, method="average", metric="cosine")
    grupos = fcluster(arvore, t=pessoas, criterion="maxclust") if pessoas else \
        fcluster(arvore, t=limiar, criterion="distance")
    return [int(g) for g in grupos]


def numerar(trechos, grupos):
    """Pessoa 1, 2... pela ordem em que cada uma fala pela primeira vez."""
    ordem = {}
    for t, g in zip(trechos, grupos):
        ordem.setdefault(g, len(ordem) + 1)
        t["pessoa"] = f"Pessoa {ordem[g]}"
    return len(ordem)


def separar(audio16k, pessoas=None):
    """Quem falou quando: [(inicio, fim, pessoa)], pessoas de 0 em diante."""
    import numpy as np
    import sherpa_onnx

    with wave.open(str(audio16k)) as w:
        amostras = np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16).astype(np.float32) / 32768
    cfg = sherpa_onnx.OfflineSpeakerDiarizationConfig(
        segmentation=sherpa_onnx.OfflineSpeakerSegmentationModelConfig(
            pyannote=sherpa_onnx.OfflineSpeakerSegmentationPyannoteModelConfig(model=str(SEGMENTACAO)),
            num_threads=4),
        embedding=sherpa_onnx.SpeakerEmbeddingExtractorConfig(model=str(VOZES), num_threads=4),
        clustering=sherpa_onnx.FastClusteringConfig(num_clusters=pessoas or -1, threshold=0.6),
        min_duration_on=0.3,
        min_duration_off=0.5,
    )
    sd = sherpa_onnx.OfflineSpeakerDiarization(cfg)
    resultado = sd.process(amostras).sort_by_start_time()
    return [(r.start, r.end, r.speaker) for r in resultado]


def juntar(trechos, falas):
    """Dá a cada trecho do texto a pessoa que mais falou nele; numera as pessoas pela ordem em que aparecem."""
    ordem = {}
    for t in trechos:
        melhor, sobra = None, 0.0
        for ini, fim, p in falas:
            s = min(fim, t["fim"]) - max(ini, t["inicio"])
            if s > sobra:
                melhor, sobra = p, s
        if melhor is None and falas:   # nenhuma sobreposição: a fala mais perto
            meio = (t["inicio"] + t["fim"]) / 2
            melhor = min(falas, key=lambda f: min(abs(f[0] - meio), abs(f[1] - meio)))[2]
        if melhor is not None and melhor not in ordem:
            ordem[melhor] = len(ordem) + 1
        t["pessoa"] = f"Pessoa {ordem[melhor]}" if melhor is not None else "Pessoa ?"
    return len(ordem)


def hms(s, virgula=False):
    s = max(0.0, s)
    h, m, seg, ms = int(s // 3600), int(s % 3600 // 60), int(s % 60), int(round((s - int(s)) * 1000)) % 1000
    return f"{h:02d}:{m:02d}:{seg:02d},{ms:03d}" if virgula else f"{h:02d}:{m:02d}:{seg:02d}"


def escrever(pasta_saida, nome, data, duracao, trechos, n_pessoas, metodo):
    pasta_saida.mkdir(parents=True, exist_ok=True)
    # Markdown: falas seguidas da mesma pessoa viram um parágrafo.
    linhas = [f"# Reunião de {data:%d/%m/%Y %H:%M}", "",
              f"- Duração: {hms(duracao)}",
              f"- Pessoas identificadas: {n_pessoas}",
              f"- Gravação: `{nome}` (SenseCAP Watcher)",
              f"- Transcrição local: whisper large-v3-turbo; quem falou: {metodo}",
              "", "Troque \"Pessoa 1\", \"Pessoa 2\"... pelos nomes com Localizar e substituir.", ""]
    atual, buffer, inicio = None, [], 0
    for t in trechos + [None]:
        if t is None or t["pessoa"] != atual:
            if buffer:
                linhas += [f"**{atual}** [{hms(inicio)}]", " ".join(buffer), ""]
            if t is None:
                break
            atual, buffer, inicio = t["pessoa"], [], t["inicio"]
        buffer.append(t["texto"])
    (pasta_saida / "transcricao.md").write_text("\n".join(linhas), encoding="utf-8")
    srt = []
    for i, t in enumerate(trechos, 1):
        srt += [str(i), f"{hms(t['inicio'], True)} --> {hms(t['fim'], True)}", f"{t['pessoa']}: {t['texto']}", ""]
    (pasta_saida / "transcricao.srt").write_text("\n".join(srt), encoding="utf-8")
    (pasta_saida / "transcricao.json").write_text(json.dumps(
        {"gravacao": nome, "data": data.isoformat(), "duracao_s": round(duracao, 1), "pessoas": n_pessoas,
         "trechos": trechos}, ensure_ascii=False, indent=1), encoding="utf-8")


def processar_um(wav):
    cfg = config()
    nome = wav.name
    data = quando(nome)
    pasta = TRABALHO / wav.stem
    pasta.mkdir(parents=True, exist_ok=True)
    reparar(wav)
    audio16k = pasta / "audio16k.wav"
    t0 = time.time()
    subprocess.run([FFMPEG, "-y", "-v", "error", "-i", str(wav), "-ar", "16000", "-ac", "1", "-c:a", "pcm_s16le",
                    str(audio16k)], check=True)
    with wave.open(str(audio16k)) as w:
        duracao = w.getnframes() / w.getframerate()
    log(f"{nome}: {hms(duracao)} de áudio; transcrevendo")
    trechos = transcrever(audio16k, pasta, cfg["idioma"])
    t1 = time.time()
    log(f"{nome}: {len(trechos)} trechos em {t1 - t0:.0f} s; separando as pessoas")
    if cfg["diarizacao"] == "pyannote":
        n_pessoas = juntar(trechos, separar(audio16k, cfg["pessoas"]) if trechos else [])
    else:
        n_pessoas = numerar(trechos, separar_trechos(audio16k, trechos, cfg["limiar"], cfg["pessoas"]))
    log(f"{nome}: {n_pessoas} pessoa(s) em {time.time() - t1:.0f} s")
    saida = Path(cfg["saida"]) / f"{data:%Y-%m-%d %Hh%M}"
    if saida.exists() and (saida / "transcricao.json").exists():
        antigo = json.loads((saida / "transcricao.json").read_text())
        if antigo.get("gravacao") != nome:
            saida = saida.with_name(saida.name + f" ({wav.stem})")
    metodo = ("pyannote segmentation 3.0 + WeSpeaker" if cfg["diarizacao"] == "pyannote"
              else "assinatura de voz por trecho (WeSpeaker)")
    escrever(saida, nome, data, duracao, trechos, n_pessoas, metodo)
    m4a = saida / "audio.m4a"
    subprocess.run([FFMPEG, "-y", "-v", "error", "-i", str(audio16k), "-c:a", "aac", "-b:a", "48k", str(m4a)],
                   check=True)
    RECEBIDAS.mkdir(parents=True, exist_ok=True)
    shutil.move(str(wav), RECEBIDAS / nome)
    shutil.rmtree(pasta, ignore_errors=True)
    log(f"{nome}: pronto em {saida}")
    avisar("Reunião transcrita", f"{data:%d/%m %H:%M}, {hms(duracao)}, {n_pessoas} pessoa(s)")
    if cfg.get("anarlog"):
        fila = json.loads(FILA_ANARLOG.read_text()) if FILA_ANARLOG.exists() else []
        fila.append({"audio": str(m4a), "titulo": f"Reunião {data:%d/%m/%Y %H:%M} (Watcher)", "chave": wav.stem})
        FILA_ANARLOG.write_text(json.dumps(fila, ensure_ascii=False, indent=1))
        anarlog()
    return saida


def processar(arquivos=None):
    """Processa os arquivos dados, ou tudo o que está na entrada. Um processo por vez (trava em arquivo)."""
    ENTRADA.mkdir(parents=True, exist_ok=True)
    TRABALHO.mkdir(parents=True, exist_ok=True)
    with TRAVA, open(BASE / ".trava", "w") as trava:
        fcntl.flock(trava, fcntl.LOCK_EX)
        if arquivos:
            for a in arquivos:
                destino = ENTRADA / Path(a).name
                if Path(a).resolve() != destino.resolve():
                    shutil.copy2(a, destino)
        prontos = []
        for wav in sorted(ENTRADA.glob("*.wav")):
            try:
                prontos.append(processar_um(wav))
            except Exception as e:   # um arquivo ruim não para a fila
                log(f"{wav.name}: falhou ({e}); fica em {ENTRADA}")
        return prontos


# ------------------------------------------------------------------ Anarlog (MacBook)

def anarlog():
    """Manda para o Anarlog o que está na fila; o que não for fica para a próxima."""
    cfg = config()
    if not cfg.get("anarlog") or not FILA_ANARLOG.exists():
        return
    fila = json.loads(FILA_ANARLOG.read_text())
    resto = []
    for item in fila:
        audio = Path(item["audio"])
        if not audio.exists():
            continue
        host = cfg["anarlog"]
        remoto = f"Gravador/anarlog/{item['chave']}.m4a"
        ok = subprocess.run(["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8", host,
                             "mkdir -p ~/Gravador/anarlog"], capture_output=True).returncode == 0
        ok = ok and subprocess.run(["scp", "-q", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8", str(audio),
                                    f"{host}:{remoto}"], capture_output=True).returncode == 0
        if ok:
            r = subprocess.run(["ssh", "-o", "BatchMode=yes", host,
                                f"~/.local/bin/anarlog meetings import ~/{remoto} --title {json.dumps(item['titulo'])} "
                                f"--folder {json.dumps(cfg['anarlog_pasta'])} --request-key {item['chave']} --json"],
                               capture_output=True, text=True, timeout=120)
            ok = r.returncode == 0
            log(f"Anarlog {item['chave']}: {'importado' if ok else 'falhou: ' + (r.stderr or r.stdout).strip()[:200]}")
        else:
            log(f"Anarlog {item['chave']}: MacBook fora do ar; tento depois")
        if not ok:
            resto.append(item)
    FILA_ANARLOG.write_text(json.dumps(resto, ensure_ascii=False, indent=1))


# ------------------------------------------------------------------ Wi-Fi: o servidor

class Recebedor(BaseHTTPRequestHandler):
    def _responder(self, codigo, texto):
        corpo = (texto + "\n").encode()
        self.send_response(codigo)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("Content-Length", str(len(corpo)))
        self.end_headers()
        self.wfile.write(corpo)

    def log_message(self, fmt, *args):
        pass

    def do_GET(self):
        self._responder(200 if urlparse(self.path).path == "/saude" else 404, "ok")

    def do_POST(self):
        url = urlparse(self.path)
        nome = parse_qs(url.query).get("name", [""])[0]
        token = config()["token"]
        if url.path != "/upload":
            return self._responder(404, "não existe")
        if token and not secrets.compare_digest(self.headers.get("X-Token", ""), token):
            return self._responder(403, "token errado")
        if not NOME_OK.match(nome):
            return self._responder(400, "nome inválido")
        tamanho = int(self.headers.get("Content-Length", "0"))
        ja = RECEBIDAS / nome
        if ja.exists() and ja.stat().st_size == tamanho:   # repetido: o Watcher não soube que chegou
            self.rfile.read(tamanho)
            return self._responder(200, "já recebido")
        ENTRADA.mkdir(parents=True, exist_ok=True)
        parcial = ENTRADA / (nome + ".parte")
        faltam = tamanho
        with open(parcial, "wb") as f:
            while faltam > 0:
                bloco = self.rfile.read(min(65536, faltam))
                if not bloco:
                    break
                f.write(bloco)
                faltam -= len(bloco)
        if faltam:
            parcial.unlink(missing_ok=True)
            return self._responder(400, "envio incompleto")
        parcial.rename(ENTRADA / nome)
        log(f"{nome}: recebido pelo Wi-Fi ({tamanho / 1e6:.1f} MB)")
        self._responder(200, "ok")
        threading.Thread(target=processar, daemon=True).start()


def receber(porta):
    BASE.mkdir(parents=True, exist_ok=True)
    servidor = ThreadingHTTPServer(("0.0.0.0", porta), Recebedor)
    log(f"esperando gravações em http://{ip_local()}:{porta}/upload")
    threading.Thread(target=processar, daemon=True).start()   # o que ficou de antes

    def de_tempos_em_tempos():
        while True:
            time.sleep(600)
            anarlog()
    threading.Thread(target=de_tempos_em_tempos, daemon=True).start()
    servidor.serve_forever()


# ------------------------------------------------------------------ o cartão no Mac

def cartao(pasta=None):
    candidatas = [Path(pasta)] if pasta else [v / "gravacoes" for v in Path("/Volumes").iterdir()]
    copiadas = 0
    for raiz in candidatas:
        if not raiz.is_dir():
            continue
        for wav in list(raiz.glob("*.wav")) + list((raiz / "enviadas").glob("*.wav")):
            if not NOME_OK.match(wav.name) or wav.name.startswith("._"):
                continue
            ja = RECEBIDAS / wav.name
            if (ja.exists() and ja.stat().st_size >= wav.stat().st_size) or (ENTRADA / wav.name).exists():
                continue
            ENTRADA.mkdir(parents=True, exist_ok=True)
            shutil.copy2(wav, ENTRADA / (wav.name + ".parte"))
            (ENTRADA / (wav.name + ".parte")).rename(ENTRADA / wav.name)
            copiadas += 1
            log(f"{wav.name}: copiado do cartão ({raiz})")
    if copiadas:
        processar()
    else:
        print("Nenhuma gravação nova no cartão.")
    return copiadas


# ------------------------------------------------------------------ USB

def usb(porta=None, baud=921600):
    sys.path.insert(0, str(ESP32 / "tools/muse"))
    from chat import Board, pick_port

    board = Board(porta or pick_port())

    def comando(linha, prazo=10):
        board.write(b"\n")
        board.write_line(linha)
        f = board.frame(time.monotonic() + prazo, "@rec")
        if f is None:
            raise SystemExit("O Watcher não respondeu. O firmware tem o gravador (MUSE_APPS=1)?")
        return f

    lista = comando("rec.list")
    if not lista.get("ok"):
        raise SystemExit(f"Watcher: {lista.get('error')}")
    novas = [a for a in lista["files"]
             if not ((RECEBIDAS / a["name"]).exists() and (RECEBIDAS / a["name"]).stat().st_size == a["size"])]
    if not novas:
        print("Nenhuma gravação nova no Watcher.")
        return 0
    lento = board.ser.baudrate
    if baud and baud != lento and comando(f"rec.fast={baud}").get("ok"):
        time.sleep(0.1)
        board.ser.baudrate = baud
    try:
        ENTRADA.mkdir(parents=True, exist_ok=True)
        for a in novas:
            nome, tamanho = a["name"], a["size"]
            parcial = ENTRADA / (nome + ".parte")
            inicio = time.time()
            with open(parcial, "wb") as f:
                pos = 0
                while pos < tamanho:
                    r = comando(f"rec.read={nome} {pos} 3072")
                    if not r.get("ok"):
                        raise SystemExit(f"{nome}: {r.get('error')}")
                    dados = base64.b64decode(r["data"])
                    if r["offset"] != pos or not dados:
                        raise SystemExit(f"{nome}: resposta fora de ordem em {pos}")
                    f.write(dados)
                    pos += len(dados)
                    print(f"\r{nome}: {pos * 100 // tamanho}% ({pos / max(1, time.time() - inicio) / 1024:.0f} KB/s)",
                          end="", flush=True)
            print()
            parcial.rename(ENTRADA / nome)
            if not a["sent"]:
                comando(f"rec.sent={nome}")
            log(f"{nome}: puxado pela USB ({tamanho / 1e6:.1f} MB)")
    finally:
        if board.ser.baudrate != lento:
            comando("rec.fast=0")
            time.sleep(0.1)
            board.ser.baudrate = lento
    processar()
    return len(novas)


# ------------------------------------------------------------------ instalação

def ip_local():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("192.168.0.1", 9))
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


def modelos():
    if not SEGMENTACAO.exists():
        SEGMENTACAO.parent.parent.mkdir(parents=True, exist_ok=True)
        tar = SEGMENTACAO.parent.parent / "seg.tar.bz2"
        subprocess.run(["curl", "-sSL", "-o", str(tar), URL_SEGMENTACAO], check=True)
        subprocess.run(["tar", "xjf", str(tar), "-C", str(tar.parent)], check=True)
        tar.unlink()
    if not VOZES.exists():
        subprocess.run(["curl", "-sSL", "-o", str(VOZES), URL_VOZES], check=True)
    if not WHISPER.exists():
        raise SystemExit(f"Falta o modelo do Whisper em {WHISPER} (ggml-large-v3-turbo-q5_0.bin do whisper.cpp).")
    print("Modelos prontos.")


PLIST = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>Label</key><string>{rotulo}</string>
  <key>ProgramArguments</key><array><string>{uv}</string><string>run</string><string>--script</string>
    <string>{script}</string><string>{comando}</string></array>
  <key>EnvironmentVariables</key><dict><key>PATH</key><string>/opt/homebrew/bin:/usr/bin:/bin:/usr/sbin:/sbin</string></dict>
  {extra}
  <key>StandardOutPath</key><string>{base}/{comando}.out.log</string>
  <key>StandardErrorPath</key><string>{base}/{comando}.err.log</string>
</dict></plist>
"""


def instalar():
    BASE.mkdir(parents=True, exist_ok=True)
    cfg = config()
    if not cfg["token"]:
        cfg["token"] = secrets.token_urlsafe(24)
    CONFIG.write_text(json.dumps(cfg, ensure_ascii=False, indent=1))
    os.chmod(CONFIG, 0o600)
    modelos()
    uv = shutil.which("uv") or "/opt/homebrew/bin/uv"
    agentes = HOME / "Library/LaunchAgents"
    for rotulo, comando, extra in [
        ("com.gravador.receber", "receber", "<key>RunAtLoad</key><true/><key>KeepAlive</key><true/>"),
        ("com.gravador.cartao", "cartao", "<key>StartOnMount</key><true/>"),
    ]:
        plist = agentes / f"{rotulo}.plist"
        plist.write_text(PLIST.format(rotulo=rotulo, uv=uv, script=Path(__file__).resolve(), comando=comando,
                                      extra=extra, base=BASE))
        subprocess.run(["launchctl", "bootout", f"gui/{os.getuid()}", str(plist)], capture_output=True)
        subprocess.run(["launchctl", "bootstrap", f"gui/{os.getuid()}", str(plist)], check=True)
        print(f"serviço {rotulo}: ativo")
    print(f"Configuração em {CONFIG}. Endereço para o Watcher: http://{ip_local()}:{cfg['porta']}")
    print("Agora, com o Watcher na USB: gravador.py watcher")


def watcher(porta=None):
    cfg = config()
    if not cfg["token"]:
        raise SystemExit("Rode antes: gravador.py instalar")
    arquivo = BASE / "gravador.cfg"
    arquivo.write_text(f"url=http://{ip_local()}:{cfg['porta']}\ntoken={cfg['token']}\n")
    cmd = [sys.executable, str(ESP32 / "tools/muse/app.py"), "--file-upload", str(arquivo), "--as", "gravador.cfg"]
    if porta:
        cmd[2:2] = ["--port", porta]
    subprocess.run(cmd, check=True, cwd=ESP32)
    print("Watcher configurado: ele manda as gravações para este Mac quando estiver na tomada e no Wi-Fi.")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("receber")
    p.add_argument("--porta", type=int)
    p = sub.add_parser("processar")
    p.add_argument("arquivos", nargs="*")
    p = sub.add_parser("cartao")
    p.add_argument("pasta", nargs="?")
    p = sub.add_parser("usb")
    p.add_argument("--port")
    p.add_argument("--baud", type=int, default=921600)
    sub.add_parser("anarlog")
    sub.add_parser("instalar")
    sub.add_parser("modelos")
    p = sub.add_parser("watcher")
    p.add_argument("--port")
    a = ap.parse_args()
    if a.cmd == "receber":
        receber(a.porta or config()["porta"])
    elif a.cmd == "processar":
        for pasta in processar(a.arquivos):
            print(pasta)
    elif a.cmd == "cartao":
        cartao(a.pasta)
    elif a.cmd == "usb":
        usb(a.port, a.baud)
    elif a.cmd == "anarlog":
        anarlog()
    elif a.cmd == "instalar":
        instalar()
    elif a.cmd == "modelos":
        modelos()
    elif a.cmd == "watcher":
        watcher(a.port)


if __name__ == "__main__":
    main()
