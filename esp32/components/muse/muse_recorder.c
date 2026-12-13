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

#include "muse_recorder.h"

/* Paths are a folder and a name checked to be short (is_wav, name_ok): GCC
 * can't see that, and a cut path would only fail to open. */
#pragma GCC diagnostic ignored "-Wformat-truncation"

#include <dirent.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <strings.h>
#include <unistd.h>

#include "capabilities_registry.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "muse_adpcm.h"
#include "muse_rec_wav.h"
#include "muse_sd.h"
#include "muse_state.h"
#include "muse_wifi.h"

static const char *TAG = "muse_rec";

#define REC_DIR MUSE_SD_ROOT "/gravacoes"
#define SENT_DIR REC_DIR "/enviadas"
#define MARK REC_DIR "/aberta.txt"   /* the name of the recording open, for repair after power loss */
#define CFG_PATH "/files/gravador.cfg"

#define RATE MUSE_REC_RATE
#define BLOCK_ALIGN MUSE_REC_BLOCK
#define SPB MUSE_REC_SPB
#define HDR MUSE_REC_HDR
#define RING_BYTES (256 * 1024)                /* 8 s of PCM: rides out a slow card */
#define OUT_BLOCKS 16                          /* written 16 KB at a time */
#define HEADER_EVERY_US (30 * 1000000LL)
#define SYNC_RETRY_US (5 * 60 * 1000000LL)
#define SYNC_AFTER_STOP_US (5 * 1000000LL)
#define NAME_MAX_LEN 40
#define READ_MAX 3072                          /* rec.read's largest piece */
#define FAST_IDLE_US (20 * 1000000LL)

typedef enum { ST_IDLE, ST_RECORDING, ST_PAUSED } rec_state_t;
typedef enum { CMD_START, CMD_PAUSE, CMD_RESUME, CMD_STOP, CMD_SYNC } rec_cmd_t;
typedef enum { SYNC_OFF, SYNC_WAITING, SYNC_SENDING, SYNC_FAILED } sync_state_t;
enum { EV_STARTED, EV_STOPPED, EV_FAILED, EV_SYNCED };

static const capability_field_t s_fields[] = {
    {"state", "", 0, 4},
    {"seconds", "s", 0, 0},
    {"pending", "", 0, 0},
    {"sent", "", 0, 0},
    {"free_mb", "MB", 0, 0},
    {"card", "", 0, 1},
    {"sync", "", 0, 3},
    {"sync_pct", "%", 0, 100},
};

static const capability_action_t s_actions[] = {
    {"start", "Start recording the room to the microSD, whole", NULL, 0, false},
    {"pause", "Pause the recording", NULL, 0, false},
    {"resume", "Resume a paused recording", NULL, 0, false},
    {"stop", "Stop and close the recording", NULL, 0, false},
    {"sync", "Send the recordings waiting to the computer now", NULL, 0, false},
};

static const char *const s_events[] = {"started", "stopped", "failed", "synced"};

static int dev_read(const capability_t *dev, float *v);
static int dev_call(const capability_t *dev, int action, const float *params, int n_params, const char *text);

static const capability_t s_dev = {
    .name = "recorder",
    .desc = "Meeting recorder: records the room whole to the microSD; a computer transcribes it later",
    .fields = s_fields,
    .n_fields = sizeof(s_fields) / sizeof(s_fields[0]),
    .actions = s_actions,
    .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
    .events = s_events,
    .n_events = sizeof(s_events) / sizeof(s_events[0]),
    .read = dev_read,
    .call = dev_call,
};

/* Shared with the voice task and readers. */
static _Atomic int s_state = ST_IDLE;
static _Atomic uint32_t s_samples;     /* captured into the recording open */
static _Atomic uint32_t s_dropped;     /* chunks the ring had no room for */
static _Atomic int s_pending, s_sent, s_free_mb = -1;
static _Atomic int s_sync = SYNC_OFF, s_sync_pct;
static _Atomic bool s_failed;
static char s_open_name[NAME_MAX_LEN];  /* the recording open, "" when none */

