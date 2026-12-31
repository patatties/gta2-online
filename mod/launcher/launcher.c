/* GTA2.exe - the whole game in one file.
 *
 * The game is inside this exe (an archive appended at the end, see mod/dplay/pak.h). The launcher writes
 * only the programs (exe, dlls, configs: a few MB) to a temporary run folder, starts GTA2 Manager there
 * (or gta2.exe when arguments are given, e.g. "GTA2.exe -N") and removes the folder when every program of
 * the game has exited. dplayx.dll (in the game) reads all other files straight from this exe
 * (mod/dplay/vfs.c). Saves, settings and the log go to Documents\My Games\GTA2; nothing else is written.
 *
 * Self-update: before the game starts, the launcher asks our signed update list for the newest release of the public repo
 * patatties/gta2-online, and GitHub when there is no list (mod/dplay/updatelist.h; mod/release-full.ps1 publishes one for every build). A newer
 * gta2-online-<version>.zip is downloaded and checked (SHA-256 digest or checksums.txt entry, required; CRCs,
 * the version marker in its dplayx.dll; mod/dplay/updcore.c) and its dplayx.dll and steam_api.dll are kept in
 * Documents\My Games\GTA2\update\<version>. A gta2-repack-stub-<version>.exe in that release, checked the same
 * way and validated as a small GUI PE of the version, is kept as the new launcher prefix; without it the old
 * launcher prefix is kept with its PE version resource set to the new version. The newest kept version above our own (the marker in the exe's own
 * dplayx.dll) is then written into this exe itself (rewrite_exe: GTA2.exe.gta2online-new, swapped in by renaming),
 * so GTA2.exe is that version from then on; where the exe cannot be changed, those two files go over the run
 * folder's instead. Either way the update applies at once, offline too once downloaded. Rockstar's files never come from the
 * internet: they stay the ones inside this exe. A window says so while a download runs; offline or slow (about 10 s
 * for the list and GitHub together),
 * the game starts as it is. Off: a file "no-update" in Documents\My Games\GTA2, GTA2_NOUPDATE=1, test mode
 * (GTA2_TEST=1) unless GTA2_UPDATE_URL points at a test server. GTA2 Manager's "Install update" button
 * (mod/dplay/update.c) leaves "gta2-restart" in the run folder: after GTA2 Manager has closed, the launcher
 * cleans up and starts this exe again, which applies the update.
 *
 * "GTA2.exe --update-only" (TwoFly's UPDATE button): the same self-update, then exit, never starting the game.
 * No message box ever waits for a click (TwoFly may start it hidden); the small "Updating ..." window shows only
 * while a download runs. A slow line gets more time than at a start. Exit code: 0 = up to date or updated, 1 = the
 * update failed (offline, bad download), 2 = updates are off (no-update file, GTA2_NOUPDATE=1, test mode). One
 * line "update-only: exit <code> (<why>)" goes to Documents\My Games\GTA2\update\update.log.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <wchar.h>
#include "../dplay/pak.h"
#include "../dplay/updcore.h"

#define STR2(x) #x
#define STR(x) STR2(x)
#ifndef GTA2_VERSION_RAW
#define GTA2_VERSION_RAW 0.0.0
#endif
#define GTA2_VERSION STR(GTA2_VERSION_RAW)
#define WSTR2(x) L## #x
#define WSTR(x) WSTR2(x)

static char g_self[MAX_PATH], g_run[MAX_PATH], g_saves[MAX_PATH];
static HANDLE g_pak;
static pak_footer g_ft;
static pak_entry *g_ent;
static char **g_name;
static char g_fill_file[MAX_PATH]; static DWORD g_fill_err;   /* fill_run: the file that could not be written */

static BOOL g_update_only;                       /* "--update-only": update, then exit (TwoFly) */

static void die(const char *fmt, ...)
{
    char msg[1024]; va_list ap; va_start(ap, fmt); vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
    if (!g_update_only) MessageBoxA(NULL, msg, "GTA2", MB_ICONERROR | MB_OK);   /* --update-only: never wait for a click */
    ExitProcess(1);
}

/* removes the word "--update-only" from the command line; TRUE when it was there */
static BOOL take_switch(char *cmd, const char *sw)
{
    size_t n = strlen(sw);
    for (char *s = cmd; s && *s; ) {
        while (*s == ' ' || *s == '\t') s++;
        char *e = s; while (*e && *e != ' ' && *e != '\t') e++;
        if ((size_t)(e - s) == n && !_strnicmp(s, sw, n)) { memmove(s, e, strlen(e) + 1); return TRUE; }
        s = e;
    }
    return FALSE;
}

static int read_at(uint64_t off, void *buf, DWORD n)
{
    OVERLAPPED ov = { 0 }; ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD got = 0;
    return ReadFile(g_pak, buf, n, &got, &ov) && got == n;
}

static void mkdirs(const char *path)            /* creates the parent folders of path */
{
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 3; *s; s++) if (*s == '\\') { *s = 0; CreateDirectoryA(p, NULL); *s = '\\'; }
}

static void delete_tree(const char *dir)
{
    char pat[MAX_PATH]; snprintf(pat, sizeof pat, "%s\\*", dir);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) delete_tree(p);
            else { SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL); DeleteFileA(p); }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(dir);
}

/* name of the run folder in %TEMP%. Test runs (GTA2_TEST=1) use their own: Windows keeps a program's volume
 * per exe path, and a silent test once left the user's game without sound (2026-12-05). */
static const char *g_runname = "GTA2-run";

