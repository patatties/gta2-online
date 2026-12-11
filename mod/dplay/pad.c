/* Xbox controller (XInput) for gta2.exe 9.6f: play with a gamepad next to the keyboard, with rumble.
 *
 * GTA2 itself only knows a DirectInput joystick with two digital axes and buttons, bound one control at a time in
 * GTA2 Manager, never both keyboard and pad. Here the first connected XInput pad is read directly and turned into
 * the game's own control bits, ORed into what the keyboard gives:
 *
 * - InputRecorder::get_input_bits (0x45FD10, thiscall, ecx = recorder 0x5ECAC8) returns the control word of one
 *   tick: Fwd 0x1, Back 0x2, Left 0x4, Right 0x8, Attack 0x10, Enter/Exit 0x20, Jump/Handbrake 0x40,
 *   PrevWeapon 0x80, NextWeapon 0x100, Special1-3 0x200/0x400/0x800 (bits 12-21: a key scancode for the
 *   pause/quit prompt). Its entry (51 53 55 56 8B F1) is detoured; single player (call at 0x462803) and network
 *   games (call at 0x462778, slots.c's hook calls the function itself) both go through it. Only while the recorder
 *   is not playing back (+0x38 not 1 or 3): demo replays and attract mode stay exactly as recorded.
 * - Lockstep: the pad only decides which bits this machine's player presses, like a keyboard does; what goes
 *   over the network and into the simulation is the same control word. Reading the own ped's heading to choose
 *   those bits reads game state only.
 *
 * Mapping (left stick / d-pad move, triggers drive):
 *   on foot  left stick: walk in the direction pushed (the ped turns towards it, then walks; screen-relative
 *            instead of GTA2's tank controls). Right stick: turn to aim without walking. D-pad: classic
 *            up/down/left/right. RT or X: shoot. A: jump. Y: enter car. LB/RB: previous/next weapon.
 *   in car   RT gas, LT brake/reverse (left stick up/down too), left stick steers in proportion (the digital
 *            steering is pulsed: half way = half the ticks), A handbrake, X or B shoot / horn (Special 1),
 *            Y get out. Back: Special 2, right stick click: Special 3.
 *   Start    Escape (pause / quit prompt). In the menus: d-pad / left stick = arrow keys, A = Enter, B = Escape
 *            (keyboard state injected through inputgate.c's DirectInput hooks).
 * Rumble: own ped loses health, own car takes damage (scaled), own car explodes.
 *
 * GTA2_PAD=0 turns it off. Test mode: <GTA2_TEST_DIR>\gta2-test-<pid>.pad holds "lx ly rx ry lt rt buttons"
 * (sticks -32768..32767, triggers 0..255, XInput button mask) and replaces the real pad while it exists. */
#include "gta2online.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- XInput ---- */
typedef struct { WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } XPad;
typedef struct { DWORD packet; XPad pad; } XState;
typedef struct { WORD left, right; } XVib;
typedef DWORD (WINAPI *XGetState_t)(DWORD, XState *);
typedef DWORD (WINAPI *XSetState_t)(DWORD, XVib *);
enum {
    XB_UP = 0x1, XB_DOWN = 0x2, XB_LEFT = 0x4, XB_RIGHT = 0x8, XB_START = 0x10, XB_BACK = 0x20,
    XB_LTHUMB = 0x40, XB_RTHUMB = 0x80, XB_LB = 0x100, XB_RB = 0x200, XB_A = 0x1000, XB_B = 0x2000,
    XB_X = 0x4000, XB_Y = 0x8000
};

/* ---- GTA2 control bits ---- */
enum {
    IN_FWD = 0x1, IN_BACK = 0x2, IN_LEFT = 0x4, IN_RIGHT = 0x8, IN_ATTACK = 0x10, IN_ENTER = 0x20,
    IN_JUMP = 0x40, IN_PREVW = 0x80, IN_NEXTW = 0x100, IN_SPECIAL1 = 0x200, IN_SPECIAL2 = 0x400, IN_SPECIAL3 = 0x800
};

