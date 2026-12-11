/* Rollback: the guess of other players' input in predicted ticks (GTA2_RB_GUESS).
 *
 * rollback.c predicts P ticks past the confirmed state; for the local player the input of those ticks is known, for
 * the others it is a guess. Before 0.4.72 the guess was the input word left in the Player after the confirmed tick,
 * but gta2.exe zeroes that word once a tick has used it (Player::ControlInputs 0x4A7680: mov [esi+4], 0), so other
 * players were predicted with no buttons at all: standing still, braking, never turning. They were drawn P ticks late.
 *
 * Now the confirmed input of every player is read right before each confirmed tick (tick.c's per-tick hook runs
 * before Game::ExecuteGame, after the input step put the frame's inputs in the Players; predicted ticks are skipped)
 * and the guess follows the input word of gta2.exe 9.6f (Player::CharacterControls 0x4A4AE0 makes "pressed" and
 * "changed" flags from it):
 *   - forward 0x1 / back 0x2: carried (held keys: walking, gas, brake);
 *   - left 0x4 / right 0x8 and handbrake/jump 0x40: carried only when the last TWO confirmed inputs both had them
 *     (a tap of the steering is not stretched over every predicted tick);
 *   - attack 0x10, enter/exit 0x20, previous/next weapon 0x80/0x100, special 1-3 0x200/0x400/0x800 (horn, siren,
 *     camera): never pressed anew. They act on the press, which is already in the confirmed tick, so a button still
 *     held there stays held (an automatic weapon keeps firing), and one that is up stays up: a shot, a car door or a
 *     weapon change of another player is only ever shown once it is confirmed. (Dropping a held button would make up
 *     a release in every prediction: measured, a sound of the remote gun at every new predicted frame.)
 *   - the key event bits 0x3FF000: never.
 * The history is our own memory (not game memory, not RB_STATE), reset on a new game and when a place gets another
 * Player. GTA2_RB_GUESS=0 (tests): the old guess; =2: the last confirmed input, every button (comparisons). */
#include "gta2online.h"
#include <string.h>

#define G_NETGAME       (*(volatile int *)0x673E2C)
#define G_GAME          (*(BYTE *volatile *)0x5EB4FC)
#define GAME_PLAYERS    0x04
#define GAME_NPLAYERS   0x23
#define PL_INPUT        0x04

#define IN_FWD   0x001
#define IN_BACK  0x002
#define IN_LEFT  0x004
#define IN_RIGHT 0x008
#define IN_HAND  0x040
#define IN_ONCE  0xFB0                 /* attack, enter/exit, weapons, specials: a press acts once */

static int g_mode = 1;                 /* GTA2_RB_GUESS: 0 old, 1 new, 2 last input as it was */
static BYTE *g_game;
static struct { BYTE *pl; DWORD in[2]; int n; } g_h[6];   /* in[0] the newest confirmed input, in[1] the one before */
static struct { DWORD guesses, moving, steer_kept, steer_dropped, fire_held; } g_st;

static void before_tick(void)
{
    if (!G_NETGAME || g_rb_predicting) return;
    BYTE *game = G_GAME;
    if (!game) return;
    if (game != g_game) { memset(g_h, 0, sizeof g_h); g_game = game; }
    int np = game[GAME_NPLAYERS];
    if (np > 6) np = 6;
    for (int i = 0; i < 6; i++) {
        BYTE *pl = i < np ? *(BYTE **)(game + GAME_PLAYERS + 4 * i) : NULL;
        if (pl != g_h[i].pl) { memset(&g_h[i], 0, sizeof g_h[i]); g_h[i].pl = pl; }
        if (!pl) continue;
        g_h[i].in[1] = g_h[i].in[0];
        g_h[i].in[0] = *(DWORD *)(pl + PL_INPUT);
        if (g_h[i].n < 2) g_h[i].n++;
    }
}

/* rollback.c: the input to use for player i (Player pl) in predicted ticks; old = the word the old guess used */
DWORD rbin_guess(int i, BYTE *pl, DWORD old)
{
    if (g_mode == 0 || i < 0 || i >= 6 || g_h[i].pl != pl || !g_h[i].n) return old;
    DWORD cur = g_h[i].in[0], prev = g_h[i].n > 1 ? g_h[i].in[1] : 0;
    if (g_mode == 2) return cur & ~0x3FF000u;
    DWORD g = cur & (IN_FWD | IN_BACK);
    g |= cur & prev & (IN_LEFT | IN_RIGHT | IN_HAND);
    if (g_mode == 1) g |= cur & IN_ONCE;            /* held: kept (no new press, and no made-up release either) */
    g_st.guesses++;
    if (g) g_st.moving++;
    if (cur & (IN_LEFT | IN_RIGHT)) { if (g & (IN_LEFT | IN_RIGHT)) g_st.steer_kept++; else g_st.steer_dropped++; }
    if (cur & 0x10) g_st.fire_held++;
    return g;
}

void rbin_log(void)
{
    if (g_st.guesses)
        gl_log("rollback: input guess (GTA2_RB_GUESS %d): %lu guesses, %lu with buttons, steering kept %lu dropped %lu (tapped), attack held (kept, never pressed anew) %lu",
               g_mode, (unsigned long)g_st.guesses, (unsigned long)g_st.moving, (unsigned long)g_st.steer_kept,
               (unsigned long)g_st.steer_dropped, (unsigned long)g_st.fire_held);
    memset(&g_st, 0, sizeof g_st);
}

void rbin_init(void)
{
    char v[8];
    if (GetEnvironmentVariableA("GTA2_RB_GUESS", v, sizeof v)) g_mode = atoi(v);
    tick_add(before_tick, NULL);
    if (g_mode != 1) gl_log("rollback: test: other players' input guess mode %d", g_mode);
}
