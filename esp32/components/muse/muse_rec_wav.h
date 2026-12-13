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

#include <stdint.h>
#include <string.h>

#include "muse_adpcm.h"

/*
 * The recorder's WAV (muse_recorder.h): IMA ADPCM, 16 kHz mono, blocks of
 * MUSE_REC_BLOCK bytes, each MUSE_REC_SPB samples: the first whole in the
 * block's header, the rest as 4-bit codes. ffmpeg, sox and macOS read it.
 * Header only, so the host tests (tests/rec_wav_test.c) build it as it is.
 */

#define MUSE_REC_RATE 16000
#define MUSE_REC_BLOCK 1024
#define MUSE_REC_SPB ((MUSE_REC_BLOCK - 4) * 2 + 1)   /* 2041 */
#define MUSE_REC_HDR 60                               /* RIFF, fmt (20), fact, data */

static inline void muse_rec_put16(uint8_t *p, uint16_t v)
{
    p[0] = v & 0xff;
    p[1] = v >> 8;
}

static inline void muse_rec_put32(uint8_t *p, uint32_t v)
{
    muse_rec_put16(p, v & 0xffff);
    muse_rec_put16(p + 2, v >> 16);
}

/* The header of a file holding data_bytes of blocks, samples long. */
static inline void muse_rec_wav_header(uint8_t *h, uint32_t data_bytes, uint32_t samples)
{
    memcpy(h, "RIFF", 4);
    muse_rec_put32(h + 4, MUSE_REC_HDR - 8 + data_bytes);
    memcpy(h + 8, "WAVEfmt ", 8);
    muse_rec_put32(h + 16, 20);
    muse_rec_put16(h + 20, 0x0011);   /* IMA ADPCM */
    muse_rec_put16(h + 22, 1);
    muse_rec_put32(h + 24, MUSE_REC_RATE);
    muse_rec_put32(h + 28, (uint32_t)((uint64_t)MUSE_REC_RATE * MUSE_REC_BLOCK / MUSE_REC_SPB));
    muse_rec_put16(h + 32, MUSE_REC_BLOCK);
    muse_rec_put16(h + 34, 4);
    muse_rec_put16(h + 36, 2);
    muse_rec_put16(h + 38, MUSE_REC_SPB);
    memcpy(h + 40, "fact", 4);
    muse_rec_put32(h + 44, 4);
    muse_rec_put32(h + 48, samples);
    memcpy(h + 52, "data", 4);
    muse_rec_put32(h + 56, data_bytes);
}

/* One block of MUSE_REC_SPB samples into MUSE_REC_BLOCK bytes. */
static inline void muse_rec_wav_block(muse_adpcm_t *s, const int16_t *pcm, uint8_t *out)
{
    muse_rec_put16(out, (uint16_t)pcm[0]);
    out[2] = (uint8_t)s->index;
    out[3] = 0;
    s->pred = pcm[0];
    muse_adpcm_encode_block(s, pcm + 1, MUSE_REC_SPB - 1, out + 4);
}
