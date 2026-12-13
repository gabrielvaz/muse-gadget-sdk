#!/usr/bin/env python3
"""Records phrases.tsv with Chatterbox Multilingual (local, Portuguese), one
voice for every line: voice_ref.wav (an Edge TTS pt-BR-AntonioNeural read),
and more exaggeration (emotion) per kind of win. Writes OUT/NN.wav, read by
gen_voices.py with TTS=dir:OUT.

    python3.11 -m venv v && v/bin/pip install chatterbox-tts
    v/bin/python chatterbox_batch.py OUT
"""
import os, sys, torch, torchaudio
import perth
if perth.PerthImplicitWatermarker is None:   # its native part may not load; the dummy one is fine
    perth.PerthImplicitWatermarker = perth.DummyWatermarker
from chatterbox.mtl_tts import ChatterboxMultilingualTTS

EXAGGERATION = {"todos": 1.15, "zero": 0.95, "lavada": 0.9, "virada": 1.05, "acirrado": 0.8, "normal": 0.75}
here = os.path.dirname(os.path.abspath(__file__))
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
dev = "mps" if torch.backends.mps.is_available() else "cpu"
model = ChatterboxMultilingualTTS.from_pretrained(device=dev)
i = 0
for raw in open(os.path.join(here, "phrases.tsv"), encoding="utf-8"):
    if raw.startswith("#") or not raw.strip():
        continue
    kind, text = raw.rstrip("\n").split("\t", 1)
    text = text.replace("[sirene]", "").strip()   # a sound effect, added by gen_voices.py
    path = os.path.join(out, f"{i:02d}.wav")
    if not os.path.exists(path):
        torch.manual_seed(1000 + i)
        wav = model.generate(text, language_id="pt", audio_prompt_path=os.path.join(here, "voice_ref.wav"),
                             exaggeration=EXAGGERATION[kind], cfg_weight=0.35, temperature=0.8)
        torchaudio.save(path, wav, model.sr)
    print(f"{i:02d} {kind}: {text}", flush=True)
    i += 1