static StreamBufferHandle_t s_ring;
static QueueHandle_t s_cmds;

/* The writer task's own. */
static FILE *s_f;
static muse_adpcm_t s_enc;
static int16_t *s_blk;
static size_t s_blk_n;
static uint8_t *s_out;
static size_t s_out_n;
static uint32_t s_blocks;
static int64_t s_header_at;
static int64_t s_sync_at;
static bool s_sync_forced;
static bool s_counts_dirty = true;

/* ---------------------------------------------------------------- WAV */

static bool write_header(FILE *f, uint32_t blocks)
{
    uint8_t h[HDR];
    muse_rec_wav_header(h, blocks * BLOCK_ALIGN, blocks * SPB);
    long at = ftell(f);
    bool ok = fseek(f, 0, SEEK_SET) == 0 && fwrite(h, 1, HDR, f) == HDR;
    ok = fseek(f, at < HDR ? HDR : at, SEEK_SET) == 0 && ok;
    return ok;
}

static void encode_block(const int16_t *pcm, uint8_t *out)
{
    muse_rec_wav_block(&s_enc, pcm, out);
}

/* A recording a power cut left open: its header says what the file holds. */
static void repair(void)
{
    FILE *m = fopen(MARK, "r");
    if (!m) {
        return;
    }
    char name[NAME_MAX_LEN] = "";
    if (fgets(name, sizeof(name), m)) {
        name[strcspn(name, "\r\n")] = '\0';
    }
    fclose(m);
    char path[96];
    struct stat st;
    snprintf(path, sizeof(path), REC_DIR "/%s", name);
    if (name[0] && stat(path, &st) == 0 && st.st_size >= HDR) {
        uint32_t blocks = (uint32_t)((st.st_size - HDR) / BLOCK_ALIGN);
        FILE *f = fopen(path, "r+b");
        if (f) {
            uint8_t h[HDR];
            muse_rec_wav_header(h, blocks * BLOCK_ALIGN, blocks * SPB);
            fwrite(h, 1, HDR, f);
            fclose(f);
            truncate(path, HDR + (off_t)blocks * BLOCK_ALIGN);
            ESP_LOGW(TAG, "%s repaired: %lu s kept", name, (unsigned long)((uint64_t)blocks * SPB / RATE));
        }
    }
    unlink(MARK);
}

/* ---------------------------------------------------------------- the card */

static bool is_wav(const char *n)
{
    size_t l = strlen(n);
    return l > 4 && l < NAME_MAX_LEN && n[0] != '.' && !strcasecmp(n + l - 4, ".wav");
}

static int count_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) {
        return 0;
    }
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        n += e->d_type != DT_DIR && is_wav(e->d_name);
    }
    closedir(d);
    return n;
}

static void refresh_counts(void)
{
    if (!muse_sd_mounted()) {
        s_free_mb = -1;
        return;
    }
    int pending = count_dir(REC_DIR) - (s_f ? 1 : 0);
    s_pending = pending < 0 ? 0 : pending;
    s_sent = count_dir(SENT_DIR);
    uint32_t free_mb, total_mb;
    s_free_mb = muse_sd_space(&free_mb, &total_mb) ? (int)free_mb : -1;
    s_counts_dirty = false;
}

static bool card_ready(void)
{
    if (muse_sd_mount() != ESP_OK) {
        return false;
    }
    mkdir(REC_DIR, 0775);
    mkdir(SENT_DIR, 0775);
    return true;
}

/* A write failed: the card is full or out. What's written so far stays. */
static void fail(const char *why)
{
    ESP_LOGE(TAG, "recording stopped: %s", why);
    s_state = ST_IDLE;
    if (s_f) {
        write_header(s_f, s_blocks);
        fclose(s_f);
        s_f = NULL;
    }
    s_open_name[0] = '\0';
    unlink(MARK);
    s_failed = true;
    muse_sd_unmount();
    s_counts_dirty = true;
    capabilities_registry_event(&s_dev, EV_FAILED);
}

