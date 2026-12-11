/* Rollback: a one-shot sound made in a predicted tick plays right away, once (GTA2_RB_SOUND).
 *
 * gta2.exe's sound engine (9.6f; names from the gta2_re decompilation): the sound object at 0x5DCBC8 is serviced once
 * per tick at the end of Game::ExecuteGame. Every service rebuilds a queue of requested samples from the game's
 * state (each with an audio entity index +0x00, the entity's sound counter +0x04, the sample +0x14, a loop count
 * +0x30: 1 = played once, 0 = a loop such as an engine), and sound_obj::ProcessActiveQueues 0x417410 keeps playing
 * the ones already on a channel and starts the new ones on a free channel j of the sample manager 0x66C950 (2D
 * handles at +0x58 + 4j, 3D at +0x26C4): copy into the active list (+0xDC0 + 0x68 j), InitialiseChannel 0x4B60C0
 * (AIL_set_sample_address), frequency, volume, pan, loops, StartChannel 0x4B61E0 (AIL_start_sample).
 *
 * rollback.c skips every mss32 call of predicted ticks, so a sound only started when its tick was confirmed: the
 * local player's own shot was heard P ticks (the input lead, 80-280 ms on a client) after it was seen.
 *
 * Here, on the 2D path (the game's default; the 3D path is left as it was):
 *   - predicted tick, a new one-shot start that is not in the log yet: the channel's handle in the sample manager is
 *     swapped for one of our own spare handles (VOICES, made from the game's digital driver) for exactly the calls
 *     of that start (init, frequency, volume, pan, loops, start: rollback.c lets calls on that handle through), then
 *     put back. The sound plays now, on a handle no confirmed state knows, and goes into the log, keyed by (game
 *     tick, audio entity, its sound counter, sample).
 *   - predicted tick, a start already in the log (the same frame predicted again next tick): nothing, as before.
 *   - confirmed tick, a start in the log: the game's own start call is left out (the channel stays silent, the game
 *     sees it end as a played sound ends); the log entry is done. Not in the log: played as always.
 *   - a predicted sound whose event is never confirmed (a wrong guess) just plays out; it is not cut off.
 *   - loops (engines, sirens, horns held, the car radio streams) are not touched: they follow the confirmed state.
 * The log and the spare handles are our own memory (not game memory, not RB_STATE). The handle swap is put back
 * within the same start, and a predicted state is thrown away anyway. Sound state never feeds the simulation (it
 * already differs between machines: it is heard from the local player's place).
 *
 * GTA2_RB_SOUND=0 (tests): as before. GTA2_TEST_SNDLOG=1: one log line per one-shot start decision. The 10 s
 * rollback line is followed by "rollback: sounds: ...". */
#include "gta2online.h"
#include <string.h>

#define G_GAME          (*(BYTE *volatile *)0x5EB4FC)
#define G_RNG           (*(BYTE *volatile *)0x5E8108)   /* +0: game tick counter */
#define SOUND_OBJ       ((BYTE *)0x5DCBC8)
#define SO_3D           0x1D                            /* byte: 3D sound on */
#define SO_ACTIVE       0xDC0                           /* active samples, 0x68 each */
#define SAMPLE_SIZE     0x68
#define SM              ((BYTE *)0x66C950)              /* cSampleManager */
#define SM_DRIVER       0x00                            /* HDIGDRIVER */
#define SM_H2D          0x58                            /* HSAMPLE[16] */

#define A_CALL_INIT2D   0x417C36                        /* call InitialiseChannel 0x4B60C0 (2D path of the new starts) */
#define A_INIT2D        0x4B60C0
#define A_CALL_START2D  0x417CA0                        /* call StartChannel 0x4B61E0 */
#define A_START2D       0x4B61E0

#define VOICES          16
#define LOG_N           64
#define NEAR_FRAMES     2                               /* a start this many frames off is the same sound */
#define SMP_PLAYING     4

typedef void (__thiscall *Init2D_t)(void *, int, int);
typedef void (__thiscall *Start2D_t)(void *, int);
typedef void *(WINAPI *Alloc_t)(void *);
typedef void (WINAPI *Init_t)(void *);
typedef void (WINAPI *Type_t)(void *, int, unsigned);
typedef int (WINAPI *Status_t)(void *);

void *volatile g_snd_pass;            /* rollback.c: mss32 calls on this handle are made in predicted ticks too */

static int g_on;
static int g_testlog;
static Alloc_t p_alloc; static Init_t p_init; static Type_t p_type; static Status_t p_status;
static void *g_voice[VOICES]; static void *g_voice_dig; static int g_nvoice, g_next_voice;

typedef struct { DWORD frame; int ent, cnt, samp; long long t; BYTE state; } SndEnt;   /* state 1 played early, 0 free */
static SndEnt g_log[LOG_N];
static BYTE *g_log_game; static DWORD g_log_last_frame;