/* run folders of earlier sessions that were not cleaned up (crash, power loss) */
static void clean_old_runs(const char *temp)
{
    char pat[MAX_PATH]; snprintf(pat, sizeof pat, "%s%s-*", temp, g_runname);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        DWORD pid = strtoul(fd.cFileName + strlen(g_runname) + 1, NULL, 10);
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (p) { DWORD alive = WaitForSingleObject(p, 0) == WAIT_TIMEOUT; CloseHandle(p); if (alive) continue; }
        char d[MAX_PATH]; snprintf(d, sizeof d, "%s%s", temp, fd.cFileName);
        delete_tree(d);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static void open_pak(void)
{
    g_pak = CreateFileA(g_self, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (g_pak == INVALID_HANDLE_VALUE) die("Cannot read %s.", g_self);
    LARGE_INTEGER sz; GetFileSizeEx(g_pak, &sz);
    if (!read_at(sz.QuadPart - sizeof g_ft, &g_ft, sizeof g_ft) || memcmp(g_ft.magic, PAK_MAGIC, 8))
        die("GTA2.exe is damaged (no game archive inside).");
    g_ent = malloc(g_ft.count * sizeof *g_ent);
    g_name = malloc(g_ft.count * sizeof *g_name);
    if (!read_at(g_ft.entries, g_ent, g_ft.count * sizeof *g_ent)) die("GTA2.exe is damaged.");
    for (uint32_t i = 0; i < g_ft.count; i++) {
        g_name[i] = calloc(1, g_ent[i].name_len + 1);
        read_at(g_ent[i].name_off, g_name[i], g_ent[i].name_len);
    }
}

static BOOL extract(uint32_t i, const char *to)
{
    uint8_t *b = malloc(g_ent[i].size ? g_ent[i].size : 1);
    if (!read_at(g_ent[i].data_off, b, g_ent[i].size)) die("GTA2.exe is damaged (%s).", g_name[i]);
    HANDLE f = CreateFileA(to, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { free(b); return FALSE; }
    DWORD w; BOOL ok = WriteFile(f, b, g_ent[i].size, &w, NULL) && w == g_ent[i].size; CloseHandle(f);
    free(b);
    return ok;
}

/* a program still running from `dir` (GTA2 or GTA2 Manager whose launcher has gone, or that hangs): such a
 * folder must not be cleared and written again */
static DWORD running_from(const char *dir)
{
    char want[MAX_PATH];
    if (!GetLongPathNameA(dir, want, sizeof want)) snprintf(want, sizeof want, "%s", dir);
    size_t n = strlen(want);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe; pe.dwSize = sizeof pe;
    DWORD found = 0;
    for (BOOL more = Process32First(snap, &pe); more && !found; more = Process32Next(snap, &pe)) {
        if (pe.th32ProcessID == GetCurrentProcessId()) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!h) continue;
        char img[MAX_PATH]; DWORD len = sizeof img;
        if (QueryFullProcessImageNameA(h, 0, img, &len) && len > n && img[n] == '\\' && !_strnicmp(img, want, n)) found = pe.th32ProcessID;
        CloseHandle(h);
    }
    CloseHandle(snap);
    return found;
}

/* clears `run` and writes the programs into it; FALSE when a file cannot be written (in use) */
static BOOL fill_run(const char *run)
{
    delete_tree(run);                           /* leftovers of a session that crashed */
    CreateDirectoryA(run, NULL);
    /* the programs as files; for the data only the folders (the game may change into them) */
    for (uint32_t i = 0; i < g_ft.count; i++) {
        char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", run, g_name[i]);
        mkdirs(p);
        if ((g_ent[i].flags & PAK_EXTRACT) && !extract(i, p)) { g_fill_err = GetLastError(); snprintf(g_fill_file, sizeof g_fill_file, "%s", p); return FALSE; }
    }
    return TRUE;
}

/* ---------------------------------------------------------------- self-update (see the top) */

static char g_upd_root[MAX_PATH], g_upd_status[96] = "Off";
static FILE *g_upd_logf;
static DWORD g_main_tid;
#define WM_UPD_FOUND (WM_APP + 1)
static char g_found_ver[32];

static void upd_file_log(const char *fmt, ...)
{
    if (!g_upd_logf) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(g_upd_logf, "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    va_list ap; va_start(ap, fmt); vfprintf(g_upd_logf, fmt, ap); va_end(ap);
    fputc('\n', g_upd_logf); fflush(g_upd_logf);
}

static BOOL env_is(const char *name, const char *val)
{
    char v[16]; DWORD n = GetEnvironmentVariableA(name, v, sizeof v);
    return n && n < sizeof v && !strcmp(v, val);
}

static BOOL on_found(const char *version)       /* worker thread: the main thread shows the window */
{
    lstrcpynA(g_found_ver, version, sizeof g_found_ver);
    PostThreadMessageA(g_main_tid, WM_UPD_FOUND, 0, 0);
    return TRUE;
}

/* the version of the gta2-online inside this exe: the marker in its dplayx.dll (an update rewrites that), else
 * the launcher's own */
static char g_own_ver[32] = GTA2_VERSION;
static void own_version(void)
{
    for (uint32_t i = 0; i < g_ft.count; i++) {
        if (_stricmp(g_name[i], "dplayx.dll") || g_ent[i].size > MAX_ZIP) continue;
        uint8_t *b = malloc(g_ent[i].size + 1);
        if (b && read_at(g_ent[i].data_off, b, g_ent[i].size)) {
            static const char key[] = "GTA2ONLINE-VERSION=";
            for (uint32_t k = 0; k + sizeof key + 1 < g_ent[i].size; k++) {
                if (b[k] != 'G' || memcmp(b + k, key, sizeof key - 1)) continue;
                const char *v = (const char *)b + k + sizeof key - 1;
                size_t n = 0;
                while (n < 20 && k + sizeof key - 1 + n < g_ent[i].size && ((v[n] >= '0' && v[n] <= '9') || v[n] == '.')) n++;
                if (n && n < 20 && v[n] == 0) { memcpy(g_own_ver, v, n); g_own_ver[n] = 0; break; }
            }
        }
        free(b);
        break;
    }
}

static int g_fetch_result = UPD_FAILED;
static BOOL g_worker_alive;                      /* still checking/downloading when the game started */
static DWORD WINAPI fetch_thread(void *arg)
{
    (void)arg;
    char api[1024] = UPD_REPO_API "?per_page=20", version[32];
    if (upd_allow_http) GetEnvironmentVariableA("GTA2_UPDATE_URL", api, sizeof api);
    ZFile files[MAX_FILES], stub = { 0 }; int nf = 0;
    char have[32];                                /* a version kept already is not downloaded again */
    if (!upd_cache_best(g_upd_root, g_own_ver, have)) lstrcpynA(have, g_own_ver, sizeof have);
    g_fetch_result = upd_fetch_ex(api, have, version, files, &nf, g_update_only, on_found, NULL, &stub);
    if (g_fetch_result == UPD_GOT) {
        if (!upd_cache_store(g_upd_root, version, files, nf, &stub)) g_fetch_result = UPD_FAILED;
        for (int i = 0; i < nf; i++) free(files[i].data);
        free(stub.data);
    }
    return 0;
}

/* a small window "Updating GTA2 Online to x ..." while the download runs */
static HWND show_updating(const char *version)
{
    char text[128]; snprintf(text, sizeof text, "Updating GTA2 Online to %s ...", version);
    int w = 340, h = 70;
    HWND wnd = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, "STATIC", text, WS_POPUP | WS_BORDER | SS_CENTER | SS_CENTERIMAGE,
                               (GetSystemMetrics(SM_CXSCREEN) - w) / 2, (GetSystemMetrics(SM_CYSCREEN) - h) / 2, w, h, NULL, NULL, NULL, NULL);
    if (wnd) {
        SendMessageA(wnd, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), FALSE);
        ShowWindow(wnd, SW_SHOWNOACTIVATE); UpdateWindow(wnd);
    }
    return wnd;
}

/* old versions (ours or below) and temporary folders of cut-off downloads */
static void upd_clean(void)
{
    char pat[MAX_PATH]; snprintf(pat, sizeof pat, "%s\\*", g_upd_root);
    WIN32_FIND_DATAA fd; HANDLE f = FindFirstFileA(pat, &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
        char d[MAX_PATH]; snprintf(d, sizeof d, "%s\\%s", g_upd_root, fd.cFileName);
        const char *tmp = strstr(fd.cFileName, ".tmp");
        if (tmp) {                                /* <version>.<pid>.tmp: only when that launcher is gone */
            const char *dot = tmp;
            while (dot > fd.cFileName && dot[-1] != '.') dot--;
            DWORD pid = strtoul(dot, NULL, 10);
            HANDLE p = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : NULL;
            BOOL alive = p && WaitForSingleObject(p, 0) == WAIT_TIMEOUT;
            if (p) CloseHandle(p);
            if (!alive) delete_tree(d);
        } else if (upd_version_ok(fd.cFileName) && upd_version_cmp(fd.cFileName, g_own_ver) <= 0) delete_tree(d);
    } while (FindNextFileA(f, &fd));
    FindClose(f);
}

/* the check before the game starts; returns the version to apply from the cache, or "" */
static void self_update(char use[32])
{
    use[0] = 0;
    snprintf(g_upd_root, sizeof g_upd_root, "%s\\update", g_saves);
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\no-update", g_saves);
    BOOL test = env_is("GTA2_TEST", "1");
    if (env_is("GTA2_NOUPDATE", "1")) { lstrcpynA(g_upd_status, "Off (GTA2_NOUPDATE=1)", sizeof g_upd_status); return; }
    if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) { lstrcpynA(g_upd_status, "Off (no-update file)", sizeof g_upd_status); return; }
    if (test && !GetEnvironmentVariableA("GTA2_UPDATE_URL", NULL, 0)) { lstrcpynA(g_upd_status, "Off (test mode)", sizeof g_upd_status); return; }
    upd_allow_http = test;
    lstrcpynA(upd_list_dir, g_upd_root, sizeof upd_list_dir);
    CreateDirectoryA(g_upd_root, NULL);
    snprintf(p, sizeof p, "%s\\update.log", g_upd_root);
    g_upd_logf = fopen(p, "w");
    upd_log = upd_file_log;
    upd_file_log("GTA2.exe %s (launcher %s), checking for updates", g_own_ver, GTA2_VERSION);

    upd_clean();

    g_main_tid = GetCurrentThreadId();
    MSG m; PeekMessageA(&m, NULL, 0, 0, PM_NOREMOVE);   /* the thread's message queue, before the worker posts */
    HANDLE t = CreateThread(NULL, 0, fetch_thread, NULL, 0, NULL);
    HWND wnd = NULL;
    if (t) {
        /* the update list and GitHub together get about 10 s when they are silent or slow (updatelist.h, Http): the
         * worker then ends by itself; once a download runs (the window shows), up to 90 s */
        DWORD start = GetTickCount();
        BOOL late = FALSE;
        for (;;) {
            DWORD spent = GetTickCount() - start, limit = wnd ? 90000 : g_update_only ? 30000 : 12000;
            if (spent >= limit) { late = TRUE; break; }
            DWORD r = MsgWaitForMultipleObjects(1, &t, FALSE, limit - spent, QS_ALLINPUT);
            if (r != WAIT_OBJECT_0 + 1) { late = r != WAIT_OBJECT_0; break; }
            while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) {
                if (m.message == WM_UPD_FOUND && !wnd) wnd = show_updating(g_found_ver);
                TranslateMessage(&m); DispatchMessageA(&m);
            }
        }
        if (late && WaitForSingleObject(t, 0) == WAIT_TIMEOUT) {
            /* the worker goes on while the game runs (the launcher waits for it); what it keeps applies next start */
            g_worker_alive = TRUE;
            if (wnd) { upd_file_log("update: download still running after 90 s, starting without it"); g_fetch_result = UPD_FAILED; }
            else { upd_file_log("update: no answer within 12 s, starting without waiting"); g_fetch_result = UPD_OFFLINE; }
        }
        else CloseHandle(t);                              /* a hung worker keeps its handle; it ends with us */
    }
    if (wnd) DestroyWindow(wnd);

    char best[32];
    if (upd_cache_best(g_upd_root, g_own_ver, best)) lstrcpynA(use, best, 32);
    if (use[0]) snprintf(g_upd_status, sizeof g_upd_status, "On (updated to %s)", use);
    else if (g_fetch_result == UPD_OFFLINE) lstrcpynA(g_upd_status, "On (no answer)", sizeof g_upd_status);
    else if (g_fetch_result == UPD_FAILED) lstrcpynA(g_upd_status, "On (update failed, see update.log)", sizeof g_upd_status);
    else lstrcpynA(g_upd_status, "On (up to date)", sizeof g_upd_status);
}

