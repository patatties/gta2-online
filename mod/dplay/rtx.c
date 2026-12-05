/* Optional RTX path tracing: NVIDIA RTX Remix (Remix Plus 1.5.1, x86) with the MIT-licensed
 * "GTA2 RTX Remix Upgraded" mod 1.3 (github.com/kirmm3la/gta2-rtx-remix-upgraded, based on
 * github.com/gebdag/gta2-rtx-remix). Single exe (GTA2.exe) only; switched on in GTA2 Manager > Video.
 *
 * Files: nothing of NVIDIA's or the mod's is in this repository or in GTA2.exe. On first use GTA2 Manager
 * downloads the two release zips from GitHub (exact URLs, sizes and SHA-256 pinned below; ~780 MB),
 * unpacks them with Windows' own tar.exe into a new folder and moves that to Documents\My Games\GTA2\rtx
 * (follows GTA2_SAVES, so test runs never touch the real Documents folder). Only the documented parts
 * are unpacked: Remix's d3d9.dll + .trex\ (bridge, no debug symbols, no launcher) and the mod's
 * gta2dx9*.dll / *.ini / rtx.conf / gta2dx9_hd\ / rtx-remix\ (+ gta2dx9_voice\ for the voices). The mod's
 * copies under Rockstar's names (d3ddll.dll, Dmavideo.dll, DMAGlide.dll) and its .reg files are left out.
 *
 * Running: the mod and Remix find everything beside gta2.exe (GetModuleFileName(NULL), the DLL search
 * order, the working folder). So with RTX on, gta2.exe started from the temporary run folder copies the
 * programs into the RTX folder and starts itself again there (rtx_relaunch, from DllMain, before anything
 * else happens); vfs.c still reads the game data from GTA2.exe and writes saves/settings to
 * Documents\My Games\GTA2. In that process (rtx_init):
 *   - registry values served for this process only (portreg overrides, never written): rendername =
 *     gta2dx9.dll, videoname = gta2dx9_vid.dll, lighting = 1; in single player also max_frame_rate =
 *     min_frame_rate = 0 (the mod paces frames itself). GTA2 Manager never sees them, so changing the
 *     resolution cannot reset them, and RTX off is exactly the normal renderer;
 *   - fps.c (interpolation), the Bink movie fixes of bink.c and zoom.c's Hor+ part are off (the mod has
 *     its own frame cap, intro handling and widescreen framing); the wheel zoom stays;
 *   - network games are lockstep: every setting of the mod that changes the simulation is forced neutral,
 *     so RTX and normal players stay in sync: spawn_offscreen, blood (a debug flag), gibs, auto-save after
 *     a payout and the frame cap (GTA2's own 30 fps pacing stays on); its F4 panel is closed there;
 *   - "RTX voices" in GTA2 Manager decides [voice] enabled.
 * Test mode (GTA2_TEST=1): the mod's window is small, at the test position, never topmost, never takes
 * the focus, the mouse or the keyboard.
 */
#include "gta2online.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <wininet.h>
#include <bcrypt.h>

typedef struct { const char *what, *file, *url; ULONGLONG size; const char *sha256; } Package;
static const Package g_remix = {
    "RTX Remix (Remix Plus 1.5.1)", "Remix_Plus_v1.5.1_x86_games_release.zip",
    "https://github.com/RemixProjGroup/dxvk-remix/releases/download/remix-plus-1.5.1/Remix_Plus_v1.5.1_x86_games_release.zip",
    325979536ull, "3124aaa937e9ffb2c7173a7c02e25f92a50b6db0a51c928b7884876de2ec8912" };
static const Package g_mod = {
    "GTA2 RTX mod 1.3", "GTA2_RTX_Upgraded_v1.3.zip",
    "https://github.com/kirmm3la/gta2-rtx-remix-upgraded/releases/download/v1.3/GTA2_RTX_Upgraded_v1.3.zip",
    493319485ull, "f28d6bc3fde50c9939d002e145c99364f350eefb8912d5ca30b280c2b58dbd20" };
#define MARKER "gta2-online-rtx.txt"      /* written last: the unpacked folder is complete */

#define G_NETGAME (*(volatile int *)0x673E2C)

static char g_dir[MAX_PATH];
static BOOL g_active, g_cmd_net, g_test;
static int g_test_x, g_test_y;

/* ---------------------------------------------------------------- small helpers */