static int g_redir_j = -1; static void *g_redir_saved;  /* predicted start going to one of our handles */
static int g_skip_j = -1;                               /* confirmed start that was played early */
static struct { DWORD early, dup, matched, normal, unconfirmed, nearby, fuzzy, slid, novoice, loops; long long gain_us, gain_max; } g_st;

static long long us_now(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return c.QuadPart * 1000000 / f.QuadPart;
}

static void *voice(void)
{
    void *dig = *(void **)(SM + SM_DRIVER);
    if (!dig || !p_alloc) return NULL;
    if (dig != g_voice_dig) { g_nvoice = 0; g_voice_dig = dig; }   /* driver reopened: the old handles went with it */
    while (g_nvoice < VOICES) {
        void *h = p_alloc(dig);
        if (!h) break;
        p_init(h);
        p_type(h, 1, 1);                                /* as the game's own (cSampleManager::AllocSamples 0x4B6F70) */
        g_voice[g_nvoice++] = h;
    }
    for (int i = 0; i < g_nvoice; i++) {
        void *h = g_voice[(g_next_voice + i) % g_nvoice];
        if (p_status(h) != SMP_PLAYING) { g_next_voice = (g_next_voice + i + 1) % g_nvoice; return h; }
    }
    return NULL;
}

static void log_new_game(void)
{
    BYTE *game = G_GAME;
    DWORD f = G_RNG ? *(DWORD *)G_RNG : 0;
    if (game != g_log_game || f + 64 < g_log_last_frame) { memset(g_log, 0, sizeof g_log); g_log_game = game; }
    g_log_last_frame = f;
}

static SndEnt *find(DWORD f, int ent, int cnt, int samp)
{
    for (int i = 0; i < LOG_N; i++)
        if (g_log[i].state && g_log[i].frame == f && g_log[i].ent == ent && g_log[i].cnt == cnt && g_log[i].samp == samp) return &g_log[i];
    return NULL;
}

/* no exact match: the same emitter a frame or two off, or another variant of the sound (gta2 picks some at random, e.g.
 * footsteps), predicted early and not confirmed yet: the same event, predicted slightly wrong */
static SndEnt *find_near(DWORD f, int ent, int samp)
{
    for (int i = 0; i < LOG_N; i++)
        if (g_log[i].state && g_log[i].ent == ent && labs((LONG)(g_log[i].frame - f)) <= NEAR_FRAMES && abs(g_log[i].samp - samp) <= 3) return &g_log[i];
    return NULL;
}

/* confirmed tick at frame f: entries far behind it were never confirmed */
static void expire(DWORD f)
{
    for (int i = 0; i < LOG_N; i++)
        if (g_log[i].state && (LONG)(f - g_log[i].frame) > NEAR_FRAMES + 1) {
            g_st.unconfirmed++;
            if (g_testlog) gl_log("sound: frame %lu entity %d sample %d: predicted start never confirmed", (unsigned long)g_log[i].frame, g_log[i].ent, g_log[i].samp);
            g_log[i].state = 0;
        }
}

/* the call at 0x417C36: InitialiseChannel(j, sample) of a new 2D start; the active sample j is already filled in */
static void __fastcall init2d(BYTE *sm, void *edx, int j, int samp)
{
    g_redir_j = g_skip_j = -1;
    if (g_on && j >= 0 && j < 16 && G_RNG && !rb_proof() && rb_active()) {
        BYTE *a = SOUND_OBJ + SO_ACTIVE + j * SAMPLE_SIZE;
        DWORD f = *(DWORD *)G_RNG;
        int ent = *(int *)(a + 0x00), cnt = *(int *)(a + 0x04), loops = *(int *)(a + 0x30);
        log_new_game();
        if (!g_rb_predicting) expire(f);
        if (loops != 1) g_st.loops++;
        else if (g_rb_predicting) {
            SndEnt *e = find(f, ent, cnt, samp);
            if (!e && (e = find_near(f, ent, samp)) != NULL) {   /* the same sound, predicted a frame later (or earlier) than last tick */
                if (g_testlog) gl_log("sound: frame %lu entity %d sample %d: same sound predicted again at frame %lu", (unsigned long)e->frame, ent, e->samp, (unsigned long)f);
                e->frame = f; e->cnt = cnt; e->samp = samp; g_st.slid++;
            }
            if (e) g_st.dup++;
            else {
                void *v = voice();
                if (!v) g_st.novoice++;
                else {
                    int k; for (k = 0; k < LOG_N && g_log[k].state; k++) {}
                    if (k == LOG_N) { k = 0; for (int i = 1; i < LOG_N; i++) if ((LONG)(g_log[i].frame - g_log[k].frame) < 0) k = i; }
                    g_log[k].frame = f; g_log[k].ent = ent; g_log[k].cnt = cnt; g_log[k].samp = samp; g_log[k].t = us_now(); g_log[k].state = 1;
                    void **slot = (void **)(sm + SM_H2D) + j;
                    g_redir_saved = *slot; *slot = v; g_snd_pass = v; g_redir_j = j;
                    g_st.early++;
                    if (g_testlog) gl_log("sound: frame %lu entity %d count %d sample %d: started early (predicted tick)", (unsigned long)f, ent, cnt, samp);
                }
            }
        } else {
            SndEnt *e = find(f, ent, cnt, samp);
            int fuzzy = 0;
            if (!e) e = find_near(f, ent, samp), fuzzy = e != NULL;
            if (e) {
                long long gain = us_now() - e->t;
                g_st.fuzzy += fuzzy;
                g_st.matched++; g_st.gain_us += gain; if (gain > g_st.gain_max) g_st.gain_max = gain;
                e->state = 0;
                g_skip_j = j;
                if (g_testlog) gl_log("sound: frame %lu entity %d count %d sample %d: confirmed, already playing (%lld ms earlier%s)", (unsigned long)f, ent, cnt, samp, gain / 1000, fuzzy ? ", predicted a frame or two off or as another variant" : "");
            } else {
                g_st.normal++;
                for (int i = 0; i < LOG_N; i++)
                    if (g_log[i].state && g_log[i].ent == ent && g_log[i].samp == samp && labs((LONG)(g_log[i].frame - f)) <= 3) { g_st.nearby++; break; }
                if (g_testlog) gl_log("sound: frame %lu entity %d count %d sample %d: started (confirmed tick)", (unsigned long)f, ent, cnt, samp);
            }
        }
    }
    ((Init2D_t)A_INIT2D)(sm, j, samp);
}