/* ---- gta2.exe 9.6f ---- */
#define A_GET_INPUT    0x45FD10        /* u32 __thiscall InputRecorder::get_input_bits(InputRecorder*) */
#define A_GET_INPUT_GO 0x45FD16        /* after the 6 prologue bytes */
#define REC_REPLAY     0x38            /* recorder: 0 live, 1 playback, 3 attract */
#define G_GAME         (*(BYTE *volatile *)0x5EB4FC)
#define GAME_DRAW_PLAYER 0x1C          /* Player* of this machine (the one drawn) */
#define PL_TURN_SPEED  0x08            /* Ang16: + while Left is held, - Right (accel 11/tick, max 48) */
#define PL_PED         0x2C4
#define PED_CHAR       0x168           /* Char* (game object) */
#define PED_CAR        0x16C           /* Car* while in a car */
#define PED_HEALTH     0x216           /* s16 */
#define CHAR_ROT       0x40            /* Ang16 0..1439 (4 per degree), Left turns it up */
#define CAR_DAMAGE     0x74            /* s16, 32001 = exploded */
#define ANG_FULL       1440
#define TURN_ACCEL     11
#define TURN_MAX       48

static const BYTE g_prologue[6] = { 0x51, 0x53, 0x55, 0x56, 0x8B, 0xF1 };

static XGetState_t g_get;
static XSetState_t g_set;
static BYTE *g_tramp;                  /* prologue + jmp back */
static BOOL g_on, g_test;
static char g_test_file[MAX_PATH];
static int g_pad = -1;                 /* connected pad index */
static DWORD g_next_scan;
static XPad g_cur;                     /* last state read */
static BOOL g_have;                    /* g_cur is a connected pad */
static volatile DWORD g_ingame_at;     /* GetTickCount of the last game input read */
static float g_steer_acc;
static int g_last_health = -1, g_last_damage = -1;
static void *g_last_car;
static float g_rumble_l, g_rumble_r;   /* 0..1 */
static DWORD g_rumble_until, g_rumble_sent;
static WORD g_prev_buttons;
static int g_esc_pending;              /* 1 = press to deliver, 2 = release to deliver */
static BYTE g_key = 0x01;              /* the key g_esc_pending delivers: Escape (Start), F1 / F2 (d-pad: radio) */
static struct { DWORD ticks, active, pulses; } g_st;

/* ---------------------------------------------------------------- reading the pad */

static BOOL read_test_pad(XPad *p)
{
    static DWORD last; static XPad cached; static BOOL have;
    DWORD now = GetTickCount();
    if (now - last < 50) { *p = cached; return have; }
    last = now;
    FILE *f = fopen(g_test_file, "rb");
    have = FALSE;
    if (f) {
        int lx, ly, rx, ry, lt, rt; unsigned b;
        if (fscanf(f, "%d %d %d %d %d %d %x", &lx, &ly, &rx, &ry, &lt, &rt, &b) == 7) {
            cached = (XPad){ (WORD)b, (BYTE)lt, (BYTE)rt, (SHORT)lx, (SHORT)ly, (SHORT)rx, (SHORT)ry };
            have = TRUE;
        }
        fclose(f);
    }
    *p = cached;
    return have;
}

static BOOL poll(void)
{
    if (g_test) { g_have = read_test_pad(&g_cur); return g_have; }
    if (!g_get) return g_have = FALSE;
    XState s;
    if (g_pad >= 0) {
        if (g_get((DWORD)g_pad, &s) == 0) { g_cur = s.pad; return g_have = TRUE; }
        gl_log("pad: controller %d disconnected", g_pad);
        g_pad = -1;
    }
    DWORD now = GetTickCount();
    if ((LONG)(now - g_next_scan) < 0) return g_have = FALSE;
    g_next_scan = now + 2000;          /* asking for absent pads is slow: once every 2 s */
    for (int i = 0; i < 4; i++)
        if (g_get((DWORD)i, &s) == 0) {
            g_pad = i; g_cur = s.pad;
            gl_log("pad: controller %d connected", i);
            return g_have = TRUE;
        }
    return g_have = FALSE;
}

/* stick with a radial dead zone, scaled to 0..1 outside it */
static void stick(SHORT sx, SHORT sy, float dead, float *x, float *y, float *mag)
{
    float fx = sx / 32767.0f, fy = sy / 32767.0f;
    if (fx < -1) fx = -1;
    if (fy < -1) fy = -1;
    float m = sqrtf(fx * fx + fy * fy);
    if (m <= dead) { *x = *y = *mag = 0; return; }
    float s = (m > 1 ? 1 : m);
    float k = (s - dead) / (1 - dead) / m;
    *x = fx * k; *y = fy * k; *mag = (s - dead) / (1 - dead);
}

/* ---------------------------------------------------------------- rumble */

