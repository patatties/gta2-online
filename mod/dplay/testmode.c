/* Test mode (GTA2_TEST=1, set by mod\test\gta2.ps1, which runs the game on an invisible desktop):
 *
 * - screenshots from inside the process: DirectDraw Blt/Flip to the primary surface are watched;
 *   when <game>\gta2-test-<pid>.shot exists (it holds the output path), the next frame is saved
 *   as a .bmp and the request file is removed.
 * - keyboard input without the real keyboard: DirectInput8 keyboard state comes only from
 *   <game>\gta2-test-<pid>.keys (lines "<DIK code hex> [<hold ms> [<pause ms>]]"); the user's real
 *   typing never reaches a test instance.
 * - audio volume GTA2_TEST_VOLUME percent (default 10) for every audio session of the process.
 *
 * Outside test mode only the DirectDraw present hooks are installed (gta2.exe only): they paint the drop-in
 * catch-up screen (catchup.c) over the picture while a joiner recomputes a running game.
 */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>
#include <objbase.h>

static char g_shot_req[MAX_PATH], g_keys_req[MAX_PATH];
static BOOL g_test;            /* GTA2_TEST=1 (otherwise only the catch-up screen hooks) */

/* ---------------------------------------------------------------- vtable patching */

typedef struct { void **vtbl; int slot; void *orig; } VPatch;
static VPatch g_vp[96];
static int g_nvp;
static CRITICAL_SECTION g_lock;

/* replaces vtbl[slot] with hook once per vtable */
void dd_vpatch(void *obj, int slot, void *hook)
{
    void **vtbl = *(void ***)obj;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_nvp; i++)
        if (g_vp[i].vtbl == vtbl && g_vp[i].slot == slot) { LeaveCriticalSection(&g_lock); return; }
    void *orig = vtbl[slot];
    if (orig != hook && g_nvp < 96) {
        DWORD old;
        VirtualProtect(&vtbl[slot], sizeof(void *), PAGE_EXECUTE_READWRITE, &old);
        vtbl[slot] = hook;
        VirtualProtect(&vtbl[slot], sizeof(void *), old, &old);
        g_vp[g_nvp++] = (VPatch){ vtbl, slot, orig };
    }
    LeaveCriticalSection(&g_lock);
}

void *dd_vorig(void *obj, int slot)
{
    void **vtbl = *(void ***)obj;
    for (int i = 0; i < g_nvp; i++)
        if (g_vp[i].vtbl == vtbl && g_vp[i].slot == slot) return g_vp[i].orig;
    return vtbl[slot];
}

/* ---------------------------------------------------------------- screenshots (DirectDraw) */

enum { DD_QI = 0, DD_CREATESURFACE = 6, S_RELEASE = 2, S_BLT = 5, S_FLIP = 11, S_GETATTACHED = 12, S_GETCAPS = 14, S_GETDC = 17, S_RELEASEDC = 26 };
typedef HRESULT (WINAPI *GetAttached_t)(void *, DWORD *, void **);
typedef ULONG (WINAPI *Release_t)(void *);
typedef HRESULT (WINAPI *QI_t)(void *, REFIID, void **);
typedef HRESULT (WINAPI *CreateSurface_t)(void *, void *, void **, void *);
typedef HRESULT (WINAPI *Blt_t)(void *, RECT *, void *, RECT *, DWORD, void *);
typedef HRESULT (WINAPI *Flip_t)(void *, void *, DWORD);
typedef HRESULT (WINAPI *GetCaps_t)(void *, DWORD *);
typedef HRESULT (WINAPI *GetDC_t)(void *, HDC *);
typedef HRESULT (WINAPI *ReleaseDC_t)(void *, HDC);
#define DDSCAPS_PRIMARYSURFACE_ 0x00000200

static DWORD g_last_check;

static BOOL shot_requested(char *out, size_t cap)
{
    if (!g_test) return FALSE;
    DWORD now = GetTickCount();
    if (now - g_last_check < 150) return FALSE;
    g_last_check = now;
    FILE *f = fopen(g_shot_req, "rb");
    if (!f) return FALSE;
    size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = 0;
    while (n && (out[n - 1] == '\r' || out[n - 1] == '\n' || out[n - 1] == ' ')) out[--n] = 0;
    return n > 0;
}

