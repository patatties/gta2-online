/* A second key set next to the one in GTA2 Manager: W A S D to walk and drive, F to get in or out, and the mouse
 * (gta2.exe 9.6f).
 *
 * GTA2 binds one key per control (GTA2 Manager > Control, values "0".."11" of the Control key: DirectInput scan
 * codes in the order of the control bits). Those bindings stay as they are; this adds fixed extra keys and ORs
 * their control bits into what the game reads, like pad.c does for the controller (pad.c's get_input_bits detour
 * calls keys2_bits):
 *   W Fwd, S Back, A Left, D Right, F Enter/Exit. A key that is bound to a control in GTA2 Manager is left to
 *   that control (never both).
 *   Mouse (on foot): moving it turns the character towards where it points, like the controller's right stick:
 *   the movement builds an aim direction around the character, started from the way it faces. Turning with the
 *   keys (or a car) hands control back until the mouse moves again. Left button: Attack, right button: Next
 *   weapon, middle button: Previous weapon (also in a car). The wheel stays zoom.c's zoom.
 * Keys come from inputgate.c's record of the key events the game itself got (so chat typing, drop-in catch-up and
 * a lost focus count as released); the mouse from the game's own DirectInput mouse, read by zoom.c once a frame
 * (keys2_mouse). DirectInput gives it only while the game is in front: in the background nothing moves or fires.
 * Without a DirectInput mouse (a window) the Windows cursor is used, only while it is over the game's window in front.
 * Lockstep: only this machine's control bits change, as with any key; reading the own ped's heading is reading.
 *
 * GTA2 Manager > Control > "gta2-online": WasdKeys and MouseControls in our key of the settings file (on by
 * default), read at game start. Test mode: <GTA2_TEST_DIR>\gta2-test-<pid>.mouse holding "dx dy buttons" is one
 * mouse movement (buttons stay until the next file); log "keys2 test: ..." shows the aim. */
#include "gta2online.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { IN_FWD = 0x1, IN_BACK = 0x2, IN_LEFT = 0x4, IN_RIGHT = 0x8, IN_ATTACK = 0x10, IN_ENTER = 0x20,
       IN_PREVW = 0x80, IN_NEXTW = 0x100 };

#define DIK_W 0x11
#define DIK_A 0x1E
#define DIK_S 0x1F
#define DIK_D 0x20
#define DIK_F 0x21

#define G_GAME         (*(BYTE *volatile *)0x5EB4FC)
#define GAME_DRAW_PLAYER 0x1C
#define PL_PED         0x2C4
#define PED_CHAR       0x168
#define PED_CAR        0x16C
#define CHAR_ROT       0x40
#define AIM_RADIUS     400.0f        /* mickeys: how far the aim point can be from the character */
#define AIM_START      6             /* mickeys of movement before the mouse takes over the turning */

static const struct { BYTE dik; DWORD bit; } g_wasd[] = {
    { DIK_W, IN_FWD }, { DIK_S, IN_BACK }, { DIK_A, IN_LEFT }, { DIK_D, IN_RIGHT }, { DIK_F, IN_ENTER } };
#define NWASD (int)(sizeof g_wasd / sizeof *g_wasd)

static BOOL g_keys_on, g_mouse_on, g_test;
static BOOL g_key_free[NWASD];         /* not bound to a control in GTA2 Manager */
static char g_test_file[MAX_PATH];
static LONG g_dx, g_dy;                /* mouse movement since the last tick (game thread) */
static BYTE g_buttons;                 /* bit 0 left, 1 right, 2 middle */
static POINT g_cursor;                 /* without a DirectInput mouse: the cursor in the window's client area */
static BOOL g_have_cursor;
static BOOL g_aim;                     /* the mouse decides the heading */
static LONG g_pending;                 /* movement while not aiming yet */
static float g_ax, g_ay;               /* aim direction, x right, y up on the screen */
static struct { DWORD ticks, keys, turns, clicks; } g_st;

/* zoom.c, once a frame: the game's DirectInput mouse (DIMOUSESTATE), ok = FALSE when it gave nothing */
void keys2_mouse(LONG dx, LONG dy, DWORD buttons, BOOL ok)
{
    if (!g_mouse_on || g_test) return;
    if (ok) {
        g_dx += dx; g_dy += dy;
        g_buttons = (BYTE)(((buttons & 0x80) ? 1 : 0) | ((buttons & 0x8000) ? 2 : 0) | ((buttons & 0x800000) ? 4 : 0));
        g_have_cursor = FALSE;
        return;
    }
    /* no DirectInput mouse (a window): the Windows cursor, only while it is over this game's window in front */
    g_buttons = 0;
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    POINT pt;
    RECT rc;
    if (!fg || !GetWindowThreadProcessId(fg, &pid) || pid != GetCurrentProcessId() || !GetCursorPos(&pt) ||
        !GetClientRect(fg, &rc) || !ScreenToClient(fg, &pt) || !PtInRect(&rc, pt)) { g_have_cursor = FALSE; return; }
    if (g_have_cursor) { g_dx += pt.x - g_cursor.x; g_dy += pt.y - g_cursor.y; }
    g_cursor = pt; g_have_cursor = TRUE;
    BOOL swap = GetSystemMetrics(SM_SWAPBUTTON);
    if (GetAsyncKeyState(swap ? VK_RBUTTON : VK_LBUTTON) < 0) g_buttons |= 1;
    if (GetAsyncKeyState(swap ? VK_LBUTTON : VK_RBUTTON) < 0) g_buttons |= 2;
    if (GetAsyncKeyState(VK_MBUTTON) < 0) g_buttons |= 4;
}

