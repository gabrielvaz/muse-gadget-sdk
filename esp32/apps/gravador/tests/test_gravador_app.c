/*
 * Runs the Gravador app's real callbacks (gravador.c) on the host against a
 * fake gadget and a fake "recorder" that behaves as muse_recorder.c does:
 * start, pause, resume and stop move its state; seconds count while it
 * records. Checks the wheel, the buttons, the texts and the no-card and
 * no-recorder cases.
 *
 *   cc -std=c11 -Wall -Wextra -O1 -g -fsanitize=address,undefined \
 *      tests/test_gravador_app.c -o /tmp/test_gravador && /tmp/test_gravador
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../../components/muse_apps/sdk/gadget.h"

#define MAX_OBJ 64
#define MAX_PROP 260

static int32_t props[MAX_OBJ][MAX_PROP], alive[MAX_OBJ];
static char texts[MAX_OBJ][128];
static int32_t n_obj = 2;

int32_t sys_info(int32_t key) { return key == INFO_SCREEN_WIDTH || key == INFO_SCREEN_HEIGHT ? 412 : 1; }
int32_t sys_timer(int32_t id, int32_t ms, int32_t repeat) { assert(id == 1 && ms >= 10); (void)repeat; return 0; }
int32_t ui_create(int32_t kind, int32_t parent) { (void)kind; (void)parent; assert(n_obj < MAX_OBJ); alive[n_obj] = 1; return n_obj++; }
static int valid(int32_t o) { return o == UI_ROOT || (o > 1 && o < n_obj && alive[o]); }
int32_t ui_set(int32_t o, int32_t p, int32_t v) { assert(valid(o) && p > 0 && p < MAX_PROP); props[o][p] = v; return 0; }
int32_t ui_set_text(int32_t o, int32_t p, const char *t) { assert(valid(o) && p == P_TEXT && strlen(t) < sizeof texts[0]); strcpy(texts[o], t); return 0; }
int32_t ui_on(int32_t o, int32_t ev) { assert(valid(o) && ev); return 0; }
int32_t ui_align(int32_t o, int32_t a, int32_t dx, int32_t dy) { assert(valid(o)); (void)a; (void)dx; (void)dy; return 0; }
int32_t ui_style(int32_t o, int32_t s, int32_t p, int32_t v) { assert(valid(o)); (void)s; (void)p; (void)v; return 0; }
int32_t ui_animate(int32_t o, int32_t p, int32_t to, int32_t ms, int32_t e) { assert(valid(o) && ms > 0); (void)p; (void)to; (void)e; return 0; }
int32_t ui_animate_stop(int32_t o, int32_t p) { assert(valid(o)); (void)p; return 0; }

/* The fake recorder. */
#define REC 5
static int has_recorder = 1, card = 1, opened, closed;
static float st[8] = {0, 0, 0, 0, 30000, 1, 1, 0};   /* state, seconds, pending, sent, free_mb, card, sync, pct */
static const char *calls[16];
static int n_calls;
int32_t dev_find(const char *name) { return has_recorder && !strcmp(name, "recorder") ? REC : ERR_DENIED; }
int32_t dev_action(int32_t d, const char *n)
{
    assert(d == REC);
    const char *names[] = {"start", "pause", "resume", "stop", "sync"};
    for (int i = 0; i < 5; i++) if (!strcmp(n, names[i])) return i;
    return ERR_NOT_FOUND;
}
int32_t dev_call(int32_t d, int32_t a, const void *p, int32_t l, const char *t)
{
    assert(d == REC && a >= 0 && a <= 4 && l == 0 && t && !*t);
    (void)p;
    const char *names[] = {"start", "pause", "resume", "stop", "sync"};
    calls[n_calls++] = names[a];
    if (a == 0 && card) { st[0] = 1; st[1] = 0; }
    if (a == 1 && st[0] == 1) st[0] = 2;
    if (a == 2 && st[0] == 2) st[0] = 1;
    if (a == 3 && (st[0] == 1 || st[0] == 2)) { st[0] = 0; st[2] += 1; }
    return 0;
}
int32_t dev_read(int32_t d, void *out, int32_t size)
{
    assert(d == REC && size == (int32_t)sizeof(gadget_reading_t));
    gadget_reading_t *r = out;
    if (!card) st[0] = 3;
    st[5] = card;
    r->t_ms = 0;
    r->count = 8;
    for (int i = 0; i < 8; i++) r->v[i] = st[i];
    return 8;
}
int32_t dev_open(int32_t d, int32_t hz) { assert(d == REC && hz == 0); opened++; return 0; }
int32_t dev_close(int32_t d) { assert(d == REC); closed++; return 0; }