/* ---------------------------------------------------------------- launcher prefix: stub asset or version resource */

/* small growable buffer for the VS_VERSION_INFO resource */
typedef struct { BYTE *b; DWORD n, cap; } RcBuf;
static void rc_put(RcBuf *b, const void *p, DWORD n)
{
    if (b->n + n > b->cap) {
        DWORD cap = b->cap ? b->cap : 256;
        while (cap < b->n + n) cap *= 2;
        BYTE *nb = realloc(b->b, cap);
        if (!nb) return;
        b->b = nb; b->cap = cap;
    }
    memcpy(b->b + b->n, p, n); b->n += n;
}
static void rc_zero(RcBuf *b, DWORD n) { static const BYTE z[64] = { 0 }; while (n) { DWORD k = n > sizeof z ? sizeof z : n; rc_put(b, z, k); n -= k; } }
static void rc_wstr(RcBuf *b, const wchar_t *s) { rc_put(b, s, (DWORD)((wcslen(s) + 1) * sizeof(wchar_t))); }
static void rc_pad4(RcBuf *b) { while (b->n & 3) rc_zero(b, 1); }
static void rc_put16(RcBuf *b, DWORD at, WORD v) { if (b->b && at + 1 < b->n) { b->b[at] = (BYTE)(v & 0xFF); b->b[at + 1] = (BYTE)(v >> 8); } }
static DWORD rc_block_begin(RcBuf *b, WORD value_len, WORD type, const wchar_t *key)
{
    DWORD start = b->n;
    WORD h[3] = { 0, value_len, type };
    rc_put(b, h, 6);
    rc_wstr(b, key);
    rc_pad4(b);
    return start;
}
static void rc_block_end(RcBuf *b, DWORD start)
{
    rc_pad4(b);
    rc_put16(b, start, (WORD)(b->n - start));
}
static void rc_string(RcBuf *b, const wchar_t *key, const wchar_t *val)
{
    DWORD s = rc_block_begin(b, (WORD)(wcslen(val) + 1), 1, key);
    rc_wstr(b, val);
    rc_block_end(b, s);
}

