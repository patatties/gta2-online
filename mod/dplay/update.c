/* Self-update of the public mod (gta2-online-<version>.zip installed into the player's own GTA2 folder).
 *
 * At start, one process asks our signed update list, else GitHub, for the latest release of patatties/gta2-online (updatelist.h), in a background thread
 * (the game and GTA2 Manager never wait for it). A newer release's zip is downloaded and checked:
 *   - the SHA-256 digest of the asset, when the list or GitHub gives one
 *   - every zip entry's CRC-32
 *   - its dplayx.dll is a 32-bit DLL that carries the marker "GTA2ONLINE-VERSION=<the release's version>"
 * Then the files of the zip that differ from ours are written as <name>.gta2online-new and swapped in. A
 * loaded DLL cannot be overwritten but can be renamed, so the current one becomes
 * <name>.<pid>.gta2online-old (deleted at a later start). The new version runs from the next start on;
 * GTA2 Manager shows "next start: <version>" next to its version label.
 *
 * Who checks: GTA2 Manager; gta2.exe only when it was not started by GTA2 Manager (GTA2_UPDATE_CHECKED is
 * inherited). A lock file keeps two processes from updating at once.
 * Never in test mode (GTA2_TEST=1), with GTA2_NOUPDATE=1, or when a file named "no-update" is in the game folder.
 *
 * The one-file GTA2.exe updates itself in its launcher, before the game starts (mod/launcher/launcher.c), and
 * passes its outcome in GTA2_UPDATE_STATUS. While GTA2 Manager stays open, it looks again every 15 minutes
 * (first after 1 minute when the launcher got no answer) and keeps a newer version in the launcher's cache.
 *
 * Both: GTA2 Manager always has an update button at the bottom left: "Check for updates" / "Up to date" (look
 * now, and install what is found), "Checking...", "Updates off", or "Install update <version>" when GitHub has a
 * newer one. Pressed, it downloads with a progress bar in its place (0-100%), then GTA2 Manager closes and the
 * new version starts (the one-file GTA2.exe rewrites itself with it first: mod/launcher/launcher.c). It closes GTA2 Manager and starts it again with that version (the one-file exe: its launcher sees
 * the file "gta2-restart" in the run folder, starts itself again and applies the update). A running game is
 * never updated: only GTA2 Manager offers it, and GTA2 is not running then.
 * Tests: with GTA2_TEST=1, GTA2_UPDATE_URL=<url of a "latest release" JSON> (http allowed) points the check
 * at a local server instead of GitHub.
 */
#include "gta2online.h"
#include "updcore.h"
#include <stdio.h>
#include <string.h>

/* found in the new dplayx.dll before it is installed: proves the download is our DLL of that version */
__attribute__((used)) const char g_version_marker[] = "GTA2ONLINE-VERSION=" GTA2_VERSION;

/* the "latest" release; the one-file GTA2.exe reads the release list instead (mod/launcher/launcher.c) */
#define UPDATE_API UPD_REPO_API "/latest"

static char g_status[96] = "Off";
static char g_ready[32];                 /* version installed for the next start (folder) or kept in the cache (GTA2.exe) */
static BOOL g_test, g_single;
static volatile LONG g_checking;         /* a check runs (start, button or the 15-minute look) */
static BOOL g_checked_none;              /* the last check found nothing newer */
static void (*g_check_progress)(DWORD, DWORD);   /* check() from the button: its download's progress */

void update_status(char *out, size_t cap)
{
    if (g_ready[0]) snprintf(out, cap, "%s ready: Install update", g_ready);
    else lstrcpynA(out, g_status, (int)cap);
}
const char *update_ready(void) { return g_ready[0] ? g_ready : NULL; }
BOOL update_on(void) { return g_ready[0] || !strncmp(g_status, "On", 2); }

/* ---------------------------------------------------------------- helpers */

static void path_in_game(char *out, size_t cap, const char *name) { snprintf(out, cap, "%s\\%s", g_game_dir, name); }

