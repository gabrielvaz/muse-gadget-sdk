/*
 * Lorcana lore counter for two players: board-free logic (both counts, who
 * won, the wheel's gestures, screen power), shared by the firmware
 * (lore_app.c), the SDL simulator and the host tests. No LVGL, no ESP-IDF.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LORE_MIN 0
#define LORE_MAX 99   /* two digits on screen */
#define LORE_WIN 20   /* Disney Lorcana: first to 20 lore wins */
#define LORE_PLAYERS 2

/* --- Game --------------------------------------------------------------- */
/* The game as it was played, lore by lore: one event per count change, in
 * order (bit 0: the player, bit 1: it was a +1, else a -1). Replaying them
 * from 0 x 0 gives the counts after each one. */
#define LORE_HIST_MAX 200
#define LORE_EV(player, up) ((uint8_t)((player) | ((up) ? 2 : 0)))

typedef struct {
    uint8_t n;                   /* events */
    uint8_t ev[LORE_HIST_MAX];
} lore_hist_t;

typedef struct {
    int lore[LORE_PLAYERS];
    int sel;      /* the player the wheel adjusts: the last one touched */
    int winner;   /* the first to reach LORE_WIN, -1: none yet */
    int max_lead[LORE_PLAYERS];   /* this game's biggest lead of each player, >= 0 */
    lore_hist_t hist;
} lore_game_t;

/* How a game was won, from the final score and how it went: picks the
 * winner's voice line. */
typedef enum {
    LORE_WIN_ZERO,       /* 20 x 0 */
    LORE_WIN_ROUT,       /* the loser at 5 or less (and never well ahead) */
    LORE_WIN_COMEBACK,   /* the loser once led by LORE_COMEBACK_LEAD or more */
    LORE_WIN_CLOSE,      /* the loser at 16+, within 4 */
    LORE_WIN_PLAIN,      /* anything else */
    LORE_WIN_KINDS
} lore_win_kind_t;

#define LORE_COMEBACK_LEAD 5

/* Clamped to LORE_MIN..LORE_MAX. */
int lore_add(int value, int delta);
/* A value read back from storage: out of range means none was stored. */
int lore_sanitize(int stored);
bool lore_won(int value);

void lore_game_init(lore_game_t *g, int p0, int p1, int sel);
/* Adds delta to one player's lore and selects that player. Returns true if
 * the count changed. Keeps the winner: the first to 20 stays the winner
 * while at 20 or more; taking a winner back below 20 (a miscount) hands it
 * to the other player if they are at 20, else to nobody. */
bool lore_game_add(lore_game_t *g, int player, int delta);
void lore_game_select(lore_game_t *g, int player);
void lore_game_reset(lore_game_t *g);   /* both to 0, no winner, player 0 selected */
/* Restores the biggest leads saved with the counts (at least the current one). */
void lore_game_restore_leads(lore_game_t *g, int lead0, int lead1);
/* Restores the events saved with the counts; kept only if replaying them
 * gives the current counts (else they are rebuilt: player 1's lore, then
 * player 2's). */
void lore_game_restore_hist(lore_game_t *g, const lore_hist_t *h);
/* A win's celebration, from r (any random number): one of count, never
 * last (the previous one, -1: none) when there's another to pick. */
int lore_fx_pick(int last, int count, uint32_t r);

/* g has a winner: what kind of win it was. */
lore_win_kind_t lore_win_kind(const lore_game_t *g);
/* Both counts after the first `upto` events of h (0: 0 x 0). */
void lore_hist_counts(const lore_hist_t *h, int upto, int out[LORE_PLAYERS]);

/* --- Settings (the long-press menu) ------------------------------------ */
#define LORE_THEMES       12
#define LORE_OFF_OPTIONS  5
#define LORE_VOLUME_STEP  10
#define LORE_BRIGHT_STEP  10
#define LORE_BRIGHT_MIN   10   /* never a black screen */
extern const int lore_off_options_s[LORE_OFF_OPTIONS];   /* 1, 5, 10, 30 min; 0: never */

/* The timer in the divider's pill. */
enum { LORE_TIMER_OFF, LORE_TIMER_GAME, LORE_TIMER_ROUND, LORE_TIMER_MODES };

