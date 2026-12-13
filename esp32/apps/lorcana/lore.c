/*
 * Lore: the two-player Disney Lorcana lore counter as a Muse gadget app
 * (WebAssembly, apps API 1.2), for the launcher of a Muse firmware built
 * with MUSE_APPS=1. The same rules as the standalone firmware: they come
 * from ../lore_core.c, compiled in.
 *
 * The screen is split across the middle: player 1 on the bottom half, player
 * 2 on the top half turned 180 degrees. Each half is two touch areas: its
 * left side counts -1, its right side +1. Its count, its name and its
 * progress to 20 along the rim.
 *
 *   tap right / left of a half   +1 / -1 for that player (selects them)
 *   long press                   the menu
 *   swipe left to right          the game chart (as that player sees it)
 *   swipe right to left          the menu; on the chart, back
 *   wheel turn                   +1 / -1 for the selected player
 *   wheel click                  select the other player
 *   wheel held 1 s               "Zerar os dois?": click resets, turn cancels
 *
 * The win's voice line and fanfare come from the gadget's "clips" device
 * (components/muse/muse_clips.c): WAV files on the gadget's own flash, put
 * there once over USB (tools/upload_audio.py), played with no network. A
 * voice line from /lorcana/voz/<kind> or /lorcana/voz/todos, then a tune
 * from /lorcana/fanfarra. Without that device, tones on a "speaker" device.
 *
 * Differences from the firmware, from what the apps API offers: nothing is
 * kept when the app closes (state_save needs the VM, so offline it can't);
 * digits are images (apps only have Montserrat up to 48 px); no tap clicks;
 * the gadget's own settings handle screen sleep and power; holding the wheel
 * 2 s closes the app (the firmware's exit hold).
 *
 * Build, from esp32/components/muse_apps/sdk:
 *   ~/gadget-venv/bin/python build.py ../../../apps/lorcana/lore.c \
 *       ../../../apps/lorcana/lore_core.c -o ../../../apps/lorcana/lore.wasm
 */
#include "../../components/muse_apps/sdk/gadget.h"
#include "lore_core.h"
#include "digits.h"

GADGET_MANIFEST("{\"api\":\"1.2\",\"name\":\"lore\",\"title\":\"Lore\",\"icon\":\"star\",\"color\":\"yellow\","
                "\"requires\":[\"touch\"],\"uses\":[\"battery\",\"speaker\",\"clips\"]}");

/* ---- Themes (the menu's "Tema"): the firmware's, names without accents
 * (the apps' fonts are ASCII). ---- */
typedef struct {
    const char *name;
    int32_t bg, bg_sel, ring, accent, text, muted, dim, pad, alt;
} theme_t;

static const theme_t THEMES[LORE_THEMES] = {
    { "Noite", 0x0B1026, 0x161F42, 0x1E2748, 0xE8B44A, 0xF4F1E8, 0x8C93B0, 0x4A5270, 0x46538A, 0x6FA8FF },
    { "Fogo",  0x1A0A08, 0x2E140F, 0x3A1D16, 0xFF8A3D, 0xFFF1E6, 0xB8938A, 0x6B4A42, 0x7A3A2A, 0x5EC8FF },
    { "Mata",  0x07160F, 0x0F2A1D, 0x163A28, 0x7BE0A0, 0xEEF8F0, 0x8FB3A0, 0x3F6152, 0x2E6B4E, 0xFF9F6B },
    { "Mar",   0x051622, 0x0B2A3D, 0x113A52, 0x4FD3F0, 0xEAF8FC, 0x88AFC0, 0x3B5E70, 0x1F6A88, 0xFFB04A },
    { "Uva",   0x140A22, 0x25143D, 0x311B52, 0xC890FF, 0xF5EEFF, 0xA898C2, 0x5A4878, 0x5E3A90, 0x7BE0A0 },
    { "Dia",   0xF3EFE4, 0xE3DCC8, 0xD6CDB5, 0xB9791B, 0x1B1F2E, 0x6B6656, 0xB3AA94, 0xC9BFA4, 0x2F6FD0 },
    { "Lore",  0x0A0F24, 0x141C3C, 0x1E2748, 0xE8B44A, 0xF4F1E8, 0x8C93B0, 0x4A5270, 0x46538A, 0x6FA8FF },
    { "Rubi",  0x1C070C, 0x33101A, 0x451624, 0xFF4D6D, 0xFFEFF2, 0xC2939C, 0x6E3E48, 0x8A2A3C, 0x5ED0E0 },
    { "Prata", 0x111418, 0x1E242B, 0x2A323B, 0xB8C4D0, 0xF2F5F8, 0x8D97A3, 0x4B545E, 0x4F5C6A, 0xFFB04A },
    { "Ambar", 0x181204, 0x2B2108, 0x3A2D0C, 0xFFC233, 0xFFF8E6, 0xBBA67A, 0x66583A, 0x7A5E1A, 0x6FA8FF },
    { "Rosa",  0x1E0B1A, 0x33142D, 0x451B3D, 0xFF7AC8, 0xFFF0FA, 0xC495B4, 0x6E4563, 0x8C3A74, 0x7BE0D0 },
    { "Neon",  0x050505, 0x121512, 0x1C221C, 0xB6FF3B, 0xF4FFF0, 0x8FA08A, 0x465046, 0x3F5A2A, 0xD070FF },
};
static const theme_t *T = &THEMES[0];