static BOOL env_is(const char *name, const char *val)
{
    char v[16];
    DWORD n = GetEnvironmentVariableA(name, v, sizeof v);
    return n && n < sizeof v && !strcmp(v, val);
}


/* ---------------------------------------------------------------- files */

static BOOL same_as_file(const char *path, const ZFile *f)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    BOOL same = FALSE;
    DWORD size = GetFileSize(h, NULL), got = 0;
    if (size == f->size) {
        BYTE *b = malloc(size ? size : 1);
        same = b && ReadFile(h, b, size, &got, NULL) && got == size && !memcmp(b, f->data, size);
        free(b);
    }
    CloseHandle(h);
    return same;
}

static BOOL write_file(const char *path, const BYTE *data, DWORD n)
{
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    DWORD w = 0;
    BOOL ok = WriteFile(h, data, n, &w, NULL) && w == n && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) DeleteFileA(path);
    return ok;
}

static void delete_matching(const char *pattern)   /* in the game folder; files in use stay */
{
    char p[MAX_PATH];
    WIN32_FIND_DATAA fd;
    path_in_game(p, sizeof p, pattern);
    HANDLE f = FindFirstFileA(p, &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        path_in_game(p, sizeof p, fd.cFileName);
        if (DeleteFileA(p)) gl_log("update: removed %s", fd.cFileName);
    } while (FindNextFileA(f, &fd));
    FindClose(f);
}

/* writes all changed files as .gta2online-new, then swaps them in; on any failure everything is put back */
static BOOL install(ZFile *files, int nf)
{
    char target[MAX_PATH], neu[MAX_PATH], old[MAX_PATH];
    int todo[MAX_FILES], nt = 0, done = 0;
    BOOL had[MAX_FILES] = { 0 };
    for (int i = 0; i < nf; i++) {
        path_in_game(target, sizeof target, files[i].name);
        if (same_as_file(target, &files[i])) continue;
        snprintf(neu, sizeof neu, "%s.gta2online-new", target);
        if (!write_file(neu, files[i].data, files[i].size)) {
            gl_log("update: cannot write %s (error %lu)", neu, GetLastError());
            for (int k = 0; k < nt; k++) { path_in_game(target, sizeof target, files[todo[k]].name); snprintf(neu, sizeof neu, "%s.gta2online-new", target); DeleteFileA(neu); }
            return FALSE;
        }
        todo[nt++] = i;
    }
    for (; done < nt; done++) {
        ZFile *f = &files[todo[done]];
        path_in_game(target, sizeof target, f->name);
        snprintf(neu, sizeof neu, "%s.gta2online-new", target);
        snprintf(old, sizeof old, "%s.%lu.gta2online-old", target, GetCurrentProcessId());
        had[done] = GetFileAttributesA(target) != INVALID_FILE_ATTRIBUTES;
        if (had[done] && !MoveFileExA(target, old, MOVEFILE_REPLACE_EXISTING)) break;
        if (!MoveFileExA(neu, target, MOVEFILE_REPLACE_EXISTING)) {
            if (had[done]) MoveFileExA(old, target, MOVEFILE_REPLACE_EXISTING);
            break;
        }
        gl_log("update: replaced %s", f->name);
    }
    if (done == nt) return TRUE;
    gl_log("update: could not swap in %s (error %lu), putting everything back", files[todo[done]].name, GetLastError());
    for (int k = done - 1; k >= 0; k--) {
        path_in_game(target, sizeof target, files[todo[k]].name);
        snprintf(old, sizeof old, "%s.%lu.gta2online-old", target, GetCurrentProcessId());
        if (had[k]) MoveFileExA(old, target, MOVEFILE_REPLACE_EXISTING); else DeleteFileA(target);
    }
    for (int k = 0; k < nt; k++) { path_in_game(target, sizeof target, files[todo[k]].name); snprintf(neu, sizeof neu, "%s.gta2online-new", target); DeleteFileA(neu); }
    return FALSE;
}

/* ---------------------------------------------------------------- the check */