static void save_surface(void *surf, const char *path)
{
    HDC sdc = NULL;
    if (FAILED(((GetDC_t)dd_vorig(surf, S_GETDC))(surf, &sdc)) || !sdc) { gl_log("test: GetDC failed"); return; }
    BITMAP bm = { 0 };
    HGDIOBJ cur = GetCurrentObject(sdc, OBJ_BITMAP);
    int w = 640, h = 480;
    if (cur && GetObject(cur, sizeof bm, &bm) && bm.bmWidth > 1) { w = bm.bmWidth; h = bm.bmHeight; }
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), w, h, 1, 24, BI_RGB, 0, 0, 0, 0, 0 }, { { 0, 0, 0, 0 } } };
    void *bits = NULL;
    HDC mdc = CreateCompatibleDC(sdc);
    HBITMAP dib = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ old = SelectObject(mdc, dib);
    BitBlt(mdc, 0, 0, w, h, sdc, 0, 0, SRCCOPY);
    SelectObject(mdc, old);
    ((ReleaseDC_t)dd_vorig(surf, S_RELEASEDC))(surf, sdc);
    DWORD stride = ((DWORD)w * 3 + 3) & ~3u, size = stride * (DWORD)h;
    BITMAPFILEHEADER fh = { 0x4D42, sizeof fh + sizeof(BITMAPINFOHEADER) + size, 0, 0, sizeof fh + sizeof(BITMAPINFOHEADER) };
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(&fh, sizeof fh, 1, f);
        fwrite(&bi.bmiHeader, sizeof bi.bmiHeader, 1, f);
        fwrite(bits, 1, size, f);
        fclose(f);
        DeleteFileA(g_shot_req);
        gl_log("test: screenshot %dx%d -> %s", w, h, path);
    }
    DeleteObject(dib);
    DeleteDC(mdc);
}

static BOOL is_primary(void *surf)
{
    DWORD caps[4] = { 0 };
    return SUCCEEDED(((GetCaps_t)dd_vorig(surf, S_GETCAPS))(surf, caps)) && (caps[0] & DDSCAPS_PRIMARYSURFACE_);
}

/* drop-in catch-up: the catch-up screen over the picture that is about to be shown */
static void overlay_surface(void *surf)
{
    HDC sdc = NULL;
    if (FAILED(((GetDC_t)dd_vorig(surf, S_GETDC))(surf, &sdc)) || !sdc) return;
    BITMAP bm = { 0 };
    HGDIOBJ cur = GetCurrentObject(sdc, OBJ_BITMAP);
    int w = 640, h = 480;
    if (cur && GetObject(cur, sizeof bm, &bm) && bm.bmWidth > 1) { w = bm.bmWidth; h = bm.bmHeight; }
    catchup_overlay_dc(sdc, w, h);
    ((ReleaseDC_t)dd_vorig(surf, S_RELEASEDC))(surf, sdc);
}

static HRESULT WINAPI h_Blt(void *self, RECT *dr, void *src, RECT *sr, DWORD flags, void *fx)
{
    char path[MAX_PATH];
    if (src && ses_catchup_progress() >= 0 && is_primary(self)) overlay_surface(src);   /* windowed: back buffer -> primary */
    HRESULT r = ((Blt_t)dd_vorig(self, S_BLT))(self, dr, src, sr, flags, fx);
    if (src && is_primary(self) && shot_requested(path, sizeof path)) save_surface(src, path);
    return r;
}

static HRESULT WINAPI h_Flip(void *self, void *over, DWORD flags)
{
    char path[MAX_PATH];
    if (ses_catchup_progress() >= 0) {                    /* fullscreen: the back buffer becomes the picture */
        if (over) overlay_surface(over);
        else {
            DWORD caps[4] = { 0x00000004 /* DDSCAPS_BACKBUFFER */, 0, 0, 0 };
            void *back = NULL;
            if (SUCCEEDED(((GetAttached_t)dd_vorig(self, S_GETATTACHED))(self, caps, &back)) && back) {
                overlay_surface(back);
                ((Release_t)dd_vorig(back, S_RELEASE))(back);
            }
        }
    }
    HRESULT r = ((Flip_t)dd_vorig(self, S_FLIP))(self, over, flags);
    if (shot_requested(path, sizeof path)) save_surface(self, path);
    return r;
}

/* Windowed mode on a 32-bit desktop: GTA2 draws everything in 16 bit (the GetDeviceCaps hook tells it so), but an
 * off-screen surface created without a pixel format gets the desktop's 32-bit format. The frontend's pictures
 * (menu background and logo: two images, 278 and 362 wide, Blt to the back buffer) are written into such
 * surfaces as 16-bit pixels, so only the left half of each picture held them and the rest stayed black: the menu
 * looked cut into strips. Plain off-screen surfaces (not textures, not render targets, not the primary) without
 * a pixel format now get the 16-bit 565 format the game writes; the Blt converts them. Fullscreen is 16 bit
 * already: there the format is the same as before. */