typedef struct {
    int volume;    /* 0 (mute) to 100, in LORE_VOLUME_STEP steps */
    int theme;     /* 0 .. LORE_THEMES - 1 */
    int off_idx;   /* index into lore_off_options_s */
    int bright;    /* backlight in use, LORE_BRIGHT_MIN to 100, in LORE_BRIGHT_STEP steps */
    int music;     /* 1: a tune after a win's voice line */
    int voice;     /* 1: the win's voice line */
    int timer;     /* LORE_TIMER_*: off, the game's stopwatch, a 50-minute round */
    int first;     /* Quem começa: LORE_FIRST_ARROW or LORE_FIRST_DICE */
} lore_settings_t;
enum { LORE_FIRST_ARROW, LORE_FIRST_DICE };

void lore_settings_default(lore_settings_t *s);
/* Out-of-range values (nothing stored, or an older layout) become defaults. */
void lore_settings_sanitize(lore_settings_t *s);
/* Steps: volume and brightness by 10 within their range; theme and screen time wrap. */
/* which: 0 volume, 1 theme, 2 off, 3 brightness, 4 music, 5 voice (toggles), 6 timer (cycles),
 * 7 Quem começa's arrow or dice (toggles). */
void lore_settings_step(lore_settings_t *s, int which, int dir);

/* --- Round timer: a tournament round, counted down -------------------- */
#define LORE_ROUND_MS      (50u * 60u * 1000u)   /* a Lorcana tournament round */
#define LORE_ROUND_WARN_MS (5u * 60u * 1000u)    /* "5 minutes left" */

typedef struct {
    bool on;
    uint32_t start_ms, len_ms;
    bool warned, ended;   /* each event fires once */
} lore_round_t;

typedef enum { LORE_ROUND_EV_NONE, LORE_ROUND_EV_WARN, LORE_ROUND_EV_END } lore_round_ev_t;

void lore_round_start(lore_round_t *r, uint32_t now_ms, uint32_t len_ms);
void lore_round_stop(lore_round_t *r);
/* Seconds left, rounded up (0 once over); -1: off. */
int lore_round_left_s(const lore_round_t *r, uint32_t now_ms);
/* The next event due, once each: 5 minutes left, then time up. */
lore_round_ev_t lore_round_poll(lore_round_t *r, uint32_t now_ms);

/* --- The game's stopwatch: from the first lore to the win --------------- */
typedef struct {
    bool on;
    uint32_t start_ms;   /* when it last started */
    uint32_t base_ms;    /* counted before that */
} lore_watch_t;

void lore_watch_reset(lore_watch_t *w);
/* Running only while a game is on: some lore and no winner yet (a win stops
 * it, taking the win back resumes it). */
void lore_watch_follow(lore_watch_t *w, const lore_game_t *g, uint32_t now_ms);
uint32_t lore_watch_ms(const lore_watch_t *w, uint32_t now_ms);

/* --- Finished games, newest last ---------------------------------------- */
#define LORE_GAMES_MAX 10
#define LORE_REC_UNFINISHED 2   /* a game the power cut short: no winner */
typedef struct {
    uint16_t no;              /* game number, from 1 */
    uint8_t winner, lore[2];  /* winner: 0, 1 or LORE_REC_UNFINISHED */
    uint16_t secs;            /* how long it took (0: unknown) */
} lore_game_rec_t;

typedef struct {
    uint8_t n;
    uint16_t next_no;
    lore_game_rec_t g[LORE_GAMES_MAX];
} lore_games_t;

void lore_games_init(lore_games_t *l);
/* Out-of-range contents (nothing stored, another layout) start empty. */
void lore_games_sanitize(lore_games_t *l);
/* Adds a finished game (winner < 0: one left unfinished); the oldest goes when full. */
void lore_games_push(lore_games_t *l, int winner, int lore0, int lore1, uint32_t secs);
/* Drops the newest (a win taken back), giving its number back. */
void lore_games_pop(lore_games_t *l);
/* The newest, i = 0; the oldest, i = n - 1. */
const lore_game_rec_t *lore_games_at(const lore_games_t *l, int i);

/* --- Who goes first: an arrow spinning, stopping toward a player ---------- */
/* Angles in tenths of a degree, 0 = up (toward player 2, the top half),
 * clockwise. From r (any random number): where the spin ends, 3 or 4 whole
 * turns plus a stop well inside one half (never near the divider). */
