#include "lore_core.h"

#include <string.h>

int lore_add(int value, int delta)
{
    int v = value + delta;
    return v < LORE_MIN ? LORE_MIN : v > LORE_MAX ? LORE_MAX : v;
}

int lore_sanitize(int stored)
{
    return stored < LORE_MIN || stored > LORE_MAX ? 0 : stored;
}

bool lore_won(int value)
{
    return value >= LORE_WIN;
}

static int other(int p) { return p ? 0 : 1; }

static void settle_winner(lore_game_t *g, int changed)
{
    if (g->winner >= 0 && !lore_won(g->lore[g->winner])) g->winner = -1;
    if (g->winner < 0) {
        /* The one just counted first, then the other (a restored game). */
        if (changed >= 0 && lore_won(g->lore[changed])) g->winner = changed;
        else if (changed >= 0 && lore_won(g->lore[other(changed)])) g->winner = other(changed);
    }
}

static void track_leads(lore_game_t *g)
{
    for (int p = 0; p < LORE_PLAYERS; p++) {
        int lead = g->lore[p] - g->lore[other(p)];
        if (lead > g->max_lead[p]) g->max_lead[p] = lead;
    }
}

void lore_hist_counts(const lore_hist_t *h, int upto, int out[LORE_PLAYERS])
{
    out[0] = out[1] = 0;
    for (int i = 0; i < upto && i < h->n; i++) out[h->ev[i] & 1] += h->ev[i] & 2 ? 1 : -1;
}

/* No record of how it went: player 1's lore, then player 2's. */
static void hist_start(lore_game_t *g)
{
    lore_hist_t *h = &g->hist;
    h->n = 0;
    for (int p = 0; p < LORE_PLAYERS; p++)
        for (int i = 0; i < g->lore[p] && h->n < LORE_HIST_MAX; i++) h->ev[h->n++] = LORE_EV(p, true);
}

static void hist_track(lore_game_t *g, int player, int delta)
{
    lore_hist_t *h = &g->hist;
    if (h->n < LORE_HIST_MAX) h->ev[h->n++] = LORE_EV(player, delta > 0);
}

void lore_game_restore_hist(lore_game_t *g, const lore_hist_t *h)
{
    bool ok = h->n <= LORE_HIST_MAX;
    int c[LORE_PLAYERS] = { 0, 0 };
    for (int i = 0; ok && i < h->n; i++) {
        c[h->ev[i] & 1] += h->ev[i] & 2 ? 1 : -1;
        ok = c[0] >= 0 && c[1] >= 0 && !(h->ev[i] & ~3);
    }
    ok = ok && c[0] == g->lore[0] && c[1] == g->lore[1];
    if (ok) g->hist = *h;
    else hist_start(g);
}

void lore_game_restore_leads(lore_game_t *g, int lead0, int lead1)
{
    g->max_lead[0] = lead0 > 0 && lead0 <= LORE_MAX ? lead0 : 0;
    g->max_lead[1] = lead1 > 0 && lead1 <= LORE_MAX ? lead1 : 0;
    track_leads(g);
}

lore_win_kind_t lore_win_kind(const lore_game_t *g)
{
    int w = g->winner < 0 ? 0 : g->winner, l = other(w);
    int lw = g->lore[w], ll = g->lore[l];
    if (g->max_lead[l] >= LORE_COMEBACK_LEAD) return LORE_WIN_COMEBACK;
    if (ll == 0) return LORE_WIN_ZERO;
    if (ll <= 5) return LORE_WIN_ROUT;
    if (ll >= 16 && lw - ll <= 4) return LORE_WIN_CLOSE;
    return LORE_WIN_PLAIN;
}

void lore_game_init(lore_game_t *g, int p0, int p1, int sel)
{
    g->max_lead[0] = g->max_lead[1] = 0;
    g->lore[0] = lore_sanitize(p0);
    g->lore[1] = lore_sanitize(p1);
    g->sel = sel == 1 ? 1 : 0;
    g->winner = -1;
    /* Restored: if both are at 20, which came first is lost; the leader wins. */
    if (lore_won(g->lore[0]) || lore_won(g->lore[1]))
        g->winner = g->lore[1] > g->lore[0] ? 1 : 0;
    track_leads(g);
    hist_start(g);
}