/* VS_VERSION_INFO with the same strings as build.ps1's launcher.rc (language 0409, code page 1200) */
static BYTE *make_version_resource(const char *version, DWORD *out_size)
{
    unsigned p[4] = { 0, 0, 0, 0 };
    sscanf(version, "%u.%u.%u.%u", &p[0], &p[1], &p[2], &p[3]);
    wchar_t wver[40];
    if (!MultiByteToWideChar(CP_ACP, 0, version, -1, wver, 40)) return NULL;
    RcBuf b = { 0 };
    DWORD root = rc_block_begin(&b, 52, 0, L"VS_VERSION_INFO");
    DWORD ms = (p[0] << 16) | (p[1] & 0xFFFF), ls = (p[2] << 16) | (p[3] & 0xFFFF);
    DWORD fi[13] = { 0xFEEF04BD, 0x00010000, ms, ls, ms, ls, 0x3F, 0, 0x00040004, 1, 0, 0, 0 };
    rc_put(&b, fi, sizeof fi);
    DWORD sfi = rc_block_begin(&b, 0, 1, L"StringFileInfo");
    DWORD st = rc_block_begin(&b, 0, 1, L"040904B0");
    rc_string(&b, L"CompanyName", L"patatties");
    rc_string(&b, L"FileDescription", L"GTA2 - GTA2 Online");
    rc_string(&b, L"FileVersion", wver);
    rc_string(&b, L"InternalName", L"GTA2");
    rc_string(&b, L"OriginalFilename", L"GTA2.exe");
    rc_string(&b, L"ProductName", L"GTA2 Online");
    rc_string(&b, L"ProductVersion", wver);
    rc_block_end(&b, st);
    rc_block_end(&b, sfi);
    DWORD vfi = rc_block_begin(&b, 0, 1, L"VarFileInfo");
    DWORD tr = rc_block_begin(&b, 4, 0, L"Translation");
    WORD lang[2] = { 0x0409, 1200 };
    rc_put(&b, lang, sizeof lang);
    rc_block_end(&b, tr);
    rc_block_end(&b, vfi);
    rc_block_end(&b, root);
    if (!b.b) return NULL;
    *out_size = b.n;
    return b.b;
}