static bool flush_out(void)
{
    if (!s_out_n) {
        return true;
    }
    if (fwrite(s_out, 1, s_out_n, s_f) != s_out_n) {
        fail("card write");
        return false;
    }
    s_out_n = 0;
    return true;
}

/* Everything captured so far, encoded and (by blocks of 16) written. */
static void drain(void)
{
    static int16_t pcm[512];
    size_t got;
    while (s_f && (got = xStreamBufferReceive(s_ring, pcm, sizeof(pcm), 0)) > 0) {
        size_t n = got / 2;
        for (size_t i = 0; i < n; i++) {
            s_blk[s_blk_n++] = pcm[i];
            if (s_blk_n == SPB) {
                encode_block(s_blk, s_out + s_out_n);
                s_out_n += BLOCK_ALIGN;
                s_blocks++;
                s_blk_n = 0;
                if (s_out_n == OUT_BLOCKS * BLOCK_ALIGN && !flush_out()) {
                    return;
                }
            }
        }
    }
}

static void start(void)
{
    if (s_f) {
        return;
    }
    s_failed = false;
    if (!card_ready()) {
        s_counts_dirty = true;
        capabilities_registry_event(&s_dev, EV_FAILED);
        return;
    }
    char name[NAME_MAX_LEN], path[96];
    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    if (t.tm_year + 1900 >= 2024) {
        strftime(name, sizeof(name), "%Y%m%d-%H%M%S.wav", &t);
    } else {   /* no clock yet: numbered */
        for (int i = 1; i < 10000; i++) {
            snprintf(name, sizeof(name), "gravacao-%04d.wav", i);
            snprintf(path, sizeof(path), REC_DIR "/%s", name);
            struct stat st;
            char sent[96];
            snprintf(sent, sizeof(sent), SENT_DIR "/%s", name);
            if (stat(path, &st) != 0 && stat(sent, &st) != 0) {
                break;
            }
        }
    }
    snprintf(path, sizeof(path), REC_DIR "/%s", name);
    s_f = fopen(path, "wb");
    uint8_t h[HDR];
    muse_rec_wav_header(h, 0, 0);
    if (!s_f || fwrite(h, 1, HDR, s_f) != HDR) {
        if (s_f) {
            fclose(s_f);
            s_f = NULL;
        }
        fail("can't create the file");
        return;
    }
    FILE *m = fopen(MARK, "w");
    if (m) {
        fprintf(m, "%s\n", name);
        fclose(m);
    }
    snprintf(s_open_name, sizeof(s_open_name), "%s", name);
    memset(&s_enc, 0, sizeof(s_enc));
    s_blk_n = s_out_n = 0;
    s_blocks = 0;
    s_samples = 0;
    s_dropped = 0;
    xStreamBufferReset(s_ring);   /* nobody feeds it yet: the state is still idle */
    s_header_at = esp_timer_get_time() + HEADER_EVERY_US;
    s_state = ST_RECORDING;
    s_counts_dirty = true;
    ESP_LOGI(TAG, "recording %s", name);
    capabilities_registry_event(&s_dev, EV_STARTED);
    muse_state_nudge();
}

static void stop(void)
{
    if (!s_f) {
        return;
    }
    s_state = ST_IDLE;
    vTaskDelay(pdMS_TO_TICKS(60));   /* a chunk on its way lands first */
    drain();
    if (!s_f) {
        return;   /* drain failed it */
    }
    if (s_blk_n) {   /* the last block, filled with silence */
        memset(s_blk + s_blk_n, 0, (SPB - s_blk_n) * sizeof(int16_t));
        encode_block(s_blk, s_out + s_out_n);
        s_out_n += BLOCK_ALIGN;
        s_blocks++;
        s_blk_n = 0;
    }
    if (!flush_out()) {
        return;
    }
    bool ok = write_header(s_f, s_blocks);
    ok = fclose(s_f) == 0 && ok;
    s_f = NULL;
    unlink(MARK);
    ESP_LOGI(TAG, "%s closed: %lu s, %lu chunks dropped%s", s_open_name,
             (unsigned long)((uint64_t)s_blocks * SPB / RATE), (unsigned long)s_dropped, ok ? "" : ", header not written");
    s_open_name[0] = '\0';
    s_counts_dirty = true;
    s_sync_at = esp_timer_get_time() + SYNC_AFTER_STOP_US;
    capabilities_registry_event(&s_dev, EV_STOPPED);
}

