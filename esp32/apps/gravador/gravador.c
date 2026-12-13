/*
 * Gravador: records meetings whole to the Watcher's microSD, through the
 * firmware's "recorder" device (components/muse/muse_recorder.h). The app is
 * only the controls: the recording goes on with the app closed, and the
 * recordings go to the Mac Mini by themselves (Wi-Fi), or off the card, or
 * over USB; the Mac transcribes them and tells the speakers apart.
 *
 * The wheel's click (or the big button) starts, pauses and resumes; Parar, on
 * the screen, stops (a click never ends a meeting by accident). Holding the
 * wheel 2 s closes the app, as everywhere; the recording keeps going.
 *
 * Build, from esp32/components/muse_apps/sdk:
 *   ~/gadget-venv/bin/python build.py ../../../apps/gravador/gravador.c -o ../../../apps/gravador/gravador.wasm
 */
#include "../../components/muse_apps/sdk/gadget.h"

GADGET_MANIFEST("{\"api\":\"1.2\",\"name\":\"gravador\",\"title\":\"Gravador\",\"icon\":\"mic\",\"color\":\"red\","
                "\"uses\":[\"recorder\"]}");

#define BG 0x121214
#define RING 0x23232B
#define RED 0xD64545
#define AMBER 0xC7A252
#define GRAY 0x8E8CA8
#define PALE 0xD8D5CC
#define GREEN 0x5FA87D
#define SLATE 0x3A3A46

#define TM_POLL 1
#define POLL_MS 500

/* The recorder's readings (muse_recorder.h), in order. */
enum { F_STATE, F_SECONDS, F_PENDING, F_SENT, F_FREE_MB, F_CARD, F_SYNC, F_SYNC_PCT, F_COUNT };
enum { S_IDLE, S_RECORDING, S_PAUSED, S_NO_CARD, S_FAILED };
enum { SYNC_OFF, SYNC_WAITING, SYNC_SENDING, SYNC_FAILED };

static int32_t rec;   /* the device, or 0 */
static int32_t act_start, act_pause, act_resume, act_stop;
static int32_t ring, state_label, time_label, info_label, main_button, main_label, stop_button;
static int32_t last_state = -1;
static float v[F_COUNT];

/* ---- text, without snprintf ---- */

static char *put_u(char *p, int32_t n, int32_t width)
{
    char tmp[10];
    int32_t k = 0;
    if (n < 0) n = 0;
    do {
        tmp[k++] = (char)('0' + n % 10);
        n /= 10;
    } while (n && k < 10);
    while (k < width) tmp[k++] = '0';
    while (k) *p++ = tmp[--k];
    return p;
}

static char *put_s(char *p, const char *s)
{
    while (*s) *p++ = *s++;
    return p;
}

/* "HH:MM:SS" */
static void show_time(int32_t secs)
{
    char buf[12], *p = buf;
    p = put_u(p, secs / 3600, 2);
    *p++ = ':';
    p = put_u(p, secs / 60 % 60, 2);
    *p++ = ':';
    p = put_u(p, secs % 60, 2);
    *p = '\0';
    ui_set_text(time_label, P_TEXT, buf);
}

/* ---- the screen ---- */

static int32_t label(int32_t font, int32_t color, int32_t dy)
{
    int32_t l = ui_create(W_LABEL, UI_ROOT);
    ui_set(l, P_TEXT_FONT, font);
    ui_set(l, P_TEXT_COLOR, color);
    ui_set(l, P_TEXT_ALIGN, TEXT_ALIGN_CENTER);
    ui_align(l, ALIGN_CENTER, 0, dy);
    return l;
}

static int32_t button(int32_t color, int32_t *text)
{
    int32_t b = ui_create(W_BUTTON, UI_ROOT);
    ui_set(b, P_BG_COLOR, color);
    ui_set(b, P_RADIUS, RADIUS_CIRCLE);
    ui_set(b, P_WIDTH, 132);
    ui_set(b, P_HEIGHT, 56);
    ui_on(b, UI_CLICKED);
    int32_t l = ui_create(W_LABEL, b);
    ui_set(l, P_TEXT_FONT, FONT_20);
    ui_set(l, P_TEXT_COLOR, PALE);
    ui_align(l, ALIGN_CENTER, 0, 0);
    if (text) *text = l;
    return b;
}