static const char *leaf_of(const char *p)
{
    const char *a = strrchr(p, '\\'), *b = strrchr(p, '/');
    if (b > a) a = b;
    return a ? a + 1 : p;
}

static BOOL is_exe(const char *name)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    return !_stricmp(leaf_of(exe), name);
}

static BOOL exists(const char *dir, const char *rel)
{
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s\\%s", dir, rel);
    return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
}

static void delete_tree(const char *dir)
{
    char pat[MAX_PATH];
    snprintf(pat, sizeof pat, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            char p[MAX_PATH];
            snprintf(p, sizeof p, "%s\\%s", dir, fd.cFileName);
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) delete_tree(p);
            else { SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL); DeleteFileA(p); }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(dir);
}

const char *rtx_dir(void)
{
    if (!g_dir[0]) {
        const char *saves = vfs_saves_dir();
        if (!saves) return NULL;
        snprintf(g_dir, sizeof g_dir, "%s\\rtx", saves);
    }
    return g_dir;
}

/* an NVIDIA RTX card (GeForce RTX, NVIDIA RTX / Quadro RTX); user32 only, so it is safe in DllMain */
BOOL rtx_gpu(char *name, size_t cap)
{
    DISPLAY_DEVICEA dd;
    if (name && cap) name[0] = 0;
    for (DWORD i = 0; ; i++) {
        memset(&dd, 0, sizeof dd);
        dd.cb = sizeof dd;
        if (!EnumDisplayDevicesA(NULL, i, &dd, 0)) break;
        char s[sizeof dd.DeviceString + 1];
        lstrcpynA(s, dd.DeviceString, sizeof s);
        CharUpperA(s);
        if (strstr(s, "NVIDIA") && strstr(s, "RTX")) {
            if (name && cap) lstrcpynA(name, dd.DeviceString, (int)cap);
            return TRUE;
        }
        if (name && cap && !name[0]) lstrcpynA(name, dd.DeviceString, (int)cap);
    }
    return FALSE;
}

BOOL rtx_installed(void)
{
    const char *d = rtx_dir();
    return d && exists(d, MARKER) && exists(d, "d3d9.dll") && exists(d, ".trex\\NvRemixBridge.exe") &&
           exists(d, "gta2dx9.dll") && exists(d, "gta2dx9_vid.dll") && exists(d, "gta2dx9.ini");
}

BOOL rtx_voices_installed(void)
{
    const char *d = rtx_dir();
    return d && exists(d, "gta2dx9_voice\\1001.wav");
}

BOOL rtx_active(void) { return g_active; }

BOOL rtx_net_game(void) { return g_active && (g_cmd_net || G_NETGAME != 0); }

/* the command line after the program name */
static const char *cmd_args(void)
{
    const char *c = GetCommandLineA();
    if (*c == '"') { c = strchr(c + 1, '"'); c = c ? c + 1 : ""; }
    else while (*c && *c != ' ' && *c != '\t') c++;
    while (*c == ' ' || *c == '\t') c++;
    return c;
}

/* ---------------------------------------------------------------- download and unpack (GTA2 Manager) */