#define RED    0xC2413B
#define ON_RED 0xFFF4EE

/* ---- Layout, within a half (RES x HALF, its rim at the bottom), unrotated ---- */
static int32_t RES, HALF;
#define NAME_TOP  12
#define NUM_MID   90      /* the count's middle, from the half's top */
#define GLYPH_X   100     /* the "-" / "+" marks' centres, from the screen's side */
#define GLYPH_L   28
#define GLYPH_T   6
#define RIM_W     12

/* ---- Timers ---- */
#define TM_HOLD    1      /* the wheel held: ask to reset */
#define TM_CHART   2      /* the chart, a while after a win */
#define TM_FX      3      /* the win celebration's end */
#define TM_TUNE    4      /* the next note of the fanfare */
#define TM_BATTERY 5

#define HOLD_MS        1000   /* before the firmware's 2 s exit hold */
#define CHART_AFTER_MS 5000
#define FX_MS          4000
#define CHART_ANIM_MS  1600
#define CONFETTI       18

/* ---- State ---- */
typedef struct {
    int32_t half, pad[2], arc, name, numbox, dig[2];
    int32_t shown[2];   /* the digit each image holds, -1: none */
} side_t;

static lore_game_t g;
static int32_t volume = 60, bright = 30;   /* % */
static side_t side[LORE_PLAYERS];
static int32_t battery_dev, bat_pill, bat_label;
static int32_t speaker_dev = -1, tone_action = -1;
static int32_t clips_dev = -1, clips_play = -1, clips_stop = -1;
static int32_t prompt, menu, chart;
static int32_t menu_caption[6];
static int32_t chart_line[LORE_PLAYERS], chart_score[LORE_PLAYERS];
static int32_t confetti[CONFETTI];
static int32_t prev_winner = -1;
static int32_t theme_index;

/* Touch bookkeeping: a press that became a swipe or a long press isn't a tap. */
static int32_t press_player;      /* the half the current touch began on */
static int32_t press_spent;       /* this press already did something */

/* The wheel's button. */
static int32_t wheel_down, wheel_hold_fired;

/* The chart's lines growing in. */
static int32_t chart_anim_start = -1;
static int32_t chart_n;                     /* points */
static int32_t chart_xy[LORE_PLAYERS][64 * 2];

/* The fanfare. */
static const int16_t TUNE[] = { 523, 659, 784, 1047, 784, 1047 };
static const int16_t TUNE_MS[] = { 120, 120, 120, 260, 110, 420 };
static int32_t tune_step = -1;

/* ---- Small helpers ---- */
static char *put_u(char *p, int32_t v)
{
    char tmp[12];
    int32_t n = 0;
    if (v < 0) {
        *p++ = '-';
        v = -v;
    }
    do {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v && n < 12);
    while (n) *p++ = tmp[--n];
    return p;
}

static char *put_s(char *p, const char *s)
{
    while (*s) *p++ = *s++;
    return p;
}

/* A box with no theme look: no padding, border, scrolling or touch. */
static int32_t plain(int32_t parent)
{
    int32_t o = ui_create(W_OBJ, parent);
    ui_set(o, P_PAD_ALL, 0);
    ui_set(o, P_BORDER_WIDTH, 0);
    ui_set(o, P_RADIUS, 0);
    ui_set(o, P_BG_OPA, OPA_TRANSP);
    ui_set(o, P_SCROLLABLE, 0);
    ui_set(o, P_CLICKABLE, 0);
    return o;
}

static int32_t rect(int32_t parent, int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, int32_t color)
{
    int32_t o = plain(parent);
    ui_set(o, P_X, x);
    ui_set(o, P_Y, y);
    ui_set(o, P_WIDTH, w);
    ui_set(o, P_HEIGHT, h);
    ui_set(o, P_RADIUS, radius);
    ui_set(o, P_BG_COLOR, color);
    ui_set(o, P_BG_OPA, OPA_COVER);
    return o;
}

static int32_t label(int32_t parent, int32_t font, int32_t color, const char *text)
{
    int32_t l = ui_create(W_LABEL, parent);
    ui_set(l, P_TEXT_FONT, font);
    ui_set(l, P_TEXT_COLOR, color);
    ui_set_text(l, P_TEXT, text);
    return l;
}

/* A full-screen layer over the counter, hidden, that eats the taps behind it. */
static int32_t layer(void)
{
    int32_t o = plain(UI_ROOT);
    ui_set(o, P_WIDTH, RES);
    ui_set(o, P_HEIGHT, RES);
    ui_set(o, P_BG_COLOR, T->bg);
    ui_set(o, P_BG_OPA, OPA_COVER);
    ui_set(o, P_CLICKABLE, 1);
    ui_set(o, P_HIDDEN, 1);
    return o;
}