static void show_info(void)
{
    char buf[96], *p = buf;
    int32_t state = (int32_t)v[F_STATE];
    if (!rec) {
        p = put_s(p, "Este firmware nao tem\no gravador");
    } else if (state == S_NO_CARD) {
        p = put_s(p, "Coloque um cartao microSD");
    } else if (state == S_FAILED) {
        p = put_s(p, "Falha ao gravar no cartao.\nConfira o microSD.");
    } else {
        p = put_u(p, (int32_t)v[F_PENDING], 1);
        p = put_s(p, " para enviar, ");
        p = put_u(p, (int32_t)v[F_SENT], 1);
        p = put_s(p, " enviadas\n");
        int32_t sync = (int32_t)v[F_SYNC];
        if (sync == SYNC_SENDING) {
            p = put_s(p, "Enviando ao Mac ");
            p = put_u(p, (int32_t)v[F_SYNC_PCT], 1);
            p = put_s(p, "%");
        } else if (sync == SYNC_FAILED) {
            p = put_s(p, "Envio falhou, tento de novo");
        } else {
            int32_t mb = (int32_t)v[F_FREE_MB];
            p = put_u(p, mb / 1024, 1);
            *p++ = '.';
            p = put_u(p, mb % 1024 * 10 / 1024, 1);
            p = put_s(p, " GB livres");
            if (sync == SYNC_OFF) p = put_s(p, ", sem Wi-Fi");
        }
    }
    *p = '\0';
    ui_set_text(info_label, P_TEXT, buf);
}

static void show_state(int32_t state)
{
    int32_t active = state == S_RECORDING || state == S_PAUSED;
    int32_t accent = state == S_RECORDING ? RED : state == S_PAUSED ? AMBER : state >= S_NO_CARD ? GRAY : GREEN;
    ui_style(ring, PART_INDICATOR, P_ARC_COLOR, accent);
    ui_set(state_label, P_TEXT_COLOR, accent);
    ui_set_text(state_label, P_TEXT,
                !rec ? "SEM GRAVADOR"
                : state == S_RECORDING ? "GRAVANDO"
                : state == S_PAUSED ? "PAUSADO"
                : state == S_NO_CARD ? "SEM MICROSD"
                : state == S_FAILED ? "FALHOU"
                : "PRONTO");
    if (state == S_RECORDING) {
        ui_animate(state_label, P_OPA, 90, 800, EASE_IN_OUT | ANIM_REPEAT | ANIM_REVERSE);
    } else {
        ui_animate_stop(state_label, P_OPA);
        ui_set(state_label, P_OPA, OPA_COVER);
    }
    ui_set_text(main_label, P_TEXT, state == S_RECORDING ? "Pausar" : state == S_PAUSED ? "Continuar" : "Gravar");
    ui_set(main_button, P_BG_COLOR, state == S_RECORDING ? SLATE : RED);
    ui_set(main_button, P_DISABLED, !rec || state == S_NO_CARD);
    ui_set(stop_button, P_HIDDEN, !active);
    ui_align(main_button, ALIGN_CENTER, active ? -72 : 0, 96);
    ui_set(ring, P_VALUE, active ? 600 : 0);
    if (!active) show_time(0);
}

static void refresh(void)
{
    if (!rec) return;
    gadget_reading_t r;
    if (dev_read(rec, &r, sizeof r) < F_COUNT) return;
    for (int32_t i = 0; i < F_COUNT; i++) v[i] = r.v[i];
    int32_t state = (int32_t)v[F_STATE];
    if (state != last_state) {
        show_state(state);
        last_state = state;
    }
    if (state == S_RECORDING || state == S_PAUSED) {
        int32_t secs = (int32_t)v[F_SECONDS];
        show_time(secs);
        ui_set(ring, P_VALUE, secs % 60 * 10);   /* fills once a minute */
    }
    show_info();
}