static void *pixfmt_before_create(void *desc, DWORD *copy, int words)
{
    DWORD *d = desc;
    if (!d || (d[0] != 0x6C && d[0] != 0x7C) || (int)(d[0] / 4) > words) return desc;
    DWORD flags = d[1], caps = d[0x68 / 4];
    if (!(flags & 0x1 /* DDSD_CAPS */) || (flags & 0x1000 /* DDSD_PIXELFORMAT */)) return desc;
    if (!(caps & 0x40 /* OFFSCREENPLAIN */) || (caps & (0x1000 /* TEXTURE */ | 0x2000 /* 3DDEVICE */ | 0x200 /* PRIMARY */))) return desc;
    HDC dc = GetDC(NULL);
    int bpp = dc ? GetDeviceCaps(dc, BITSPIXEL) : 0;   /* the real desktop depth (our hook answers gta2.exe only) */
    if (dc) ReleaseDC(NULL, dc);
    if (bpp == 16) return desc;
    memcpy(copy, d, d[0]);
    copy[1] |= 0x1000;
    DWORD *pf = copy + 0x48 / 4;
    memset(pf, 0, 0x20);
    pf[0] = 0x20; pf[1] = 0x40 /* DDPF_RGB */; pf[3] = 16; pf[4] = 0xF800; pf[5] = 0x07E0; pf[6] = 0x001F;
    static int logged;
    if (!logged++) gl_log("ddraw: off-screen pictures get the game's 16-bit format (desktop %d bit)", bpp);
    return copy;
}

static HRESULT WINAPI h_CreateSurface(void *self, void *desc, void **out, void *outer)
{
    DWORD big[0x80 / 4], fmt[0x80 / 4];  /* texup.c: a texture described SCALE times bigger */
    desc = pixfmt_before_create(desc, fmt, sizeof fmt / 4);
    void *use = texup_before_create(desc, big, sizeof big / 4);
    HRESULT r = ((CreateSurface_t)dd_vorig(self, DD_CREATESURFACE))(self, use, out, outer);
    texup_after_create(desc, use, out, r);
    if (SUCCEEDED(r) && out && *out) {
        dd_vpatch(*out, S_BLT, (void *)h_Blt);
        dd_vpatch(*out, S_FLIP, (void *)h_Flip);
    }
    return r;
}

/* test mode: log the display modes the renderer sees */
typedef HRESULT (WINAPI *EnumModesCb)(void *desc, void *ctx);
typedef struct { EnumModesCb cb; void *ctx; } EnumCtx;
static HRESULT WINAPI log_mode(void *desc, void *ctx)
{
    DWORD *d = desc;   /* DDSURFACEDESC: size, flags, height, width, ... pixel format at +0x48 (bits at +0x54) */
    gl_log("test: mode %lux%lu %lu bpp", d[3], d[2], d[0x54 / 4]);
    EnumCtx *c = ctx;
    return c->cb(desc, c->ctx);
}
typedef HRESULT (WINAPI *EnumModes_t)(void *, DWORD, void *, void *, EnumModesCb);
static HRESULT WINAPI h_EnumDisplayModes(void *self, DWORD flags, void *desc, void *ctx, EnumModesCb cb)
{
    EnumCtx c = { cb, ctx };
    return ((EnumModes_t)dd_vorig(self, 8))(self, flags, desc, &c, log_mode);
}

static HRESULT WINAPI h_DDQueryInterface(void *self, REFIID iid, void **out)
{
    HRESULT r = ((QI_t)dd_vorig(self, DD_QI))(self, iid, out);
    /* IDirectDraw2/4/7 have CreateSurface at the same slot; Direct3D interfaces are left alone */
    static const GUID dd2 = { 0xB3A6F3E0, 0x2B43, 0x11CF, { 0xA2, 0xDE, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56 } };
    static const GUID dd4 = { 0x9C59509A, 0x39BD, 0x11D1, { 0x8C, 0x4A, 0x00, 0xC0, 0x4F, 0xD9, 0x30, 0xC5 } };
    static const GUID dd7 = { 0x15E65EC0, 0x3B9C, 0x11D2, { 0xB9, 0x2F, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B } };
    if (SUCCEEDED(r) && out && *out && (IsEqualGUID(iid, &dd2) || IsEqualGUID(iid, &dd4) || IsEqualGUID(iid, &dd7))) {
        dd_vpatch(*out, DD_QI, (void *)h_DDQueryInterface);
        if (g_test) dd_vpatch(*out, 8, (void *)h_EnumDisplayModes);
        dd_vpatch(*out, DD_CREATESURFACE, (void *)h_CreateSurface);
    }
    return r;
}

static HRESULT WINAPI h_DirectDrawCreate(GUID *g, void **out, IUnknown *outer)
{
    HRESULT (WINAPI *real)(GUID *, void **, IUnknown *) = hooks_original("ddraw.dll", "DirectDrawCreate");
    HRESULT r = real(g, out, outer);
    if (SUCCEEDED(r) && out && *out) {
        dd_vpatch(*out, DD_QI, (void *)h_DDQueryInterface);
        dd_vpatch(*out, DD_CREATESURFACE, (void *)h_CreateSurface);
        if (g_test) dd_vpatch(*out, 8, (void *)h_EnumDisplayModes);
    }
    return r;
}

/* ------------------------------------------------------------------ keyboard (DirectInput8) */

enum { DEV_ACQUIRE = 7, DEV_GETSTATE = 9, DEV_GETDATA = 10, DEV_SETCOOP = 13 };
typedef HRESULT (WINAPI *Acquire_t)(void *);
typedef HRESULT (WINAPI *GetState_t)(void *, DWORD, void *);
typedef HRESULT (WINAPI *GetData_t)(void *, DWORD, void *, DWORD *, DWORD);
typedef HRESULT (WINAPI *SetCoop_t)(void *, HWND, DWORD);