/* ---------------------------------------------------------------- Wi-Fi */

static bool load_cfg(char *url, size_t url_n, char *token, size_t token_n)
{
    FILE *f = fopen(CFG_PATH, "r");
    if (!f) {
        return false;
    }
    char line[160];
    url[0] = token[0] = '\0';
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strncmp(line, "url=", 4)) {
            snprintf(url, url_n, "%s", line + 4);
        } else if (!strncmp(line, "token=", 6)) {
            snprintf(token, token_n, "%s", line + 6);
        }
    }
    fclose(f);
    size_t l = strlen(url);
    while (l && url[l - 1] == '/') {
        url[--l] = '\0';
    }
    return url[0] != '\0';
}

/* 1 sent, 0 failed, -1 given up for a command waiting. */
static int upload(const char *base, const char *token, const char *name)
{
    char path[96], url[224];
    snprintf(path, sizeof(path), REC_DIR "/%s", name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 0;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    snprintf(url, sizeof(url), "%s/upload?name=%s&size=%ld", base, name, size);
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 20000,
    };
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    if (!h) {
        fclose(f);
        return 0;
    }
    esp_http_client_set_header(h, "Content-Type", "audio/wav");
    if (token[0]) {
        esp_http_client_set_header(h, "X-Token", token);
    }
    int result = 0;
    static uint8_t buf[8192];
    if (esp_http_client_open(h, (int)size) == ESP_OK) {
        long sent = 0;
        result = 1;
        while (sent < size) {
            if (uxQueueMessagesWaiting(s_cmds)) {
                result = -1;
                break;
            }
            size_t n = fread(buf, 1, sizeof(buf), f);
            if (!n) {
                result = 0;
                break;
            }
            size_t off = 0;
            while (off < n) {
                int w = esp_http_client_write(h, (const char *)buf + off, (int)(n - off));
                if (w <= 0) {
                    break;
                }
                off += (size_t)w;
            }
            if (off < n) {
                result = 0;
                break;
            }
            sent += (long)n;
            s_sync_pct = (int)(sent * 100 / (size ? size : 1));
        }
        if (result == 1) {
            esp_http_client_fetch_headers(h);
            int status = esp_http_client_get_status_code(h);
            if (status != 200 && status != 201) {
                ESP_LOGW(TAG, "%s: the computer answered HTTP %d", name, status);
                result = 0;
            }
        }
    } else {
        ESP_LOGW(TAG, "%s: no connection to %s", name, base);
    }
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    fclose(f);
    return result;
}

