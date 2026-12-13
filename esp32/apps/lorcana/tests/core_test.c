/* Host tests of lore_core.c: two players' counts and winner, wheel
 * gestures, screen power. */
#include <stdio.h>
#include <stdlib.h>
#include "../lore_core.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void counts(void)
{
    CHECK(lore_add(0, -1) == 0);
    CHECK(lore_add(5, 1) == 6);
    CHECK(lore_add(99, 1) == 99);
    CHECK(lore_sanitize(150) == 0);
    CHECK(lore_sanitize(-3) == 0);
    CHECK(lore_sanitize(12) == 12);
    CHECK(!lore_won(19) && lore_won(20));
}

static void two_players(void)
{
    lore_game_t g;
    lore_game_init(&g, 0, 0, 0);
    CHECK(g.lore[0] == 0 && g.lore[1] == 0 && g.sel == 0 && g.winner == -1);

    /* Each player's count is its own; touching a player selects it. */
    CHECK(lore_game_add(&g, 1, +1));
    CHECK(g.lore[0] == 0 && g.lore[1] == 1 && g.sel == 1);
    CHECK(lore_game_add(&g, 0, +1) && lore_game_add(&g, 0, +1));
    CHECK(g.lore[0] == 2 && g.lore[1] == 1 && g.sel == 0);
    CHECK(lore_game_add(&g, 0, -1));
    CHECK(g.lore[0] == 1);
    /* Below 0: no count change, but it still selects. */
    lore_game_t h; lore_game_init(&h, 0, 0, 1);
    CHECK(lore_game_add(&h, 0, -1) && h.sel == 0 && h.lore[0] == 0);
    CHECK(!lore_game_add(&h, 0, -1));
    CHECK(!lore_game_add(&h, 2, +1) && !lore_game_add(&h, -1, +1));

    /* The wheel adjusts the selected player; a click switches. */
    lore_game_init(&g, 3, 7, 1);
    CHECK(lore_game_apply(&g, LORE_ACT_ADD) && g.lore[1] == 8 && g.lore[0] == 3);
    CHECK(lore_game_apply(&g, LORE_ACT_SWITCH) && g.sel == 0);
    CHECK(lore_game_apply(&g, LORE_ACT_SUB) && g.lore[0] == 2 && g.lore[1] == 8);
    CHECK(!lore_game_apply(&g, LORE_ACT_ASK_RESET));

    /* First to 20 wins, and stays the winner when the other gets there. */
    lore_game_init(&g, 19, 19, 0);
    CHECK(g.winner == -1);
    lore_game_add(&g, 1, +1);
    CHECK(g.winner == 1);
    lore_game_add(&g, 0, +1);
    CHECK(g.winner == 1 && g.lore[0] == 20);
    /* A miscount: the winner goes back below 20; the other, at 20, wins. */
    lore_game_add(&g, 1, -1);
    CHECK(g.winner == 0);
    lore_game_add(&g, 0, -1);
    CHECK(g.winner == -1);
    lore_game_add(&g, 0, +3);
    CHECK(g.winner == 0 && g.lore[0] == 22);

    /* Reset clears both, the winner and the selection. */
    CHECK(lore_game_apply(&g, LORE_ACT_CONFIRM_RESET));
    CHECK(g.lore[0] == 0 && g.lore[1] == 0 && g.winner == -1 && g.sel == 0);

    /* Restored from storage. */
    lore_game_init(&g, 120, 25, 7);
    CHECK(g.lore[0] == 0 && g.lore[1] == 25 && g.sel == 0 && g.winner == 1);
    lore_game_init(&g, 21, 20, 1);
    CHECK(g.winner == 0 && g.sel == 1);
}

static void a_ok(bool changed, const lore_game_t *g, int sel)
{
    CHECK(changed && g->sel == sel);
}

static void play(lore_game_t *g, const int *steps, int n)
{
    /* steps: player 0 or 1 scores 1, repeated */
    for (int i = 0; i < n; i++) lore_game_add(g, steps[i], +1);
}