static BOOL patch_pe_version(const char *path, const char *version)
{
    DWORD n = 0;
    BYTE *res = make_version_resource(version, &n);
    if (!res) return FALSE;
    HANDLE h = BeginUpdateResourceA(path, FALSE);
    if (!h) { free(res); return FALSE; }
    BOOL ok = UpdateResourceA(h, MAKEINTRESOURCEA(16), MAKEINTRESOURCEA(1), MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), res, n);
    if (!EndUpdateResourceA(h, !ok)) ok = FALSE;
    free(res);
    return ok;
}

/* the current launcher prefix (first `first` bytes of this exe) with its PE version resource set to `version` */
static BYTE *patched_prefix(const char *version, DWORD first, DWORD *size_out)
{
    char tmp[MAX_PATH];
    snprintf(tmp, sizeof tmp, "%s\\prefix.%lu.exe", g_upd_root, GetCurrentProcessId());
    HANDLE out = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) { upd_file_log("update: cannot write %s (error %lu)", tmp, GetLastError()); return NULL; }
    const DWORD BUF = 1u << 20;
    BYTE *buf = malloc(BUF);
    BOOL ok = buf != NULL;
    uint64_t off = 0; DWORD left = first;
    while (ok && left) {
        DWORD k = left > BUF ? BUF : left, w = 0;
        if (!read_at(off, buf, k) || !WriteFile(out, buf, k, &w, NULL) || w != k) ok = FALSE;
        off += k; left -= k;
    }
    free(buf);
    CloseHandle(out);
    if (!ok) { DeleteFileA(tmp); upd_file_log("update: copying the launcher failed"); return NULL; }
    if (!patch_pe_version(tmp, version)) {
        upd_file_log("update: cannot update the launcher's version resource (error %lu)", GetLastError());
        DeleteFileA(tmp); return NULL;
    }
    HANDLE in = CreateFileA(tmp, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (in == INVALID_HANDLE_VALUE) { DeleteFileA(tmp); upd_file_log("update: reading the updated launcher failed"); return NULL; }
    DWORD n = GetFileSize(in, NULL), got = 0;
    BYTE *p = NULL;
    if (n != INVALID_FILE_SIZE && n >= 4096 && n <= MAX_ZIP) {
        p = malloc(n);
        if (!p || !ReadFile(in, p, n, &got, NULL) || got != n) { free(p); p = NULL; }
    }
    CloseHandle(in);
    DeleteFileA(tmp);
    if (!p) { upd_file_log("update: reading the updated launcher failed"); return NULL; }
    *size_out = n;
    return p;
}

/* Rewrites this exe with the kept version's dplayx.dll and steam_api.dll in its archive: GTA2.exe itself is then
 * that version (also on a USB stick, without the cache). Written next to it as GTA2.exe.gta2online-new, then
 * swapped in (a running exe can be renamed: this one becomes GTA2.exe.<pid>.gta2online-old, deleted at a later
 * start). The launcher prefix is the release's verified stub.exe when the cache has one, else the current
 * launcher with its PE version resource set to `version`; Rockstar's files are copied as they are. FALSE: this
 * exe is unchanged. */