#include "../gravador.c"

static int find_text(const char *t)
{
    for (int32_t i = 2; i < n_obj; i++) if (strstr(texts[i], t)) return i;
    return 0;
}

static void tick(void) { on_event(EV_TIMER, TM_POLL, 0); }
static void wheel(void) { on_event(EV_BUTTON, BUTTON_PRIMARY, BTN_DOWN); on_event(EV_BUTTON, BUTTON_PRIMARY, BTN_UP); }

int main(void)
{
    on_start();
    assert(opened == 1);
    assert(!strcmp(texts[state_label], "PRONTO"));
    assert(!strcmp(texts[main_label], "Gravar"));
    assert(props[stop_button][P_HIDDEN] == 1);
    assert(!strcmp(texts[time_label], "00:00:00"));
    assert(find_text("0 para enviar, 0 enviadas") && find_text("29.2 GB livres"));

    /* The wheel's press alone does nothing; its release starts. */
    on_event(EV_BUTTON, BUTTON_PRIMARY, BTN_DOWN);
    assert(n_calls == 0);
    on_event(EV_BUTTON, BUTTON_PRIMARY, BTN_UP);
    assert(n_calls == 1 && !strcmp(calls[0], "start"));
    st[1] = 3725;   /* 1 h 2 min 5 s */
    tick();
    assert(!strcmp(texts[state_label], "GRAVANDO"));
    assert(!strcmp(texts[time_label], "01:02:05"));
    assert(!strcmp(texts[main_label], "Pausar"));
    assert(props[stop_button][P_HIDDEN] == 0);

    wheel();   /* pause */
    tick();
    assert(!strcmp(calls[1], "pause") && !strcmp(texts[state_label], "PAUSADO"));
    assert(!strcmp(texts[main_label], "Continuar"));
    on_event(EV_UI, main_button, UI_CLICKED);   /* resume, from the screen */
    tick();
    assert(!strcmp(calls[2], "resume") && !strcmp(texts[state_label], "GRAVANDO"));

    on_event(EV_UI, stop_button, UI_CLICKED);
    tick();
    assert(!strcmp(calls[3], "stop") && !strcmp(texts[state_label], "PRONTO"));
    assert(!strcmp(texts[time_label], "00:00:00"));
    assert(find_text("1 para enviar"));
    assert(props[stop_button][P_HIDDEN] == 1);

    st[6] = 2; st[7] = 45;   /* sending */
    tick();
    assert(find_text("Enviando ao Mac 45%"));
    st[6] = 0;
    tick();
    assert(find_text("sem Wi-Fi"));

    card = 0;   /* the card comes out */
    tick();
    assert(!strcmp(texts[state_label], "SEM MICROSD") && find_text("Coloque um cartao microSD"));
    assert(props[main_button][P_DISABLED] == 1);
    int before = n_calls;
    wheel();
    assert(n_calls == before);   /* nothing to start without a card */

    on_stop(0);
    assert(closed == 1);

    /* A firmware without the recorder says so. */
    n_obj = 2; has_recorder = 0; rec = 0; last_state = -1;
    on_start();
    assert(!strcmp(texts[state_label], "SEM GRAVADOR") && find_text("nao tem"));
    assert(props[main_button][P_DISABLED] == 1);

    printf("gravador app: all checks passed\n");
    return 0;
}
