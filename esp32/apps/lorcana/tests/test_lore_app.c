/*
 * Runs the Lore app's real callbacks (lore.c, with lore_core.c) on the host
 * against a fake gadget: objects and their properties in arrays, a clock,
 * timers and the Watcher's devices (a battery and the clips player, no
 * speaker). Checks taps,
 * swipes, the wheel, the reset prompt, the win, the chart and themes.
 *
 *   cc -std=c11 -Wall -Wextra -O1 -g -fsanitize=address,undefined \
 *      tests/test_lore_app.c lore_core.c -o /tmp/test_lore && /tmp/test_lore
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../../components/muse_apps/sdk/gadget.h"

#define MAX_OBJ 256   /* the firmware's limits.objects */
#define MAX_PROP 260

static int32_t props[MAX_OBJ][MAX_PROP], parent_of[MAX_OBJ], kind_of[MAX_OBJ], alive[MAX_OBJ];
static char texts[MAX_OBJ][64];
static int32_t image_digit_len[MAX_OBJ];   /* the PNG length last set: tells the digit */
static int32_t line_points[MAX_OBJ];
static int32_t n_live, max_live, decodes;
static int32_t clock_ms, frame_rate = 30, exited, brightness;
static int32_t timer_due[9], timer_every[9];
static uint32_t rnd = 12345;

static int32_t new_obj(int32_t kind, int32_t parent)
{
    for (int32_t i = 2; i < MAX_OBJ; i++) {
        if (alive[i]) continue;
        memset(props[i], 0, sizeof props[i]);
        texts[i][0] = '\0';
        image_digit_len[i] = 0;
        line_points[i] = 0;
        alive[i] = 1;
        kind_of[i] = kind;
        parent_of[i] = parent;
        if (++n_live > max_live) max_live = n_live;
        return i;
    }
    assert(!"over the firmware's 256 objects");
    return 0;
}

static int valid(int32_t o) { return o == UI_ROOT || (o > 1 && o < MAX_OBJ && alive[o]); }

/* ---- The gadget API, as much as the app uses ---- */
int32_t sys_millis(void) { return clock_ms; }
void sys_log(const char *t) { (void)t; }
int32_t sys_info(int32_t key)
{
    switch (key) {
    case INFO_SCREEN_WIDTH: case INFO_SCREEN_HEIGHT: return 412;
    case INFO_TOUCH: case INFO_KNOB: case INFO_ROUND: return 1;
    default: return 0;
    }
}
int32_t sys_random(void) { rnd = rnd * 1103515245u + 12345u; return (int32_t)(rnd >> 1); }
int32_t sys_timer(int32_t id, int32_t ms, int32_t repeat)
{
    assert(id >= 1 && id <= 8 && ms >= 10);
    timer_due[id] = clock_ms + ms;
    timer_every[id] = repeat ? ms : 0;
    return 0;
}
int32_t sys_timer_stop(int32_t id) { assert(id >= 1 && id <= 8); timer_due[id] = 0; return 0; }
int32_t sys_frame_rate(int32_t fps) { assert(fps >= 0 && fps <= 30); frame_rate = fps; return 0; }
void sys_exit(void) { exited = 1; }
int32_t sys_brightness(int32_t pct) { assert(pct == -1 || (pct >= 1 && pct <= 100)); brightness = pct; return 0; }