static BOOL rewrite_exe(const char *version)
{
    static const char *names[] = { "dplayx.dll", "steam_api.dll" };
    uint8_t *repl[2] = { 0 }; DWORD repl_size[2] = { 0 };
    for (int i = 0; i < 2; i++) {
        char from[MAX_PATH]; snprintf(from, sizeof from, "%s\\%s\\%s", g_upd_root, version, names[i]);
        HANDLE f = CreateFileA(from, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (f == INVALID_HANDLE_VALUE) continue;
        DWORD n = GetFileSize(f, NULL), got = 0;
        if (n != INVALID_FILE_SIZE && n <= MAX_ZIP && (repl[i] = malloc(n ? n : 1)) && ReadFile(f, repl[i], n, &got, NULL) && got == n) repl_size[i] = n;
        else { free(repl[i]); repl[i] = NULL; }
        CloseHandle(f);
    }
    if (!repl[0] || !upd_dll_bytes_ok(repl[0], repl_size[0], version)) { free(repl[0]); free(repl[1]); return FALSE; }

    /* the new launcher prefix: the release's verified stub asset when we have it, else the current launcher
     * with the new version in its PE version resource */
    uint8_t *prefix = NULL; DWORD prefix_size = 0;
    char spath[MAX_PATH];
    snprintf(spath, sizeof spath, "%s\\%s\\stub.exe", g_upd_root, version);
    HANDLE sf = CreateFileA(spath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (sf != INVALID_HANDLE_VALUE) {
        DWORD n = GetFileSize(sf, NULL), got = 0;
        uint8_t *sb = NULL;
        if (n != INVALID_FILE_SIZE && n >= 4096 && n <= MAX_STUB) {
            sb = malloc(n);
            if (!sb || !ReadFile(sf, sb, n, &got, NULL) || got != n) { free(sb); sb = NULL; }
        }
        CloseHandle(sf);
        if (sb && upd_stub_bytes_ok(sb, n, version)) {
            prefix = sb; prefix_size = n;
            upd_file_log("update: using the release's launcher stub as the new prefix");
        } else {
            if (sb) upd_file_log("update: cached launcher stub is not valid, updating the current launcher instead");
            free(sb);
        }
    }
    if (!prefix) {
        uint64_t first = (uint64_t)-1;
        for (uint32_t i = 0; i < g_ft.count; i++) if (g_ent[i].data_off < first) first = g_ent[i].data_off;
        for (uint32_t i = 0; i < g_ft.count; i++) if (g_ent[i].name_off < first) first = g_ent[i].name_off;
        if (first == (uint64_t)-1 || first > MAX_ZIP) { free(repl[0]); free(repl[1]); return FALSE; }
        prefix = patched_prefix(version, (DWORD)first, &prefix_size);
        if (!prefix) { free(repl[0]); free(repl[1]); return FALSE; }
        upd_file_log("update: launcher prefix kept, PE version resource set to %s", version);
    }

    char neu[MAX_PATH], old[MAX_PATH];
    snprintf(neu, sizeof neu, "%s.gta2online-new", g_self);
    snprintf(old, sizeof old, "%s.%lu.gta2online-old", g_self, GetCurrentProcessId());
    HANDLE out = CreateFileA(neu, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) {
        upd_file_log("update: cannot write %s (error %lu): the update runs from the cache", neu, GetLastError());
        free(prefix); free(repl[0]); free(repl[1]); return FALSE;
    }
    BOOL ok = TRUE;
    uint64_t pos = 0;
    const DWORD BUF = 1u << 20;
    uint8_t *buf = malloc(BUF);
    #define PUT(p, n) do { DWORD w_ = 0; if (ok && !(WriteFile(out, (p), (n), &w_, NULL) && w_ == (n))) ok = FALSE; pos += (n); } while (0)
    #define COPY(off, n) do { uint64_t o_ = (off), left_ = (n); while (ok && left_) { DWORD k_ = left_ > BUF ? BUF : (DWORD)left_; \
        if (!read_at(o_, buf, k_)) { ok = FALSE; break; } PUT(buf, k_); o_ += k_; left_ -= k_; } } while (0)
    ok = buf != NULL;
    PUT(prefix, prefix_size);                                  /* the launcher prefix */
    pak_entry *ne = malloc(g_ft.count * sizeof *ne);
    if (!ne) ok = FALSE;
    for (uint32_t i = 0; ok && i < g_ft.count; i++) {          /* the files, two of them new */
        ne[i] = g_ent[i];
        ne[i].data_off = pos;
        int r = !_stricmp(g_name[i], names[0]) ? 0 : !_stricmp(g_name[i], names[1]) ? 1 : -1;
        if (r >= 0 && repl[r]) { PUT(repl[r], repl_size[r]); ne[i].data_size = ne[i].size = repl_size[r]; }
        else COPY(g_ent[i].data_off, g_ent[i].size);
    }
    for (uint32_t i = 0; ok && i < g_ft.count; i++) {          /* names */
        ne[i].name_off = (uint32_t)pos;
        PUT(g_name[i], g_ent[i].name_len);
    }
    pak_footer ft = g_ft;
    ft.entries = pos;
    if (ok) PUT(ne, g_ft.count * sizeof *ne);
    if (ok) PUT(&ft, sizeof ft);
    #undef PUT
    #undef COPY
    if (ok && !FlushFileBuffers(out)) ok = FALSE;
    CloseHandle(out);
    free(buf); free(ne); free(prefix); free(repl[0]); free(repl[1]);
    if (ok) {                                                  /* read back: footer, table and the new DLL */
        HANDLE in = CreateFileA(neu, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        ok = in != INVALID_HANDLE_VALUE;
        if (ok) {
            LARGE_INTEGER sz; pak_footer f2; DWORD got = 0;
            OVERLAPPED ov = { 0 };
            ok = GetFileSizeEx(in, &sz) && (uint64_t)sz.QuadPart == pos;
            uint64_t at = pos - sizeof f2; ov.Offset = (DWORD)at; ov.OffsetHigh = (DWORD)(at >> 32);
            ok = ok && ReadFile(in, &f2, sizeof f2, &got, &ov) && got == sizeof f2 && !memcmp(f2.magic, PAK_MAGIC, 8) && f2.count == g_ft.count;
            pak_entry *e2 = ok ? malloc(f2.count * sizeof *e2) : NULL;
            ov.Offset = (DWORD)f2.entries; ov.OffsetHigh = (DWORD)(f2.entries >> 32);
            ok = ok && e2 && ReadFile(in, e2, f2.count * sizeof *e2, &got, &ov) && got == f2.count * sizeof *e2;
            for (uint32_t i = 0; ok && i < f2.count; i++) {
                if (e2[i].data_off + e2[i].size > f2.entries || e2[i].name_len != g_ent[i].name_len) ok = FALSE;
                else if (!_stricmp(g_name[i], "dplayx.dll")) {
                    uint8_t *d = malloc(e2[i].size ? e2[i].size : 1);
                    ov.Offset = (DWORD)e2[i].data_off; ov.OffsetHigh = (DWORD)(e2[i].data_off >> 32);
                    ok = d && ReadFile(in, d, e2[i].size, &got, &ov) && got == e2[i].size && upd_dll_bytes_ok(d, e2[i].size, version);
                    free(d);
                }
            }
            free(e2);
            CloseHandle(in);
        }
        if (!ok) SetLastError(ERROR_INVALID_DATA);
    }
    if (!ok) { upd_file_log("update: writing %s failed (error %lu): the update runs from the cache", neu, GetLastError()); DeleteFileA(neu); return FALSE; }
    if (!MoveFileExA(g_self, old, 0)) {
        upd_file_log("update: cannot rename %s (error %lu): the update runs from the cache", g_self, GetLastError());
        DeleteFileA(neu); return FALSE;
    }
    if (!MoveFileExA(neu, g_self, 0)) {
        upd_file_log("update: cannot put the new exe in place (error %lu): the update runs from the cache", GetLastError());
        MoveFileExA(old, g_self, 0); DeleteFileA(neu); return FALSE;
    }
    SetFileAttributesA(old, FILE_ATTRIBUTE_HIDDEN);
    upd_file_log("update: %s is now gta2-online %s", g_self, version);
    return TRUE;
}

/* GTA2.exe.<pid>.gta2online-old left by earlier updates (in use while that launcher still ran) */
static void delete_old_exes(void)
{
    char pat[MAX_PATH], dir[MAX_PATH];
    snprintf(dir, sizeof dir, "%s", g_self);
    char *slash = strrchr(dir, '\\'); if (!slash) return; *slash = 0;
    snprintf(pat, sizeof pat, "%s.*.gta2online-old", g_self);
    WIN32_FIND_DATAA fd; HANDLE f = FindFirstFileA(pat, &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", dir, fd.cFileName);
        SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL);
        if (!DeleteFileA(p)) SetFileAttributesA(p, FILE_ATTRIBUTE_HIDDEN);
    } while (FindNextFileA(f, &fd));
    FindClose(f);
    char neu[MAX_PATH]; snprintf(neu, sizeof neu, "%s.gta2online-new", g_self); DeleteFileA(neu);   /* cut off */
}

