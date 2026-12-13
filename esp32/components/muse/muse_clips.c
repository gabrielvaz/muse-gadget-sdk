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

#include "muse_clips.h"

#include <dirent.h>
#include <strings.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "capabilities_registry.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "muse_audio.h"
#include "muse_state.h"

static const char *TAG = "muse_clips";

#define ROOT "/files"          /* muse_apps_store.c's FILES_ROOT */
#define TEXT_MAX 200           /* the text play() takes */
#define PICK_MAX 32            /* files one play() picks among */
#define LAST_MAX 8             /* folders whose last pick is remembered */

typedef struct {
    char text[TEXT_MAX + 1];
    uint8_t volume;
} play_t;

static SemaphoreHandle_t s_lock;
static play_t s_queue[MUSE_CLIPS_QUEUE];
static int s_head, s_count;
static atomic_bool s_stop;
static struct {
    uint32_t key;   /* the text's hash */
    uint32_t pick;  /* the file's */
} s_last[LAST_MAX];
static int s_last_next;

static uint32_t hash(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) {
        h = (h ^ (uint8_t)*s++) * 16777619u;
    }
    return h;
}

/* A name safe to join under ROOT: no "..", no empty segment. */
static bool path_ok(const char *p, size_t len)
{
    if (!len || p[0] != '/' || len > 96) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char c = p[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                  c == '.' || c == '/';
        if (!ok || (c == '.' && (i == 0 || p[i - 1] == '/'))) {
            return false;   /* no "..", no hidden names */
        }
    }
    return true;
}

static bool is_wav(const char *name)
{
    size_t n = strlen(name);
    return n > 4 && name[0] != '.' && !strcasecmp(name + n - 4, ".wav");
}

/* Fills out with the file to play for text: a file, or one picked from the
 * folders' .wav files. False if there's none. */
static bool resolve(const char *text, char *out, size_t out_cap)
{
    static char names[PICK_MAX][112];
    int n = 0;
    const char *p = text;
    while (*p && n < PICK_MAX) {
        const char *bar = strchr(p, '|');
        size_t len = bar ? (size_t)(bar - p) : strlen(p);
        if (path_ok(p, len)) {
            char full[112];
            snprintf(full, sizeof full, ROOT "%.*s", (int)len, p);
            while (strlen(full) > sizeof ROOT && full[strlen(full) - 1] == '/') {
                full[strlen(full) - 1] = '\0';
            }
            DIR *d = opendir(full);
            if (d) {
                struct dirent *e;
                while ((e = readdir(d)) && n < PICK_MAX) {
                    if (is_wav(e->d_name)) {
                        int w = snprintf(names[n], sizeof names[0], "%s/%s", full, e->d_name);
                        if (w > 0 && w < (int)sizeof names[0]) {
                            n++;   /* else too long a name: skipped */
                        }
                    }
                }
                closedir(d);
            } else if (is_wav(full)) {
                snprintf(names[n++], sizeof names[0], "%s", full);
            }
        }
        p = bar ? bar + 1 : p + len;
    }
    if (!n) {
        return false;
    }
    uint32_t key = hash(text);
    int slot = -1;
    for (int i = 0; i < LAST_MAX; i++) {
        if (s_last[i].key == key) {
            slot = i;
        }
    }
    int pick = (int)(esp_random() % (uint32_t)n);
    for (int tries = 0; n > 1 && slot >= 0 && hash(names[pick]) == s_last[slot].pick && tries < 8; tries++) {
        pick = (int)(esp_random() % (uint32_t)n);
    }
    if (slot < 0) {
        slot = s_last_next;
        s_last_next = (s_last_next + 1) % LAST_MAX;
    }
    s_last[slot].key = key;
    s_last[slot].pick = hash(names[pick]);
    snprintf(out, out_cap, "%s", names[pick]);
    return true;
}

static int16_t ulaw(uint8_t u)
{
    u = ~u;
    int t = ((u & 0x0F) << 3) + 0x84;
    t <<= (u & 0x70) >> 4;
    return (int16_t)((u & 0x80) ? 0x84 - t : t - 0x84);
}

static uint32_t le32(const uint8_t *b)
{
    return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24;
}