int32_t ui_create(int32_t kind, int32_t parent) { assert(valid(parent)); return new_obj(kind, parent); }
static void delete_tree(int32_t o)
{
    for (int32_t i = 2; i < MAX_OBJ; i++)
        if (alive[i] && parent_of[i] == o) delete_tree(i);
    if (o != UI_ROOT) { alive[o] = 0; n_live--; }
}
int32_t ui_clean(int32_t o)
{
    assert(valid(o));
    for (int32_t i = 2; i < MAX_OBJ; i++)
        if (alive[i] && parent_of[i] == o) delete_tree(i);
    return 0;
}
int32_t ui_set(int32_t o, int32_t p, int32_t v) { assert(valid(o) && p > 0 && p < MAX_PROP); props[o][p] = v; return 0; }
int32_t ui_get(int32_t o, int32_t p) { assert(valid(o) && p > 0 && p < MAX_PROP); return props[o][p]; }
int32_t ui_set_text(int32_t o, int32_t p, const char *t)
{
    assert(valid(o) && p == P_TEXT && strlen(t) < sizeof texts[0]);
    strcpy(texts[o], t);
    return 0;
}
int32_t ui_on(int32_t o, int32_t ev) { assert(valid(o) && ev); return 0; }
int32_t ui_align(int32_t o, int32_t a, int32_t dx, int32_t dy) { assert(valid(o)); (void)a; (void)dx; (void)dy; return 0; }
int32_t ui_align_to(int32_t o, int32_t b, int32_t a, int32_t dx, int32_t dy) { assert(valid(o) && valid(b)); (void)a; (void)dx; (void)dy; return 0; }
int32_t ui_set_parent(int32_t o, int32_t p) { assert(valid(o) && valid(p)); parent_of[o] = p; return 0; }
int32_t ui_image_set(int32_t o, const void *d, int32_t len) { assert(valid(o) && kind_of[o] == W_IMAGE && d && len > 0); image_digit_len[o] = len; decodes++; return 0; }
int32_t ui_line_points(int32_t o, const void *xy, int32_t len)
{
    assert(valid(o) && kind_of[o] == W_LINE && xy && len % 8 == 0 && len / 8 <= 64);
    line_points[o] = len / 8;
    return 0;
}
int32_t ui_style(int32_t o, int32_t sel, int32_t p, int32_t v) { assert(valid(o)); (void)sel; (void)p; (void)v; return 0; }
int32_t ui_animate(int32_t o, int32_t p, int32_t to, int32_t ms, int32_t e) { assert(valid(o) && ms > 0); (void)p; (void)to; (void)e; return 0; }
int32_t ui_animate_stop(int32_t o, int32_t p) { assert(valid(o)); (void)p; return 0; }

#define BATTERY 7
#define CLIPS 9
static char played[8][96];   /* the clips' play texts, in order */
static int32_t n_played, n_stops;
static float played_volume;
int32_t dev_find(const char *name)
{
    return !strcmp(name, DEV_BATTERY) ? BATTERY : !strcmp(name, "clips") ? CLIPS : ERR_NOT_FOUND;
}
int32_t dev_action(int32_t d, const char *n)
{
    assert(d == CLIPS);
    return !strcmp(n, "play") ? 0 : !strcmp(n, "stop") ? 1 : ERR_NOT_FOUND;
}
int32_t dev_call(int32_t d, int32_t a, const void *p, int32_t l, const char *t)
{
    assert(d == CLIPS && t);
    if (a == 1) {
        assert(l == 0);
        n_stops++;
        return 0;
    }
    assert(a == 0 && l == (int32_t)sizeof(float) && n_played < 8 && strlen(t) < sizeof played[0]);
    memcpy(&played_volume, p, sizeof played_volume);
    strcpy(played[n_played++], t);
    return 0;
}
int32_t dev_read(int32_t d, void *out, int32_t size)
{
    assert(d == BATTERY && size == (int32_t)sizeof(gadget_reading_t));
    gadget_reading_t *r = out;
    r->t_ms = clock_ms;
    r->count = 4;
    r->v[0] = 80; r->v[1] = 3.9f; r->v[2] = 0; r->v[3] = 0;
    return 4;
}

/* ---- The app ---- */
#include "../lore.c"

#include "../digits.h"   /* again: pragma once */

static void advance(int32_t ms)
{
    int32_t end = clock_ms + ms;
    while (clock_ms < end) {
        clock_ms += 10;
        for (int32_t id = 1; id <= 8; id++) {
            if (timer_due[id] && clock_ms >= timer_due[id]) {
                timer_due[id] = timer_every[id] ? clock_ms + timer_every[id] : 0;
                on_event(EV_TIMER, id, 0);
            }
        }
        if (frame_rate && clock_ms % 33 < 10) on_frame(clock_ms);
    }
}

static void tap(int32_t pad)
{
    on_event(EV_UI, pad, UI_PRESSED);
    on_event(EV_UI, pad, UI_CLICKED);
}

static void click(int32_t obj) { on_event(EV_UI, obj, UI_CLICKED); }

static void wheel_click(void)
{
    on_event(EV_BUTTON, BUTTON_PRIMARY, BTN_DOWN);
    advance(100);
    on_event(EV_BUTTON, BUTTON_PRIMARY, BTN_UP);
}