static void sync_now(void)
{
    static char url[160], token[80];
    if (!load_cfg(url, sizeof(url), token, sizeof(token))) {
        s_sync = SYNC_OFF;
        return;
    }
    if (s_sync == SYNC_OFF) {
        s_sync = SYNC_WAITING;
    }
    int64_t now = esp_timer_get_time();
    if (s_f || now < s_sync_at || !s_pending || !muse_wifi_connected() ||
        (muse_state_on_battery() && !s_sync_forced)) {
        return;
    }
    if (!card_ready()) {
        return;
    }
    DIR *d = opendir(REC_DIR);
    if (!d) {
        return;
    }
    s_sync = SYNC_SENDING;
    int sent = 0, failed = 0;
    bool interrupted = false;
    struct dirent *e;
    char names[8][NAME_MAX_LEN];
    int n = 0;
    while (n < 8 && (e = readdir(d))) {   /* a few at a time: renames change the folder */
        if (e->d_type != DT_DIR && is_wav(e->d_name)) {
            snprintf(names[n++], NAME_MAX_LEN, "%s", e->d_name);
        }
    }
    closedir(d);
    for (int i = 0; i < n && !interrupted; i++) {
        s_sync_pct = 0;
        ESP_LOGI(TAG, "sending %s", names[i]);
        int r = upload(url, token, names[i]);
        if (r == 1) {
            char from[96], to[96];
            snprintf(from, sizeof(from), REC_DIR "/%s", names[i]);
            snprintf(to, sizeof(to), SENT_DIR "/%s", names[i]);
            rename(from, to);
            sent++;
        } else if (r < 0) {
            interrupted = true;
        } else {
            failed++;
            break;
        }
    }
    refresh_counts();
    s_sync_pct = 0;
    if (failed) {
        s_sync = SYNC_FAILED;
        s_sync_at = esp_timer_get_time() + SYNC_RETRY_US;
    } else {
        s_sync = SYNC_WAITING;
        s_sync_forced = s_sync_forced && s_pending > 0 && !interrupted;
    }
    if (sent) {
        ESP_LOGI(TAG, "%d recording(s) sent", sent);
        capabilities_registry_event(&s_dev, EV_SYNCED);
    }
}

/* ---------------------------------------------------------------- the task */

static void rec_task(void *arg)
{
    (void)arg;
    if (card_ready()) {
        repair();
    }
    refresh_counts();
    int64_t idle_check = 0;
    for (;;) {
        uint8_t cmd;
        TickType_t wait = pdMS_TO_TICKS(s_f ? 100 : 1000);
        if (xQueueReceive(s_cmds, &cmd, wait) == pdTRUE) {
            switch (cmd) {
            case CMD_START:
                start();
                break;
            case CMD_PAUSE:
                if (s_state == ST_RECORDING) {
                    s_state = ST_PAUSED;
                }
                break;
            case CMD_RESUME:
                if (s_f && s_state == ST_PAUSED) {
                    s_state = ST_RECORDING;
                    muse_state_nudge();
                }
                break;
            case CMD_STOP:
                stop();
                break;
            case CMD_SYNC:
                s_sync_forced = true;
                s_sync_at = 0;
                break;
            }
        }
        if (s_f) {
            drain();
            if (s_f && esp_timer_get_time() >= s_header_at) {
                if (!flush_out()) {
                    continue;
                }
                write_header(s_f, s_blocks);
                fflush(s_f);
                fsync(fileno(s_f));
                s_header_at = esp_timer_get_time() + HEADER_EVERY_US;
            }
            continue;
        }
        int64_t now = esp_timer_get_time();
        if (s_counts_dirty || now >= idle_check) {
            if (!muse_sd_mounted()) {
                card_ready();
            }
            refresh_counts();
            idle_check = now + 30 * 1000000LL;
        }
        sync_now();
    }
}

/* ---------------------------------------------------------------- the device */

static int dev_read(const capability_t *dev, float *v)
{
    (void)dev;
    int st = s_state;
    int state = st == ST_RECORDING ? 1 : st == ST_PAUSED ? 2 : !muse_sd_mounted() ? 3 : s_failed ? 4 : 0;
    v[0] = (float)state;
    v[1] = st == ST_IDLE ? 0 : (float)(s_samples / RATE);
    v[2] = (float)s_pending;
    v[3] = (float)s_sent;
    v[4] = (float)(s_free_mb < 0 ? 0 : s_free_mb);
    v[5] = muse_sd_mounted() ? 1 : 0;
    v[6] = (float)s_sync;
    v[7] = (float)s_sync_pct;
    return 8;
}

static int dev_call(const capability_t *dev, int action, const float *params, int n_params, const char *text)
{
    (void)dev;
    (void)params;
    (void)n_params;
    (void)text;
    if (action < CMD_START || action > CMD_SYNC) {
        return -1;
    }
    uint8_t cmd = (uint8_t)action;
    return xQueueSend(s_cmds, &cmd, 0) == pdTRUE ? 0 : -1;
}