/* the call at 0x417CA0: StartChannel(j) */
static void __fastcall start2d(BYTE *sm, void *edx, int j)
{
    if (j == g_skip_j) { g_skip_j = -1; return; }       /* played early: the channel stays silent */
    ((Start2D_t)A_START2D)(sm, j);
    if (j == g_redir_j) {
        ((void **)(sm + SM_H2D))[j] = g_redir_saved;
        g_snd_pass = NULL; g_redir_j = -1;
    }
}

void snd_log(void)
{
    if (!g_on) return;
    gl_log("rollback: sounds: %lu one-shots started early in predicted ticks (%lu predicted again, %lu of them a frame or two off; %lu without a free voice), "
           "%lu confirmed and not started again (%lu of them predicted a frame or two off or as another variant; avg %lld ms, max %lld ms earlier), %lu started at the confirmed tick (%lu near an early one), %lu early ones never confirmed, %lu loop starts",
           (unsigned long)g_st.early, (unsigned long)g_st.dup, (unsigned long)g_st.slid, (unsigned long)g_st.novoice, (unsigned long)g_st.matched,
           (unsigned long)g_st.fuzzy,
           g_st.matched ? g_st.gain_us / g_st.matched / 1000 : 0, g_st.gain_max / 1000, (unsigned long)g_st.normal,
           (unsigned long)g_st.nearby, (unsigned long)g_st.unconfirmed, (unsigned long)g_st.loops);
    memset(&g_st, 0, sizeof g_st);
}

static BOOL patch_call(DWORD at, DWORD old_target, void *new_target)
{
    BYTE *p = (BYTE *)(ULONG_PTR)at;
    if (p[0] != 0xE8 || at + 5 + *(LONG *)(p + 1) != old_target) return FALSE;
    LONG rel = (LONG)((DWORD)(ULONG_PTR)new_target - (at + 5));
    DWORD old;
    VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old);
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return TRUE;
}

void snd_init(void)
{
    char v[8];
    if (GetEnvironmentVariableA("GTA2_RB_SOUND", v, sizeof v) && v[0] == '0') { gl_log("rollback: test: sounds of predicted ticks as before (GTA2_RB_SOUND=0)"); return; }
    g_testlog = GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_SNDLOG", v, sizeof v) && v[0] == '1';
    HMODULE m = GetModuleHandleA("mss32.dll");
    if (!m) return;
    p_alloc = (Alloc_t)GetProcAddress(m, "_AIL_allocate_sample_handle@4");
    p_init = (Init_t)GetProcAddress(m, "_AIL_init_sample@4");
    p_type = (Type_t)GetProcAddress(m, "_AIL_set_sample_type@12");
    p_status = (Status_t)GetProcAddress(m, "_AIL_sample_status@4");
    if (!p_alloc || !p_init || !p_type || !p_status) { gl_log("rollback: sounds: mss32 functions missing, sounds as before"); return; }
    BYTE *a = (BYTE *)A_CALL_INIT2D, *b = (BYTE *)A_CALL_START2D;
    if (a[0] != 0xE8 || A_CALL_INIT2D + 5 + *(LONG *)(a + 1) != A_INIT2D || b[0] != 0xE8 || A_CALL_START2D + 5 + *(LONG *)(b + 1) != A_START2D) {
        gl_log("rollback: sounds: unknown gta2.exe, sounds as before"); return;
    }
    patch_call(A_CALL_INIT2D, A_INIT2D, (void *)init2d);
    patch_call(A_CALL_START2D, A_START2D, (void *)start2d);
    g_on = 1;
}
