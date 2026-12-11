/* Input gate: while blocked, GTA2 sees no local input at all.
 *
 * Used by drop-in (session.c): a joiner recomputes the running game from the recording while the open slot it
 * takes over was played without input by a bot on the host; any local key during catch-up would desync.
 *
 * GTA2 9.6f reads player input only through DirectInput 8 (gta2.exe imports no GetAsyncKeyState/GetKeyState/
 * joyGet*): the keyboard and the joystick buffered (GetDeviceData, in-game controls), the keyboard immediate in
 * the menus (GetDeviceState), the mouse only for zoom.c's wheel. All three devices come from
 * IDirectInput8::CreateDevice (DirectInput8Create is called at 0x44BA16 and 0x44BEF3, the joystick is created
 * in the EnumDevices callback 0x44BC40). This file owns the DirectInput8Create import hook, patches
 * IDirectInput8::CreateDevice (slot 3) and, on every device vtable, GetDeviceState (slot 9) and GetDeviceData
 * (slot 10). Test mode's device hooks (scripted keys, testmode.c) are installed first, so the gate wraps them:
 * scripted test keys are blocked too.
 *
 * Blocked: the real calls still run (buffers are drained, so nothing pressed during the block arrives later),
 * then GetDeviceData returns no events and GetDeviceState an idle state. Not blocked: unchanged results.
 *
 * Test mode: <GTA2_TEST_DIR>\gta2-test-<pid>.block holding a number of milliseconds blocks input that long.
 */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>

enum { DI_CREATEDEVICE = 3, DEV_GETSTATE = 9, DEV_GETDATA = 10 };
typedef HRESULT (WINAPI *CreateDevice_t)(void *, REFGUID, void **, void *);
typedef HRESULT (WINAPI *GetState_t)(void *, DWORD, void *);
typedef HRESULT (WINAPI *GetData_t)(void *, DWORD, void *, DWORD *, DWORD);

static volatile LONG g_block;            /* inputgate_block() */
static volatile LONG g_test_until;       /* test mode: blocked until this tick, 0 = no */
static BOOL g_test;
static char g_block_req[MAX_PATH];

/* ---------------------------------------------------------------- vtable patching (once per vtable and slot) */

typedef struct { void **vtbl; int slot; void *orig; } VPatch;
static VPatch g_vp[32];
static volatile LONG g_nvp;
static CRITICAL_SECTION g_lock;

static void vpatch(void *obj, int slot, void *hook)
{
    void **vtbl = *(void ***)obj;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_nvp; i++)
        if (g_vp[i].vtbl == vtbl && g_vp[i].slot == slot) { LeaveCriticalSection(&g_lock); return; }
    if (vtbl[slot] != hook && g_nvp < 32) {
        g_vp[g_nvp] = (VPatch){ vtbl, slot, vtbl[slot] };
        InterlockedIncrement(&g_nvp);
        DWORD old;
        VirtualProtect(&vtbl[slot], sizeof(void *), PAGE_EXECUTE_READWRITE, &old);
        vtbl[slot] = hook;
        VirtualProtect(&vtbl[slot], sizeof(void *), old, &old);
    }
    LeaveCriticalSection(&g_lock);
}

static void *vorig(void *obj, int slot)
{
    void **vtbl = *(void ***)obj;
    for (int i = 0; i < g_nvp; i++)
        if (g_vp[i].vtbl == vtbl && g_vp[i].slot == slot) return g_vp[i].orig;
    return vtbl[slot];
}

/* ---------------------------------------------------------------- the gate */

