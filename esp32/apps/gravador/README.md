# Gravador de reuniões (SenseCAP Watcher + Mac Mini)

O Watcher grava a reunião inteira no microSD. O Mac Mini transcreve e separa quem falou, sem internet.

```
Watcher (app Gravador)  ──►  microSD /gravacoes/AAAAMMDD-HHMMSS.wav  (ADPCM, ~29 MB por hora)
        │ Wi-Fi (na tomada)   │ cartão no Mac      │ cabo USB
        ▼                     ▼                    ▼
Mac Mini: gravador.py  ──►  whisper (texto) + assinatura de voz (quem falou)
        ▼
iCloud Drive/Watcher/Reuniões/AAAA-MM-DD HHhMM/  transcricao.md · .srt · .json · audio.m4a
        ▼
Anarlog do MacBook (anarlog meetings import), quando ele estiver ligado
```

## Peças

| Onde | O quê |
|---|---|
| `components/muse/muse_sd.c` | Monta o microSD do Watcher (barramento da câmera, CS no GPIO46, alimentação no pino 8 do expansor) |
| `components/muse/muse_recorder.c` | Dispositivo `recorder`: grava, conserta arquivo cortado, envia pelo Wi-Fi, comandos `rec.*` na USB |
| `components/muse/muse_rec_wav.h` | O formato do WAV (IMA ADPCM, 16 kHz, blocos de 1024 bytes) |
| `components/muse/muse_voice.c` | Enquanto grava, o microfone é do gravador (sem "Hey Muse") |
| `apps/gravador/gravador.c` | O app: Gravar, Pausar, Continuar, Parar e o que falta enviar |
| `apps/gravador/mac/gravador.py` | O lado do Mac: recebe, transcreve, separa quem falou, manda ao Anarlog |

## Instalar

De uma vez, com o Watcher na USB (de `esp32/`): `apps/gravador/gravar_no_watcher.sh`. Ele faz os passos abaixo, inclusive o Lore e as falas dele (`--sem-falas` pula as falas), e só para uma vez, para você ligar o Run apps no Watcher.

Passo a passo:

1. Firmware (de `esp32/`): `MUSE_APPS=1 tools/muse/board.sh flash watcher`
2. No Watcher: **Settings > Run apps** ligado.
3. App: `python3 tools/muse/app.py --install-file apps/gravador/gravador.wasm`
4. Mac Mini: `apps/gravador/mac/gravador.py instalar`. Cria o token, baixa os modelos e liga os serviços `com.gravador.receber` (Wi-Fi) e `com.gravador.cartao` (ao pôr um cartão).
5. Com o Watcher na USB: `apps/gravador/mac/gravador.py watcher`. Grava `/files/gravador.cfg` no Watcher com o endereço do Mac e o token.

Use um microSD formatado em FAT32 ou exFAT. O firmware nunca formata o cartão.

## Usar

- **Gravar:** clique na roda ou toque em Gravar. Clique de novo para pausar. Para encerrar, toque em **Parar** na tela. Fechar o app não para a gravação.
- **Wi-Fi:** com o Watcher na tomada e no Wi-Fi, as gravações vão sozinhas para o Mac e passam para `gravacoes/enviadas/` no cartão. Nada é apagado.
- **Cartão:** pôs o cartão no Mac, o serviço copia o que for novo. Na mão: `gravador.py cartao /Volumes/NOME/gravacoes`.
- **USB:** `gravador.py usb`. Usa 921600 baud: cerca de 7 min por hora de áudio. A 115200 seriam cerca de 55 min.
- **Reprocessar:** `gravador.py processar ARQUIVO.wav`.

## Ajustes (`~/Gravador/config.json`)

| Chave | Padrão | Para quê |
|---|---|---|
| `limiar` | `0.4` | Mais alto junta vozes parecidas; mais baixo separa mais |
| `pessoas` | `0` | Número fixo de pessoas (0 = descobre sozinho) |
| `diarizacao` | `"trechos"` | `"pyannote"` usa janelas deslizantes (nos testes, mais lento e errou mais) |
| `anarlog` | `gabrielvaz@macbook-pro-de-gabriel` | `""` desliga o envio ao Anarlog |
| `saida` | iCloud `Watcher/Reuniões` | Onde ficam as transcrições |

## Testes

- `cc -std=c11 -Wall -Wextra -fsanitize=address,undefined tests/test_gravador_app.c -o /tmp/t && /tmp/t` (de `apps/gravador`)
- `tests/rec_wav_test.c` (de `esp32/`): o WAV do firmware decodificado pelo ffmpeg (SNR 37 dB)

## Limites

- Um microfone só: quando duas pessoas falam juntas, a fala vai para uma delas.
- Enquanto grava, o Muse não atende o "Hey Muse" nem o botão de falar.
- O envio pelo Wi-Fi só acontece na tomada, para poupar a bateria. O botão `sync` do dispositivo força o envio.
- O endereço do Mac fica fixo no `gravador.cfg`. Reserve o IP do Mac Mini no roteador.