bool lore_game_add(lore_game_t *g, int player, int delta)
{
    if (player < 0 || player >= LORE_PLAYERS) return false;
    bool changed = g->sel != player;
    g->sel = player;
    int v = lore_add(g->lore[player], delta);
    if (v != g->lore[player]) {
        g->lore[player] = v;
        track_leads(g);
        hist_track(g, player, delta);
        settle_winner(g, player);
        changed = true;
    }
    return changed;
}

void lore_game_select(lore_game_t *g, int player)
{
    if (player >= 0 && player < LORE_PLAYERS) g->sel = player;
}

void lore_game_reset(lore_game_t *g)
{
    g->lore[0] = g->lore[1] = 0;
    g->max_lead[0] = g->max_lead[1] = 0;
    g->winner = -1;
    g->sel = 0;
    hist_start(g);
}

bool lore_game_apply(lore_game_t *g, lore_action_t a)
{
    switch (a) {
    case LORE_ACT_ADD: return lore_game_add(g, g->sel, +1);
    case LORE_ACT_SUB: return lore_game_add(g, g->sel, -1);
    case LORE_ACT_SWITCH:
    case LORE_ACT_STANDBY: g->sel = other(g->sel); return true;
    case LORE_ACT_CONFIRM_RESET: lore_game_reset(g); return true;
    default: return false;
    }
}

const int lore_off_options_s[LORE_OFF_OPTIONS] = { 60, 300, 600, 1800, 0 };

void lore_settings_default(lore_settings_t *s)
{
    s->volume = 90;
    s->theme = 0;
    s->off_idx = 2;   /* 10 min */
    s->bright = 30;
    s->music = 1;
    s->voice = 1;
    s->timer = LORE_TIMER_GAME;
    s->first = LORE_FIRST_DICE;
}

void lore_settings_sanitize(lore_settings_t *s)
{
    lore_settings_t d;
    lore_settings_default(&d);
    if (s->volume < 0 || s->volume > 100 || s->volume % LORE_VOLUME_STEP) s->volume = d.volume;
    if (s->theme < 0 || s->theme >= LORE_THEMES) s->theme = d.theme;
    if (s->off_idx < 0 || s->off_idx >= LORE_OFF_OPTIONS) s->off_idx = d.off_idx;
    if (s->bright < LORE_BRIGHT_MIN || s->bright > 100 || s->bright % LORE_BRIGHT_STEP) s->bright = d.bright;
    if (s->music != 0 && s->music != 1) s->music = d.music;
    if (s->voice != 0 && s->voice != 1) s->voice = d.voice;
    if (s->timer < 0 || s->timer >= LORE_TIMER_MODES) s->timer = d.timer;
    if (s->first != LORE_FIRST_ARROW && s->first != LORE_FIRST_DICE) s->first = d.first;
}

void lore_settings_step(lore_settings_t *s, int which, int dir)
{
    dir = dir < 0 ? -1 : 1;
    if (which == 0) {
        int v = s->volume + dir * LORE_VOLUME_STEP;
        s->volume = v < 0 ? 0 : v > 100 ? 100 : v;
    } else if (which == 3) {
        int v = s->bright + dir * LORE_BRIGHT_STEP;
        s->bright = v < LORE_BRIGHT_MIN ? LORE_BRIGHT_MIN : v > 100 ? 100 : v;
    } else if (which == 1) {
        s->theme = (s->theme + dir + LORE_THEMES) % LORE_THEMES;
    } else if (which == 4) {
        s->music = !s->music;
    } else if (which == 5) {
        s->voice = !s->voice;
    } else if (which == 6) {
        s->timer = (s->timer + dir + LORE_TIMER_MODES) % LORE_TIMER_MODES;
    } else if (which == 7) {
        s->first = s->first == LORE_FIRST_DICE ? LORE_FIRST_ARROW : LORE_FIRST_DICE;
    } else {
        s->off_idx = (s->off_idx + dir + LORE_OFF_OPTIONS) % LORE_OFF_OPTIONS;
    }
}