static void rumble(float l, float r, DWORD ms)
{
    if (l > g_rumble_l) g_rumble_l = l;
    if (r > g_rumble_r) g_rumble_r = r;
    DWORD until = GetTickCount() + ms;
    if ((LONG)(until - g_rumble_until) > 0) g_rumble_until = until;
}

static void rumble_send(void)
{
    if (!g_set || g_pad < 0) return;
    DWORD now = GetTickCount();
    if (g_rumble_until && (LONG)(now - g_rumble_until) >= 0) { g_rumble_l = g_rumble_r = 0; g_rumble_until = 0; }
    DWORD key = ((DWORD)(g_rumble_l * 255) << 8) | (DWORD)(g_rumble_r * 255);
    if (key == g_rumble_sent) return;
    g_rumble_sent = key;
    XVib v = { (WORD)(g_rumble_l * 65535), (WORD)(g_rumble_r * 65535) };
    g_set((DWORD)g_pad, &v);
}

static void watch_damage(BYTE *ped)
{
    int health = *(SHORT *)(ped + PED_HEALTH);
    if (g_last_health >= 0 && health < g_last_health) {
        float k = (g_last_health - health) / 50.0f;
        rumble(0.35f + (k > 0.6f ? 0.6f : k), 0.5f, 180);
    }
    g_last_health = health;
    BYTE *car = *(BYTE **)(ped + PED_CAR);
    if (car != g_last_car) { g_last_car = car; g_last_damage = -1; }
    if (!car) return;
    int dmg = *(SHORT *)(car + CAR_DAMAGE);
    if (g_last_damage >= 0 && dmg > g_last_damage) {
        if (dmg >= 32000) rumble(1.0f, 1.0f, 600);
        else {
            float k = (dmg - g_last_damage) / 1500.0f;
            if (k > 1) k = 1;
            if (k > 0.04f) rumble(0.25f + 0.75f * k, 0.15f + 0.6f * k, 90 + (DWORD)(160 * k));
        }
    }
    g_last_damage = dmg;
}

/* ---------------------------------------------------------------- pad -> control bits */

static int wrap_ang(int a)
{
    a %= ANG_FULL;
    if (a > ANG_FULL / 2) a -= ANG_FULL;
    if (a <= -ANG_FULL / 2) a += ANG_FULL;
    return a;
}

/* screen direction (x right, y up as the stick reports it) to GTA2's heading: the ped moves along (sin a, cos a)
 * in map coordinates (y grows down the screen), so up on the screen is 720 (180 degrees); Left turns it up */
int pad_heading_of(float x, float y)
{
    float a = atan2f(x, -y);           /* radians; map direction (x, -y) = (sin a, cos a) */
    int u = (int)lrintf(a * (ANG_FULL / 6.28318531f));
    return (u + ANG_FULL) % ANG_FULL;
}

/* Left/Right bits that turn the ped towards target without overshooting (turn speed grows 11 per tick
 * while held and drops to 0 at release) */
DWORD pad_turn_towards(BYTE *player, int cur, int target, int *diff_out)
{
    int d = wrap_ang(target - cur);
    *diff_out = d;
    int s = wrap_ang(*(SHORT *)(player + PL_TURN_SPEED));   /* stored modulo 1440: -40 reads 1400 */
    /* start only beyond 6 degrees (no hunting around the target), never reverse in one tick */
    if (d > 24 || (s > 0 && d > 0)) {
        if (s < 0) return 0;
        int next = s + TURN_ACCEL;
        if (next > TURN_MAX) next = TURN_MAX;
        return next <= d ? IN_LEFT : 0;
    }
    if (d < -24 || (s < 0 && d < 0)) {
        if (s > 0) return 0;
        int next = -s + TURN_ACCEL;
        if (next > TURN_MAX) next = TURN_MAX;
        return next <= -d ? IN_RIGHT : 0;
    }
    return 0;
}