static void win_kinds(void)
{
    lore_game_t g;
    /* 20 x 0 */
    lore_game_init(&g, 0, 0, 0);
    for (int i = 0; i < 20; i++) lore_game_add(&g, 0, +1);
    CHECK(g.winner == 0 && lore_win_kind(&g) == LORE_WIN_ZERO);
    /* 20 x 2: a rout */
    lore_game_init(&g, 0, 0, 0);
    lore_game_add(&g, 1, +2);
    for (int i = 0; i < 20; i++) lore_game_add(&g, 0, +1);
    CHECK(lore_win_kind(&g) == LORE_WIN_ROUT);
    /* Player 1 led 18 x 2, player 2 then won 20 x 18: a comeback */
    lore_game_init(&g, 0, 0, 0);
    lore_game_add(&g, 0, +18); lore_game_add(&g, 1, +2);
    for (int i = 0; i < 18; i++) lore_game_add(&g, 1, +1);
    CHECK(g.winner == 1 && g.max_lead[0] == 18 && lore_win_kind(&g) == LORE_WIN_COMEBACK);
    /* Even from 18 x 2 to 20 x 18 by the leader's opponent after 0 x 0: the
     * comeback wins over a close final score */
    /* 20 x 18, never more than 3 apart: close */
    lore_game_init(&g, 0, 0, 0);
    int seq[38]; for (int i = 0; i < 36; i++) seq[i] = i % 2; seq[36] = 0; seq[37] = 0;
    play(&g, seq, 38);
    CHECK(g.winner == 0 && g.lore[1] == 18 && lore_win_kind(&g) == LORE_WIN_CLOSE);
    /* 20 x 11, the winner ahead throughout: plain */
    lore_game_init(&g, 0, 0, 0);
    lore_game_add(&g, 0, +9); lore_game_add(&g, 1, +11); lore_game_add(&g, 0, +11);
    CHECK(g.max_lead[1] == 2 && lore_win_kind(&g) == LORE_WIN_PLAIN);
    /* A lead of 4 isn't a comeback */
    lore_game_init(&g, 0, 0, 0);
    lore_game_add(&g, 1, +4); lore_game_add(&g, 0, +20);
    CHECK(lore_win_kind(&g) == LORE_WIN_ROUT);
    /* Reset forgets the leads; restore keeps saved ones */
    lore_game_reset(&g);
    CHECK(g.max_lead[0] == 0 && g.max_lead[1] == 0);
    lore_game_init(&g, 3, 10, 0);
    lore_game_restore_leads(&g, 2, 1);
    CHECK(g.max_lead[0] == 2 && g.max_lead[1] == 7);
}

static void settings(void)
{
    lore_settings_t s = { .volume = 55, .theme = 99, .off_idx = -1, .bright = 5 };
    lore_settings_sanitize(&s);
    CHECK(s.volume == 90 && s.theme == 0 && s.off_idx == 2 && s.bright == 30);
    for (int i = 0; i < 12; i++) lore_settings_step(&s, 3, +1);
    CHECK(s.bright == 100);
    for (int i = 0; i < 12; i++) lore_settings_step(&s, 3, -1);
    CHECK(s.bright == LORE_BRIGHT_MIN);
    s.bright = 30;
    lore_settings_step(&s, 0, +1);
    CHECK(s.volume == 100);
    lore_settings_step(&s, 0, +1);
    CHECK(s.volume == 100);
    for (int i = 0; i < 12; i++) lore_settings_step(&s, 0, -1);
    CHECK(s.volume == 0);
    lore_settings_step(&s, 1, -1);
    CHECK(s.theme == LORE_THEMES - 1);
    lore_settings_step(&s, 1, +1);
    CHECK(s.theme == 0);
    lore_settings_step(&s, 2, +1); lore_settings_step(&s, 2, +1);
    CHECK(s.off_idx == 4 && lore_off_options_s[s.off_idx] == 0);
    lore_settings_step(&s, 2, +1);
    CHECK(s.off_idx == 0 && lore_off_options_s[0] == 60);
    /* A press that closed the menu: no reset question and its release counts
     * nothing, but held on it opens Ajustes at 3 s and powers off at 5 s */
    lore_wheel_t w = {0};
    lore_wheel_swallow_press(&w, 0);
    CHECK(lore_wheel_step(&w, LORE_IN_NONE, 2000, false) == LORE_ACT_NONE);
    CHECK(!w.prompt);
    CHECK(lore_wheel_step(&w, LORE_IN_NONE, 3000, false) == LORE_ACT_SETTINGS);
    CHECK(lore_wheel_step(&w, LORE_IN_NONE, 4000, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&w, LORE_IN_NONE, 5000, false) == LORE_ACT_POWER_OFF);
    CHECK(lore_wheel_step(&w, LORE_IN_RELEASE, 6100, false) == LORE_ACT_NONE);
    /* ... and a short one counts nothing */
    lore_wheel_swallow_press(&w, 7000);
    CHECK(lore_wheel_step(&w, LORE_IN_NONE, 7500, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&w, LORE_IN_RELEASE, 7600, false) == LORE_ACT_NONE);
}