/* Plays one WAV file; false if it was cut short. */
static bool play_file(const char *path, int volume, bool (*abort)(void))
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        ESP_LOGW(TAG, "%s: can't open", path);
        return true;
    }
    uint8_t h[12];
    int format = 0;
    uint32_t data = 0;
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
        goto bad;
    }
    for (;;) {   /* the chunks, up to "data" */
        uint8_t c[8];
        if (fread(c, 1, 8, f) != 8) {
            goto bad;
        }
        uint32_t len = le32(c + 4);
        if (!memcmp(c, "fmt ", 4)) {
            uint8_t fmt[16];
            if (len < 16 || fread(fmt, 1, 16, f) != 16) {
                goto bad;
            }
            int tag = fmt[0] | fmt[1] << 8, channels = fmt[2] | fmt[3] << 8, bits = fmt[14] | fmt[15] << 8;
            if (channels != 1 || le32(fmt + 4) != MUSE_AUDIO_RATE || !((tag == 1 && bits == 16) || (tag == 7 && bits == 8))) {
                ESP_LOGW(TAG, "%s: not mono 16 kHz PCM16 or mu-law", path);
                fclose(f);
                return true;
            }
            format = tag;
            len -= 16;
        } else if (!memcmp(c, "data", 4)) {
            data = len;
            break;
        }
        if (fseek(f, (long)(len + (len & 1)), SEEK_CUR)) {
            goto bad;
        }
    }
    if (!format) {
        goto bad;
    }
    ESP_LOGI(TAG, "playing %s", path);
    static int16_t pcm[MUSE_AUDIO_CHUNK];
    static uint8_t raw[MUSE_AUDIO_CHUNK * 2];
    int gain = volume * 256 / 100;
    bool whole = true;
    while (data) {
        if (atomic_load(&s_stop) || (abort && abort())) {
            whole = false;
            break;
        }
        size_t bytes_per = format == 1 ? 2 : 1;
        size_t want = MUSE_AUDIO_CHUNK * bytes_per;
        if (want > data) {
            want = data - data % bytes_per;
        }
        size_t got = want ? fread(raw, 1, want, f) : 0;
        if (!got) {
            break;
        }
        data -= got;
        size_t frames = got / bytes_per;
        for (size_t i = 0; i < frames; i++) {
            int s = format == 1 ? (int16_t)(raw[2 * i] | raw[2 * i + 1] << 8) : ulaw(raw[i]);
            pcm[i] = (int16_t)(s * gain / 256);
        }
        muse_audio_write(pcm, frames);
    }
    muse_audio_write_end();
    fclose(f);
    return whole;
bad:
    ESP_LOGW(TAG, "%s: not a WAV file", path);
    fclose(f);
    return true;
}

static const capability_field_t s_play_params[] = {
    { "volume", "%", 0, 100 },
};
static const capability_action_t s_actions[] = {
    { "play",
      "Plays a WAV clip from the gadget's own files: a file or a folder (then one of its .wav files at random, never "
      "the same twice in a row); several joined by '|' pick among all. Mono 16 kHz, PCM16 or mu-law. Queued, up to 4.",
      s_play_params, 1, true },
    { "stop", "Drops queued clips and cuts the one playing.", NULL, 0, false },
};
static const char *const s_events[] = { "done" };

static int clips_call(const capability_t *dev, int action, const float *params, int n_params, const char *text)
{
    (void)dev;
    if (action == 1) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_count = 0;
        xSemaphoreGive(s_lock);
        atomic_store(&s_stop, true);
        return 0;
    }
    if (action != 0 || !text || !*text || strlen(text) > TEXT_MAX) {
        return -1;
    }
    muse_mode_t mode = muse_state_mode(NULL);
    if (mode == MUSE_MODE_LISTENING || mode == MUSE_MODE_SPEAKING || mode == MUSE_MODE_OFF) {
        return -1;   /* Muse's turn comes first */
    }
    int r = -1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_count < MUSE_CLIPS_QUEUE) {
        play_t *p = &s_queue[(s_head + s_count) % MUSE_CLIPS_QUEUE];
        snprintf(p->text, sizeof p->text, "%s", text);
        p->volume = (uint8_t)(n_params > 0 ? params[0] : 100);
        s_count++;
        r = 0;
    }
    xSemaphoreGive(s_lock);
    if (!r) {
        atomic_store(&s_stop, false);
        muse_state_nudge();   /* the voice task */
    }
    return r;
}

static const capability_t s_clips = {
    .name = "clips",
    .desc = "Plays sound clips (voice lines, music) stored on the gadget's own flash, through its speaker. Works "
            "offline. Put WAV files there with files.put; a play waits while Muse listens or speaks.",
    .actions = s_actions,
    .n_actions = 2,
    .events = s_events,
    .n_events = 1,
    .call = clips_call,
};

void muse_clips_register(void)
{
    if (!s_lock && !(s_lock = xSemaphoreCreateMutex())) {
        return;
    }
    capabilities_registry_register(&s_clips);
}

bool muse_clips_pending(void)
{
    return s_lock && s_count > 0;
}

void muse_clips_play(bool (*abort)(void))
{
    if (!s_lock) {
        return;
    }
    bool played = false;
    for (;;) {
        play_t p;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool any = s_count > 0;
        if (any) {
            p = s_queue[s_head];
            s_head = (s_head + 1) % MUSE_CLIPS_QUEUE;
            s_count--;
        }
        xSemaphoreGive(s_lock);
        if (!any) {
            break;
        }
        char path[112];
        if (!resolve(p.text, path, sizeof path)) {
            ESP_LOGW(TAG, "no clip at %s", p.text);
            continue;
        }
        played = true;
        if (!play_file(path, p.volume, abort)) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            if (!atomic_load(&s_stop)) {
                s_count = 0;   /* aborted by a press: the rest goes too */
            }
            xSemaphoreGive(s_lock);
            atomic_store(&s_stop, false);
            break;
        }
    }
    if (played) {
        capabilities_registry_event(&s_clips, 0);
    }
}