static DWORD pad_bits(void)
{
    if (!poll()) { g_prev_buttons = 0; return 0; }
    const XPad *p = &g_cur;
    WORD b = p->buttons;
    if (chat_pad(b, p->ly)) { g_prev_buttons = b; g_steer_acc = 0; rumble_send(); return 0; }   /* chat.c: the pad types */
    DWORD out = 0;
    float lx, ly, lm, rx, ry, rm;
    stick(p->lx, p->ly, 0.24f, &lx, &ly, &lm);
    stick(p->rx, p->ry, 0.30f, &rx, &ry, &rm);
    BOOL rt = p->rt > 40, lt = p->lt > 40;

    BYTE *game = G_GAME, *player = game ? *(BYTE **)(game + GAME_DRAW_PLAYER) : NULL;
    BYTE *ped = player ? *(BYTE **)(player + PL_PED) : NULL;
    BYTE *chr = ped ? *(BYTE **)(ped + PED_CHAR) : NULL;
    BOOL in_car = ped && *(void **)(ped + PED_CAR);

    if (b & XB_UP) out |= IN_FWD;
    if (b & XB_DOWN) out |= IN_BACK;
    if (b & XB_LEFT) out |= IN_LEFT;
    if (b & XB_RIGHT) out |= IN_RIGHT;
    if (b & XB_A) out |= IN_JUMP;
    if (b & XB_Y) out |= IN_ENTER;
    if (b & XB_X) out |= IN_ATTACK;
    if (b & XB_LB) out |= IN_PREVW;
    if (b & XB_RB) out |= IN_NEXTW;
    if (b & XB_BACK) out |= IN_SPECIAL2;
    if (b & XB_RTHUMB) out |= IN_SPECIAL3;

    if (in_car) {
        if (rt || ly > 0.55f) out |= IN_FWD;
        if (lt || ly < -0.55f) out |= IN_BACK;
        if (b & XB_B) out |= IN_SPECIAL1 | IN_ATTACK;
        /* analog steering through the digital bit: a sigma-delta pulse, full lock from 85% */
        float a = fabsf(lx) >= 0.85f ? 1.0f : fabsf(lx);
        g_steer_acc += a;
        if (a > 0 && g_steer_acc >= 0.999f) {
            g_steer_acc -= 1.0f;
            out |= lx < 0 ? IN_LEFT : IN_RIGHT;
        } else if (a == 0) g_steer_acc = 0;
    } else {
        g_steer_acc = 0;
        if (rt) out |= IN_ATTACK;
        if (b & XB_B) out |= IN_SPECIAL1;
        if (chr && player && !(out & (IN_LEFT | IN_RIGHT | IN_FWD | IN_BACK))) {
            int cur = *(SHORT *)(chr + CHAR_ROT), diff = 0;
            if (rm > 0) out |= pad_turn_towards(player, cur, pad_heading_of(rx, ry), &diff);
            else if (lm > 0) {
                out |= pad_turn_towards(player, cur, pad_heading_of(lx, ly), &diff);
                if (diff < 300 && diff > -300) out |= IN_FWD;   /* within 75 degrees: walk while turning */
            }
            if (rm > 0 && lm > 0) {             /* aiming with the right stick and walking: walk only if roughly ahead */
                int d2 = wrap_ang(pad_heading_of(lx, ly) - cur);
                if (d2 < 360 && d2 > -360) out |= IN_FWD;
            }
        }
    }
    if (!g_esc_pending) {   /* one key press and release at a time */
        WORD pressed = b & ~g_prev_buttons;
        if (pressed & XB_START) { g_key = 0x01; g_esc_pending = 1; }        /* Escape: pause */
        else if (pressed & XB_RIGHT) { g_key = 0x3B; g_esc_pending = 1; }   /* F1: next radio station */
        else if (pressed & XB_LEFT) { g_key = 0x3C; g_esc_pending = 1; }    /* F2: previous radio station */
    }
    g_prev_buttons = b;
    if (ped) watch_damage(ped);
    if (g_test && chr && (g_st.ticks % 5) == 0 && (lm > 0 || rm > 0))
        gl_log("pad test: stick %.2f,%.2f rot %d turn %d pos %ld,%ld bits %lx", lx, ly, *(SHORT *)(chr + CHAR_ROT),
               *(SHORT *)(player + PL_TURN_SPEED), *(LONG *)(ped + 0x1AC), *(LONG *)(ped + 0x1B0), out);
    rumble_send();
    return out;
}

/* ---------------------------------------------------------------- the detour */

typedef DWORD (__thiscall *GetInput_t)(void *);

static DWORD __fastcall get_input_hook(void *rec, void *edx)
{
    DWORD v = ((GetInput_t)g_tramp)(rec);
    g_ingame_at = GetTickCount();
    int state = *(int *)((BYTE *)rec + REC_REPLAY);   /* 1 playback, 3 attract demo: as recorded */
    if (state == 1 || state == 3) return v;
    if (chat_blocks_input()) { if (g_on) pad_bits(); return 0; }   /* chat.c: typing, no controls this tick */
    DWORD p = g_on ? pad_bits() : 0;
    g_st.ticks++;
    if (p) g_st.active++;
    if (g_st.ticks % 9000 == 0 && g_have) gl_log("pad: %lu ticks, %lu with pad input", g_st.ticks, g_st.active);
    return v | p | keys2_bits(v | p);   /* keys2.c: W A S D + F, the mouse */
}