static int32_t shown(int32_t obj)
{
    return obj && !ui_get(obj, P_HIDDEN);
}

/* ---- Sound: tones, where the gadget has a speaker ---- */
static void tone(int32_t hz, int32_t ms)
{
    if (speaker_dev <= 0 || tone_action < 0 || volume <= 0) return;
    float p[3] = { (float)hz, (float)ms, (float)volume };
    dev_call(speaker_dev, tone_action, p, sizeof p, "");
}

/* ---- Sound: the win's voice line and fanfare, from the gadget's own files ---- */
static const char *const WIN_FOLDER[LORE_WIN_KINDS] = { "zero", "lavada", "virada", "acirrado", "normal" };

/* True if the clips device took them; else the caller plays tones. */
static int32_t win_clips(lore_win_kind_t kind)
{
    if (clips_dev <= 0 || clips_play < 0 || volume <= 0) return 0;
    char path[64];
    int k = kind >= 0 && kind < LORE_WIN_KINDS ? kind : LORE_WIN_PLAIN;
    *put_s(put_s(put_s(path, "/lorcana/voz/"), WIN_FOLDER[k]), "|/lorcana/voz/todos") = '\0';
    float vol = (float)volume;
    if (dev_call(clips_dev, clips_play, &vol, sizeof vol, path) < 0) return 0;
    dev_call(clips_dev, clips_play, &vol, sizeof vol, "/lorcana/fanfarra");
    return 1;
}

static void clips_cut(void)
{
    if (clips_dev > 0 && clips_stop >= 0) dev_call(clips_dev, clips_stop, 0, 0, "");
}

static void tune_next(void)
{
    if (tune_step < 0 || tune_step >= (int32_t)(sizeof TUNE / sizeof TUNE[0])) {
        tune_step = -1;
        return;
    }
    tone(TUNE[tune_step], TUNE_MS[tune_step]);
    sys_timer(TM_TUNE, TUNE_MS[tune_step] + 30, 0);
    tune_step++;
}

/* ---- The counter ---- */
static void show_count(side_t *s, int32_t value, int32_t color)
{
    int32_t d[2], n = 0;
    if (value >= 10) d[n++] = value / 10;
    d[n++] = value % 10;
    int32_t w = 0;
    for (int32_t i = 0; i < n; i++) w += DIGIT_W[d[i]];
    ui_set(s->numbox, P_WIDTH, w);
    ui_set(s->numbox, P_X, (RES - w) / 2);
    ui_set(s->numbox, P_TRANSFORM_PIVOT_X, w / 2);
    int32_t x = 0;
    for (int32_t i = 0; i < 2; i++) {
        int32_t img = s->dig[i];
        if (i >= n) {
            ui_set(img, P_HIDDEN, 1);
            continue;
        }
        if (s->shown[i] != d[i]) {   /* decoding costs: only when the digit changes */
            ui_image_set(img, DIGIT_PNG[d[i]], DIGIT_LEN[d[i]]);
            s->shown[i] = d[i];
        }
        ui_set(img, P_HIDDEN, 0);
        ui_set(img, P_X, x);
        ui_set(img, P_IMAGE_RECOLOR, color);
        x += DIGIT_W[d[i]];
    }
}

static void update(void)
{
    for (int32_t p = 0; p < LORE_PLAYERS; p++) {
        side_t *s = &side[p];
        int32_t won = g.winner == p, lost = g.winner >= 0 && !won, sel = g.sel == p;
        show_count(s, g.lore[p], won ? T->accent : lost ? T->dim : T->text);
        ui_set(s->arc, P_VALUE, g.lore[p] > LORE_WIN ? LORE_WIN : g.lore[p]);
        char buf[16];
        if (won) {
            ui_set_text(s->name, P_TEXT, "VENCEU!");
        } else {
            *put_u(put_s(buf, "JOGADOR "), p + 1) = '\0';
            ui_set_text(s->name, P_TEXT, buf);
        }
        ui_set(s->name, P_TEXT_COLOR, won ? T->accent : sel ? T->text : T->muted);
        ui_set(s->half, P_BG_COLOR, sel && g.winner < 0 ? T->bg_sel : T->bg);
    }
}

/* ---- The win ---- */
static void fx_stop(void)
{
    sys_timer_stop(TM_FX);
    for (int32_t p = 0; p < LORE_PLAYERS; p++) {
        ui_animate_stop(side[p].numbox, P_TRANSFORM_SCALE);
        ui_set(side[p].numbox, P_TRANSFORM_SCALE, 100);
    }
    for (int32_t i = 0; i < CONFETTI; i++) {
        if (!confetti[i]) continue;
        ui_animate_stop(confetti[i], P_TRANSLATE_Y);
        ui_animate_stop(confetti[i], P_OPA);
        ui_set(confetti[i], P_HIDDEN, 1);
    }
}

/* The winner's count pulses and confetti falls over their half (from its
 * rim towards the middle, as they see it). */