static void power(void)
{
    lore_power_cfg_t p = { .dim_ms = 20000, .off_ms = 120000 };
    CHECK(lore_screen_for_idle(&p, 0) == LORE_SCREEN_ON);
    CHECK(lore_screen_for_idle(&p, 19999) == LORE_SCREEN_ON);
    CHECK(lore_screen_for_idle(&p, 20000) == LORE_SCREEN_DIM);
    CHECK(lore_screen_for_idle(&p, 120000) == LORE_SCREEN_OFF);
    lore_power_cfg_t never = { .dim_ms = 20000, .off_ms = 0 };
    CHECK(lore_screen_for_idle(&never, 999999) == LORE_SCREEN_DIM);
}

static void wheel(void)
{
    lore_wheel_t w = {0};
    CHECK(lore_wheel_step(&w, LORE_IN_TURN_CW, 0, false) == LORE_ACT_ADD);
    CHECK(lore_wheel_step(&w, LORE_IN_TURN_CCW, 0, false) == LORE_ACT_SUB);
    /* Click switches player */
    CHECK(lore_wheel_step(&w, LORE_IN_PRESS, 100, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&w, LORE_IN_NONE, 300, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&w, LORE_IN_RELEASE, 400, false) == LORE_ACT_SWITCH);

    /* Hold asks to reset once; its release does nothing; a click confirms */
    CHECK(lore_wheel_step(&w, LORE_IN_PRESS, 1000, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&w, LORE_IN_NONE, 2499, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&w, LORE_IN_NONE, 2500, false) == LORE_ACT_ASK_RESET);
    CHECK(lore_wheel_step(&w, LORE_IN_NONE, 3900, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&w, LORE_IN_RELEASE, 3950, false) == LORE_ACT_NONE);
    CHECK(w.prompt);
    CHECK(lore_wheel_step(&w, LORE_IN_PRESS, 5000, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&w, LORE_IN_RELEASE, 5100, false) == LORE_ACT_CONFIRM_RESET);
    CHECK(!w.prompt);

    /* Held on past the question: Ajustes at 3 s, the question closes; the
     * release counts nothing */
    CHECK(lore_wheel_step(&w, LORE_IN_PRESS, 5500, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&w, LORE_IN_NONE, 7000, false) == LORE_ACT_ASK_RESET);
    CHECK(w.prompt);
    CHECK(lore_wheel_step(&w, LORE_IN_NONE, 8499, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&w, LORE_IN_NONE, 8500, false) == LORE_ACT_SETTINGS);
    CHECK(!w.prompt);
    CHECK(lore_wheel_step(&w, LORE_IN_RELEASE, 8600, false) == LORE_ACT_NONE);

    /* A turn cancels the prompt instead of counting */
    w.prompt = true;
    CHECK(lore_wheel_step(&w, LORE_IN_TURN_CW, 6000, false) == LORE_ACT_CANCEL_RESET);
    CHECK(!w.prompt);

    /* Screen off: the waking press, its hold and release count nothing */
    CHECK(lore_wheel_step(&w, LORE_IN_PRESS, 7000, true) == LORE_ACT_WAKE);
    CHECK(lore_wheel_step(&w, LORE_IN_NONE, 9000, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&w, LORE_IN_RELEASE, 9100, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&w, LORE_IN_TURN_CW, 9200, true) == LORE_ACT_WAKE);
    CHECK(lore_wheel_step(&w, LORE_IN_TURN_CW, 9300, false) == LORE_ACT_ADD);

    /* Double click: the first switches, the second undoes it and asks for standby */
    lore_wheel_t d = {0};
    lore_game_t g; lore_game_init(&g, 0, 0, 0);
    CHECK(lore_wheel_step(&d, LORE_IN_PRESS, 100, false) == LORE_ACT_NONE);
    a_ok(lore_game_apply(&g, lore_wheel_step(&d, LORE_IN_RELEASE, 180, false)), &g, 1);
    CHECK(lore_wheel_step(&d, LORE_IN_PRESS, 300, false) == LORE_ACT_NONE);
    lore_action_t a = lore_wheel_step(&d, LORE_IN_RELEASE, 380, false);
    CHECK(a == LORE_ACT_STANDBY);
    lore_game_apply(&g, a);
    CHECK(g.sel == 0);
    /* Two clicks far apart: two switches, no standby */
    CHECK(lore_wheel_step(&d, LORE_IN_PRESS, 1000, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&d, LORE_IN_RELEASE, 1080, false) == LORE_ACT_SWITCH);
    CHECK(lore_wheel_step(&d, LORE_IN_PRESS, 1600, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&d, LORE_IN_RELEASE, 1680, false) == LORE_ACT_SWITCH);
    /* A turn between clicks breaks the double click */
    CHECK(lore_wheel_step(&d, LORE_IN_TURN_CW, 1700, false) == LORE_ACT_ADD);
    CHECK(lore_wheel_step(&d, LORE_IN_PRESS, 1750, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&d, LORE_IN_RELEASE, 1800, false) == LORE_ACT_SWITCH);

    /* Hold 5 s: asks to reset at 1.5 s, Ajustes at 3 s, powers off at 5 s,
     * release does nothing */
    lore_wheel_t o = {0};
    CHECK(lore_wheel_step(&o, LORE_IN_PRESS, 0, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&o, LORE_IN_NONE, 1500, false) == LORE_ACT_ASK_RESET);
    CHECK(lore_wheel_step(&o, LORE_IN_NONE, 3000, false) == LORE_ACT_SETTINGS);
    CHECK(lore_wheel_step(&o, LORE_IN_NONE, 4999, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&o, LORE_IN_NONE, 5000, false) == LORE_ACT_POWER_OFF);
    CHECK(!o.prompt);
    CHECK(lore_wheel_step(&o, LORE_IN_NONE, 9000, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&o, LORE_IN_RELEASE, 9100, false) == LORE_ACT_NONE);
    /* With the prompt already open (from touch), a hold still powers off,
     * and a 2 s hold's release doesn't confirm the reset */
    o.prompt = true;
    CHECK(lore_wheel_step(&o, LORE_IN_PRESS, 10000, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&o, LORE_IN_NONE, 12000, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&o, LORE_IN_RELEASE, 12050, false) == LORE_ACT_NONE);
    CHECK(o.prompt);
    CHECK(lore_wheel_step(&o, LORE_IN_PRESS, 13000, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&o, LORE_IN_NONE, 18000, false) == LORE_ACT_POWER_OFF);
    /* The press that wakes the screen never powers off */
    lore_wheel_t k = {0};
    CHECK(lore_wheel_step(&k, LORE_IN_PRESS, 0, true) == LORE_ACT_WAKE);
    CHECK(lore_wheel_step(&k, LORE_IN_NONE, 6000, false) == LORE_ACT_NONE);

    /* Timer wrap-around */
    lore_wheel_t z = {0};
    CHECK(lore_wheel_step(&z, LORE_IN_PRESS, 0xFFFFFF00u, false) == LORE_ACT_NONE);
    CHECK(lore_wheel_step(&z, LORE_IN_NONE, 0x00000600u, false) == LORE_ACT_ASK_RESET);
}