/* ---------------------------------------------------------------- keyboard injection (inputgate.c) */

static BOOL in_game(void) { return GetTickCount() - g_ingame_at < 300; }

#define DIK_ESCAPE 0x01
#define DIK_RETURN 0x1C
#define DIK_UP     0xC8
#define DIK_LEFT   0xCB
#define DIK_RIGHT  0xCD
#define DIK_DOWN   0xD0

void pad_kbd_state(BYTE *keys, DWORD size)
{
    if (!g_on || size < 256 || in_game()) return;
    if (!poll()) return;
    float lx, ly, lm;
    stick(g_cur.lx, g_cur.ly, 0.5f, &lx, &ly, &lm);
    WORD b = g_cur.buttons;
    if ((b & XB_UP) || ly > 0.5f) keys[DIK_UP] = 0x80;
    if ((b & XB_DOWN) || ly < -0.5f) keys[DIK_DOWN] = 0x80;
    if ((b & XB_LEFT) || lx < -0.5f) keys[DIK_LEFT] = 0x80;
    if ((b & XB_RIGHT) || lx > 0.5f) keys[DIK_RIGHT] = 0x80;
    if (b & (XB_A | XB_START)) keys[DIK_RETURN] = 0x80;
    if (b & (XB_B | XB_BACK)) keys[DIK_ESCAPE] = 0x80;
}

/* buffered keyboard data (in game): Start becomes one Escape press and release, d-pad right / left F1 / F2 (radio) */
void pad_kbd_data(void *data, DWORD cb, DWORD *count, DWORD flags)
{
    if (!g_on || !data || !count || *count || flags || cb < 8 || !g_esc_pending) return;
    DWORD *ev = (DWORD *)data;
    memset(data, 0, cb);
    ev[0] = g_key;
    ev[1] = g_esc_pending == 1 ? 0x80 : 0;
    if (cb >= 12) ev[2] = GetTickCount();
    *count = 1;
    g_esc_pending = g_esc_pending == 1 ? 2 : 0;
}

/* ---------------------------------------------------------------- init */

void pad_init(void)
{
    char exe[MAX_PATH], v[8], dir[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    if (memcmp((void *)A_GET_INPUT, g_prologue, sizeof g_prologue)) { gl_log("pad: unknown gta2.exe, controller off"); return; }

    /* the detour also carries keys2.c's W A S D and mouse, so it goes in with or without a controller */
    BOOL want = !(GetEnvironmentVariableA("GTA2_PAD", v, sizeof v) && v[0] == '0');
    if (!want) gl_log("pad: off (GTA2_PAD=0)");
    g_test = GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1';
    if (!want) {
    } else if (g_test) {
        if (!GetEnvironmentVariableA("GTA2_TEST_DIR", dir, sizeof dir)) lstrcpynA(dir, g_game_dir, sizeof dir);
        snprintf(g_test_file, sizeof g_test_file, "%s\\gta2-test-%lu.pad", dir, GetCurrentProcessId());
    } else {
        static const char *dlls[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
        for (int i = 0; i < 3 && !g_get; i++) {
            HMODULE m = LoadLibraryA(dlls[i]);
            if (!m) continue;
            g_get = (XGetState_t)GetProcAddress(m, "XInputGetState");
            g_set = (XSetState_t)GetProcAddress(m, "XInputSetState");
            if (g_get) gl_log("pad: %s", dlls[i]);
        }
        if (!g_get) { gl_log("pad: no XInput, controller off"); want = FALSE; }
    }

    g_tramp = VirtualAlloc(NULL, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!g_tramp) return;
    memcpy(g_tramp, g_prologue, 6);
    g_tramp[6] = 0xE9;
    *(DWORD *)(g_tramp + 7) = A_GET_INPUT_GO - (DWORD)(g_tramp + 11);

    BYTE jmp[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
    *(DWORD *)(jmp + 1) = (DWORD)get_input_hook - (A_GET_INPUT + 5);
    DWORD old;
    VirtualProtect((void *)A_GET_INPUT, 6, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)A_GET_INPUT, jmp, 6);
    VirtualProtect((void *)A_GET_INPUT, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)A_GET_INPUT, 6);
    g_on = want;
    if (want) gl_log("pad: Xbox controller support on%s", g_test ? " (test pad file)" : "");
}