typedef struct { BYTE dik; DWORD hold, pause; } KeyStep;
static KeyStep g_steps[256];
static int g_nsteps, g_step;
static DWORD g_step_start;     /* tick when the current step began, 0 = not started */
static BYTE g_down;            /* DIK currently held, 0 = none */
typedef struct { DWORD ofs, data, time, seq; UINT_PTR app; } DIOD;   /* DIDEVICEOBJECTDATA (DirectInput 8) */
static DIOD g_events[64];
static int g_nev;
static DWORD g_seq, g_last_keys_check;

static void push_event(BYTE dik, BOOL down)
{
    if (g_nev < 64) g_events[g_nev++] = (DIOD){ dik, down ? 0x80 : 0, GetTickCount(), ++g_seq, 0 };
}

/* advances the scripted key presses; called from every keyboard read */
static void keys_tick(void)
{
    DWORD now = GetTickCount();
    if (g_step >= g_nsteps && now - g_last_keys_check > 100) {
        g_last_keys_check = now;
        FILE *f = fopen(g_keys_req, "rb");
        if (f) {
            char line[128];
            g_nsteps = g_step = 0;
            while (fgets(line, sizeof line, f) && g_nsteps < 256) {
                unsigned dik, hold = 120, pause = 250;
                if (sscanf(line, "%x %u %u", &dik, &hold, &pause) >= 1 && dik && dik < 256)
                    g_steps[g_nsteps++] = (KeyStep){ (BYTE)dik, hold, pause };
            }
            fclose(f);
            DeleteFileA(g_keys_req);
            g_step_start = 0;
            gl_log("test: %d key steps", g_nsteps);
        }
    }
    if (g_step >= g_nsteps) return;
    KeyStep *s = &g_steps[g_step];
    if (!g_step_start) { g_step_start = now; g_down = s->dik; push_event(s->dik, TRUE); }
    else if (g_down && now - g_step_start >= s->hold) { push_event(g_down, FALSE); g_down = 0; }
    else if (!g_down && now - g_step_start >= s->hold + s->pause) { g_step++; g_step_start = 0; }
}

static HRESULT WINAPI h_Acquire(void *self)
{
    ((Acquire_t)dd_vorig(self, DEV_ACQUIRE))(self);
    return 0;   /* DI_OK: a test instance never has the real keyboard */
}

static HRESULT WINAPI h_GetDeviceState(void *self, DWORD size, void *data)
{
    HRESULT r = ((GetState_t)dd_vorig(self, DEV_GETSTATE))(self, size, data);
    if (size == 256) {                       /* keyboard: only scripted keys */
        EnterCriticalSection(&g_lock);
        keys_tick();
        memset(data, 0, size);
        if (g_down) ((BYTE *)data)[g_down] = 0x80;
        LeaveCriticalSection(&g_lock);
        return 0;
    }
    if (FAILED(r)) { memset(data, 0, size); return 0; }   /* mouse/joystick: nothing */
    return r;
}

static HRESULT WINAPI h_GetDeviceData(void *self, DWORD cb, void *data, DWORD *count, DWORD flags)
{
    DWORD cap = count ? *count : 0;
    ((GetData_t)dd_vorig(self, DEV_GETDATA))(self, cb, data, count, flags);   /* drain the real buffer, then drop it */
    if (!count) return 0;
    EnterCriticalSection(&g_lock);
    keys_tick();
    DWORD n = 0;
    while (n < cap && n < (DWORD)g_nev) {
        if (data) memcpy((BYTE *)data + n * cb, &g_events[n], cb < sizeof(DIOD) ? cb : sizeof(DIOD));
        n++;
    }
    if (!(flags & 1)) { memmove(g_events, g_events + n, (g_nev - n) * sizeof *g_events); g_nev -= n; }   /* DIGDD_PEEK = 1 */
    *count = n;
    LeaveCriticalSection(&g_lock);
    return 0;
}

static HRESULT WINAPI h_SetCooperativeLevel(void *self, HWND w, DWORD flags)
{
    (void)flags;
    return ((SetCoop_t)dd_vorig(self, DEV_SETCOOP))(self, w, 0x02 | 0x08);   /* DISCL_NONEXCLUSIVE | DISCL_BACKGROUND */
}

/* a DirectInput device the game created (called by inputgate.c, which owns the DirectInput8Create hook):
   in test mode its keyboard state comes only from the script */
void testmode_input_device(void *dev)
{
    if (!g_keys_req[0]) return;   /* not in test mode */
    dd_vpatch(dev, DEV_ACQUIRE, (void *)h_Acquire);
    dd_vpatch(dev, DEV_GETSTATE, (void *)h_GetDeviceState);
    dd_vpatch(dev, DEV_GETDATA, (void *)h_GetDeviceData);
    dd_vpatch(dev, DEV_SETCOOP, (void *)h_SetCooperativeLevel);
}