static void fx_start(int32_t p)
{
    fx_stop();
    ui_animate(side[p].numbox, P_TRANSFORM_SCALE, 118, 380, EASE_IN_OUT | ANIM_REPEAT | ANIM_REVERSE);
    for (int32_t i = 0; i < CONFETTI; i++) {
        int32_t c = confetti[i];
        if (!c) continue;
        uint32_t r = (uint32_t)sys_random();
        ui_set_parent(c, side[p].half);
        ui_set(c, P_X, 30 + (int32_t)(r % (uint32_t)(RES - 60)));
        ui_set(c, P_Y, -10);
        ui_set(c, P_TRANSLATE_Y, 0);
        ui_set(c, P_OPA, OPA_COVER);
        ui_set(c, P_BG_COLOR, i % 3 == 0 ? T->accent : i % 3 == 1 ? T->alt : T->text);
        ui_set(c, P_HIDDEN, 0);
        int32_t ms = 1400 + (int32_t)((r >> 8) % 1600);
        ui_animate(c, P_TRANSLATE_Y, HALF + 20, ms, EASE_IN | ANIM_REPEAT);
    }
    sys_timer(TM_FX, FX_MS, 0);
}

/* After a count changed: the winner's celebration, fanfare and chart. */
static void after_change(void)
{
    update();
    if (g.winner >= 0 && g.winner != prev_winner) {
        fx_start(g.winner);
        if (!win_clips(lore_win_kind(&g))) {
            tune_step = 0;
            tune_next();
        }
        sys_timer(TM_CHART, CHART_AFTER_MS, 0);
    } else if (g.winner < 0 && prev_winner >= 0) {   /* taken back */
        fx_stop();
        sys_timer_stop(TM_CHART);
        tune_step = -1;
        clips_cut();
    }
    prev_winner = g.winner;
}

static void add(int32_t player, int32_t delta)
{
    if (lore_game_add(&g, player, delta)) {
        if (delta > 0) tone(1800, 12);
        after_change();
    } else {
        update();   /* the selection moved */
    }
}

static void reset_game(void)
{
    lore_game_reset(&g);
    after_change();
}

/* ---- The prompt: "Zerar os dois?" ---- */
static int32_t prompt_yes, prompt_no;

static void show_prompt(int32_t open)
{
    ui_set(prompt, P_HIDDEN, !open);
}

static int32_t pill(int32_t parent, const char *text, int32_t bg, int32_t fg)
{
    int32_t b = ui_create(W_BUTTON, parent);
    ui_set(b, P_WIDTH, 140);
    ui_set(b, P_HEIGHT, 64);
    ui_set(b, P_RADIUS, RADIUS_CIRCLE);
    ui_set(b, P_BG_COLOR, bg);
    ui_set(b, P_SHADOW_WIDTH, 0);
    int32_t l = label(b, FONT_20, fg, text);
    ui_align(l, ALIGN_CENTER, 0, 0);
    ui_on(b, UI_CLICKED);
    return b;
}

static void make_prompt(void)
{
    prompt = layer();
    int32_t q = label(prompt, FONT_28, T->text, "Zerar os dois?");
    ui_align(q, ALIGN_CENTER, 0, -84);
    prompt_yes = pill(prompt, "Zerar", RED, ON_RED);
    ui_align(prompt_yes, ALIGN_CENTER, -78, -6);
    prompt_no = pill(prompt, "Cancelar", T->ring, T->text);
    ui_align(prompt_no, ALIGN_CENTER, 78, -6);
    int32_t hint = label(prompt, FONT_20, T->muted, "Roda: aperte zera,\ngire cancela");
    ui_set(hint, P_TEXT_ALIGN, TEXT_ALIGN_CENTER);
    ui_align(hint, ALIGN_CENTER, 0, 80);
}

/* ---- The menu ---- */
enum { M_RESET, M_VOLUME, M_BRIGHT, M_THEME, M_EXIT, M_CLOSE, M_ITEMS };
static int32_t menu_btn[M_ITEMS];
static const int16_t MENU_POS[M_ITEMS][2] = {
    { -100, -56 }, { 0, -56 }, { 100, -56 }, { -100, 58 }, { 0, 58 }, { 100, 58 },
};
static const int32_t VOLUMES[] = { 0, 30, 60, 100 };
static const int32_t BRIGHTS[] = { 10, 30, 60, 100 };

static int32_t next_of(const int32_t *steps, int32_t n, int32_t v)
{
    for (int32_t i = 0; i < n; i++)
        if (steps[i] > v) return steps[i];
    return steps[0];
}

static void menu_values(void)
{
    char buf[20];
    *put_s(put_u(put_s(buf, "Volume "), volume), "%") = '\0';
    ui_set_text(menu_caption[M_VOLUME], P_TEXT, buf);
    *put_s(put_u(put_s(buf, "Brilho "), bright), "%") = '\0';
    ui_set_text(menu_caption[M_BRIGHT], P_TEXT, buf);
    ui_set_text(menu_caption[M_THEME], P_TEXT, T->name);
}