static void call(int32_t action)
{
    if (rec && action >= 0) dev_call(rec, action, 0, 0, "");
    sys_timer(TM_POLL, 150, 0);   /* the answer shows soon, then the usual pace */
}

/* The wheel's click and the big button. */
static void primary(void)
{
    int32_t state = (int32_t)v[F_STATE];
    if (state == S_RECORDING) {
        call(act_pause);
    } else if (state == S_PAUSED) {
        call(act_resume);
    } else if (state != S_NO_CARD) {
        call(act_start);
    }
}

GADGET_EXPORT(on_start) void on_start(void)
{
    int32_t w = sys_info(INFO_SCREEN_WIDTH), h = sys_info(INFO_SCREEN_HEIGHT);
    int32_t side = w < h ? w : h;
    ui_set(UI_ROOT, P_BG_COLOR, BG);

    ring = ui_create(W_ARC, UI_ROOT);
    ui_set(ring, P_WIDTH, side - 16);
    ui_set(ring, P_HEIGHT, side - 16);
    ui_align(ring, ALIGN_CENTER, 0, 0);
    ui_set(ring, P_CLICKABLE, 0);
    ui_set(ring, P_ROTATION, 270);
    ui_set(ring, P_BG_START_ANGLE, 0);
    ui_set(ring, P_BG_END_ANGLE, 360);
    ui_set(ring, P_MIN_VALUE, 0);
    ui_set(ring, P_MAX_VALUE, 600);
    ui_set(ring, P_ARC_COLOR, RING);
    ui_set(ring, P_ARC_WIDTH, side / 30);
    ui_style(ring, PART_INDICATOR, P_ARC_WIDTH, side / 30);
    ui_style(ring, PART_INDICATOR, P_ARC_ROUNDED, 1);
    ui_style(ring, PART_KNOB, P_BG_OPA, OPA_TRANSP);
    ui_style(ring, PART_KNOB, P_PAD_ALL, 0);

    state_label = label(FONT_20, GRAY, -104);
    time_label = label(FONT_48, PALE, -44);
    info_label = label(FONT_14, GRAY, 26);
    ui_set(info_label, P_WIDTH, side - 90);
    ui_set(info_label, P_LONG_MODE, LONG_WRAP);

    main_button = button(RED, &main_label);
    int32_t stop_label;
    stop_button = button(SLATE, &stop_label);
    ui_set_text(stop_label, P_TEXT, "Parar");
    ui_align(stop_button, ALIGN_CENTER, 72, 96);

    rec = dev_find("recorder");
    if (rec > 0) {
        act_start = dev_action(rec, "start");
        act_pause = dev_action(rec, "pause");
        act_resume = dev_action(rec, "resume");
        act_stop = dev_action(rec, "stop");
        dev_open(rec, 0);   /* its events */
    } else {
        rec = 0;
    }
    show_state(S_IDLE);
    show_info();
    refresh();
    sys_timer(TM_POLL, POLL_MS, 1);
}

GADGET_EXPORT(on_event) void on_event(int32_t type, int32_t a, int32_t b)
{
    switch (type) {
    case EV_BUTTON:
        /* On the release: holding the wheel closes the app and never releases here. */
        if (b == BTN_UP && (a == BUTTON_PRIMARY || a == BUTTON_ENTER)) primary();
        break;
    case EV_UI:
        if (b != UI_CLICKED) break;
        if (a == main_button) primary();
        if (a == stop_button) call(act_stop);
        break;
    case EV_TIMER:
        if (a == TM_POLL) {
            refresh();
            sys_timer(TM_POLL, POLL_MS, 1);
        }
        break;
    case EV_DEV_EVENT:
    case EV_SCREEN:
        refresh();
        break;
    }
}

GADGET_EXPORT(on_stop) void on_stop(int32_t reason)
{
    (void)reason;
    if (rec) dev_close(rec);   /* the recording goes on: it is the firmware's */
}