static void history(void)
{
    lore_game_t g;
    lore_game_init(&g, 0, 0, 0);
    CHECK(g.hist.n == 0);
    /* J1 +2, J2 +1, J1 -1 (a fix), J2 +1, J1 +1 */
    lore_game_add(&g, 0, 1); lore_game_add(&g, 0, 1);
    lore_game_add(&g, 1, 1);
    lore_game_add(&g, 0, -1);
    lore_game_add(&g, 1, 1);
    lore_game_add(&g, 0, 1);
    CHECK(g.hist.n == 6);
    CHECK(g.hist.ev[0] == LORE_EV(0, true) && g.hist.ev[2] == LORE_EV(1, true) && g.hist.ev[3] == LORE_EV(0, false));
    int c[2];
    lore_hist_counts(&g.hist, 3, c);
    CHECK(c[0] == 2 && c[1] == 1);
    lore_hist_counts(&g.hist, 4, c);
    CHECK(c[0] == 1 && c[1] == 1);
    lore_hist_counts(&g.hist, g.hist.n, c);
    CHECK(c[0] == g.lore[0] && c[1] == g.lore[1]);
    /* A -1 at 0 changes nothing */
    lore_game_t z;
    lore_game_init(&z, 0, 0, 0);
    lore_game_add(&z, 1, -1);
    CHECK(z.hist.n == 0);
    /* Full: stops recording, nothing overruns */
    for (int i = 0; i < LORE_HIST_MAX + 20; i++) lore_game_add(&z, 0, i & 1 ? -1 : +1);
    CHECK(z.hist.n == LORE_HIST_MAX);
    /* Reset */
    lore_game_reset(&g);
    CHECK(g.hist.n == 0);
    /* Restore: kept when replaying gives the counts, else rebuilt */
    lore_game_t a;
    lore_game_init(&a, 0, 0, 0);
    lore_game_add(&a, 0, 1); lore_game_add(&a, 1, 1); lore_game_add(&a, 1, 1);
    lore_hist_t saved = a.hist;
    lore_game_t b;
    lore_game_init(&b, 1, 2, 1);
    CHECK(b.hist.n == 3 && b.hist.ev[0] == LORE_EV(0, true) && b.hist.ev[1] == LORE_EV(1, true));
    lore_game_restore_hist(&b, &saved);
    CHECK(b.hist.n == 3 && b.hist.ev[1] == LORE_EV(1, true));
    lore_game_t d;
    lore_game_init(&d, 5, 2, 0);
    lore_game_restore_hist(&d, &saved);   /* replays to 1 x 2, not 5 x 2 */
    CHECK(d.hist.n == 7);
    lore_hist_t junk = { .n = 3, .ev = { 1, 1, 1 } };   /* J2 -1 at 0 */
    lore_game_restore_hist(&d, &junk);
    CHECK(d.hist.n == 7);
}

