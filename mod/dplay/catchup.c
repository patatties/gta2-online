/* Drop-in catch-up screen: a player who joins a running game recomputes it from the start (session.c
 * "drop-in"), at full speed. Before this file the joiner watched that fast-forward of the whole match so far,
 * with its sound. Now, while catching up:
 *   - every frame the game presents is covered by a black "Joining the game" screen with progress
 *     (testmode.c's DirectDraw Blt/Flip hooks call catchup_overlay just before the picture is shown);
 *   - the game draws at most a few times per second (fps.c net_tick_draw), so the catch-up itself is faster;
 *   - this program's audio sessions are muted, and unmuted again when the joiner plays (only the sessions
 *     muted here: a mute the user set in the Volume Mixer stays). If the game ends while muted, the next start
 *     unmutes it (testmode.c restore_volume_thread).
 * The simulation is untouched: drawing and sound do not change the game state (draws are skipped in normal
 * network play too), so the joiner stays in sync.
 */
#include "gta2online.h"
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>

/* ---------------------------------------------------------------- picture */

void catchup_overlay_dc(HDC dc, int w, int h)
{
    int pct = ses_catchup_progress();
    if (pct < 0 || w <= 0 || h <= 0) return;
    RECT all = { 0, 0, w, h };
    FillRect(dc, &all, (HBRUSH)GetStockObject(BLACK_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    int big = h / 14 > 12 ? h / 14 : 12, small = h / 26 > 10 ? h / 26 : 10;
    HFONT f1 = CreateFontW(-big, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Arial");
    HFONT f2 = CreateFontW(-small, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Arial");
    HGDIOBJ old = SelectObject(dc, f1);
    RECT r1 = { 0, h / 2 - big - small, w, h / 2 - small / 2 };
    DrawTextW(dc, L"Joining the game", -1, &r1, DT_CENTER | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, f2);
    WCHAR line[96];
    wsprintfW(line, L"Catching up with the match: %d%%", pct);
    RECT r2 = { 0, h / 2 + small / 2, w, h / 2 + small * 2 };
    DrawTextW(dc, line, -1, &r2, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    /* progress bar */
    int bw = w / 2, bh = small / 2 > 4 ? small / 2 : 4, bx = (w - bw) / 2, by = h / 2 + small * 5 / 2;
    RECT frame = { bx, by, bx + bw, by + bh }, fill = { bx + 2, by + 2, bx + 2 + (bw - 4) * pct / 100, by + bh - 2 };
    HBRUSH grey = CreateSolidBrush(RGB(90, 90, 90)), yellow = CreateSolidBrush(RGB(255, 200, 0));
    FillRect(dc, &frame, grey);
    if (fill.right > fill.left) FillRect(dc, &fill, yellow);
    DeleteObject(grey); DeleteObject(yellow);
    SelectObject(dc, old);
    DeleteObject(f1); DeleteObject(f2);
}

/* ---------------------------------------------------------------- sound */

static const GUID CLSID_MMDeviceEnumerator_ = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const GUID IID_IMMDeviceEnumerator_ = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const GUID IID_IAudioSessionManager2_ = { 0x77AA99A0, 0x1BD6, 0x484F, { 0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F } };
static const GUID IID_IAudioSessionControl2_ = { 0xBFB7FF88, 0x7239, 0x4FC9, { 0x8F, 0xA2, 0x07, 0xC9, 0x50, 0xBE, 0x9C, 0x6D } };
static const GUID IID_ISimpleAudioVolume_ = { 0x87CE5498, 0x68D6, 0x44E5, { 0x92, 0x15, 0x6D, 0xA4, 0x7E, 0xF8, 0x83, 0xD8 } };

static volatile LONG g_active;             /* catch-up running: the mute thread keeps new sessions muted */
static volatile LONG g_thread;             /* mute thread running */
#define MAX_MUTED 16
static ISimpleAudioVolume *g_muted[MAX_MUTED];   /* sessions muted here (owned by the mute thread) */
static int g_nmuted;

/* mute every unmuted session of this process (when mute) or unmute the ones muted here */
static void mute_pass(IMMDeviceEnumerator *en, BOOL mute)
{
    if (!mute) {
        for (int i = 0; i < g_nmuted; i++) { g_muted[i]->lpVtbl->SetMute(g_muted[i], FALSE, NULL); g_muted[i]->lpVtbl->Release(g_muted[i]); }
        if (g_nmuted) gl_log("dropin: sound back on (%d audio sessions)", g_nmuted);
        g_nmuted = 0;
        return;
    }
    DWORD pid = GetCurrentProcessId();
    IMMDeviceCollection *col = NULL;
    if (FAILED(en->lpVtbl->EnumAudioEndpoints(en, eRender, DEVICE_STATE_ACTIVE, &col))) return;
    UINT n = 0;
    col->lpVtbl->GetCount(col, &n);
    for (UINT i = 0; i < n; i++) {
        IMMDevice *dev = NULL; IAudioSessionManager2 *mgr = NULL; IAudioSessionEnumerator *se = NULL;
        if (FAILED(col->lpVtbl->Item(col, i, &dev))) continue;
        if (SUCCEEDED(dev->lpVtbl->Activate(dev, &IID_IAudioSessionManager2_, CLSCTX_ALL, NULL, (void **)&mgr)) &&
            SUCCEEDED(mgr->lpVtbl->GetSessionEnumerator(mgr, &se))) {
            int k = 0;
            se->lpVtbl->GetCount(se, &k);
            for (int j = 0; j < k; j++) {
                IAudioSessionControl *c = NULL; IAudioSessionControl2 *c2 = NULL; ISimpleAudioVolume *sv = NULL;
                DWORD spid = 0; BOOL muted = TRUE;
                if (SUCCEEDED(se->lpVtbl->GetSession(se, j, &c)) &&
                    SUCCEEDED(c->lpVtbl->QueryInterface(c, &IID_IAudioSessionControl2_, (void **)&c2)) &&
                    SUCCEEDED(c2->lpVtbl->GetProcessId(c2, &spid)) && spid == pid &&
                    SUCCEEDED(c->lpVtbl->QueryInterface(c, &IID_ISimpleAudioVolume_, (void **)&sv)) &&
                    SUCCEEDED(sv->lpVtbl->GetMute(sv, &muted)) && !muted && g_nmuted < MAX_MUTED &&
                    SUCCEEDED(sv->lpVtbl->SetMute(sv, TRUE, NULL))) {
                    g_muted[g_nmuted++] = sv; sv = NULL;      /* keep the reference: unmuted at the end */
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

static DWORD WINAPI mute_thread(LPVOID unused)
{
    HRESULT (WINAPI *cci)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *) = hooks_original("ole32.dll", "CoCreateInstance");
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *en = NULL;
    if (cci && SUCCEEDED(cci(&CLSID_MMDeviceEnumerator_, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator_, (void **)&en))) {
        while (g_active) { mute_pass(en, TRUE); Sleep(250); }   /* the game may open sessions at any time */
        mute_pass(en, FALSE);
        en->lpVtbl->Release(en);
    }
    CoUninitialize();
    InterlockedExchange(&g_thread, 0);
    return 0;
}

/* session.c: the joiner starts catching up (sound off) */
void catchup_begin(void)
{
    if (InterlockedExchange(&g_active, 1)) return;
    gl_log("dropin: catch-up screen on, sound muted while catching up");
    if (!InterlockedExchange(&g_thread, 1)) {
        HANDLE t = CreateThread(NULL, 0, mute_thread, NULL, 0, NULL);
        if (t) CloseHandle(t); else InterlockedExchange(&g_thread, 0);
    }
}

/* session.c: the joiner plays now, or left (sound back on) */
void catchup_end(void)
{
    if (!InterlockedExchange(&g_active, 0)) return;
    gl_log("dropin: catch-up screen off");
}