static void read_test_mouse(void)
{
    FILE *f = fopen(g_test_file, "rb");
    if (!f) return;
    long dx = 0, dy = 0; unsigned b = 0;
    int n = fscanf(f, "%ld %ld %u", &dx, &dy, &b);
    fclose(f);
    DeleteFileA(g_test_file);
    if (n >= 2) { g_dx += dx; g_dy += dy; }
    if (n == 3) g_buttons = (BYTE)b;
    gl_log("keys2 test: mouse %ld,%ld buttons %u", dx, dy, b);
}

/* pad.c's detour, every live tick (not in replays, not while chatting): extra control bits; others = the bits
 * the keyboard and the pad already give */
DWORD keys2_bits(DWORD others)
{
    if (!g_keys_on && !g_mouse_on) return 0;
    DWORD out = 0;
    g_st.ticks++;
    if (g_st.ticks % 9000 == 0) gl_log("keys2: %lu ticks, %lu with WASD, %lu mouse turns, %lu with a button", g_st.ticks, g_st.keys, g_st.turns, g_st.clicks);
    if (inputgate_blocked()) { g_dx = g_dy = 0; g_aim = FALSE; return 0; }   /* drop-in catch-up: no local input */
    if (g_keys_on) {
        for (int i = 0; i < NWASD; i++)
            if (g_key_free[i] && inputgate_key_down(g_wasd[i].dik)) out |= g_wasd[i].bit;
        if (out) g_st.keys++;
        if (out && g_test && g_st.keys % 10 == 1) gl_log("keys2 test: keys give bits %lx", out);
    }
    if (!g_mouse_on) return out;
    if (g_test) read_test_mouse();
    LONG dx = g_dx, dy = g_dy;
    g_dx = g_dy = 0;
    if (g_buttons & 1) out |= IN_ATTACK;
    if (g_buttons & 2) out |= IN_NEXTW;
    if (g_buttons & 4) out |= IN_PREVW;
    if (g_buttons) g_st.clicks++;

    BYTE *game = G_GAME, *player = game ? *(BYTE **)(game + GAME_DRAW_PLAYER) : NULL;
    BYTE *ped = player ? *(BYTE **)(player + PL_PED) : NULL;
    BYTE *chr = ped ? *(BYTE **)(ped + PED_CHAR) : NULL;
    if (!chr || *(void **)(ped + PED_CAR) || ((others | out) & (IN_LEFT | IN_RIGHT))) {   /* the keys (or a car) turn */
        g_aim = FALSE; g_pending = 0;
        return out;
    }
    int cur = *(SHORT *)(chr + CHAR_ROT);
    if (!g_aim && (dx || dy)) {
        g_pending += labs(dx) + labs(dy);
        if (g_pending < AIM_START) return out;
        float a = cur * (6.28318531f / 1440);   /* the way it faces: map (sin a, cos a), screen y up = -cos a */
        g_ax = AIM_RADIUS * sinf(a); g_ay = -AIM_RADIUS * cosf(a);
        g_aim = TRUE;
    }
    if (!g_aim) return out;
    g_ax += dx; g_ay -= dy;                      /* the mouse's y grows down the screen */
    float m = sqrtf(g_ax * g_ax + g_ay * g_ay);
    if (m > AIM_RADIUS) { g_ax *= AIM_RADIUS / m; g_ay *= AIM_RADIUS / m; }
    else if (m < 1) return out;
    int diff = 0, target = pad_heading_of(g_ax, g_ay);
    DWORD t = pad_turn_towards(player, cur, target, &diff);
    if (t) g_st.turns++;
    out |= t;
    if (g_test && (g_st.ticks % 5 == 0 || dx || dy))
        gl_log("keys2 test: aim %d rot %d diff %d bits %lx", target, cur, diff, out);
    return out;
}

void keys2_init(void)
{
    char exe[MAX_PATH], v[8], dir[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    g_keys_on = portreg_get_own("WasdKeys", 1) != 0;
    g_mouse_on = portreg_get_own("MouseControls", 1) != 0;
    if (GetEnvironmentVariableA("GTA2_KEYS2", v, sizeof v)) { g_keys_on = (atoi(v) & 1) != 0; g_mouse_on = (atoi(v) & 2) != 0; }
    g_test = GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1';
    if (g_test) {
        if (!GetEnvironmentVariableA("GTA2_TEST_DIR", dir, sizeof dir)) lstrcpynA(dir, g_game_dir, sizeof dir);
        snprintf(g_test_file, sizeof g_test_file, "%s\\gta2-test-%lu.mouse", dir, GetCurrentProcessId());
    }
    char bound[96] = "";
    for (int i = 0; i < NWASD; i++) {
        g_key_free[i] = TRUE;
        for (int c = 0; c < 12; c++) {
            char name[4];
            snprintf(name, sizeof name, "%d", c);
            if (portreg_get_dword("HKEY_LOCAL_MACHINE\\SOFTWARE\\DMA Design Ltd\\GTA2\\Control", name, 0) == g_wasd[i].dik) {
                g_key_free[i] = FALSE;
                snprintf(bound + strlen(bound), sizeof bound - strlen(bound), " %c", "WSADF"[i]);
            }
        }
    }
    gl_log("keys2: WASD + F %s%s%s, mouse %s", g_keys_on ? "on" : "off", bound[0] ? " (left to GTA2 Manager's controls:" : "",
           bound[0] ? strcat(bound, ")") : "", g_mouse_on ? "on (aim, left shoots, right / middle weapons)" : "off");
}
