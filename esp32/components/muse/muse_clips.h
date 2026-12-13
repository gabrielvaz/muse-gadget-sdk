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

/*
 * Sound clips for apps (CONFIG_MUSE_WASM_APPS): the "clips" device plays WAV
 * files kept on the gadget's own flash (the "files" partition, put there with
 * tools/muse/app.py --file-upload or files.put), with no network.
 *
 * play(volume) with text: a file ("/lorcana/fanfarra/1.wav") or a folder, then
 * one of its .wav files at random, never the same one twice in a row. Several
 * paths joined by '|' pick among all their files. Up to MUSE_CLIPS_QUEUE
 * plays wait their turn. stop() drops what's queued and cuts what's playing.
 * The "done" event comes when the queue runs dry.
 *
 * WAV: mono, 16 kHz, 16-bit PCM or 8-bit mu-law (format 7).
 *
 * The voice task plays them (muse_voice.c), between turns, as it plays its
 * chirps: Muse listening or speaking comes first, and a play then fails.
 */

#include <stdbool.h>

#define MUSE_CLIPS_QUEUE 4

/* Registers the device; from board_capabilities_init, on boards with a speaker. */
void muse_clips_register(void);

/* Something waits to be played: the voice task stays awake for it. */
bool muse_clips_pending(void);

/* On the voice task, with the codecs claimed: plays the queue until it's
 * empty, stop() is called or abort() says so (a press, say). */
void muse_clips_play(bool (*abort)(void));