static void round_timer(void)
{
    lore_round_t r = { 0 };
    CHECK(lore_round_left_s(&r, 1000) == -1 && lore_round_poll(&r, 1000) == LORE_ROUND_EV_NONE);
    lore_round_start(&r, 1000, LORE_ROUND_MS);
    CHECK(lore_round_left_s(&r, 1000) == 50 * 60);
    CHECK(lore_round_left_s(&r, 1001) == 50 * 60);       /* rounded up */
    CHECK(lore_round_left_s(&r, 1000 + 61000) == 49 * 60 - 1);
    CHECK(lore_round_poll(&r, 1000 + 44 * 60000) == LORE_ROUND_EV_NONE);
    CHECK(lore_round_poll(&r, 1000 + 45 * 60000) == LORE_ROUND_EV_WARN);   /* 5 minutes left, once */
    CHECK(lore_round_poll(&r, 1000 + 46 * 60000) == LORE_ROUND_EV_NONE);
    CHECK(lore_round_poll(&r, 1000 + 50 * 60000) == LORE_ROUND_EV_END);
    CHECK(lore_round_poll(&r, 1000 + 51 * 60000) == LORE_ROUND_EV_NONE);
    CHECK(lore_round_left_s(&r, 1000 + 60 * 60000) == 0);
    lore_round_stop(&r);
    CHECK(lore_round_left_s(&r, 5000) == -1);
    /* Across the 32-bit millisecond wrap: 7.9 s gone of 10. */
    lore_round_start(&r, 0xFFFFF000u, 10000);
    CHECK(lore_round_left_s(&r, 0x00000F00u) == 3);
    /* Late poll past the end: only the end (no warning first). */
    lore_round_start(&r, 0, LORE_ROUND_MS);
    CHECK(lore_round_poll(&r, LORE_ROUND_MS + 5) == LORE_ROUND_EV_END);
    CHECK(lore_round_poll(&r, LORE_ROUND_MS + 6) == LORE_ROUND_EV_NONE);
}

