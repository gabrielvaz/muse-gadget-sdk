#!/usr/bin/env python3
"""Generates voices.bin, the counter's victory lines, from phrases.tsv.

Voice: OpenAI gpt-4o-mini-tts, one voice (VOICE) with acting directions per
kind of win (OPENAI_API_KEY). TTS=edge uses Microsoft Edge TTS
pt-BR-AntonioNeural instead (no key, flatter); TTS=dir:DIR takes DIR/NN.wav
from chatterbox_batch.py (local Chatterbox, with emotion). ffmpeg turns each line into
16 kHz mono mu-law.

voices.bin, little-endian: "LVO1", u8 kinds, u8 count, u16 sample rate, then
count entries {u8 kind, u8 0, u16 0, u32 offset, u32 length} (offset from the
file's start), then the mu-law data. Kinds follow lore_win_kind_t.
"""
import json, os, struct, subprocess, sys, tempfile, urllib.request

KINDS = ["zero", "lavada", "virada", "acirrado", "normal"]   # = lore_win_kind_t order
EDGE_VOICE, RATE_PCT, PITCH = "pt-BR-AntonioNeural", "+8%", "+4Hz"
TTS = os.environ.get("TTS", "openai")
OPENAI_MODEL, VOICE = "gpt-4o-mini-tts", "ash"
BASE = ("Fale em português do Brasil, com sotaque brasileiro e gírias naturais. Você é um narrador "
        "de mesa de card game, estilo locutor de futebol, zoando os amigos que estão jogando. "
        "Energia alta, muita emoção, ênfase exagerada nas exclamações, ritmo rápido, "
        "como quem está se divertindo muito. ")
ACTING = {
    "zero": "O placar foi 20 a 0: tire sarro sem dó, rindo, debochado, incrédulo com a surra.",
    "lavada": "Foi uma lavada: tom debochado e brincalhão, com pena fingida de quem perdeu.",
    "virada": "Foi uma virada inacreditável: grite de euforia, surpreso, como gol nos acréscimos.",
    "acirrado": "Foi um jogo apertadíssimo: soe aliviado e tenso, como quem prendeu a respiração até o fim.",
    "normal": "Vitória tranquila: comemore com alegria e animação, parabenizando o vencedor.",
}

def openai_tts(kind, text, out):
    body = json.dumps({"model": OPENAI_MODEL, "voice": VOICE, "input": text, "response_format": "mp3",
                       "instructions": BASE + ACTING[kind]}).encode()
    req = urllib.request.Request("https://api.openai.com/v1/audio/speech", data=body, headers={
        "Authorization": "Bearer " + os.environ["OPENAI_API_KEY"], "Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as r:
        open(out, "wb").write(r.read())
SR = 16000
here = os.path.dirname(os.path.abspath(__file__))
edge = os.environ.get("EDGE_TTS", "edge-tts")

lines = []
for raw in open(os.path.join(here, "phrases.tsv"), encoding="utf-8"):
    if raw.startswith("#") or not raw.strip():
        continue
    kind, text = raw.rstrip("\n").split("\t", 1)
    lines.append((255 if kind == "todos" else KINDS.index(kind), text))   # 255: any kind of win

def siren(path, seconds=2.6):
    """A police siren (a wailing tone, 700 to 1200 Hz), as 16 kHz mu-law."""
    w = 2 * 3.14159265 * 0.9   # wails per second
    expr = f"0.55*sin(2*PI*(950*t-250/{w}*cos({w}*t)))"
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
                    f"aevalsrc={expr}:s={SR}:d={seconds}", "-af", "afade=t=out:st={:.1f}:d=0.5".format(seconds - 0.5),
                    "-ac", "1", "-ar", str(SR), "-f", "mulaw", path], check=True)

clips = []
with tempfile.TemporaryDirectory() as tmp:
    for i, (kind, text) in enumerate(lines):
        fx = "[sirene]" in text
        text = text.replace("[sirene]", "").strip()
        mp3, raw = os.path.join(tmp, f"{i}.mp3"), os.path.join(tmp, f"{i}.ulaw")
        if TTS.startswith("dir:"):   # recorded elsewhere (chatterbox_batch.py): NN.wav in that order
            mp3 = os.path.join(TTS[4:], f"{i:02d}.wav")
        elif TTS == "edge":
            subprocess.run([edge, "--voice", EDGE_VOICE, f"--rate={RATE_PCT}", f"--pitch={PITCH}",
                            "--text", text, "--write-media", mp3], check=True, capture_output=True)
        else:
            openai_tts(KINDS[kind] if kind < 255 else "virada", text, mp3)
        # Trim the silences, even out the loudness, a high-pass for the small speaker.
        af = ("silenceremove=start_periods=1:start_threshold=-45dB,areverse,"
              "silenceremove=start_periods=1:start_threshold=-45dB,areverse,"
              "highpass=f=180,loudnorm=I=-14:TP=-1.5:LRA=7")
        subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", mp3, "-af", af, "-ac", "1",
                        "-ar", str(SR), "-f", "mulaw", raw], check=True)
        if len(sys.argv) > 1:   # also keep a WAV to listen to
            os.makedirs(sys.argv[1], exist_ok=True)
            subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "mulaw", "-ar", str(SR), "-ac", "1",
                            "-i", raw, os.path.join(sys.argv[1], f"{KINDS[kind] if kind < 255 else 'todos'}_{i:02d}.wav")], check=True)
        pcm = open(raw, "rb").read()
        if fx:   # the line, a short pause, then the siren
            siren(raw + ".siren")
            pcm += b"\xff" * (SR // 4) + open(raw + ".siren", "rb").read()
        clips.append((kind, pcm))
        print(f"{KINDS[kind] if kind < 255 else 'todos':9s} {len(clips[-1][1]) / SR:4.1f}s  {text}")

head = struct.pack("<4sBBH", b"LVO1", len(KINDS), len(clips), SR)
off = len(head) + 12 * len(clips)
index, data = b"", b""
for kind, pcm in clips:
    index += struct.pack("<BBHII", kind, 0, 0, off + len(data), len(pcm))
    data += pcm
open(os.path.join(here, "voices.bin"), "wb").write(head + index + data)
print(f"voices.bin: {len(clips)} falas, {(len(head + index + data)) / 1024:.0f} KB")