static void check(void)
{
    char api[1024] = UPDATE_API, version[32];
    if (g_test) GetEnvironmentVariableA("GTA2_UPDATE_URL", api, sizeof api);
    upd_log = gl_log;
    upd_allow_http = g_test;
    lstrcpynA(upd_list_dir, g_game_dir, sizeof upd_list_dir);

    ZFile files[MAX_FILES];
    int nf = 0, r = upd_fetch(api, GTA2_VERSION, version, files, &nf, FALSE, NULL, g_check_progress);
    if (r == UPD_OFFLINE) { lstrcpynA(g_status, "On (no answer)", sizeof g_status); return; }
    if (r == UPD_CURRENT) { lstrcpynA(g_status, "On (up to date)", sizeof g_status); return; }
    if (r != UPD_GOT) return;
    if (install(files, nf)) {
        lstrcpynA(g_ready, version, sizeof g_ready);
        gl_log("update: version %s installed, it runs from the next start", version);
        managerui_update_notice();
    }
    for (int i = 0; i < nf; i++) free(files[i].data);
}

static DWORD WINAPI update_thread(void *arg)
{
    (void)arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    char lockp[MAX_PATH];
    path_in_game(lockp, sizeof lockp, "gta2-online-update.lock");
    HANDLE lock = CreateFileA(lockp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (lock == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (e == ERROR_SHARING_VIOLATION) gl_log("update: another process is checking");
        else gl_log("update: cannot write in the game folder (error %lu), no update", e);
        lstrcpynA(g_status, e == ERROR_SHARING_VIOLATION ? "On" : "Off (folder not writable)", sizeof g_status);
        return 0;
    }
    delete_matching("*.gta2online-new");     /* left by an update that was cut off */
    InterlockedExchange(&g_checking, 1);
    check();
    g_checked_none = !g_ready[0] && strstr(g_status, "up to date") != NULL;
    InterlockedExchange(&g_checking, 0);
    managerui_update_notice();
    CloseHandle(lock);
    return 0;
}

/* ---------------------------------------------------------------- the one-file GTA2.exe, while GTA2 Manager is open */

static void single_setup(char root[MAX_PATH], char api[1024])
{
    snprintf(root, MAX_PATH, "%s\\update", vfs_saves_dir());
    lstrcpynA(api, UPD_REPO_API "?per_page=20", 1024);
    if (g_test) GetEnvironmentVariableA("GTA2_UPDATE_URL", api, 1024);
    upd_log = gl_log;
    upd_allow_http = g_test;
    lstrcpynA(upd_list_dir, root, sizeof upd_list_dir);
}

static char g_avail[32];                 /* a newer version GitHub has (not downloaded yet) */
static volatile LONG g_progress = -1;    /* download in percent while "Install update" downloads, else -1 */

static BOOL look_only(const char *version) { (void)version; return FALSE; }

static void on_progress(DWORD done, DWORD total)
{
    int pct = total ? (int)((unsigned long long)done * 100 / total) : 0;
    if (pct > 100) pct = 100;
    if (pct == g_progress) return;
    InterlockedExchange(&g_progress, pct);
    managerui_update_progress(pct);
}

/* one look for the one-file GTA2.exe (no download): a newer version kept already, or one on GitHub */
static void single_look(void)
{
    char root[MAX_PATH], api[1024], version[32];
    single_setup(root, api);
    if (upd_cache_best(root, GTA2_VERSION, version)) {     /* an earlier download (or another GTA2.exe) kept it */
        lstrcpynA(g_ready, version, sizeof g_ready);
        gl_log("update: version %s is ready, GTA2 Manager offers \"Install update\"", version);
        return;
    }
    ZFile files[MAX_FILES];
    int nf = 0, r = upd_fetch(api, GTA2_VERSION, version, files, &nf, TRUE, look_only, NULL);
    g_checked_none = r == UPD_CURRENT;
    if (r == UPD_FOUND) {
        lstrcpynA(g_avail, version, sizeof g_avail);
        gl_log("update: version %s is available, GTA2 Manager offers \"Install update\"", version);
    }
}

/* the one-file GTA2.exe: download the newest version into the launcher's cache (progress in the button) */
static void single_download(void)
{
    char root[MAX_PATH], api[1024], version[32];
    single_setup(root, api);
    if (upd_cache_best(root, GTA2_VERSION, version)) { lstrcpynA(g_ready, version, sizeof g_ready); return; }
    ZFile files[MAX_FILES];
    int nf = 0, r = upd_fetch(api, GTA2_VERSION, version, files, &nf, TRUE, NULL, on_progress);
    g_checked_none = r == UPD_CURRENT;
    if (r == UPD_GOT) {
        if (upd_cache_store(root, version, files, nf, NULL)) lstrcpynA(g_ready, version, sizeof g_ready);
        for (int i = 0; i < nf; i++) free(files[i].data);
    }
}

static DWORD WINAPI single_thread(void *arg)
{
    (void)arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    DWORD wait = strstr(g_status, "no answer") || strstr(g_status, "failed") ? 60000 : 15 * 60000;
    char t[16];
    if (g_test && GetEnvironmentVariableA("GTA2_TEST_UPDATE_WAIT", t, sizeof t)) wait = strtoul(t, NULL, 10);
    for (;;) {
        Sleep(wait);
        wait = 15 * 60000;
        if (g_ready[0] || g_avail[0]) return 0;            /* the button found one meanwhile */
        if (InterlockedCompareExchange(&g_checking, 1, 0)) continue;
        managerui_update_notice();
        single_look();
        InterlockedExchange(&g_checking, 0);
        managerui_update_notice();
        if (g_ready[0] || g_avail[0]) return 0;
    }
}

/* the button pressed: download (progress bar), then GTA2 Manager closes and the new version starts */
static DWORD WINAPI button_thread(void *arg)
{
    (void)arg;
    if (!g_ready[0]) {
        if (g_single) single_download();
        else {
            char lockp[MAX_PATH];
            path_in_game(lockp, sizeof lockp, "gta2-online-update.lock");
            HANDLE lock = CreateFileA(lockp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, NULL);
            if (lock != INVALID_HANDLE_VALUE) {
                g_check_progress = on_progress;
                check();
                g_check_progress = NULL;
                g_checked_none = !g_ready[0] && strstr(g_status, "up to date") != NULL;
                CloseHandle(lock);
            }
        }
    }
    InterlockedExchange(&g_progress, -1);
    if (g_ready[0] && update_install_now()) {
        managerui_update_close();                          /* GTA2 Manager closes; the new version starts */
        return 0;
    }
    if (g_ready[0]) gl_log("update: could not start the new version");
    else if (g_avail[0]) { gl_log("update: download of %s failed", g_avail); }
    InterlockedExchange(&g_checking, 0);
    managerui_update_notice();
    return 0;
}

/* the text of GTA2 Manager's update button */
void update_button_text(char *out, size_t cap)
{
    if (g_progress >= 0) snprintf(out, cap, "Downloading %ld%%", g_progress);
    else if (g_ready[0]) snprintf(out, cap, "Install update %s", g_ready);
    else if (g_checking) lstrcpynA(out, "Checking...", (int)cap);
    else if (g_avail[0]) snprintf(out, cap, "Install update %s", g_avail);
    else if (strncmp(g_status, "On", 2)) lstrcpynA(out, "Updates off", (int)cap);
    else if (g_checked_none) lstrcpynA(out, "Up to date", (int)cap);
    else lstrcpynA(out, "Check for updates", (int)cap);
}

/* the button: looks for, downloads (progress) and starts the newest version in its own thread; FALSE when
 * nothing starts (switched off, or already busy) */
BOOL update_button_pressed(void)
{
    if (strncmp(g_status, "On", 2) && !g_ready[0]) return FALSE;   /* switched off (no-update file, test mode, ...) */
    if (InterlockedCompareExchange(&g_checking, 1, 0)) return FALSE;
    gl_log("update: update button pressed (%s)", g_ready[0] ? g_ready : g_avail[0] ? g_avail : "look now");
    HANDLE t = CreateThread(NULL, 0, button_thread, NULL, 0, NULL);
    if (t) CloseHandle(t); else { InterlockedExchange(&g_checking, 0); return FALSE; }
    return TRUE;
}

/* GTA2 Manager's "Install update" button: start again with the new version. TRUE: GTA2 Manager should close. */
BOOL update_install_now(void)
{
    if (!g_ready[0]) return FALSE;
    if (g_single) {
        /* our launcher waits for GTA2 Manager to end; this file makes it start itself again (it then applies
         * the kept version) instead of only cleaning up */
        char p[MAX_PATH];
        snprintf(p, sizeof p, "%s\\gta2-restart", g_game_dir);
        HANDLE h = CreateFileA(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) { gl_log("update: cannot write %s (error %lu)", p, GetLastError()); return FALSE; }
        CloseHandle(h);
        gl_log("update: Install update %s: GTA2.exe starts again", g_ready);
        return TRUE;
    }
    char exe[MAX_PATH], line[MAX_PATH + 4];
    path_in_game(exe, sizeof exe, "gta2 manager.exe");
    snprintf(line, sizeof line, "\"%s\"", exe);
    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(exe, line, NULL, NULL, FALSE, 0, NULL, g_game_dir, &si, &pi)) {
        gl_log("update: cannot start %s again (error %lu)", exe, GetLastError());
        return FALSE;
    }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    gl_log("update: Install update %s: GTA2 Manager starts again", g_ready);
    return TRUE;
}