static void menu_circle(int32_t item, int32_t bg, int32_t fg, const char *sym, const char *caption)
{
    int32_t d = 76;
    int32_t b = ui_create(W_BUTTON, menu);
    ui_set(b, P_WIDTH, d);
    ui_set(b, P_HEIGHT, d);
    ui_set(b, P_RADIUS, RADIUS_CIRCLE);
    ui_set(b, P_BG_COLOR, bg);
    ui_set(b, P_SHADOW_WIDTH, 0);
    ui_align(b, ALIGN_CENTER, MENU_POS[item][0], MENU_POS[item][1] - 10);
    int32_t icon = label(b, FONT_28, fg, sym);
    ui_align(icon, ALIGN_CENTER, 0, 0);
    ui_on(b, UI_CLICKED);
    menu_btn[item] = b;
    int32_t c = label(menu, FONT_14, T->muted, caption);
    ui_align_to(c, b, ALIGN_OUT_BOTTOM_MID, 0, 4);
    menu_caption[item] = c;
}

static void make_menu(void)
{
    menu = layer();
    ui_on(menu, UI_CLICKED);   /* the background closes it */
    menu_circle(M_RESET, T->accent, T->bg, SYM_REFRESH, "Zerar");
    menu_circle(M_VOLUME, T->ring, T->text, SYM_VOLUME_MAX, "");
    menu_circle(M_BRIGHT, T->ring, T->text, SYM_IMAGE, "");
    menu_circle(M_THEME, T->ring, T->text, SYM_SHUFFLE, "");
    menu_circle(M_EXIT, T->ring, T->text, SYM_POWER, "Sair");
    menu_circle(M_CLOSE, T->ring, T->text, SYM_CLOSE, "Fechar");
    menu_values();
}

static void show_menu(int32_t open)
{
    ui_set(menu, P_HIDDEN, !open);
}

/* ---- The chart: both players' lore, lore by lore ---- */
static int32_t chart_back, chart_reset;

/* Both lines' points, at most 64 each: the counts after evenly spaced events. */
static void chart_points(void)
{
    const lore_hist_t *h = &g.hist;
    int32_t n = h->n + 1;              /* 0 x 0, then one per event */
    chart_n = n < 64 ? n : 64;
    int32_t top = LORE_WIN;
    int32_t cnt[LORE_PLAYERS];
    for (int32_t i = 0; i < chart_n; i++) {
        int32_t upto = chart_n == 1 ? 0 : (int32_t)((int64_t)i * (n - 1) / (chart_n - 1));
        lore_hist_counts(h, upto, cnt);
        for (int32_t p = 0; p < LORE_PLAYERS; p++)
            if (cnt[p] > top) top = cnt[p];
    }
    int32_t x0 = RES * 16 / 100, x1 = RES * 84 / 100;
    int32_t y0 = RES * 26 / 100, y1 = RES * 68 / 100;   /* top and bottom of the plot */
    for (int32_t i = 0; i < chart_n; i++) {
        int32_t upto = chart_n == 1 ? 0 : (int32_t)((int64_t)i * (n - 1) / (chart_n - 1));
        lore_hist_counts(h, upto, cnt);
        for (int32_t p = 0; p < LORE_PLAYERS; p++) {
            chart_xy[p][i * 2] = chart_n == 1 ? x0 : x0 + (x1 - x0) * i / (chart_n - 1);
            chart_xy[p][i * 2 + 1] = y1 - (y1 - y0) * cnt[p] / top;
        }
    }
}

/* Shows the first k of the points (the lines growing in). */
static void chart_draw(int32_t k)
{
    if (k < 1) k = 1;
    if (k > chart_n) k = chart_n;
    for (int32_t p = 0; p < LORE_PLAYERS; p++)
        ui_line_points(chart_line[p], chart_xy[p], k * 2 * (int32_t)sizeof(int32_t));
}

static int32_t chart_button(int32_t dx, const char *sym)
{
    int32_t b = ui_create(W_BUTTON, chart);
    ui_set(b, P_WIDTH, 72);
    ui_set(b, P_HEIGHT, 56);
    ui_set(b, P_RADIUS, RADIUS_CIRCLE);
    ui_set(b, P_BG_COLOR, T->ring);
    ui_set(b, P_SHADOW_WIDTH, 0);
    ui_align(b, ALIGN_CENTER, dx, RES * 34 / 100);
    int32_t l = label(b, FONT_28, T->text, sym);
    ui_align(l, ALIGN_CENTER, 0, 0);
    ui_on(b, UI_CLICKED);
    return b;
}

