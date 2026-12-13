/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The meeting recorder: the device "recorder", for apps (the Gravador app).
 * It records the mic, whole, to the microSD (muse_sd.h) as IMA ADPCM WAV
 * (16 kHz mono, 4 bits a sample: about 29 MB an hour), in
 * /sdcard/gravacoes/AAAAMMDD-HHMMSS.wav.
 *
 * Actions: start, pause, resume, stop, and sync (send what's waiting now).
 * Readings: state (0 idle, 1 recording, 2 paused, 3 no card, 4 failed),
 * seconds (of the recording open), pending and sent (recordings on the card,
 * not yet and already sent), free_mb (the card's), card (1 mounted), sync
 * (0 not set up, 1 waiting, 2 sending, 3 last send failed), sync_pct.
 * Events: started, stopped, failed, synced.
 *
 * The voice task records: while muse_recorder_capturing(), it reads the mic
 * and hands each chunk to muse_recorder_feed() (no wake word, no talk).
 * A task of the recorder's own encodes and writes the card, so a slow write
 * never drops audio; the WAV header is brought up to date every 30 s, and a
 * recording cut off by power loss is repaired at the next boot.
 *
 * Recordings leave the card three ways, none of them deleting it:
 * 1. Wi-Fi: with /files/gravador.cfg ("url=http://HOST:PORT" and
 *    "token=SECRET" lines, uploaded with tools/muse/app.py --file-upload), each
 *    finished recording is POSTed to URL/upload?name=NAME (header X-Token)
 *    while on USB power, then moved to /sdcard/gravacoes/enviadas/.
 * 2. The card itself, read on a computer.
 * 3. USB: the console's rec.* lines (muse_recorder_console).
 */

void muse_recorder_register(void);

/* For the voice task: whether to capture now, and each 20 ms chunk captured. */
bool muse_recorder_capturing(void);
void muse_recorder_feed(const int16_t *pcm, size_t frames);

/* The console's rec.* lines, answered with "@rec {json}" lines:
 * rec.list, rec.read=NAME OFFSET LEN (base64, LEN up to 3072),
 * rec.sent=NAME (moves it to enviadas/), rec.fast=BAUD (230400, 460800 or
 * 921600 after the answer; 0 back; back by itself after 20 s without a rec. line).
 * Returns false for any other line. */
bool muse_recorder_console(const char *line);