void lore_wheel_swallow_press(lore_wheel_t *w, uint32_t now_ms)
{
    w->down = true;
    w->swallow_release = true;
    w->menu_press = true;
    w->hold_fired = w->off_fired = w->settings_fired = w->clicked = false;
    w->down_at = now_ms;
}

lore_screen_t lore_screen_for_idle(const lore_power_cfg_t *cfg, uint32_t idle_ms)
{
    if (cfg->off_ms && idle_ms >= cfg->off_ms) return LORE_SCREEN_OFF;
    if (cfg->dim_ms && idle_ms >= cfg->dim_ms) return LORE_SCREEN_DIM;
    return LORE_SCREEN_ON;
}

lore_action_t lore_wheel_step(lore_wheel_t *w, lore_input_t in, uint32_t now_ms, bool screen_off)
{
    if (screen_off) {
        if (in == LORE_IN_NONE || in == LORE_IN_RELEASE) {
            w->down = false;
            return LORE_ACT_NONE;
        }
        /* A press that wakes: its hold and release count nothing. */
        w->down = in == LORE_IN_PRESS;
        w->swallow_release = w->down;
        w->menu_press = false;
        w->hold_fired = w->off_fired = w->settings_fired = w->clicked = false;
        w->down_at = now_ms;
        return LORE_ACT_WAKE;
    }

    switch (in) {
    case LORE_IN_TURN_CW:
    case LORE_IN_TURN_CCW:
        w->clicked = false;
        if (w->prompt) { w->prompt = false; return LORE_ACT_CANCEL_RESET; }
        return in == LORE_IN_TURN_CW ? LORE_ACT_ADD : LORE_ACT_SUB;
    case LORE_IN_PRESS:
        w->down = true;
        w->hold_fired = w->off_fired = w->settings_fired = false;
        w->swallow_release = w->menu_press = false;
        w->down_at = now_ms;
        return LORE_ACT_NONE;
    case LORE_IN_RELEASE: {
        bool was_down = w->down;
        w->down = false;
        if (!was_down || w->swallow_release || w->hold_fired) {
            w->swallow_release = false;
            return LORE_ACT_NONE;
        }
        if (w->prompt) { w->prompt = false; w->clicked = false; return LORE_ACT_CONFIRM_RESET; }
        if (w->clicked && (uint32_t)(now_ms - w->click_at) <= LORE_DOUBLE_MS) {
            w->clicked = false;
            return LORE_ACT_STANDBY;
        }
        w->clicked = true;
        w->click_at = now_ms;
        return LORE_ACT_SWITCH;
    }
    case LORE_IN_NONE:
    default:
        if (!w->down || (w->swallow_release && !w->menu_press)) return LORE_ACT_NONE;
        uint32_t held = now_ms - w->down_at;
        if (!w->off_fired && held >= LORE_HOLD_OFF_MS) {
            w->off_fired = w->hold_fired = true;
            w->prompt = false;
            return LORE_ACT_POWER_OFF;
        }
        if (!w->settings_fired && held >= LORE_HOLD_SETTINGS_MS) {
            w->settings_fired = w->hold_fired = true;
            w->clicked = false;
            w->prompt = false;   /* the reset question gives way */
            return LORE_ACT_SETTINGS;
        }
        if (w->menu_press) return LORE_ACT_NONE;   /* no reset question from a menu */
        if (!w->hold_fired && held >= LORE_HOLD_RESET_MS) {
            w->hold_fired = true;
            w->clicked = false;
            if (w->prompt) return LORE_ACT_NONE;   /* already asking */
            w->prompt = true;
            return LORE_ACT_ASK_RESET;
        }
        return LORE_ACT_NONE;
    }
}

int lore_fx_pick(int last, int count, uint32_t r)
{
    if (count <= 1) return 0;
    if (last < 0 || last >= count) return (int)(r % (uint32_t)count);
    int fx = (int)(r % (uint32_t)(count - 1));
    return fx >= last ? fx + 1 : fx;   /* skip the last one */
}

/* --- Round timer ------------------------------------------------------- */
void lore_round_start(lore_round_t *r, uint32_t now_ms, uint32_t len_ms)
{
    r->on = true;
    r->start_ms = now_ms;
    r->len_ms = len_ms;
    r->warned = len_ms <= LORE_ROUND_WARN_MS;   /* started short: no warning */
    r->ended = false;
}