int32_t lore_spin_target(uint32_t r);
/* The player an angle points at: 1 (top half) or 0 (bottom half). */
int lore_spin_player(int32_t angle);
/* The dice: each player rolls one; the higher starts (-1: a tie, roll again). */
int lore_dice_first(int die0, int die1);

/* --- Screen power ------------------------------------------------------ */
typedef enum {
    LORE_SCREEN_ON,    /* full (low) brightness */
    LORE_SCREEN_DIM,   /* readable, dimmer; input still counts */
    LORE_SCREEN_OFF,   /* panel off, chip light-sleeps; input only wakes */
} lore_screen_t;

typedef struct {
    uint32_t dim_ms;   /* idle time before dimming (0: never) */
    uint32_t off_ms;   /* idle time before the screen turns off (0: never) */
} lore_power_cfg_t;

lore_screen_t lore_screen_for_idle(const lore_power_cfg_t *cfg, uint32_t idle_ms);

/* --- Wheel gestures ---------------------------------------------------- */
typedef enum {
    LORE_IN_NONE = 0,   /* a timer tick, for the hold */
    LORE_IN_TURN_CW,
    LORE_IN_TURN_CCW,
    LORE_IN_PRESS,
    LORE_IN_RELEASE,
} lore_input_t;

typedef enum {
    LORE_ACT_NONE = 0,
    LORE_ACT_ADD,           /* selected player +1 */
    LORE_ACT_SUB,           /* selected player -1 */
    LORE_ACT_SWITCH,        /* select the other player */
    LORE_ACT_ASK_RESET,     /* open the "reset?" prompt */
    LORE_ACT_CONFIRM_RESET, /* prompt open: both to 0 */
    LORE_ACT_CANCEL_RESET,  /* prompt open: close it */
    LORE_ACT_WAKE,          /* screen was off: turn it on, count nothing */
    LORE_ACT_STANDBY,       /* double click: screen off (undoes the first click's switch) */
    LORE_ACT_POWER_OFF,     /* held LORE_HOLD_OFF_MS: turn the device off */
    LORE_ACT_SETTINGS,      /* held LORE_HOLD_SETTINGS_MS: open Ajustes */
} lore_action_t;

#define LORE_HOLD_RESET_MS 1500   /* wheel held this long asks to reset */
#define LORE_HOLD_SETTINGS_MS 3000   /* held this long opens Ajustes */
#define LORE_HOLD_OFF_MS   5000   /* held this long turns the device off */
#define LORE_DOUBLE_MS     400    /* second click within this: standby */

typedef struct {
    bool down;            /* wheel pressed */
    bool hold_fired;      /* this press was a hold: its release counts nothing */
    bool off_fired;       /* this press asked to power off */
    bool settings_fired;  /* this press opened Ajustes */
    bool menu_press;      /* this press closed a menu: only its 3 s and 5 s holds count */
    bool clicked;         /* a click just switched player (a second one: standby) */
    uint32_t click_at;
    bool swallow_release; /* this press woke the screen: its release counts nothing */
    uint32_t down_at;
    bool prompt;          /* "reset?" prompt open */
} lore_wheel_t;

/*
 * One wheel event (or LORE_IN_NONE as a timer tick) at now_ms.
 * Turn: +1 / -1 for the selected player. Click: switch player.
 * Double click: screen off (standby), the selection as it was.
 * Hold 1.5 s: ask to reset; then click confirms, turn cancels.
 * Hold 3 s: Ajustes (the reset question closes).
 * Hold 5 s: power off.
 * screen_off: any event only wakes the screen.
 */
lore_action_t lore_wheel_step(lore_wheel_t *w, lore_input_t in, uint32_t now_ms, bool screen_off);
/* A press that only closed a menu: its release and the 1.5 s hold count
 * nothing; held on, it still opens Ajustes (3 s) and powers off (5 s). */
void lore_wheel_swallow_press(lore_wheel_t *w, uint32_t now_ms);

/* Applies a wheel action to the game; true if a count or the selection
 * changed. Prompt actions are the UI's and return false. */
bool lore_game_apply(lore_game_t *g, lore_action_t a);

#ifdef __cplusplus
}
#endif