/* ---------------------------------------------------------------- audio volume
 * Every audio session of this process, on every active playback device, is held at the test
 * volume for as long as the process runs (Miles/DirectSound may open new sessions at any time). */
#include <mmdeviceapi.h>
#include <audiopolicy.h>

static const GUID CLSID_MMDeviceEnumerator_ = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const GUID IID_IMMDeviceEnumerator_ = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const GUID IID_IAudioSessionManager2_ = { 0x77AA99A0, 0x1BD6, 0x484F, { 0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F } };
static const GUID IID_IAudioSessionControl2_ = { 0xBFB7FF88, 0x7239, 0x4FC9, { 0x8F, 0xA2, 0x07, 0xC9, 0x50, 0xBE, 0x9C, 0x6D } };
static const GUID IID_ISimpleAudioVolume_ = { 0x87CE5498, 0x68D6, 0x44E5, { 0x92, 0x15, 0x6D, 0xA4, 0x7E, 0xF8, 0x83, 0xD8 } };

static void quiet_device(IMMDevice *dev, float vol, DWORD pid)
{
    IAudioSessionManager2 *mgr = NULL;
    IAudioSessionEnumerator *en = NULL;
    if (FAILED(dev->lpVtbl->Activate(dev, &IID_IAudioSessionManager2_, CLSCTX_ALL, NULL, (void **)&mgr))) return;
    if (SUCCEEDED(mgr->lpVtbl->GetSessionEnumerator(mgr, &en))) {
        int n = 0;
        en->lpVtbl->GetCount(en, &n);
        for (int i = 0; i < n; i++) {
            IAudioSessionControl *c = NULL;
            IAudioSessionControl2 *c2 = NULL;
            ISimpleAudioVolume *sv = NULL;
            DWORD spid = 0;
            if (SUCCEEDED(en->lpVtbl->GetSession(en, i, &c)) &&
                SUCCEEDED(c->lpVtbl->QueryInterface(c, &IID_IAudioSessionControl2_, (void **)&c2)) &&
                SUCCEEDED(c2->lpVtbl->GetProcessId(c2, &spid)) && spid == pid &&
                SUCCEEDED(c->lpVtbl->QueryInterface(c, &IID_ISimpleAudioVolume_, (void **)&sv))) {
                float cur = -1;
                sv->lpVtbl->GetMasterVolume(sv, &cur);
                if (cur > vol + 0.001f || cur < vol - 0.001f) sv->lpVtbl->SetMasterVolume(sv, vol, NULL);
            }
            if (sv) sv->lpVtbl->Release(sv);
            if (c2) c2->lpVtbl->Release(c2);
            if (c) c->lpVtbl->Release(c);
        }
        en->lpVtbl->Release(en);
    }
    mgr->lpVtbl->Release(mgr);
}

static DWORD WINAPI quiet_thread(LPVOID p)
{
    float vol = (float)(int)(INT_PTR)p / 100.0f;
    DWORD pid = GetCurrentProcessId();
    HRESULT (WINAPI *cci)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *) = hooks_original("ole32.dll", "CoCreateInstance");
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *en = NULL;
    if (FAILED(cci(&CLSID_MMDeviceEnumerator_, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator_, (void **)&en))) {
        gl_log("test: no audio device enumerator, volume not limited");
        return 0;
    }
    for (;;) {
        IMMDeviceCollection *col = NULL;
        if (SUCCEEDED(en->lpVtbl->EnumAudioEndpoints(en, eRender, DEVICE_STATE_ACTIVE, &col))) {
            UINT n = 0;
            col->lpVtbl->GetCount(col, &n);
            for (UINT i = 0; i < n; i++) {
                IMMDevice *dev = NULL;
                if (SUCCEEDED(col->lpVtbl->Item(col, i, &dev))) { quiet_device(dev, vol, pid); dev->lpVtbl->Release(dev); }
            }
            col->lpVtbl->Release(col);
        }
        Sleep(250);
    }
}