static void close_pak(void)
{
    CloseHandle(g_pak);
    for (uint32_t i = 0; i < g_ft.count; i++) free(g_name[i]);
    free(g_name); free(g_ent);
    g_name = NULL; g_ent = NULL;
}

/* puts the kept version's files over the run folder's; FALSE leaves (or puts back) the exe's own */
static BOOL apply_update(const char *version)
{
    static const char *names[] = { "dplayx.dll", "steam_api.dll" };
    for (int i = 0; i < 2; i++) {
        char from[MAX_PATH], to[MAX_PATH];
        snprintf(from, sizeof from, "%s\\%s\\%s", g_upd_root, version, names[i]);
        snprintf(to, sizeof to, "%s\\%s", g_run, names[i]);
        if (GetFileAttributesA(from) == INVALID_FILE_ATTRIBUTES) continue;
        if (!CopyFileA(from, to, FALSE)) {
            upd_file_log("update: cannot copy %s into %s (error %lu)", from, g_run, GetLastError());
            for (uint32_t k = 0; k < g_ft.count; k++)        /* the exe's own files back */
                if (!_stricmp(g_name[k], "dplayx.dll") || !_stricmp(g_name[k], "steam_api.dll")) {
                    char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", g_run, g_name[k]); extract(k, p);
                }
            return FALSE;
        }
    }
    upd_file_log("update: running gta2-online %s (this exe has %s)", version, g_own_ver);
    return TRUE;
}