bool muse_recorder_capturing(void)
{
    return s_ring && s_state == ST_RECORDING;
}

void muse_recorder_feed(const int16_t *pcm, size_t frames)
{
    size_t bytes = frames * sizeof(int16_t);
    if (s_state != ST_RECORDING) {
        return;
    }
    if (xStreamBufferSpacesAvailable(s_ring) < bytes) {   /* whole chunks only: never half a sample */
        s_dropped++;
        return;
    }
    xStreamBufferSend(s_ring, pcm, bytes, 0);
    s_samples += (uint32_t)frames;
}

void muse_recorder_register(void)
{
    if (!muse_sd_available() || s_ring) {
        return;
    }
    uint8_t *ring = heap_caps_malloc(RING_BYTES + 1, MALLOC_CAP_SPIRAM);
    static StaticStreamBuffer_t ring_ctl;
    s_blk = heap_caps_malloc(SPB * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    s_out = heap_caps_malloc(OUT_BLOCKS * BLOCK_ALIGN, MALLOC_CAP_SPIRAM);
    s_cmds = xQueueCreate(8, 1);
    if (!ring || !s_blk || !s_out || !s_cmds) {
        ESP_LOGE(TAG, "no memory for the recorder");
        return;
    }
    s_ring = xStreamBufferCreateStatic(RING_BYTES, 2, ring, &ring_ctl);
    if (xTaskCreatePinnedToCore(rec_task, "muse_rec", 6144, NULL, 4, NULL, 1) != pdPASS) {
        ESP_LOGE(TAG, "no recorder task");
        return;
    }
    capabilities_registry_register(&s_dev);
}

/* ---------------------------------------------------------------- the console */

static esp_timer_handle_t s_fast_timer;

/* The console's speed, where it is a UART (the Watcher's USB-C goes to a CH342). */
#if CONFIG_ESP_CONSOLE_UART
#include "driver/uart.h"
static bool set_baud(int baud)
{
    uart_wait_tx_done(CONFIG_ESP_CONSOLE_UART_NUM, pdMS_TO_TICKS(500));
    return uart_set_baudrate(CONFIG_ESP_CONSOLE_UART_NUM, baud ? baud : CONFIG_ESP_CONSOLE_UART_BAUDRATE) == ESP_OK;
}
#define CAN_SET_BAUD 1
#else
static bool set_baud(int baud)
{
    (void)baud;
    return false;
}
#define CAN_SET_BAUD 0
#endif

static void fast_off(void *arg)
{
    (void)arg;
    set_baud(0);
}

static void say(const char *json)
{
    printf("@rec %s\n", json);
    fflush(stdout);
}

static bool name_ok(const char *n)
{
    if (!is_wav(n)) {
        return false;
    }
    for (const char *p = n; *p; p++) {
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '-' ||
              *p == '_' || *p == '.')) {
            return false;
        }
    }
    return true;
}

/* REC_DIR or SENT_DIR, whichever holds it. */
static bool find(const char *name, char *path, size_t n, bool *sent)
{
    struct stat st;
    snprintf(path, n, REC_DIR "/%s", name);
    if (stat(path, &st) == 0) {
        *sent = false;
        return true;
    }
    snprintf(path, n, SENT_DIR "/%s", name);
    *sent = true;
    return stat(path, &st) == 0;
}

static void list_dir(const char *dir, bool sent, bool *first)
{
    DIR *d = opendir(dir);
    if (!d) {
        return;
    }
    struct dirent *e;
    char path[96];
    while ((e = readdir(d))) {
        if (e->d_type == DT_DIR || !is_wav(e->d_name) || !strcmp(e->d_name, s_open_name)) {
            continue;
        }
        struct stat st;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        long size = stat(path, &st) == 0 ? (long)st.st_size : 0;
        printf("%s{\"name\":\"%s\",\"size\":%ld,\"sent\":%s}", *first ? "" : ",", e->d_name, size,
               sent ? "true" : "false");
        *first = false;
    }
    closedir(d);
}