static void games_and_watch(void)
{
    /* Settings: music and voice toggle, the timer cycles; bad values become defaults. */
    lore_settings_t st;
    lore_settings_default(&st);
    CHECK(st.music == 1 && st.voice == 1 && st.timer == LORE_TIMER_GAME);
    lore_settings_step(&st, 4, +1);
    lore_settings_step(&st, 5, +1);
    CHECK(st.music == 0 && st.voice == 0);
    lore_settings_step(&st, 6, +1);
    CHECK(st.timer == LORE_TIMER_ROUND);
    lore_settings_step(&st, 6, +1);
    CHECK(st.timer == LORE_TIMER_OFF);
    st.music = 7; st.voice = -1; st.timer = 9;
    lore_settings_sanitize(&st);
    CHECK(st.music == 1 && st.voice == 1 && st.timer == LORE_TIMER_GAME);

    /* The stopwatch runs from the first lore to the win. */
    lore_watch_t w;
    lore_watch_reset(&w);
    lore_game_t g;
    lore_game_init(&g, 0, 0, 0);
    lore_watch_follow(&w, &g, 1000);
    CHECK(!w.on && lore_watch_ms(&w, 5000) == 0);
    lore_game_add(&g, 0, +1);
    lore_watch_follow(&w, &g, 2000);
    CHECK(w.on && lore_watch_ms(&w, 62000) == 60000);
    for (int i = 0; i < 19; i++) lore_game_add(&g, 0, +1);
    lore_watch_follow(&w, &g, 302000);   /* the win: stops at 5:00 */
    CHECK(!w.on && lore_watch_ms(&w, 900000) == 300000);
    lore_game_add(&g, 0, -1);            /* taken back: resumes */
    lore_watch_follow(&w, &g, 400000);
    CHECK(w.on && lore_watch_ms(&w, 410000) == 310000);

    /* Finished games: newest first, the oldest dropped when full, numbered. */
    lore_games_t l;
    lore_games_init(&l);
    CHECK(l.n == 0 && lore_games_at(&l, 0) == NULL);
    lore_games_push(&l, 1, 14, 20, 1925);
    CHECK(l.n == 1 && lore_games_at(&l, 0)->no == 1 && lore_games_at(&l, 0)->winner == 1);
    lore_games_push(&l, -1, 7, 5, 600);   /* a game the power cut short */
    CHECK(l.n == 2 && lore_games_at(&l, 0)->winner == LORE_REC_UNFINISHED && lore_games_at(&l, 0)->no == 2);
    lore_games_sanitize(&l);
    CHECK(l.n == 2);
    lore_games_pop(&l);
    lore_games_pop(&l);   /* a win taken back */
    CHECK(l.n == 0 && l.next_no == 1);
    for (int i = 0; i < 12; i++) lore_games_push(&l, i & 1, 20, i, 60u * i);
    CHECK(l.n == LORE_GAMES_MAX && lore_games_at(&l, 0)->no == 12 && lore_games_at(&l, LORE_GAMES_MAX - 1)->no == 3);
    CHECK(lore_games_at(&l, 0)->lore[1] == 11 && lore_games_at(&l, 0)->secs == 660);
    lore_games_push(&l, 0, 20, 0, 100000);
    CHECK(lore_games_at(&l, 0)->secs == 65535);
    l.n = 200;
    lore_games_sanitize(&l);
    CHECK(l.n == 0 && l.next_no == 1);
}

static void draw_first(void)
{
    int hits[2] = { 0, 0 };
    for (uint32_t r = 0; r < 256; r++) {
        int32_t t = lore_spin_target(r * 2654435761u);
        CHECK(t >= 3 * 3600 && t < 5 * 3600);
        int32_t a = t % 3600;
        CHECK(abs(a - 900) >= 150 && abs(a - 2700) >= 150);   /* never near the divider */
        hits[lore_spin_player(t)]++;
    }
    CHECK(lore_spin_player(0) == 1 && lore_spin_player(1800) == 0 && lore_spin_player(3600 + 100) == 1);
    CHECK(lore_spin_player(-100) == 1);
    CHECK(hits[0] > 80 && hits[1] > 80);
}

int main(void)
{
    history();
    counts();
    two_players();
    win_kinds();
    settings();
    power();
    wheel();
    round_timer();
    draw_first();
    games_and_watch();
    {   /* celebrations: never the same twice in a row, all reachable */
        int seen[5] = { 0 }, last = -1;
        uint32_t seed = 1;
        for (int i = 0; i < 200; i++) {
            seed = seed * 1103515245u + 12345u;
            int fx = lore_fx_pick(last, 5, seed >> 16);
            CHECK(fx >= 0 && fx < 5 && fx != last);
            seen[fx] = 1;
            last = fx;
        }
        CHECK(seen[0] && seen[1] && seen[2] && seen[3] && seen[4]);
    }
    printf(fails ? "lore_core: %d failed\n" : "lore_core: all passed\n", fails);
    return fails ? EXIT_FAILURE : EXIT_SUCCESS;
}