static void make_chart(void)
{
    chart = layer();
    int32_t title = label(chart, FONT_20, T->muted, "Partida");
    ui_align(title, ALIGN_TOP_MID, 0, RES * 12 / 100);
    /* The goal: a faint line at 20. */
    int32_t x0 = RES * 16 / 100, x1 = RES * 84 / 100;
    int32_t y0 = RES * 26 / 100, y1 = RES * 68 / 100;
    rect(chart, x0, y1, x1 - x0, 2, 0, T->dim);
    for (int32_t p = 0; p < LORE_PLAYERS; p++) {
        int32_t l = ui_create(W_LINE, chart);
        ui_set(l, P_LINE_WIDTH, 5);
        ui_set(l, P_LINE_ROUNDED, 1);
        ui_set(l, P_LINE_COLOR, p ? T->alt : T->accent);
        ui_set(l, P_X, 0);
        ui_set(l, P_Y, 0);
        chart_line[p] = l;
        chart_score[p] = label(chart, FONT_20, p ? T->alt : T->accent, "");
        ui_align(chart_score[p], ALIGN_CENTER, p ? 60 : -60, (y1 - RES / 2) + 26);
    }
    (void)y0;
    chart_back = chart_button(-48, SYM_LEFT);
    chart_reset = chart_button(48, SYM_REFRESH);
}

static void show_chart(int32_t open)
{
    ui_set(chart, P_HIDDEN, !open);
    if (!open) {
        chart_anim_start = -1;
        sys_frame_rate(0);
        return;
    }
    show_menu(0);
    show_prompt(0);
    char buf[16];
    for (int32_t p = 0; p < LORE_PLAYERS; p++) {
        *put_u(put_s(buf, p ? "J2  " : "J1  "), g.lore[p]) = '\0';
        ui_set_text(chart_score[p], P_TEXT, buf);
    }
    chart_points();
    chart_draw(1);
    chart_anim_start = sys_millis();
    sys_frame_rate(30);
}

/* ---- Building the screen ---- */
static void pad_bar(int32_t pad, int32_t w, int32_t h, int32_t cx, int32_t cy)
{
    rect(pad, cx - w / 2, cy - h / 2, w, h, h / 2, T->text);
}

static int32_t make_pad(side_t *s, int32_t plus)
{
    int32_t pad = plain(s->half);
    ui_set(pad, P_CLICKABLE, 1);
    ui_set(pad, P_X, plus ? RES / 2 : 0);
    ui_set(pad, P_Y, 0);
    ui_set(pad, P_WIDTH, RES / 2);
    ui_set(pad, P_HEIGHT, HALF);
    ui_set(pad, P_BG_COLOR, T->pad);
    ui_style(pad, STATE_PRESSED, P_BG_OPA, 102);
    ui_on(pad, UI_PRESSED | UI_CLICKED | UI_LONG_PRESSED);
    int32_t cx = plus ? RES / 2 - GLYPH_X : GLYPH_X;
    pad_bar(pad, GLYPH_L, GLYPH_T, cx, NUM_MID);
    if (plus) pad_bar(pad, GLYPH_T, GLYPH_L, cx, NUM_MID);
    return pad;
}

static void make_side(int32_t p)
{
    side_t *s = &side[p];
    /* Player 1 (index 0) at the bottom; player 2 on top, turned to face them. */
    s->half = plain(UI_ROOT);
    ui_set(s->half, P_X, 0);
    ui_set(s->half, P_Y, p == 0 ? HALF : 0);
    ui_set(s->half, P_WIDTH, RES);
    ui_set(s->half, P_HEIGHT, HALF);
    ui_set(s->half, P_BG_OPA, OPA_COVER);
    if (p == 1) {
        ui_set(s->half, P_TRANSFORM_PIVOT_X, RES / 2);
        ui_set(s->half, P_TRANSFORM_PIVOT_Y, HALF / 2);
        ui_set(s->half, P_TRANSFORM_ROTATION, 180);
    }
    s->pad[0] = make_pad(s, 0);
    s->pad[1] = make_pad(s, 1);

    /* Progress to 20 along this half's rim: the screen's circle, clipped by
     * the half, filling from the divider's right end round to its left. */
    s->arc = ui_create(W_ARC, s->half);
    ui_set(s->arc, P_WIDTH, RES - 16);
    ui_set(s->arc, P_HEIGHT, RES - 16);
    ui_set(s->arc, P_X, 8);
    ui_set(s->arc, P_Y, 8 - HALF);
    ui_set(s->arc, P_CLICKABLE, 0);
    ui_set(s->arc, P_ROTATION, 0);
    ui_set(s->arc, P_BG_START_ANGLE, 0);
    ui_set(s->arc, P_BG_END_ANGLE, 180);
    ui_set(s->arc, P_MIN_VALUE, 0);
    ui_set(s->arc, P_MAX_VALUE, LORE_WIN);
    ui_set(s->arc, P_ARC_WIDTH, RIM_W);
    ui_set(s->arc, P_ARC_COLOR, T->ring);
    ui_set(s->arc, P_ARC_ROUNDED, 0);
    ui_style(s->arc, PART_INDICATOR, P_ARC_WIDTH, RIM_W);
    ui_style(s->arc, PART_INDICATOR, P_ARC_COLOR, T->accent);
    ui_style(s->arc, PART_INDICATOR, P_ARC_ROUNDED, 1);
    ui_style(s->arc, PART_KNOB, P_BG_OPA, OPA_TRANSP);
    ui_style(s->arc, PART_KNOB, P_PAD_ALL, 0);

    s->name = label(s->half, FONT_28, T->muted, "");
    ui_set(s->name, P_TEXT_LETTER_SPACE, 3);
    ui_align(s->name, ALIGN_TOP_MID, 0, NAME_TOP);

    /* The count: one or two digit images in a box that can pulse. */
    s->numbox = plain(s->half);
    ui_set(s->numbox, P_Y, NUM_MID - DIGIT_H / 2);
    ui_set(s->numbox, P_HEIGHT, DIGIT_H);
    ui_set(s->numbox, P_TRANSFORM_PIVOT_Y, DIGIT_H / 2);
    for (int32_t i = 0; i < 2; i++) {
        int32_t img = ui_create(W_IMAGE, s->numbox);
        ui_set(img, P_Y, 0);
        ui_set(img, P_IMAGE_RECOLOR_OPA, OPA_COVER);
        s->dig[i] = img;
        s->shown[i] = -1;
    }
}