/* "--update-only": the self-update has run; say how it went (exit code and update.log) and exit */
static void update_only_exit(const char *use, BOOL rewritten)
{
    int code; char why[160];
    if (!strncmp(g_upd_status, "Off", 3)) { code = 2; snprintf(why, sizeof why, "updates are off%s", g_upd_status + 3); }
    else if (rewritten) { code = 0; snprintf(why, sizeof why, "updated, GTA2.exe is now %s", g_own_ver); }
    else if (use[0]) { code = 0; snprintf(why, sizeof why, "updated to %s (kept in update\\%s, applied at every start)", use, use); }
    else if (g_fetch_result == UPD_CURRENT) { code = 0; snprintf(why, sizeof why, "up to date (%s)", g_own_ver); }
    else { code = 1; snprintf(why, sizeof why, "update failed: %s", g_fetch_result == UPD_OFFLINE ? "no answer from GitHub" : "see the lines above"); }
    if (!g_upd_logf && g_upd_root[0]) {          /* updates off: the log was not opened */
        CreateDirectoryA(g_upd_root, NULL);
        char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\update.log", g_upd_root);
        g_upd_logf = fopen(p, "a");
    }
    upd_file_log("update-only: exit %d (%s)", code, why);
    if (g_upd_logf) fclose(g_upd_logf);
    ExitProcess((UINT)code);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    (void)inst; (void)prev; (void)show;
    g_update_only = take_switch(cmd, "--update-only");
    GetModuleFileNameA(NULL, g_self, sizeof g_self);
    open_pak();

    char docs[MAX_PATH];
    if (SHGetFolderPathA(NULL, CSIDL_PERSONAL | CSIDL_FLAG_CREATE, NULL, 0, docs) != S_OK) die("Cannot find the Documents folder.");
    snprintf(g_saves, sizeof g_saves, "%s\\My Games\\GTA2", docs);
    char given[MAX_PATH] = "";                  /* GTA2_SAVES set already: that folder (test runs) */
    if (GetEnvironmentVariableA("GTA2_SAVES", given, sizeof given) && given[0]) snprintf(g_saves, sizeof g_saves, "%s", given);
    char probe[MAX_PATH]; snprintf(probe, sizeof probe, "%s\\player\\x", g_saves); mkdirs(probe);

    own_version();
    delete_old_exes();
    char use[32];
    self_update(use);
    BOOL rewritten = FALSE;
    if (use[0]) {                               /* GTA2.exe itself becomes the new version */
        HWND wnd = show_updating(use);
        MSG m; while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
        BOOL done = !env_is("GTA2_UPDATE_INPLACE", "0") && rewrite_exe(use);
        if (wnd) DestroyWindow(wnd);
        if (done) {
            rewritten = TRUE;
            close_pak();
            open_pak();
            own_version();
            use[0] = 0;                         /* nothing to put over the run folder: the exe has it */
        }
    }
    if (g_update_only) update_only_exit(use, rewritten);

    char temp[MAX_PATH]; GetTempPathA(sizeof temp, temp);
    char tv[4];
    if (GetEnvironmentVariableA("GTA2_TEST", tv, sizeof tv) && tv[0] == '1') g_runname = "GTA2-test-run";
    clean_old_runs(temp);
    /* Always the same folder, so Windows Firewall remembers its permission for gta2.exe (LAN games): it
     * goes by program path. A second GTA2 at the same time gets its own folder, and so does a start while
     * something still runs from (or holds files in) the usual one: 2026-12-06 a hung GTA2 Manager (closed by
     * Windows, its error-report copy kept the DLLs mapped) made every later start fail with "Cannot write
     * ...\GTA2-run\d3dimm.dll (error 32)" although no launcher held the lock any more. */
    char lock[MAX_PATH]; snprintf(lock, sizeof lock, "%s%s.lock", temp, g_runname);
    HANDLE held = CreateFileA(lock, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    char fixed[MAX_PATH]; snprintf(fixed, sizeof fixed, "%s%s", temp, g_runname);
    BOOL ok = FALSE;
    if (held != INVALID_HANDLE_VALUE && !running_from(fixed)) {
        snprintf(g_run, sizeof g_run, "%s", fixed);
        ok = fill_run(g_run);
    }
    if (!ok) {
        snprintf(g_run, sizeof g_run, "%s%s-%lu", temp, g_runname, GetCurrentProcessId());
        if (!fill_run(g_run)) { delete_tree(g_run); die("Cannot write %s (error %lu).", g_fill_file, g_fill_err); }
    }
    if (use[0] && !apply_update(use)) snprintf(g_upd_status, sizeof g_upd_status, "On (could not apply %s)", use);
    CloseHandle(g_pak);
    if (g_upd_logf && !g_worker_alive) { fclose(g_upd_logf); g_upd_logf = NULL; }

    SetEnvironmentVariableA("GTA2_PAK", g_self);
    SetEnvironmentVariableA("GTA2_UPDATE_STATUS", g_upd_status);   /* GTA2 Manager shows it (mod/dplay/update.c) */
    SetEnvironmentVariableA("GTA2_SAVES", g_saves);

    /* no arguments: GTA2 Manager (settings, play, network game); with arguments: gta2.exe itself */
    while (cmd && *cmd == ' ') cmd++;
    const char *prog = cmd && *cmd ? "gta2.exe" : "gta2 manager.exe";
    char exe[MAX_PATH], line[MAX_PATH * 2];
    snprintf(exe, sizeof exe, "%s\\%s", g_run, prog);
    snprintf(line, sizeof line, "\"%s\" %s", exe, cmd ? cmd : "");

    /* GTA2 Manager starts gta2.exe and may exit before it: wait for every process of the game (job) */
    HANDLE job = CreateJobObjectA(NULL, NULL);
    HANDLE port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT acp = { job, port };
    BOOL use_job = job && port && SetInformationJobObject(job, JobObjectAssociateCompletionPortInformation, &acp, sizeof acp);
    /* ending this launcher (it is "GTA2.exe" in Task Manager too) ends the game with it: no GTA2 left running
     * from the run folder without a launcher to wait for it and clean up */
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim = { 0 };
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (use_job) SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim);

    STARTUPINFOA si; GetStartupInfoA(&si);       /* keeps the show state the launcher was started with */
    si.cb = sizeof si; si.lpReserved = NULL; si.lpDesktop = NULL; si.lpTitle = NULL; si.cbReserved2 = 0; si.lpReserved2 = NULL;
    si.dwFlags &= STARTF_USESHOWWINDOW;
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(exe, line, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, g_run, &si, &pi)) {
        DWORD err = GetLastError(); delete_tree(g_run);
        die("Could not start the game (error %lu).", err);
    }
    if (use_job && !AssignProcessToJobObject(job, pi.hProcess)) use_job = FALSE;
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    if (use_job) {
        DWORD msg; ULONG_PTR key; LPOVERLAPPED ov;
        while (GetQueuedCompletionStatus(port, &msg, &key, &ov, INFINITE) && msg != JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO) { }
    } else WaitForSingleObject(pi.hProcess, INFINITE);
    CloseHandle(pi.hProcess);
    /* GTA2 Manager's "Install update" (mod/dplay/update.c) leaves this file: start again, with the update */
    char restart[MAX_PATH]; snprintf(restart, sizeof restart, "%s\\gta2-restart", g_run);
    BOOL again = GetFileAttributesA(restart) != INVALID_FILE_ATTRIBUTES;
    for (int k = 0; k < 20; k++) {              /* files may stay locked for a moment after exit */
        delete_tree(g_run);
        if (GetFileAttributesA(g_run) == INVALID_FILE_ATTRIBUTES) break;
        Sleep(250);
    }
    if (again) {
        if (held != INVALID_HANDLE_VALUE) CloseHandle(held);   /* the new launcher takes the usual run folder */
        SetEnvironmentVariableA("GTA2_PAK", NULL);
        SetEnvironmentVariableA("GTA2_UPDATE_STATUS", NULL);
        if (!given[0]) SetEnvironmentVariableA("GTA2_SAVES", NULL);
        char self_line[MAX_PATH * 2];
        snprintf(self_line, sizeof self_line, "\"%s\" %s", g_self, cmd ? cmd : "");
        STARTUPINFOA si2 = { sizeof si2 };
        PROCESS_INFORMATION p2;
        if (CreateProcessA(g_self, self_line, NULL, NULL, FALSE, 0, NULL, NULL, &si2, &p2)) { CloseHandle(p2.hThread); CloseHandle(p2.hProcess); }
        else die("Could not start GTA2 again for the update (error %lu). Start GTA2.exe yourself.", GetLastError());
    }
    return 0;
}