static BOOL blocked(void)
{
    if (g_block) return TRUE;
    if (!g_test) return FALSE;
    static DWORD last_check;
    DWORD now = GetTickCount();
    if (now - last_check > 100) {
        last_check = now;
        FILE *f = fopen(g_block_req, "rb");
        if (f) {
            unsigned ms = 0;
            if (fscanf(f, "%u", &ms) != 1) ms = 0;
            fclose(f);
            DeleteFileA(g_block_req);
            g_test_until = (LONG)(now + ms);
            if (!g_test_until) g_test_until = 1;
            gl_log("inputgate: test block for %u ms", ms);
        }
    }
    LONG until = g_test_until;
    if (until && (LONG)(now - (DWORD)until) >= 0) {
        g_test_until = 0; until = 0;
        gl_log("inputgate: test block over");
    }
    return until != 0;
}

BOOL inputgate_blocked(void) { return blocked(); }

void inputgate_block(BOOL block)
{
    if (InterlockedExchange(&g_block, block ? 1 : 0) != (block ? 1 : 0))
        gl_log("inputgate: local input %s", block ? "blocked" : "free again");
}

/* keyboard devices (GUID_SysKeyboard): pad.c adds controller buttons to them as keys */
static const GUID g_sys_keyboard = { 0x6F1D2B61, 0xD5A0, 0x11CF, { 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } };
static void *volatile g_kbd[4];

static BOOL is_keyboard(void *dev)
{
    for (int i = 0; i < 4; i++) if (g_kbd[i] == dev) return TRUE;
    return FALSE;
}

static HRESULT WINAPI h_GetDeviceState(void *self, DWORD size, void *data)
{
    HRESULT r = ((GetState_t)vorig(self, DEV_GETSTATE))(self, size, data);
    if (data && SUCCEEDED(r) && !blocked() && is_keyboard(self)) pad_kbd_state((BYTE *)data, size);
    if (data && blocked()) {
        memset(data, 0, size);                     /* keyboard (256 bytes), mouse (DIMOUSESTATE/2): nothing */
        if (size == 80 || size == 272)             /* DIJOYSTATE/2: axes 0 (the game's range is -1000..1000), POVs centred */
            memset((BYTE *)data + 32, 0xFF, 16);
    }
    return r;
}

/* ---------------------------------------------------------------- focus loss (Alt+Tab)
 * The game keeps its own "held" table from the buffered key events. With the window in the background its
 * foreground keyboard device is not acquired, so the release of a key let go after Alt+Tab never arrives: the
 * key stays held (the player walks or drives on, also in a network game, which keeps running). Every key event
 * the game is handed is tracked here; when the window loses the focus (WM_ACTIVATEAPP / WM_ACTIVATE / WM_KILLFOCUS,
 * seen by a thread hook on the game's window thread) the next reads hand the game a release for every key it
 * still holds, whatever the real device says. A key still held at the return has to be pressed again. */
static BYTE g_down[256];               /* keys whose press the game got and whose release it did not (game thread) */
static volatile LONG g_release_all;    /* set on focus loss */
static HHOOK g_focus_hook;

static LRESULT CALLBACK focus_hook(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION) {
        const CWPSTRUCT *m = (const CWPSTRUCT *)lp;
        if ((m->message == WM_ACTIVATEAPP && !m->wParam) || (m->message == WM_ACTIVATE && LOWORD(m->wParam) == WA_INACTIVE) ||
            m->message == WM_KILLFOCUS) {
            if (!InterlockedExchange(&g_release_all, 1)) gl_log("inputgate: window lost the focus (message 0x%x): held keys released", m->message);
        }
    }
    return CallNextHookEx(g_focus_hook, code, wp, lp);
}

/* the releases the game still needs after a focus loss; 0 = none left */
static DWORD release_held(void *data, DWORD cb, DWORD cap)
{
    DWORD n = 0;
    for (int k = 0; k < 256 && n < cap; k++)
        if (g_down[k]) {
            g_down[k] = 0;
            DWORD *e = (DWORD *)((BYTE *)data + n * cb);
            memset(e, 0, cb);
            e[0] = (DWORD)k; e[1] = 0;
            if (cb >= 12) e[2] = GetTickCount();
            n++;
        }
    return n;
}