static void read_battery(void)
{
    gadget_reading_t r;
    if (battery_dev <= 0 || dev_read(battery_dev, &r, sizeof r) < 1) {
        ui_set(bat_pill, P_HIDDEN, 1);
        return;
    }
    int32_t pct = (int32_t)r.v[DEV_BATTERY_PERCENT];
    int32_t charging = r.count > DEV_BATTERY_CHARGING && r.v[DEV_BATTERY_CHARGING] > 0.5f;
    char buf[16], *p = buf;
    if (charging) p = put_s(p, SYM_CHARGE " ");
    *put_s(put_u(p, pct), "%") = '\0';
    ui_set_text(bat_label, P_TEXT, buf);
    ui_set(bat_label, P_TEXT_COLOR, charging ? T->accent : pct <= 15 ? RED : T->muted);
    ui_set(bat_pill, P_HIDDEN, 0);
}

static void build(int32_t menu_open)
{
    T = &THEMES[theme_index];
    ui_clean(UI_ROOT);
    ui_set(UI_ROOT, P_BG_COLOR, T->bg);
    ui_set(UI_ROOT, P_SCROLLABLE, 0);

    make_side(0);
    make_side(1);
    rect(UI_ROOT, 0, HALF - 1, RES, 2, 0, T->dim);

    /* Battery: a small pill on the divider, in the middle of the screen. */
    bat_pill = plain(UI_ROOT);
    ui_set(bat_pill, P_WIDTH, SIZE_CONTENT);
    ui_set(bat_pill, P_HEIGHT, 26);
    ui_set(bat_pill, P_PAD_LEFT, 9);
    ui_set(bat_pill, P_PAD_RIGHT, 9);
    ui_set(bat_pill, P_RADIUS, 13);
    ui_set(bat_pill, P_BG_COLOR, T->bg);
    ui_set(bat_pill, P_BG_OPA, OPA_COVER);
    ui_set(bat_pill, P_BORDER_COLOR, T->dim);
    ui_set(bat_pill, P_BORDER_WIDTH, 2);
    bat_label = label(bat_pill, FONT_16, T->muted, "");
    ui_align(bat_label, ALIGN_CENTER, 0, 0);
    ui_align(bat_pill, ALIGN_CENTER, 0, 0);
    ui_set(bat_pill, P_HIDDEN, 1);

    for (int32_t i = 0; i < CONFETTI; i++) {
        confetti[i] = rect(UI_ROOT, 0, 0, 8, 12, 2, T->accent);
        ui_set(confetti[i], P_HIDDEN, 1);
    }

    make_prompt();
    make_chart();
    make_menu();
    show_menu(menu_open);
    prev_winner = g.winner;   /* a rebuild doesn't celebrate again */
    update();
    read_battery();
}

static void rebuild(int32_t menu_open)
{
    fx_stop();
    build(menu_open);
}

/* ---- Callbacks ---- */
GADGET_EXPORT(on_start) void on_start(void)
{
    RES = sys_info(INFO_SCREEN_WIDTH);
    int32_t h = sys_info(INFO_SCREEN_HEIGHT);
    if (h < RES) RES = h;
    HALF = RES / 2;
    sys_frame_rate(0);   /* on_frame only while the chart grows */
    lore_game_init(&g, 0, 0, 0);
    battery_dev = dev_find(DEV_BATTERY);
    speaker_dev = dev_find(DEV_SPEAKER);
    if (speaker_dev > 0) tone_action = dev_action(speaker_dev, "tone");
    clips_dev = dev_find("clips");
    if (clips_dev > 0) {
        clips_play = dev_action(clips_dev, "play");
        clips_stop = dev_action(clips_dev, "stop");
    }
    sys_brightness(bright);
    build(0);
    sys_timer(TM_BATTERY, 20000, 1);
}