/* The digits the count's images show, as a number. */
static int32_t shown_count(int32_t p)
{
    int32_t v = 0;
    for (int32_t i = 0; i < 2; i++) {
        int32_t img = side[p].dig[i];
        if (props[img][P_HIDDEN]) continue;
        int32_t d = -1;
        for (int32_t k = 0; k < 10; k++)
            if (DIGIT_LEN[k] == image_digit_len[img]) d = k;
        assert(d >= 0);
        v = v * 10 + d;
    }
    return v;
}

static int is_shown(int32_t o) { return !props[o][P_HIDDEN]; }

int main(void)
{
    on_start();
    assert(frame_rate == 0 && brightness == 30);

    /* The two halves: player 1 at the bottom, player 2 on top turned round. */
    assert(props[side[0].half][P_Y] == 206 && props[side[0].half][P_TRANSFORM_ROTATION] == 0);
    assert(props[side[1].half][P_Y] == 0 && props[side[1].half][P_TRANSFORM_ROTATION] == 180);
    assert(!strcmp(texts[side[0].name], "JOGADOR 1") && !strcmp(texts[side[1].name], "JOGADOR 2"));
    assert(shown_count(0) == 0 && shown_count(1) == 0);
    assert(!strcmp(texts[bat_label], "80%") && is_shown(bat_pill));

    /* Taps: right +1, left -1, for that player, selecting them. */
    tap(side[0].pad[1]); tap(side[0].pad[1]); tap(side[0].pad[1]);
    tap(side[0].pad[0]);
    assert(g.lore[0] == 2 && shown_count(0) == 2 && g.sel == 0);
    tap(side[1].pad[1]);
    assert(g.lore[1] == 1 && g.sel == 1);
    assert(props[side[1].half][P_BG_COLOR] == THEMES[0].bg_sel && props[side[0].half][P_BG_COLOR] == THEMES[0].bg);

    /* Two digits, centred: 12 is "1" then "2". */
    for (int i = 0; i < 10; i++) tap(side[0].pad[1]);
    assert(g.lore[0] == 12 && shown_count(0) == 12);
    assert(props[side[0].numbox][P_WIDTH] == DIGIT_W[1] + DIGIT_W[2]);
    assert(props[side[0].numbox][P_X] == (412 - DIGIT_W[1] - DIGIT_W[2]) / 2);

    /* A long press opens the menu, and its release counts nothing. */
    on_event(EV_UI, side[0].pad[1], UI_PRESSED);
    on_event(EV_UI, side[0].pad[1], UI_LONG_PRESSED);
    on_event(EV_UI, side[0].pad[1], UI_CLICKED);
    assert(is_shown(menu) && g.lore[0] == 12);
    click(menu_btn[M_CLOSE]);
    assert(!is_shown(menu));

    /* A swipe isn't a tap. Player 1's left to right: the chart. */
    on_event(EV_UI, side[0].pad[1], UI_PRESSED);
    on_event(EV_GESTURE, GESTURE_RIGHT, 0);
    on_event(EV_UI, side[0].pad[1], UI_CLICKED);
    assert(is_shown(chart) && g.lore[0] == 12 && frame_rate == 30);
    advance(2000);
    assert(frame_rate == 0 && line_points[chart_line[0]] == g.hist.n + 1);
    on_event(EV_GESTURE, GESTURE_LEFT, 0);
    assert(!is_shown(chart));
    /* Player 2 sits across: the screen's left to right is their right to left. */
    on_event(EV_UI, side[1].pad[0], UI_PRESSED);
    on_event(EV_GESTURE, GESTURE_RIGHT, 0);
    assert(is_shown(menu) && !is_shown(chart));
    on_event(EV_GESTURE, GESTURE_RIGHT, 0);
    assert(!is_shown(menu));

    /* The wheel: turns count for the selected player, a click switches. */
    assert(g.sel == 0);
    on_event(EV_KNOB, 3, 0);
    assert(g.lore[0] == 15);
    wheel_click();
    assert(g.sel == 1);
    on_event(EV_KNOB, -1, 0);
    assert(g.lore[1] == 0);
    wheel_click();
    assert(g.sel == 0);

    /* Held 1 s: "Zerar os dois?"; its release switches nothing; a turn cancels. */
    on_event(EV_BUTTON, BUTTON_PRIMARY, BTN_DOWN);
    advance(1100);
    assert(is_shown(prompt));
    on_event(EV_BUTTON, BUTTON_PRIMARY, BTN_UP);
    assert(is_shown(prompt) && g.sel == 0);
    on_event(EV_KNOB, 1, 0);
    assert(!is_shown(prompt) && g.lore[0] == 15);

    /* The win: "VENCEU!", and 5 s later the chart. */
    assert(n_played == 0);
    for (int i = 0; i < 5; i++) tap(side[0].pad[1]);
    assert(g.winner == 0 && !strcmp(texts[side[0].name], "VENCEU!"));
    /* 20 x 0: a "zero" line (or one for any win), then a fanfare, offline. */
    assert(n_played == 2 && !strcmp(played[0], "/lorcana/voz/zero|/lorcana/voz/todos"));
    assert(!strcmp(played[1], "/lorcana/fanfarra") && played_volume == 60.0f);
    assert(props[side[0].dig[0]][P_IMAGE_RECOLOR] == THEMES[0].accent);
    assert(props[side[1].dig[0]][P_IMAGE_RECOLOR] == THEMES[0].dim);
    advance(4000);
    assert(!is_shown(chart));
    advance(1100);
    assert(is_shown(chart));
    advance(2000);
    assert(line_points[chart_line[0]] == g.hist.n + 1);
    assert(!strcmp(texts[chart_score[0]], "J1  20") && !strcmp(texts[chart_score[1]], "J2  0"));
    click(chart_back);
    assert(!is_shown(chart));

    /* Taking the win back cancels its chart. */
    int32_t stops = n_stops;
    tap(side[0].pad[0]);
    assert(g.winner == -1 && !strcmp(texts[side[0].name], "JOGADOR 1"));
    assert(n_stops == stops + 1);   /* the voice line stops with it */
    tap(side[0].pad[1]);
    assert(g.winner == 0);
    tap(side[0].pad[0]);
    advance(6000);
    assert(!is_shown(chart));

    /* Reset from the prompt's button, after the wheel's hold. */
    on_event(EV_BUTTON, BUTTON_PRIMARY, BTN_DOWN);
    advance(1100);
    on_event(EV_BUTTON, BUTTON_PRIMARY, BTN_UP);
    wheel_click();
    assert(!is_shown(prompt) && g.lore[0] == 0 && g.lore[1] == 0 && g.hist.n == 0);
    assert(shown_count(0) == 0);

    /* Themes: every one rebuilds with the menu open, keeping the counts and
     * staying under the object limit. */
    tap(side[1].pad[1]); tap(side[1].pad[1]);
    on_event(EV_UI, side[0].pad[1], UI_PRESSED);
    on_event(EV_UI, side[0].pad[1], UI_LONG_PRESSED);
    for (int i = 0; i < LORE_THEMES; i++) {
        click(menu_btn[M_THEME]);
        assert(is_shown(menu) && shown_count(1) == 2 && g.lore[1] == 2);
        assert(props[UI_ROOT][P_BG_COLOR] == THEMES[(i + 1) % LORE_THEMES].bg);
    }
    assert(theme_index == 0 && !strcmp(texts[menu_caption[M_THEME]], "Noite"));
    printf("objects: %d live, %d at most (limit 256)\n", n_live, max_live);
    assert(max_live < 200);

    /* Volume and brightness step round. */
    click(menu_btn[M_BRIGHT]);
    assert(brightness == 60 && !strcmp(texts[menu_caption[M_BRIGHT]], "Brilho 60%"));
    click(menu_btn[M_VOLUME]);
    assert(volume == 100);
    click(menu_btn[M_VOLUME]);
    assert(volume == 0);
    click(menu_btn[M_CLOSE]);

    /* A long game: the chart keeps to the 64 points a line takes. */
    for (int i = 0; i < 90; i++) { tap(side[0].pad[1]); tap(side[0].pad[0]); }
    assert(g.hist.n > 64);
    on_event(EV_UI, side[0].pad[1], UI_PRESSED);
    on_event(EV_GESTURE, GESTURE_RIGHT, 0);
    advance(2000);
    assert(line_points[chart_line[0]] == 64);
    click(chart_back);

    /* Images decode only when a digit changes. */
    int32_t before = decodes;
    wheel_click();
    wheel_click();
    assert(decodes == before);

    /* Sair. */
    on_event(EV_UI, side[0].pad[1], UI_PRESSED);
    on_event(EV_UI, side[0].pad[1], UI_LONG_PRESSED);
    click(menu_btn[M_EXIT]);
    assert(exited);
    on_stop(STOP_EXIT);

    puts("lore app: all checks passed");
    return 0;
}