bool muse_recorder_console(const char *line)
{
    if (strncmp(line, "rec.", 4)) {
        return false;
    }
    if (s_fast_timer) {
        esp_timer_stop(s_fast_timer);
    }
    if (!muse_sd_available()) {
        say("{\"ok\":false,\"error\":\"no card slot\"}");
        return true;
    }
    if (!muse_sd_mounted() && muse_sd_mount() != ESP_OK) {
        say("{\"ok\":false,\"error\":\"no card\"}");
        return true;
    }
    if (!strcmp(line, "rec.list")) {
        bool first = true;
        printf("@rec {\"ok\":true,\"recording\":\"%s\",\"files\":[", s_open_name);
        list_dir(REC_DIR, false, &first);
        list_dir(SENT_DIR, true, &first);
        printf("]}\n");
        fflush(stdout);
    } else if (!strncmp(line, "rec.read=", 9)) {
        char name[NAME_MAX_LEN + 1] = "", path[96];
        long offset = -1, len = 0;
        bool sent;
        static uint8_t *data;
        static unsigned char *text;
        if (!data) {
            data = heap_caps_malloc(READ_MAX, MALLOC_CAP_SPIRAM);
            text = heap_caps_malloc(READ_MAX * 4 / 3 + 8, MALLOC_CAP_SPIRAM);
        }
        if (sscanf(line + 9, "%40s %ld %ld", name, &offset, &len) != 3 || !name_ok(name) || offset < 0 || len <= 0 ||
            len > READ_MAX || !data || !text) {
            say("{\"ok\":false,\"error\":\"rec.read=NAME OFFSET LEN (LEN up to 3072)\"}");
        } else if (!strcmp(name, s_open_name) || !find(name, path, sizeof(path), &sent)) {
            say("{\"ok\":false,\"error\":\"no such recording, or it is still recording\"}");
        } else {
            FILE *f = fopen(path, "rb");
            size_t n = 0;
            long size = 0;
            if (f) {
                fseek(f, 0, SEEK_END);
                size = ftell(f);
                fseek(f, offset, SEEK_SET);
                n = fread(data, 1, (size_t)len, f);
                fclose(f);
            }
            size_t out = 0;
            mbedtls_base64_encode(text, READ_MAX * 4 / 3 + 8, &out, data, n);
            text[out] = '\0';
            printf("@rec {\"ok\":%s,\"offset\":%ld,\"n\":%u,\"size\":%ld,\"data\":\"%s\"}\n", f ? "true" : "false",
                   offset, (unsigned)n, size, (const char *)text);
            fflush(stdout);
        }
    } else if (!strncmp(line, "rec.sent=", 9)) {
        char from[96], to[96];
        bool sent;
        if (!name_ok(line + 9) || !find(line + 9, from, sizeof(from), &sent)) {
            say("{\"ok\":false,\"error\":\"no such recording\"}");
        } else {
            snprintf(to, sizeof(to), SENT_DIR "/%s", line + 9);
            bool ok = sent || rename(from, to) == 0;
            s_counts_dirty = true;
            say(ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"rename\"}");
        }
    } else if (!strncmp(line, "rec.fast=", 9)) {
        int baud = atoi(line + 9);
        if (!CAN_SET_BAUD || (baud && baud != 230400 && baud != 460800 && baud != 921600)) {
            say("{\"ok\":false,\"error\":\"rec.fast=230400, 460800, 921600 or 0\"}");
            return true;
        }
        say("{\"ok\":true}");
        vTaskDelay(pdMS_TO_TICKS(50));   /* the answer leaves at the old speed */
        set_baud(baud);
    } else {
        say("{\"ok\":false,\"error\":\"rec.list, rec.read=, rec.sent=, rec.fast=\"}");
    }
    if (!s_fast_timer) {
        const esp_timer_create_args_t a = {.callback = fast_off, .name = "rec_fast"};
        esp_timer_create(&a, &s_fast_timer);
    }
    if (s_fast_timer) {
        esp_timer_start_once(s_fast_timer, FAST_IDLE_US);
    }
    return true;
}
