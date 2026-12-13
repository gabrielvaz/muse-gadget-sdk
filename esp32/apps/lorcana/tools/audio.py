#!/usr/bin/env python3
"""The Lore app's sounds, as WAV files on the gadget's own flash (offline).

    python3 apps/lorcana/tools/audio.py build
        voices/voices.bin -> audio/voz/<tipo>/NN.wav, one file per line, and the
        built-in tunes (an original fanfare and public-domain classics) ->
        audio/fanfarra/NN.wav. 16 kHz mono mu-law, as the clips device plays.

    python3 apps/lorcana/tools/audio.py music FILE... [--at SECONDS]
        your own end-of-game music (MP3, M4A, WAV...): with ffmpeg, 15 s from
        SECONDS (0 by default) with a fade out -> audio/fanfarra/m-<name>.wav.
        Kept out of git (audio/ is ignored).

    python3 apps/lorcana/tools/audio.py upload [--port PORT]
        copies audio/ to the gadget over USB, as lorcana/... in its own files
        (tools/muse/app.py --file-upload, one file at a time). The gadget needs
        a MUSE_APPS=1 firmware; nothing goes through the network.

Run from esp32/. The app plays /lorcana/voz/<tipo> (or /lorcana/voz/todos),
then /lorcana/fanfarra: one file of each folder at random.
"""
import argparse
import math
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.dirname(HERE)
OUT = os.path.join(APP, "audio")
ESP32 = os.path.normpath(os.path.join(APP, "..", ".."))
RATE = 16000
KINDS = ["zero", "lavada", "virada", "acirrado", "normal"]   # = lore_win_kind_t
UPLOAD_MAX = 256 * 1024   # tools/muse/app.py --file-upload

# The tunes, as lore_sound.c had them: (Hz, ms), 0 Hz a rest.
G4, A4, AS4, B4 = 392, 440, 466, 494
C5, D5, DS5, E5, F5, FS5, G5, A5, B5 = 523, 587, 622, 659, 698, 740, 784, 880, 988
C6, D6, DS6, E6, G6 = 1047, 1175, 1245, 1319, 1568
SONGS = {
    "fanfarra": [(C5, 140), (E5, 140), (G5, 140), (C6, 320), (0, 70), (G5, 140), (C6, 420), (0, 90),
                 (A5, 120), (B5, 120), (C6, 120), (E6, 160), (G6, 700)],
    "ode-a-alegria": [(E5, 200), (E5, 200), (F5, 200), (G5, 200), (G5, 200), (F5, 200), (E5, 200), (D5, 200),
                      (C5, 200), (C5, 200), (D5, 200), (E5, 200), (E5, 300), (D5, 100), (D5, 400),
                      (E5, 200), (E5, 200), (F5, 200), (G5, 200), (G5, 200), (F5, 200), (E5, 200), (D5, 200),
                      (C5, 200), (C5, 200), (D5, 200), (E5, 200), (D5, 300), (C5, 100), (C5, 600)],
    "saints": [(C5, 170), (E5, 170), (F5, 170), (G5, 510), (0, 170),
               (C5, 170), (E5, 170), (F5, 170), (G5, 340), (E5, 340), (C5, 340), (E5, 340), (D5, 510), (0, 170),
               (E5, 170), (F5, 170), (G5, 340), (E5, 340), (C5, 340), (D5, 340), (C5, 700)],
    "nachtmusik": [(G5, 300), (0, 150), (D5, 150), (G5, 300), (0, 150), (D5, 150),
                   (G5, 150), (D5, 150), (G5, 150), (B5, 150), (D6, 450), (0, 150),
                   (C6, 300), (0, 150), (A5, 150), (C6, 300), (0, 150), (A5, 150),
                   (C6, 150), (A5, 150), (FS5, 150), (A5, 150), (D5, 450), (0, 150), (G5, 700)],
    "carga": [(G4, 130), (C5, 130), (E5, 130), (G5, 300), (E5, 130), (G5, 500), (0, 200),
              (G4, 130), (C5, 130), (E5, 130), (G5, 300), (E5, 130), (G5, 160), (C6, 800)],
    "guilherme-tell": [(G5, 110), (G5, 55), (G5, 55), (G5, 110), (G5, 55), (G5, 55),
                       (G5, 110), (G5, 55), (C6, 220), (D6, 220), (E6, 220), (0, 110),
                       (G5, 110), (G5, 55), (G5, 55), (G5, 110), (G5, 55), (G5, 55),
                       (G5, 110), (G5, 55), (E6, 220), (D6, 220), (C6, 600)],
    "rei-da-montanha": [(A4, 140), (B4, 140), (C5, 140), (D5, 140), (E5, 140), (C5, 140), (E5, 280),
                        (DS5, 140), (B4, 140), (DS5, 280), (D5, 140), (AS4, 140), (D5, 280),
                        (A4, 110), (B4, 110), (C5, 110), (D5, 110), (E5, 110), (C5, 110), (E5, 110), (A5, 110),
                        (G5, 110), (E5, 110), (C5, 110), (E5, 110), (G5, 220), (0, 110), (A5, 600)],
    "entertainer": [(D5, 120), (DS5, 120), (E5, 120), (C6, 240), (E5, 120), (C6, 240), (E5, 120), (C6, 480),
                    (0, 120), (C6, 120), (D6, 120), (DS6, 120), (E6, 120), (C6, 120), (D6, 120), (E6, 240),
                    (B5, 120), (D6, 240), (C6, 600)],
}