static void on_ui(int32_t obj, int32_t what)
{
    /* The pads: taps count, a long press opens the menu. */
    for (int32_t p = 0; p < LORE_PLAYERS; p++) {
        for (int32_t plus = 0; plus < 2; plus++) {
            if (obj != side[p].pad[plus]) continue;
            if (what == UI_PRESSED) {
                press_player = p;
                press_spent = 0;
            } else if (what == UI_LONG_PRESSED && !press_spent) {
                press_spent = 1;
                show_menu(1);
            } else if (what == UI_CLICKED && !press_spent) {
                add(p, plus ? +1 : -1);
            }
            return;
        }
    }
    if (what != UI_CLICKED) return;
    if (obj == prompt_yes) {
        show_prompt(0);
        reset_game();
    } else if (obj == prompt_no) {
        show_prompt(0);
    } else if (obj == chart_back) {
        show_chart(0);
    } else if (obj == chart_reset) {
        show_chart(0);
        show_prompt(1);
    } else if (obj == menu || obj == menu_btn[M_CLOSE]) {
        show_menu(0);
    } else if (obj == menu_btn[M_RESET]) {
        show_menu(0);
        show_prompt(1);
    } else if (obj == menu_btn[M_VOLUME]) {
        volume = next_of(VOLUMES, 4, volume);
        menu_values();
        tone(1800, 30);
    } else if (obj == menu_btn[M_BRIGHT]) {
        bright = next_of(BRIGHTS, 4, bright);
        sys_brightness(bright);
        menu_values();
    } else if (obj == menu_btn[M_THEME]) {
        theme_index = (theme_index + 1) % LORE_THEMES;
        rebuild(1);
    } else if (obj == menu_btn[M_EXIT]) {
        sys_exit();
    }
}

static void wheel_press(int32_t down)
{
    if (down) {
        wheel_down = 1;
        wheel_hold_fired = 0;
        sys_timer(TM_HOLD, HOLD_MS, 0);
        return;
    }
    if (!wheel_down) return;
    wheel_down = 0;
    sys_timer_stop(TM_HOLD);
    if (wheel_hold_fired) return;   /* the hold already acted */
    if (shown(prompt)) {
        show_prompt(0);
        reset_game();
    } else if (shown(chart)) {
        show_chart(0);
    } else if (shown(menu)) {
        show_menu(0);
    } else {
        lore_game_select(&g, 1 - g.sel);
        update();
    }
}

static void swipe(int32_t dir)
{
    press_spent = 1;   /* the touch that made it isn't a tap */
    if (dir != GESTURE_LEFT && dir != GESTURE_RIGHT) return;
    if (shown(prompt)) return;
    if (shown(chart)) {
        if (dir == GESTURE_LEFT) show_chart(0);
        return;
    }
    if (shown(menu)) {
        if (dir == GESTURE_RIGHT) show_menu(0);
        return;
    }
    /* On the counter, as the player who swiped sees it: player 2 sits across
     * the table, so their left to right is the screen's right to left. */
    int32_t forward = dir == GESTURE_RIGHT;
    if (press_player == 1) forward = !forward;
    if (forward) show_chart(1);
    else show_menu(1);
}

GADGET_EXPORT(on_event) void on_event(int32_t type, int32_t a, int32_t b)
{
    switch (type) {
    case EV_UI:
        on_ui(a, b);
        break;
    case EV_GESTURE:
        swipe(a);
        break;
    case EV_KNOB:
        if (shown(prompt)) {
            show_prompt(0);
        } else if (shown(chart)) {
            show_chart(0);
        } else if (!shown(menu)) {
            int32_t steps = a;
            while (steps > 0) { add(g.sel, +1); steps--; }
            while (steps < 0) { add(g.sel, -1); steps++; }
        }
        break;
    case EV_BUTTON:
        if (a == BUTTON_PRIMARY || a == BUTTON_ENTER) {
            if (b == BTN_DOWN) wheel_press(1);
            else if (b == BTN_UP) wheel_press(0);
        }
        break;
    case EV_TIMER:
        if (a == TM_HOLD && wheel_down) {
            wheel_hold_fired = 1;
            show_menu(0);
            show_chart(0);
            show_prompt(1);
        } else if (a == TM_CHART) {
            if (g.winner >= 0 && !shown(menu) && !shown(prompt)) show_chart(1);
        } else if (a == TM_FX) {
            fx_stop();
        } else if (a == TM_TUNE) {
            tune_next();
        } else if (a == TM_BATTERY) {
            read_battery();
        }
        break;
    case EV_SCREEN:
        if (a) read_battery();
        break;
    }
}

GADGET_EXPORT(on_frame) void on_frame(int32_t now_ms)
{
    if (chart_anim_start < 0) {
        sys_frame_rate(0);
        return;
    }
    int32_t t = now_ms - chart_anim_start;
    if (t >= CHART_ANIM_MS) {
        chart_draw(chart_n);
        chart_anim_start = -1;
        sys_frame_rate(0);
        return;
    }
    chart_draw(1 + (chart_n - 1) * t / CHART_ANIM_MS);
}

GADGET_EXPORT(on_stop) void on_stop(int32_t reason)
{
    (void)reason;   /* nothing to keep: state_save needs the VM */
    clips_cut();
}