/* visible test windows (GTA2_TEST_POS="x,y"): placed at x,y and never activated */
static int g_pos_x, g_pos_y;
static HWND (WINAPI *real_CreateWindowExA)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
static HWND WINAPI h_CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h,
                                     HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
{
    if (!parent && !(style & WS_CHILD)) { x = g_pos_x; y = g_pos_y; ex &= ~WS_EX_TOPMOST; }
    return real_CreateWindowExA(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
}
static BOOL WINAPI h_SetForegroundWindow(HWND h) { (void)h; return TRUE; }
static HWND WINAPI h_SetActiveWindow(HWND h) { (void)h; return NULL; }
static HWND WINAPI h_SetFocus(HWND h) { (void)h; return NULL; }

/* several game instances on one PC (two players in a test): the game's "already running" checks see nothing */
static HANDLE WINAPI h_OpenMutexA(DWORD access, BOOL inherit, LPCSTR name)
{
    gl_log("test: OpenMutexA(%s) -> not found", name ? name : "");
    SetLastError(ERROR_FILE_NOT_FOUND);
    return NULL;
}
/* GTA2 Manager starts the game with ShellExecuteA: logged in test mode, so a start that does nothing shows why */
static HINSTANCE WINAPI h_ShellExecuteA(HWND w, LPCSTR op, LPCSTR file, LPCSTR params, LPCSTR dir, INT show)
{
    static HINSTANCE (WINAPI *real)(HWND, LPCSTR, LPCSTR, LPCSTR, LPCSTR, INT);
    if (!real) real = hooks_original("shell32.dll", "ShellExecuteA");
    HINSTANCE r = real(w, op, file, params, dir, show);
    gl_log("test: ShellExecuteA(%s, %s, %s, %s) -> %ld (error %lu)", op ? op : "", file ? file : "", params ? params : "",
           dir ? dir : "", (long)(INT_PTR)r, (INT_PTR)r <= 32 ? GetLastError() : 0);
    /* on the invisible test desktop ShellExecute can be refused (SE_ERR_ACCESSDENIED seen on a laptop): start it
     * directly, as the test helper does, so the game inherits the desktop and the test environment */
    if ((INT_PTR)r <= 32 && file) {
        char cmd[2048];
        snprintf(cmd, sizeof cmd, "\"%s\" %s", file, params ? params : "");
        STARTUPINFOA si = { sizeof si }; PROCESS_INFORMATION pi;
        GetStartupInfoA(&si); si.cb = sizeof si; si.lpReserved = NULL; si.cbReserved2 = 0; si.lpReserved2 = NULL;
        if (CreateProcessA(file, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
            gl_log("test: started it with CreateProcess instead (pid %lu)", pi.dwProcessId);
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
            r = (HINSTANCE)(INT_PTR)42;
        }
    }
    return r;
}
static HWND (WINAPI *real_FindWindowExA)(HWND, HWND, LPCSTR, LPCSTR);
static HWND WINAPI h_FindWindowExA(HWND parent, HWND after, LPCSTR cls, LPCSTR title)
{
    char c[64] = "";
    if (cls && (ULONG_PTR)cls > 0xFFFF) lstrcpynA(c, cls, sizeof c);
    gl_log("test: FindWindowExA(%s, %s)", c, title ? title : "");
    return real_FindWindowExA(parent, after, cls, title);
}

/* safety net: a test instance never goes fullscreen (it would take the user's screen). gta2.exe gets the
   renderer's Vid_SetMode through GetProcAddress; mode -2 is a window, anything else is fullscreen. */
static int (WINAPI *real_Vid_SetMode)(void *, HWND, int);
/* GTA2_TEST_WINDOW larger than the screen (3440x1440 on a 1920x1080 laptop): Windows caps a window at the
   screen's size through WM_GETMINMAXINFO; the test window answers it with no cap */
static WNDPROC g_big_prev;
static LRESULT CALLBACK big_wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    LRESULT r = CallWindowProcA(g_big_prev, h, m, wp, lp);
    if (m == WM_GETMINMAXINFO) {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        mm->ptMaxTrackSize.x = mm->ptMaxSize.x = 8192;
        mm->ptMaxTrackSize.y = mm->ptMaxSize.y = 8192;
        r = 0;
    }
    return r;
}
static int WINAPI h_Vid_SetMode(void *dev, HWND w, int mode)
{
    if (mode != -2) {
        gl_log("test: the game asked for fullscreen (mode %d): test stopped to keep the user's screen free", mode);
        TerminateProcess(GetCurrentProcess(), 3);
    }
    char v[32];
    int ww = 0, wh = 0;
    if (GetEnvironmentVariableA("GTA2_TEST_WINDOW", v, sizeof v) && sscanf(v, "%dx%d", &ww, &wh) == 2 && ww > 0 && wh > 0
        && (ww >= GetSystemMetrics(SM_CXSCREEN) || wh >= GetSystemMetrics(SM_CYSCREEN))) {
        if (!g_big_prev) g_big_prev = (WNDPROC)SetWindowLongPtrA(w, GWLP_WNDPROC, (LONG_PTR)big_wndproc);
        RECT want = { 0, 0, ww, wh };
        AdjustWindowRectEx(&want, (DWORD)GetWindowLongA(w, GWL_STYLE), FALSE, (DWORD)GetWindowLongA(w, GWL_EXSTYLE));
        SetWindowPos(w, NULL, 0, 0, want.right - want.left, want.bottom - want.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    int r = real_Vid_SetMode(dev, w, mode);
    RECT rc = { 0 };
    GetClientRect(w, &rc);
    gl_log("test: Vid_SetMode(window) -> %d, client %ldx%ld", r, rc.right, rc.bottom);
    return r;
}
static FARPROC (WINAPI *real_GetProcAddress)(HMODULE, LPCSTR);
static FARPROC WINAPI h_GetProcAddress(HMODULE m, LPCSTR name)
{
    FARPROC f = real_GetProcAddress(m, name);
    if (f && (ULONG_PTR)name > 0xFFFF && !strcmp(name, "Vid_SetMode")) { real_Vid_SetMode = (void *)f; return (FARPROC)h_Vid_SetMode; }
    return f;
}

static BOOL WINAPI h_ClipCursor(const RECT *r) { (void)r; return TRUE; }
static BOOL WINAPI h_SetCursorPos(int x, int y) { (void)x; (void)y; return TRUE; }
static HWND WINAPI h_SetCapture(HWND h) { (void)h; return NULL; }

/* ---------------------------------------------------------------- setup */

/* Normal play: Windows keeps each program's volume per exe path. Test runs once shared the single exe's run
 * folder with the user's game and left its volume at 0% (2026-12-05: no sound in the user's game). If this
 * program's own session is (almost) silent or muted at the start, it goes back to 100%; later changes by
 * the user in the Volume Mixer are left alone. */
static DWORD WINAPI restore_volume_thread(LPVOID unused)
{
    DWORD pid = GetCurrentProcessId();
    HRESULT (WINAPI *cci)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *) = hooks_original("ole32.dll", "CoCreateInstance");
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *en = NULL;
    if (FAILED(cci(&CLSID_MMDeviceEnumerator_, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator_, (void **)&en))) return 0;
    for (int tries = 0; tries < 120; tries++) {               /* the game opens its sound a few seconds in */
        BOOL seen = FALSE;
        IMMDeviceCollection *col = NULL;
        if (SUCCEEDED(en->lpVtbl->EnumAudioEndpoints(en, eRender, DEVICE_STATE_ACTIVE, &col))) {
            UINT n = 0;
            col->lpVtbl->GetCount(col, &n);
            for (UINT i = 0; i < n; i++) {
                IMMDevice *dev = NULL;
                IAudioSessionManager2 *mgr = NULL;
                IAudioSessionEnumerator *se = NULL;
                if (FAILED(col->lpVtbl->Item(col, i, &dev))) continue;
                if (SUCCEEDED(dev->lpVtbl->Activate(dev, &IID_IAudioSessionManager2_, CLSCTX_ALL, NULL, (void **)&mgr)) &&
                    SUCCEEDED(mgr->lpVtbl->GetSessionEnumerator(mgr, &se))) {
                    int k = 0;
                    se->lpVtbl->GetCount(se, &k);
                    for (int j = 0; j < k; j++) {
                        IAudioSessionControl *c = NULL; IAudioSessionControl2 *c2 = NULL; ISimpleAudioVolume *sv = NULL;
                        DWORD spid = 0;
                        if (SUCCEEDED(se->lpVtbl->GetSession(se, j, &c)) &&
                            SUCCEEDED(c->lpVtbl->QueryInterface(c, &IID_IAudioSessionControl2_, (void **)&c2)) &&
                            SUCCEEDED(c2->lpVtbl->GetProcessId(c2, &spid)) && spid == pid &&
                            SUCCEEDED(c->lpVtbl->QueryInterface(c, &IID_ISimpleAudioVolume_, (void **)&sv))) {
                            float vol = 1; BOOL mute = FALSE;
                            sv->lpVtbl->GetMasterVolume(sv, &vol);
                            sv->lpVtbl->GetMute(sv, &mute);
                            if (vol < 0.05f || mute) {
                                sv->lpVtbl->SetMasterVolume(sv, 1.0f, NULL);
                                sv->lpVtbl->SetMute(sv, FALSE, NULL);
                                gl_log("audio: this program's volume was %d%%%s (left by a test run?), set back to 100%%",
                                       (int)(vol * 100 + 0.5f), mute ? " and muted" : "");
                            }
                            seen = TRUE;
                        }
                        if (sv) sv->lpVtbl->Release(sv);
                        if (c2) c2->lpVtbl->Release(c2);
                        if (c) c->lpVtbl->Release(c);
                    }
                }
                if (se) se->lpVtbl->Release(se);
                if (mgr) mgr->lpVtbl->Release(mgr);
                dev->lpVtbl->Release(dev);
            }
            col->lpVtbl->Release(col);
        }
        if (seen) break;
        Sleep(500);
    }
    en->lpVtbl->Release(en);
    return 0;
}

void testmode_init(void)
{
    char v[16];
    InitializeCriticalSection(&g_lock);
    if (!GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) || v[0] != '1') {
        CloseHandle(CreateThread(NULL, 0, restore_volume_thread, NULL, 0, NULL));
        char exe[MAX_PATH];                   /* the game: DirectDraw present hooks for the drop-in catch-up screen */
        GetModuleFileNameA(NULL, exe, sizeof exe);
        const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
        if (!_stricmp(base, "gta2.exe")) {   /* + texup.c: smoother textures; 16-bit off-screen pictures in a window */
            static const HookDef dd[] = { { "ddraw.dll", "DirectDrawCreate", (void *)h_DirectDrawCreate, 0 } };
            hooks_register(dd, 1);
        }
        return;
    }
    g_test = TRUE;
    real_FindWindowExA = hooks_original("user32.dll", "FindWindowExA");
    real_GetProcAddress = hooks_original("kernel32.dll", "GetProcAddress");
    char dir[MAX_PATH];   /* requests and marker: GTA2_TEST_DIR (set by the test helper), else the game folder */
    if (!GetEnvironmentVariableA("GTA2_TEST_DIR", dir, sizeof dir)) lstrcpynA(dir, g_game_dir, sizeof dir);
    snprintf(g_shot_req, sizeof g_shot_req, "%s\\gta2-test-%lu.shot", dir, GetCurrentProcessId());
    snprintf(g_keys_req, sizeof g_keys_req, "%s\\gta2-test-%lu.keys", dir, GetCurrentProcessId());
    {   /* marker: the test helper only touches processes that have one, never the user's own game */
        char run[MAX_PATH];
        snprintf(run, sizeof run, "%s\\gta2-test-%lu.run", dir, GetCurrentProcessId());
        CloseHandle(CreateFileA(run, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL));
    }
    int vol = 10;
    if (GetEnvironmentVariableA("GTA2_TEST_VOLUME", v, sizeof v)) vol = atoi(v);
    gl_log("test mode: volume %d%%, requests %s / .keys", vol, g_shot_req);
    CloseHandle(CreateThread(NULL, 0, quiet_thread, (LPVOID)(INT_PTR)vol, 0, NULL));

    /* windowed; settings go to gta2-test-settings.ini (portreg.c) */

    portreg_override_dword("Screen", "start_mode", 0);
    if (GetEnvironmentVariableA("GTA2_TEST_WINDOW", v, sizeof v)) {   /* GTA2_TEST_WINDOW=<w>x<h>: window size (wide HUD tests) */
        int ww = 0, wh = 0;
        if (sscanf(v, "%dx%d", &ww, &wh) == 2 && ww > 0 && wh > 0) {
            portreg_override_dword("Screen", "window_width", (DWORD)ww);
            portreg_override_dword("Screen", "window_height", (DWORD)wh);
        }
    }
    if (GetEnvironmentVariableA("GTA2_TEST_LIGHTING", v, sizeof v) && (v[0] == '0' || v[0] == '1'))   /* 1 Dusk, 0 Noon */
        portreg_override_dword("Screen", "lighting", (DWORD)(v[0] - '0'));
    if (!GetEnvironmentVariableA("GTA2_TEST_MOVIE", v, sizeof v))   /* GTA2_TEST_MOVIE=1: with the intro movie */
        portreg_override_dword("Screen", "do_play_movie", 0);   /* the intro movie crashed (binkw32), see to-do.md */

    static const HookDef hooks[] = {
        { "ddraw.dll", "DirectDrawCreate", (void *)h_DirectDrawCreate, 0 },
        /* the real cursor is never captured, moved or confined (also not by dgVoodoo) */
        { "user32.dll", "ClipCursor", (void *)h_ClipCursor, 1 },
        { "user32.dll", "SetCursorPos", (void *)h_SetCursorPos, 1 },
        { "user32.dll", "SetCapture", (void *)h_SetCapture, 1 },
        { "kernel32.dll", "OpenMutexA", (void *)h_OpenMutexA, 0 },
        { "kernel32.dll", "GetProcAddress", (void *)h_GetProcAddress, 0 },
        { "user32.dll", "FindWindowExA", (void *)h_FindWindowExA, 0 },
        { "shell32.dll", "ShellExecuteA", (void *)h_ShellExecuteA, 0 },
    };
    hooks_register(hooks, sizeof hooks / sizeof *hooks);

    char pos[32];
    if (GetEnvironmentVariableA("GTA2_TEST_POS", pos, sizeof pos)) {
        sscanf(pos, "%d,%d", &g_pos_x, &g_pos_y);
        real_CreateWindowExA = hooks_original("user32.dll", "CreateWindowExA");
        /* the window shows without activation (STARTUPINFO SW_SHOWNOACTIVATE from the test helper);
           the game may not take the foreground or the keyboard focus (dgVoodoo is left alone: hooking
           these in dgVoodoo made its window procedure recurse until the stack overflowed) */
        static const HookDef win[] = {
            { "user32.dll", "CreateWindowExA", (void *)h_CreateWindowExA, 0 },
            { "user32.dll", "SetForegroundWindow", (void *)h_SetForegroundWindow, 0 },
            { "user32.dll", "SetActiveWindow", (void *)h_SetActiveWindow, 0 },
            { "user32.dll", "SetFocus", (void *)h_SetFocus, 0 },
        };
        hooks_register(win, sizeof win / sizeof *win);
        gl_log("test mode: visible window at %d,%d, never activated", g_pos_x, g_pos_y);
    }
}