void lore_round_stop(lore_round_t *r) { r->on = false; }

int lore_round_left_s(const lore_round_t *r, uint32_t now_ms)
{
    if (!r->on) return -1;
    uint32_t el = now_ms - r->start_ms;
    if (el >= r->len_ms) return 0;
    return (int)((r->len_ms - el + 999) / 1000);
}

lore_round_ev_t lore_round_poll(lore_round_t *r, uint32_t now_ms)
{
    if (!r->on || r->ended) return LORE_ROUND_EV_NONE;
    uint32_t el = now_ms - r->start_ms;
    if (el >= r->len_ms) { r->ended = r->warned = true; return LORE_ROUND_EV_END; }
    if (!r->warned && r->len_ms - el <= LORE_ROUND_WARN_MS) { r->warned = true; return LORE_ROUND_EV_WARN; }
    return LORE_ROUND_EV_NONE;
}

/* --- Who goes first ---------------------------------------------------- */
int32_t lore_spin_target(uint32_t r)
{
    int32_t turns = 3 + (int32_t)(r & 1);
    int32_t o = (int32_t)((r >> 1) % 3000);   /* within 75 degrees of either player */
    int32_t a = o < 1500 ? (3600 - 750 + o) % 3600 : 1050 + (o - 1500);
    return turns * 3600 + a;
}

int lore_dice_first(int die0, int die1)
{
    return die0 > die1 ? 0 : die1 > die0 ? 1 : -1;
}

int lore_spin_player(int32_t angle)
{
    int32_t a = ((angle % 3600) + 3600) % 3600;
    return (a < 900 || a > 2700) ? 1 : 0;
}

/* --- The game's stopwatch --------------------------------------------- */
void lore_watch_reset(lore_watch_t *w) { w->on = false; w->start_ms = w->base_ms = 0; }

uint32_t lore_watch_ms(const lore_watch_t *w, uint32_t now_ms)
{
    return w->base_ms + (w->on ? now_ms - w->start_ms : 0);
}

void lore_watch_follow(lore_watch_t *w, const lore_game_t *g, uint32_t now_ms)
{
    bool run = g->winner < 0 && (g->lore[0] || g->lore[1]);
    if (run && !w->on) { w->on = true; w->start_ms = now_ms; }
    else if (!run && w->on) { w->base_ms += now_ms - w->start_ms; w->on = false; }
}

/* --- Finished games ---------------------------------------------------- */
void lore_games_init(lore_games_t *l) { memset(l, 0, sizeof *l); l->next_no = 1; }

void lore_games_sanitize(lore_games_t *l)
{
    bool ok = l->n <= LORE_GAMES_MAX && l->next_no >= 1;
    for (int i = 0; ok && i < l->n; i++)
        ok = l->g[i].winner <= LORE_REC_UNFINISHED && l->g[i].lore[0] <= LORE_MAX && l->g[i].lore[1] <= LORE_MAX && l->g[i].no >= 1;
    if (!ok) lore_games_init(l);
}

void lore_games_push(lore_games_t *l, int winner, int lore0, int lore1, uint32_t secs)
{
    if (l->n == LORE_GAMES_MAX) {
        memmove(&l->g[0], &l->g[1], sizeof l->g[0] * (LORE_GAMES_MAX - 1));
        l->n--;
    }
    lore_game_rec_t *r = &l->g[l->n++];
    r->no = l->next_no++;
    r->winner = winner < 0 || winner > 1 ? LORE_REC_UNFINISHED : (uint8_t)winner;
    r->lore[0] = (uint8_t)lore_add(lore0, 0);
    r->lore[1] = (uint8_t)lore_add(lore1, 0);
    r->secs = secs > 65535 ? 65535 : (uint16_t)secs;
}

void lore_games_pop(lore_games_t *l)
{
    if (!l->n) return;
    l->n--;
    if (l->next_no > 1) l->next_no--;
}

const lore_game_rec_t *lore_games_at(const lore_games_t *l, int i)
{
    return i >= 0 && i < l->n ? &l->g[l->n - 1 - i] : NULL;
}