/* DllMain: decides whether this process checks (the check itself runs in its own thread) */
void update_init(void)
{
    g_test = env_is("GTA2_TEST", "1");
    if (vfs_saves_dir() || GetEnvironmentVariableA("GTA2_PAK", NULL, 0)) {
        g_single = TRUE;
        if (!GetEnvironmentVariableA("GTA2_UPDATE_STATUS", g_status, sizeof g_status))   /* the launcher's outcome */
            lstrcpynA(g_status, "Off (GTA2.exe without updater)", sizeof g_status);
        gl_log("update: GTA2.exe: %s", g_status);
        g_checked_none = strstr(g_status, "up to date") || strstr(g_status, "updated to");   /* the launcher just looked */
        char exe[MAX_PATH];
        GetModuleFileNameA(NULL, exe, sizeof exe);
        const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
        if (!_stricmp(base, "gta2 manager.exe") && !strncmp(g_status, "On", 2) && vfs_saves_dir()) {
            HANDLE t = CreateThread(NULL, 0, single_thread, NULL, 0, NULL);
            if (t) CloseHandle(t);
        }
        return;
    }
    delete_matching("*.gta2online-old");     /* replaced by an earlier update; still loaded ones stay */

    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    BOOL manager = !_stricmp(base, "gta2 manager.exe");
    if (!manager && _stricmp(base, "gta2.exe")) return;

    char p[MAX_PATH];
    path_in_game(p, sizeof p, "no-update");
    if (env_is("GTA2_NOUPDATE", "1")) lstrcpynA(g_status, "Off (GTA2_NOUPDATE=1)", sizeof g_status);
    else if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) lstrcpynA(g_status, "Off (no-update file)", sizeof g_status);
    else if (g_test && !GetEnvironmentVariableA("GTA2_UPDATE_URL", NULL, 0)) lstrcpynA(g_status, "Off (test mode)", sizeof g_status);
    else if (!manager && GetEnvironmentVariableA("GTA2_UPDATE_CHECKED", NULL, 0)) lstrcpynA(g_status, "On (checked by GTA2 Manager)", sizeof g_status);
    else {
        lstrcpynA(g_status, "On (checking)", sizeof g_status);
        SetEnvironmentVariableA("GTA2_UPDATE_CHECKED", "1");   /* the gta2.exe GTA2 Manager starts does not check again */
        HANDLE t = CreateThread(NULL, 0, update_thread, NULL, 0, NULL);
        if (t) CloseHandle(t);
        return;
    }
    gl_log("update: %s", g_status);
}
