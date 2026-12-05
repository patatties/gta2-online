/* GTA2.exe - the whole game in one file.
 *
 * The game is inside this exe (an archive appended at the end, see mod/dplay/pak.h). The launcher writes
 * only the programs (exe, dlls, configs: a few MB) to a temporary run folder, starts GTA2 Manager there
 * (or gta2.exe when arguments are given, e.g. "GTA2.exe -N") and removes the folder when every program of
 * the game has exited. dplayx.dll (in the game) reads all other files straight from this exe
 * (mod/dplay/vfs.c). Saves, settings and the log go to Documents\My Games\GTA2; nothing else is written.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdarg.h>
#include "../dplay/pak.h"

static char g_self[MAX_PATH], g_run[MAX_PATH], g_saves[MAX_PATH];
static HANDLE g_pak;
static pak_footer g_ft;
static pak_entry *g_ent;
static char **g_name;

static void die(const char *fmt, ...)
{
    char msg[1024]; va_list ap; va_start(ap, fmt); vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
    MessageBoxA(NULL, msg, "GTA2", MB_ICONERROR | MB_OK);
    ExitProcess(1);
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

static void extract(uint32_t i, const char *to)
{
    uint8_t *b = malloc(g_ent[i].size ? g_ent[i].size : 1);
    if (!read_at(g_ent[i].data_off, b, g_ent[i].size)) die("GTA2.exe is damaged (%s).", g_name[i]);
    HANDLE f = CreateFileA(to, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) die("Cannot write %s (error %lu).", to, GetLastError());
    DWORD w; WriteFile(f, b, g_ent[i].size, &w, NULL); CloseHandle(f);
    free(b);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    (void)inst; (void)prev; (void)show;
    GetModuleFileNameA(NULL, g_self, sizeof g_self);
    open_pak();

    char docs[MAX_PATH];
    if (SHGetFolderPathA(NULL, CSIDL_PERSONAL | CSIDL_FLAG_CREATE, NULL, 0, docs) != S_OK) die("Cannot find the Documents folder.");
    snprintf(g_saves, sizeof g_saves, "%s\\My Games\\GTA2", docs);
    char given[MAX_PATH];                       /* GTA2_SAVES set already: that folder (test runs) */
    if (GetEnvironmentVariableA("GTA2_SAVES", given, sizeof given) && given[0]) snprintf(g_saves, sizeof g_saves, "%s", given);
    char probe[MAX_PATH]; snprintf(probe, sizeof probe, "%s\\player\\x", g_saves); mkdirs(probe);

    char temp[MAX_PATH]; GetTempPathA(sizeof temp, temp);
    char tv[4];
    if (GetEnvironmentVariableA("GTA2_TEST", tv, sizeof tv) && tv[0] == '1') g_runname = "GTA2-test-run";
    clean_old_runs(temp);
    /* Always the same folder, so Windows Firewall remembers its permission for gta2.exe (LAN games): it
     * goes by program path. A second GTA2 at the same time gets its own folder. */
    char lock[MAX_PATH]; snprintf(lock, sizeof lock, "%s%s.lock", temp, g_runname);
    HANDLE held = CreateFileA(lock, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (held != INVALID_HANDLE_VALUE) snprintf(g_run, sizeof g_run, "%s%s", temp, g_runname);
    else snprintf(g_run, sizeof g_run, "%s%s-%lu", temp, g_runname, GetCurrentProcessId());
    delete_tree(g_run);                         /* leftovers of a session that crashed */
    CreateDirectoryA(g_run, NULL);

    /* the programs as files; for the data only the folders (the game may change into them) */
    for (uint32_t i = 0; i < g_ft.count; i++) {
        char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", g_run, g_name[i]);
        mkdirs(p);
        if (g_ent[i].flags & PAK_EXTRACT) extract(i, p);
    }
    CloseHandle(g_pak);

    SetEnvironmentVariableA("GTA2_PAK", g_self);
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
    for (int k = 0; k < 20; k++) {              /* files may stay locked for a moment after exit */
        delete_tree(g_run);
        if (GetFileAttributesA(g_run) == INVALID_FILE_ATTRIBUTES) break;
        Sleep(250);
    }
    return 0;
}