static void say(rtx_progress_fn fn, void *ctx, const char *fmt, ...)
{
    char s[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    if (fn) fn(ctx, s);
}

typedef struct { BCRYPT_ALG_HANDLE alg; BCRYPT_HASH_HANDLE hash; } Sha;
static BOOL sha_start(Sha *s)
{
    memset(s, 0, sizeof *s);
    return BCryptOpenAlgorithmProvider(&s->alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) == 0 &&
           BCryptCreateHash(s->alg, &s->hash, NULL, 0, NULL, 0, 0) == 0;
}
static void sha_end(Sha *s, char hex[65])
{
    BYTE d[32];
    hex[0] = 0;
    if (s->hash && BCryptFinishHash(s->hash, d, 32, 0) == 0)
        for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", d[i]);
    if (s->hash) BCryptDestroyHash(s->hash);
    if (s->alg) BCryptCloseAlgorithmProvider(s->alg, 0);
}

/* TRUE when path is exactly the pinned file */
static BOOL verify_file(const Package *pk, const char *path, rtx_progress_fn fn, void *ctx)
{
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    LARGE_INTEGER sz;
    BOOL ok = GetFileSizeEx(f, &sz) && (ULONGLONG)sz.QuadPart == pk->size;
    Sha s;
    if (ok && (ok = sha_start(&s))) {
        static BYTE buf[1 << 20];
        DWORD got;
        ULONGLONG done = 0;
        int last = -1;
        while (ReadFile(f, buf, sizeof buf, &got, NULL) && got) {
            BCryptHashData(s.hash, buf, got, 0);
            done += got;
            int pct = (int)(done * 100 / pk->size);
            if (pct / 10 != last) { last = pct / 10; say(fn, ctx, "Checking %s: %d%%", pk->what, pct); }
        }
        char hex[65];
        sha_end(&s, hex);
        ok = !_stricmp(hex, pk->sha256);
        if (!ok) gl_log("rtx: %s: SHA-256 %s, expected %s", path, hex, pk->sha256);
    }
    CloseHandle(f);
    return ok;
}

static BOOL download(const Package *pk, const char *to, rtx_progress_fn fn, void *ctx, char *err, size_t errcap)
{
    char part[MAX_PATH];
    snprintf(part, sizeof part, "%s.part", to);
    HINTERNET net = InternetOpenA("gta2-online", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    HINTERNET url = net ? InternetOpenUrlA(net, pk->url, NULL, 0, INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                                           INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES, 0) : NULL;
    if (!url) {
        snprintf(err, errcap, "Could not reach GitHub to download %s (error %lu).", pk->what, GetLastError());
        if (net) InternetCloseHandle(net);
        return FALSE;
    }
    DWORD status = 0, len = sizeof status;
    HttpQueryInfoA(url, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &len, NULL);
    HANDLE f = status == 200 ? CreateFileA(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL) : INVALID_HANDLE_VALUE;
    BOOL ok = f != INVALID_HANDLE_VALUE;
    if (!ok) snprintf(err, errcap, status == 200 ? "Cannot write %s." : "Download of %s failed (HTTP %lu).",
                      status == 200 ? part : pk->what, status);
    Sha s;
    if (ok && !(ok = sha_start(&s))) snprintf(err, errcap, "No SHA-256 in Windows (bcrypt).");
    ULONGLONG done = 0;
    if (ok) {
        static BYTE buf[256 * 1024];
        DWORD got = 0, t0 = GetTickCount(), shown = 0;
        for (;;) {
            if (!InternetReadFile(url, buf, sizeof buf, &got)) { ok = FALSE; snprintf(err, errcap, "Download of %s broke off (error %lu).", pk->what, GetLastError()); break; }
            if (!got) break;
            DWORD w;
            if (!WriteFile(f, buf, got, &w, NULL) || w != got) { ok = FALSE; snprintf(err, errcap, "Cannot write %s (disk full?).", part); break; }
            BCryptHashData(s.hash, buf, got, 0);
            done += got;
            if (done > pk->size) { ok = FALSE; snprintf(err, errcap, "%s is larger than expected.", pk->what); break; }
            DWORD now = GetTickCount();
            if (now - shown > 250) {
                shown = now;
                double secs = (now - t0) / 1000.0;
                say(fn, ctx, "Downloading %s: %d%% of %llu MB (%.1f MB/s)", pk->what, (int)(done * 100 / pk->size),
                    pk->size >> 20, secs > 0 ? done / 1048576.0 / secs : 0.0);
            }
        }
        char hex[65];
        sha_end(&s, hex);
        if (ok && (done != pk->size || _stricmp(hex, pk->sha256))) {
            ok = FALSE;
            snprintf(err, errcap, "%s does not match the expected file (size %llu, SHA-256 %.16s...). Nothing was installed.", pk->what, done, hex);
        }
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    InternetCloseHandle(url);
    InternetCloseHandle(net);
    if (ok) {
        DeleteFileA(to);
        ok = MoveFileA(part, to);
        if (!ok) snprintf(err, errcap, "Cannot rename %s.", part);
    }
    if (!ok) DeleteFileA(part);
    gl_log("rtx: download %s: %s (%llu bytes)", pk->url, ok ? "ok, SHA-256 matches" : err, done);
    return ok;
}

/* the zip on disk: from GTA2_RTX_CACHE (a folder with the zips, used by tests) or downloaded into dl\.
   *temp: the caller deletes it after unpacking */
static BOOL get_zip(const Package *pk, const char *dl, char *path, BOOL *temp, rtx_progress_fn fn, void *ctx, char *err, size_t errcap)
{
    char cache[MAX_PATH];
    *temp = FALSE;
    if (GetEnvironmentVariableA("GTA2_RTX_CACHE", cache, sizeof cache) && cache[0]) {
        snprintf(path, MAX_PATH, "%s\\%s", cache, pk->file);
        if (verify_file(pk, path, fn, ctx)) { gl_log("rtx: using %s", path); return TRUE; }
    }
    snprintf(path, MAX_PATH, "%s\\%s", dl, pk->file);
    if (verify_file(pk, path, fn, ctx)) { *temp = TRUE; return TRUE; }   /* left by an interrupted install */
    *temp = TRUE;
    return download(pk, path, fn, ctx, err, errcap);
}

/* Windows' own tar.exe (bsdtar, Windows 10 1803+) unpacks zip files; it refuses absolute paths and ".." */
static BOOL untar(const char *zip, const char *to, const char *args, char *err, size_t errcap)
{
    char sys[MAX_PATH], tar[MAX_PATH], cmd[4096];
    GetSystemDirectoryA(sys, sizeof sys);
    snprintf(tar, sizeof tar, "%s\\tar.exe", sys);
    if (GetFileAttributesA(tar) == INVALID_FILE_ATTRIBUTES) { snprintf(err, errcap, "Windows' tar.exe is missing (needs Windows 10 1803 or newer)."); return FALSE; }
    snprintf(cmd, sizeof cmd, "\"%s\" -x -f \"%s\" -C \"%s\" %s", tar, zip, to, args);
    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(tar, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, to, &si, &pi)) {
        snprintf(err, errcap, "Could not start tar.exe (error %lu).", GetLastError());
        return FALSE;
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    gl_log("rtx: tar %s -> exit %lu", leaf_of(zip), code);
    if (code) snprintf(err, errcap, "Unpacking %s failed (tar exit code %lu).", leaf_of(zip), code);
    return code == 0;
}

/* only the documented parts: Remix's client d3d9.dll and its .trex\ bridge (no debug symbols); the mod
   without its copies under Rockstar's file names and without its .reg files */
#define REMIX_ARGS "--exclude \"*.pdb\" d3d9.dll .trex"
#define MOD_ARGS   "--exclude d3ddll.dll --exclude Dmavideo.dll --exclude DMAGlide.dll --exclude install.reg --exclude uninstall.reg"

BOOL rtx_install(BOOL voices, rtx_progress_fn fn, void *ctx, char *err, size_t errcap)
{
    const char *dir = rtx_dir(), *saves = vfs_saves_dir();
    err[0] = 0;
    if (!dir || !saves) { snprintf(err, errcap, "RTX works only in the single-file GTA2.exe."); return FALSE; }
    BOOL core = !rtx_installed(), voice = voices && !rtx_voices_installed();
    if (!core && !voice) return TRUE;
    ULARGE_INTEGER free_bytes;
    ULONGLONG need = core ? 3ull << 30 : 1ull << 30;
    if (GetDiskFreeSpaceExA(saves, &free_bytes, NULL, NULL) && free_bytes.QuadPart < need) {
        snprintf(err, errcap, "Not enough free disk space for RTX: %llu GB needed in %s.", need >> 30, saves);
        return FALSE;
    }
    char dl[MAX_PATH], zr[MAX_PATH] = "", zm[MAX_PATH] = "", fresh[MAX_PATH];
    BOOL tr = FALSE, tm = FALSE, ok;
    snprintf(dl, sizeof dl, "%s\\rtx-download", saves);
    CreateDirectoryA(dl, NULL);
    gl_log("rtx: install into %s (%s%s)", dir, core ? "Remix + mod" : "", voice ? (core ? " + voices" : "voices") : "");

    ok = (!core || get_zip(&g_remix, dl, zr, &tr, fn, ctx, err, errcap)) && get_zip(&g_mod, dl, zm, &tm, fn, ctx, err, errcap);
    if (ok && core) {
        /* everything into a new folder of its own first; it becomes the RTX folder only when complete */
        snprintf(fresh, sizeof fresh, "%s\\rtx.new", saves);
        delete_tree(fresh);
        CreateDirectoryA(fresh, NULL);
        say(fn, ctx, "Unpacking RTX Remix...");
        ok = untar(zr, fresh, REMIX_ARGS, err, errcap);
        if (ok) {
            char args[512];
            snprintf(args, sizeof args, "%s%s", MOD_ARGS, voices ? "" : " --exclude gta2dx9_voice");
            say(fn, ctx, "Unpacking the GTA2 RTX mod...");
            ok = untar(zm, fresh, args, err, errcap);
        }
        static const char *need_files[] = { "d3d9.dll", ".trex\\NvRemixBridge.exe", ".trex\\d3d9.dll", ".trex\\bridge.conf",
                                            "gta2dx9.dll", "gta2dx9_vid.dll", "gta2dx9.ini", "rtx.conf", "rtx-remix\\mods\\gta2rtx\\mod.usd" };
        for (size_t i = 0; ok && i < sizeof need_files / sizeof *need_files; i++)
            if (!exists(fresh, need_files[i])) { ok = FALSE; snprintf(err, errcap, "The download is incomplete: %s is missing.", need_files[i]); }
        if (ok) {
            char m[MAX_PATH];
            snprintf(m, sizeof m, "%s\\" MARKER, fresh);
            FILE *f = fopen(m, "wb");
            if (f) {
                fprintf(f, "Unpacked by gta2-online %s from:\r\n%s\r\n  SHA-256 %s\r\n%s\r\n  SHA-256 %s\r\n"
                           "Delete this folder to remove RTX; GTA2 Manager downloads it again when RTX is switched on.\r\n",
                        GTA2_VERSION, g_remix.url, g_remix.sha256, g_mod.url, g_mod.sha256);
                fclose(f);
            }
            delete_tree(dir);                    /* an incomplete or damaged earlier install */
            if (!MoveFileA(fresh, dir)) { ok = FALSE; snprintf(err, errcap, "Cannot rename %s to %s (error %lu).", fresh, dir, GetLastError()); }
        }
        if (!ok) delete_tree(fresh);
    } else if (ok && voice) {
        snprintf(fresh, sizeof fresh, "%s\\rtx.voice.new", saves);
        delete_tree(fresh);
        CreateDirectoryA(fresh, NULL);
        say(fn, ctx, "Unpacking the RTX voices...");
        ok = untar(zm, fresh, "gta2dx9_voice", err, errcap);
        char from[MAX_PATH], to[MAX_PATH];
        snprintf(from, sizeof from, "%s\\gta2dx9_voice", fresh);
        snprintf(to, sizeof to, "%s\\gta2dx9_voice", dir);
        if (ok && !exists(fresh, "gta2dx9_voice\\1001.wav")) { ok = FALSE; snprintf(err, errcap, "The voices are missing in the download."); }
        if (ok) { delete_tree(to); ok = MoveFileA(from, to); if (!ok) snprintf(err, errcap, "Cannot move the voices to %s.", dir); }
        delete_tree(fresh);
    }
    if (tr) DeleteFileA(zr);
    if (tm) DeleteFileA(zm);
    for (int i = 0; i < 30 && !RemoveDirectoryA(dl) && GetLastError() == ERROR_DIR_NOT_EMPTY; i++)
        Sleep(100);                              /* only when empty; a virus scanner may hold the zip a moment */
    gl_log("rtx: install %s%s%s", ok ? "done" : "failed: ", ok ? "" : err, "");
    say(fn, ctx, ok ? "Done." : "Failed.");
    return ok;
}

/* ---------------------------------------------------------------- start from the RTX folder */

/* the programs (exe, dlls) of the run folder, copied into the RTX folder when they differ; dgVoodoo stays
   out (the mod has its own video device), as does everything the RTX folder brings itself */
static BOOL same_file(const char *a, const char *b)
{
    HANDLE fa = CreateFileA(a, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    HANDLE fb = CreateFileA(b, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    BOOL same = fa != INVALID_HANDLE_VALUE && fb != INVALID_HANDLE_VALUE;
    LARGE_INTEGER sa, sb;
    if (same) same = GetFileSizeEx(fa, &sa) && GetFileSizeEx(fb, &sb) && sa.QuadPart == sb.QuadPart;
    static BYTE ba[1 << 16], bb[1 << 16];
    DWORD na, nb;
    while (same && ReadFile(fa, ba, sizeof ba, &na, NULL) && ReadFile(fb, bb, sizeof bb, &nb, NULL) && na) same = na == nb && !memcmp(ba, bb, na);
    if (fa != INVALID_HANDLE_VALUE) CloseHandle(fa);
    if (fb != INVALID_HANDLE_VALUE) CloseHandle(fb);
    return same;
}

/* the game's (empty) folder tree as the launcher made it in the run folder: GTA2 changes into data\ and
   its subfolders, which must exist as real folders (vfs.c serves the files inside them) */
static void mirror_dirs(const char *from, const char *to)
{
    char pat[MAX_PATH];
    snprintf(pat, sizeof pat, "%s\\*", from);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        char a[MAX_PATH], b[MAX_PATH];
        snprintf(a, sizeof a, "%s\\%s", from, fd.cFileName);
        snprintf(b, sizeof b, "%s\\%s", to, fd.cFileName);
        CreateDirectoryA(b, NULL);
        mirror_dirs(a, b);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static void sync_programs(const char *from, const char *to)
{
    static const char *skip[] = { "ddraw.dll", "d3dimm.dll", "dgvoodoo.conf", "dgvoodoocpl.exe", "gta2 manager.exe", "d3d9.dll" };
    char pat[MAX_PATH];
    mirror_dirs(from, to);
    snprintf(pat, sizeof pat, "%s\\*", from);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    int copied = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        BOOL out = !_strnicmp(fd.cFileName, "gta2-", 5) || !_strnicmp(fd.cFileName, "gta2dx9", 7);   /* logs, test files, the mod */
        for (size_t i = 0; !out && i < sizeof skip / sizeof *skip; i++) out = !_stricmp(fd.cFileName, skip[i]);
        if (out) continue;
        char a[MAX_PATH], b[MAX_PATH];
        snprintf(a, sizeof a, "%s\\%s", from, fd.cFileName);
        snprintf(b, sizeof b, "%s\\%s", to, fd.cFileName);
        if (same_file(a, b)) continue;
        if (CopyFileA(a, b, FALSE)) copied++;
        else gl_log("rtx: cannot copy %s (error %lu)", fd.cFileName, GetLastError());
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    gl_log("rtx: programs in the RTX folder up to date (%d copied)", copied);
}

BOOL rtx_relaunch(void)
{
    if (!is_exe("gta2.exe")) return FALSE;
    const char *dir = rtx_dir();
    if (!dir || !_stricmp(dir, g_game_dir) || !portreg_own_dword("RTX", 0)) return FALSE;
    char gpu[128];
    if (!rtx_gpu(gpu, sizeof gpu)) { gl_log("rtx: on, but no NVIDIA RTX graphics card (%s): normal renderer", gpu); return FALSE; }
    if (!rtx_installed()) { gl_log("rtx: on, but %s is not complete (switch RTX off and on in GTA2 Manager): normal renderer", dir); return FALSE; }
    sync_programs(g_game_dir, dir);
    char exe[MAX_PATH], line[MAX_PATH * 2];
    snprintf(exe, sizeof exe, "%s\\gta2.exe", dir);
    snprintf(line, sizeof line, "\"%s\" %s", exe, cmd_args());
    STARTUPINFOA si;
    GetStartupInfoA(&si);                         /* the same show state (test windows: never activated) */
    si.cb = sizeof si; si.lpReserved = NULL; si.lpDesktop = NULL; si.lpTitle = NULL; si.cbReserved2 = 0; si.lpReserved2 = NULL;
    si.dwFlags &= STARTF_USESHOWWINDOW;
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(exe, line, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        gl_log("rtx: cannot start %s (error %lu): normal renderer", exe, GetLastError());
        return FALSE;
    }
    gl_log("rtx: %s, game started again from the RTX folder (pid %lu)", gpu, pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

/* ---------------------------------------------------------------- the mod's settings (gta2dx9*.ini) */

static BOOL mod_ini(LPCSTR file)
{
    if (!file) return FALSE;
    const char *l = leaf_of(file);
    return !_stricmp(l, "gta2dx9.ini") || !_stricmp(l, "gta2dx9_settings.ini");
}

/* settings that change the simulation: neutral in network games (lockstep) */
static const struct { const char *section, *key; } g_sim[] = {
    { "renderer", "spawn_offscreen" }, { "renderer", "blood" }, { "renderer", "gibs" }, { "renderer", "gibs_car" },
    { "renderer", "fps_cap" }, { "save", "auto_save" },
};

static UINT WINAPI h_GetPrivateProfileIntA(LPCSTR app, LPCSTR key, INT def, LPCSTR file)
{
    UINT r = GetPrivateProfileIntA(app, key, def, file);
    if (!app || !key || !mod_ini(file)) return r;
    UINT want = r;
    if (!_stricmp(app, "voice") && !_stricmp(key, "enabled")) want = portreg_own_dword("RTXVoices", 1) ? r : 0;
    if (rtx_net_game())
        for (size_t i = 0; i < sizeof g_sim / sizeof *g_sim; i++)
            if (!_stricmp(app, g_sim[i].section) && !_stricmp(key, g_sim[i].key)) want = 0;
    if (g_test && !_stricmp(app, "renderer")) {   /* a small window, not the whole screen */
        if (!_stricmp(key, "render_width")) want = 960;
        if (!_stricmp(key, "render_height")) want = 540;
    }
    if (want != r) gl_log("rtx: %s [%s] %s = %u (forced %u%s)", leaf_of(file), app, key, r, want, rtx_net_game() ? ", network game" : "");
    return want;
}

/* gta2dx9_settings.ini (the mod's F4 panel) is read with fopen: in network games the mod gets a copy with
   the simulation settings neutral, and its Save button writes that copy, never the player's own file */
static void net_settings_path(LPCWSTR orig, WCHAR *out, size_t cap)
{
    lstrcpynW(out, orig, (int)cap);
    WCHAR *dot = wcsrchr(out, L'.');
    if (dot) lstrcpynW(dot, L".net.ini", (int)(cap - (dot - out)));
}

static HANDLE (WINAPI *real_CreateFileW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static HANDLE WINAPI h_CreateFileW(LPCWSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD fl, HANDLE tmpl)
{
    const WCHAR *l = name ? wcsrchr(name, L'\\') : NULL;
    if (l && !_wcsicmp(l + 1, L"gta2dx9_settings.ini") && rtx_net_game()) {
        WCHAR net[MAX_PATH];
        net_settings_path(name, net, MAX_PATH);
        static BOOL made;
        if (!made) {
            made = TRUE;
            CopyFileW(name, net, FALSE);
            FILE *f = _wfopen(net, L"ab");
            if (f) {
                fputs("\r\n; network game (gta2-online): settings that change the game are off, so every player stays in sync\r\n"
                      "[render]\r\nSpawnOffscreen=0\r\nBlood=0\r\nGibs=0\r\nGibsCar=0\r\nFpsCap=0.0000\r\n[save]\r\nauto_save=0\r\n", f);
                fclose(f);
            }
            gl_log("rtx: network game, the mod reads gta2dx9_settings.net.ini");
        }
        return real_CreateFileW(net, acc, share, sa, disp, fl, tmpl);
    }
    return real_CreateFileW(name, acc, share, sa, disp, fl, tmpl);
}

static BOOL WINAPI h_WritePrivateProfileStringA(LPCSTR app, LPCSTR key, LPCSTR s, LPCSTR file)
{
    if (file && !_stricmp(leaf_of(file), "gta2dx9_settings.ini") && rtx_net_game()) {
        char net[MAX_PATH];
        lstrcpynA(net, file, sizeof net);
        char *dot = strrchr(net, '.');
        if (dot) lstrcpynA(dot, ".net.ini", (int)(sizeof net - (dot - net)));
        return WritePrivateProfileStringA(app, key, s, net);
    }
    return WritePrivateProfileStringA(app, key, s, file);
}

/* the F4 panel can change those settings while playing: closed in network games; test windows get no keys */
static SHORT WINAPI h_GetAsyncKeyState(int vk)
{
    if (g_test || (vk == VK_F4 && rtx_net_game())) return 0;
    return GetAsyncKeyState(vk);
}

/* ---------------------------------------------------------------- test mode: the mod's window */

static HWND (WINAPI *real_CreateWindowExA)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
static HWND WINAPI t_CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h,
                                     HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
{
    if (!parent && !(style & WS_CHILD)) { x = g_test_x; y = g_test_y; ex &= ~WS_EX_TOPMOST; }
    return real_CreateWindowExA(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
}
static BOOL WINAPI t_SetWindowPos(HWND w, HWND after, int x, int y, int cx, int cy, UINT fl)
{
    if (after == HWND_TOPMOST) after = HWND_NOTOPMOST;
    return SetWindowPos(w, after, x, y, cx, cy, fl | SWP_NOACTIVATE);
}
static BOOL WINAPI t_SetForegroundWindow(HWND h) { (void)h; return TRUE; }
static HWND WINAPI t_SetFocus(HWND h) { (void)h; return NULL; }
static BOOL WINAPI t_BringWindowToTop(HWND h) { (void)h; return TRUE; }
static BOOL WINAPI t_AttachThreadInput(DWORD a, DWORD b, BOOL on) { (void)a; (void)b; (void)on; return FALSE; }
static BOOL WINAPI t_ClipCursor(const RECT *r) { (void)r; return TRUE; }
static BOOL WINAPI t_SetCursorPos(int x, int y) { (void)x; (void)y; return TRUE; }
static HWND WINAPI t_SetCapture(HWND h) { (void)h; return NULL; }

/* ---------------------------------------------------------------- setup (gta2.exe in the RTX folder) */

void rtx_init(void)
{
    if (!is_exe("gta2.exe")) return;
    const char *dir = rtx_dir();
    if (!dir || _stricmp(dir, g_game_dir)) return;
    g_active = TRUE;
    char v[32];
    g_test = GetEnvironmentVariableA("GTA2_TEST", v, sizeof v) && v[0] == '1';
    for (const char *a = cmd_args(); *a; a++)    /* GTA2 Manager starts network games as "gta2.exe -N" */
        if ((a[0] == '-' || a[0] == '/') && (a[1] == 'n' || a[1] == 'N') && (!a[2] || a[2] == ' ')) g_cmd_net = TRUE;

    portreg_override_string("Screen", "rendername", "gta2dx9.dll");
    portreg_override_string("Screen", "videoname", "gta2dx9_vid.dll");
    portreg_override_dword("Screen", "lighting", 1);     /* the game builds its light list only with this */
    /* the mod's video device has no window mode (device flags 0): GTA2 would try its window, fail and then
       write start_mode=1 into the player's settings. Its "fullscreen" here sets no display mode at all */
    portreg_override_dword("Screen", "start_mode", 1);
    if (!g_cmd_net) {                                    /* the mod's frame cap paces single player */
        portreg_override_dword("Screen", "max_frame_rate", 0);
        portreg_override_dword("Screen", "min_frame_rate", 0);
    }
    real_CreateFileW = hooks_original("kernel32.dll", "CreateFileW");
    static const HookDef mod[] = {
        { "kernel32.dll", "GetPrivateProfileIntA", (void *)h_GetPrivateProfileIntA, 0, 2 },
        { "kernel32.dll", "WritePrivateProfileStringA", (void *)h_WritePrivateProfileStringA, 0, 2 },
        { "kernel32.dll", "CreateFileW", (void *)h_CreateFileW, 0, 2 },
        { "user32.dll", "GetAsyncKeyState", (void *)h_GetAsyncKeyState, 0, 2 },
    };
    hooks_register(mod, sizeof mod / sizeof *mod);
    if (g_test) {
        char pos[32];
        if (GetEnvironmentVariableA("GTA2_TEST_POS", pos, sizeof pos)) sscanf(pos, "%d,%d", &g_test_x, &g_test_y);
        real_CreateWindowExA = hooks_original("user32.dll", "CreateWindowExA");
        static const HookDef win[] = {
            { "user32.dll", "CreateWindowExA", (void *)t_CreateWindowExA, 0, 2 },
            { "user32.dll", "SetWindowPos", (void *)t_SetWindowPos, 0, 2 },
            { "user32.dll", "SetForegroundWindow", (void *)t_SetForegroundWindow, 0, 2 },
            { "user32.dll", "SetFocus", (void *)t_SetFocus, 0, 2 },
            { "user32.dll", "BringWindowToTop", (void *)t_BringWindowToTop, 0, 2 },
            { "user32.dll", "AttachThreadInput", (void *)t_AttachThreadInput, 0, 2 },
            { "user32.dll", "ClipCursor", (void *)t_ClipCursor, 0, 2 },
            { "user32.dll", "SetCursorPos", (void *)t_SetCursorPos, 0, 2 },
            { "user32.dll", "SetCapture", (void *)t_SetCapture, 0, 2 },
        };
        hooks_register(win, sizeof win / sizeof *win);
    }
    gl_log("rtx: RTX renderer (gta2dx9.dll + RTX Remix) from %s%s%s", dir, g_cmd_net ? ", network game: simulation settings neutral" : "",
           g_test ? ", test window 960x540" : "");
}