static void track(const void *data, DWORD cb, DWORD n)
{
    for (DWORD i = 0; i < n; i++) {
        const DWORD *e = (const DWORD *)((const BYTE *)data + i * cb);
        g_down[e[0] & 0xFF] = (e[1] & 0x80) ? 1 : 0;
    }
}

BOOL inputgate_key_down(int dik) { return dik >= 0 && dik < 256 && g_down[dik] && !blocked(); }

static HRESULT WINAPI h_GetDeviceData(void *self, DWORD cb, void *data, DWORD *count, DWORD flags)
{
    if (g_release_all && is_keyboard(self) && data && count && *count && !flags && cb >= 8) {
        DWORD n = release_held(data, cb, *count);
        if (n) { *count = n; gl_log("inputgate: %lu held key(s) released for the game", n); return 0; }   /* DI_OK even while the device is not acquired */
        g_release_all = 0;
    }
    HRESULT r;
    if (!blocked() && is_keyboard(self)) r = chat_get_data((GetData_t)vorig(self, DEV_GETDATA), self, cb, data, count, flags);   /* chat.c: typed keys */
    else r = ((GetData_t)vorig(self, DEV_GETDATA))(self, cb, data, count, flags);   /* drains the real buffer */
    if (count && blocked()) *count = 0;
    else if (SUCCEEDED(r) && is_keyboard(self)) {
        pad_kbd_data(data, cb, count, flags);
        if (data && count && !(flags & 1) && cb >= 8) track(data, cb, *count);   /* not a peek (DIGDD_PEEK) */
    }
    return r;
}

static HRESULT WINAPI h_CreateDevice(void *self, REFGUID g, void **out, void *outer)
{
    HRESULT r = ((CreateDevice_t)vorig(self, DI_CREATEDEVICE))(self, g, out, outer);
    if (SUCCEEDED(r) && out && *out) {
        testmode_input_device(*out);               /* scripted keys first: the gate goes around them */
        if (IsEqualGUID(g, &g_sys_keyboard)) {
            for (int i = 0; i < 4; i++) if (!g_kbd[i]) { g_kbd[i] = *out; break; }
            if (!g_focus_hook) {   /* the game's window thread creates its devices */
                g_focus_hook = SetWindowsHookExA(WH_CALLWNDPROC, focus_hook, NULL, GetCurrentThreadId());
                gl_log("inputgate: focus watch %s", g_focus_hook ? "on" : "failed");
            }
        }
        vpatch(*out, DEV_GETSTATE, (void *)h_GetDeviceState);
        vpatch(*out, DEV_GETDATA, (void *)h_GetDeviceData);
    }
    return r;
}

static HRESULT WINAPI h_DirectInput8Create(HINSTANCE inst, DWORD ver, REFIID iid, void **out, void *outer)
{
    HRESULT (WINAPI *real)(HINSTANCE, DWORD, REFIID, void **, void *) = hooks_original("dinput8.dll", "DirectInput8Create");
    HRESULT r = real(inst, ver, iid, out, outer);
    if (SUCCEEDED(r) && out && *out) vpatch(*out, DI_CREATEDEVICE, (void *)h_CreateDevice);
    return r;
}

void inputgate_init(void)
{
    /* every process, like test mode's keyboard hooks before (only gta2.exe uses DirectInput) */
    InitializeCriticalSection(&g_lock);
    char v[4], dir[MAX_PATH];
    g_test = GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1';
    if (g_test) {
        if (!GetEnvironmentVariableA("GTA2_TEST_DIR", dir, sizeof dir)) lstrcpynA(dir, g_game_dir, sizeof dir);
        snprintf(g_block_req, sizeof g_block_req, "%s\\gta2-test-%lu.block", dir, GetCurrentProcessId());
    }
    static const HookDef hooks[] = { { "dinput8.dll", "DirectInput8Create", (void *)h_DirectInput8Create, 0 } };
    hooks_register(hooks, 1);
}