def ulaw(sample):
    """One 16-bit sample as G.711 mu-law."""
    sign = 0x80 if sample < 0 else 0
    if sample < 0:
        sample = -sample
    sample = min(sample, 32635) + 0x84
    exp = 7
    while exp > 0 and not sample & (0x4000 >> (7 - exp)):
        exp -= 1
    mant = (sample >> (exp + 3)) & 0x0F
    return ~(sign | exp << 4 | mant) & 0xFF


def wav(path, mulaw_bytes):
    """A mono 16 kHz mu-law WAV (format 7)."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    fmt = struct.pack("<HHIIHH", 7, 1, RATE, RATE, 1, 8)
    data = bytes(mulaw_bytes)
    body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(data)) + data
    if len(data) & 1:
        body += b"\0"
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", len(body)) + body)
    if os.path.getsize(path) > UPLOAD_MAX:
        sys.exit(f"{path}: over {UPLOAD_MAX // 1024} KB, too big to upload")


def render(notes, level=0.7):
    """The firmware's tone(): 4 ms attack, 10 ms release, a touch of 2nd harmonic."""
    out = []
    attack, release = RATE * 4 // 1000, RATE * 10 // 1000
    for hz, ms in notes + [(0, 40)]:
        n = RATE * ms // 1000
        ph, step = 0.0, 2 * math.pi * hz / RATE
        for i in range(n):
            env = min(1.0, i / attack) if i < attack else 1.0
            if n - i < release:
                env *= (n - i) / release
            v = (math.sin(ph) + 0.25 * math.sin(2 * ph)) * 0.8 * level * env if hz else 0.0
            ph += step
            out.append(ulaw(int(v * 32767)))
    return out


def build():
    vb = os.path.join(APP, "voices", "voices.bin")
    with open(vb, "rb") as f:
        b = f.read()
    if b[:4] != b"LVO1" or struct.unpack("<H", b[6:8])[0] != RATE:
        sys.exit(f"{vb}: not an LVO1 file at {RATE} Hz")
    count, seen = b[5], {}
    for i in range(count):
        kind, _, _, off, ln = struct.unpack("<BBHII", b[8 + 12 * i:20 + 12 * i])
        folder = "todos" if kind == 0xFF else KINDS[kind]
        seen[folder] = seen.get(folder, 0) + 1
        wav(os.path.join(OUT, "voz", folder, f"{seen[folder]:02d}.wav"), b[off:off + ln])
    for k, name in enumerate(SONGS):
        wav(os.path.join(OUT, "fanfarra", f"{k + 1:02d}-{name}.wav"), render(SONGS[name]))
    print(f"{count} voice lines ({', '.join(f'{k} {n}' for k, n in sorted(seen.items()))}) and "
          f"{len(SONGS)} tunes in {os.path.relpath(OUT)}")


def music(files, at):
    for src in files:
        name = "".join(c if c.isalnum() or c in "-_" else "-" for c in os.path.splitext(os.path.basename(src))[0])
        dst = os.path.join(OUT, "fanfarra", f"m-{name[:40]}.wav")
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-ss", str(at), "-t", "15", "-i", src,
                        "-af", "afade=t=out:st=13.5:d=1.5", "-ac", "1", "-ar", str(RATE), "-acodec", "pcm_mulaw",
                        dst], check=True)
        print(dst)


def upload(port):
    files = []
    for root, _, names in os.walk(OUT):
        files += [os.path.join(root, n) for n in sorted(names) if n.endswith(".wav")]
    if not files:
        sys.exit("nothing in audio/: run build first")
    total = sum(os.path.getsize(f) for f in files)
    print(f"{len(files)} files, {total // 1024} KB, to the gadget's flash")
    for f in sorted(files):
        name = "lorcana/" + os.path.relpath(f, OUT).replace(os.sep, "/")
        cmd = [sys.executable, "tools/muse/app.py"] + (["--port", port] if port else []) + \
              ["--file-upload", f, "--as", name]
        r = subprocess.run(cmd, cwd=ESP32, capture_output=True, text=True)
        ok = r.returncode == 0
        print(("ok   " if ok else "FAIL ") + name + ("" if ok else ": " + (r.stdout + r.stderr).strip()))
        if not ok:
            sys.exit(1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("build")
    m = sub.add_parser("music")
    m.add_argument("files", nargs="+")
    m.add_argument("--at", type=float, default=0)
    u = sub.add_parser("upload")
    u.add_argument("--port")
    a = ap.parse_args()
    if a.cmd == "build":
        build()
    elif a.cmd == "music":
        music(a.files, a.at)
    else:
        upload(a.port)


if __name__ == "__main__":
    main()
