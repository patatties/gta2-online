/* Game files for the single-exe build (GTA2.exe, mod/launcher).
 *
 * GTA2.exe writes only the programs (exe, dlls, configs: a few MB) to a temporary run folder and starts
 * them there with these environment variables:
 *   GTA2_PAK    path of GTA2.exe (the archive, see pak.h)
 *   GTA2_SAVES  Documents\My Games\GTA2: saves (player\), settings, log; everything the game writes
 * The file functions of the game's modules (gta2.exe, GTA2 Manager, binkw32, mss32, ...) are hooked. A path
 * inside the run folder is looked up in this order:
 *   1. the saves folder (same relative path; everything that is written goes there)
 *   2. a real file in the run folder (the extracted programs)
 *   3. the archive: read straight from GTA2.exe
 * Nothing is written anywhere else. Without GTA2_PAK (the normal folder build) nothing is hooked.
 */
#include "gta2online.h"
#include "pak.h"
#include <shlwapi.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#define VBASE 0x7E000000u               /* fake handles: VBASE + index * 4 */
#define VMAX  256

enum { VO_FREE, VO_FILE, VO_FIND };
typedef struct {
    int type;
    uint64_t off; uint32_t size, pos;            /* FILE: data at off in the pak */
    WIN32_FIND_DATAA *found; int nfound, next;   /* FIND */
} vobj;

static struct {
    int on;
    CRITICAL_SECTION cs;
    char run[MAX_PATH], run_short[MAX_PATH], saves[MAX_PATH];
    size_t run_len, run_short_len;
    HANDLE pak;
    FILETIME pak_time;
    pak_entry *ent; char **name; int *order; int n;
    vobj obj[VMAX];
} V;

static int vf_exists(const char *p) { return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES; }

static int vf_read_pak(uint64_t off, void *buf, DWORD n)
{
    OVERLAPPED ov = { 0 }; ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD got = 0;
    return ReadFile(V.pak, buf, n, &got, &ov) && got == n;
}

static void vf_mkdirs(const char *path)        /* creates the parent folders of path */
{
    char p[MAX_PATH]; lstrcpynA(p, path, sizeof p);
    for (char *s = p + 3; *s; s++) if (*s == '\\') { *s = 0; CreateDirectoryA(p, NULL); *s = '\\'; }
}

static int vf_cmp(const void *a, const void *b) { return strcmp(V.name[*(const int *)a], V.name[*(const int *)b]); }

static int vf_find_entry(const char *rel)
{
    int lo = 0, hi = V.n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, c = strcmp(V.name[V.order[mid]], rel);
        if (!c) return V.order[mid];
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

/* the part of a full path after the run folder, or NULL */
static const char *vf_in_run(const char *full)
{
    if (!_strnicmp(full, V.run, V.run_len) && (full[V.run_len] == '\\' || !full[V.run_len])) return full + V.run_len;
    if (V.run_short_len && !_strnicmp(full, V.run_short, V.run_short_len) && (full[V.run_short_len] == '\\' || !full[V.run_short_len])) return full + V.run_short_len;
    return NULL;
}

/* full path with its 8.3 names (LONGNA~1) made long. The file itself may not exist (it is in the archive):
 * the longest existing prefix is converted, the rest is kept as it is. */
static int vf_long_form(const char *full, char *out)
{
    char p[MAX_PATH];
    lstrcpynA(p, full, sizeof p);
    for (;;) {
        DWORD n = GetLongPathNameA(p, out, MAX_PATH);
        if (n && n < MAX_PATH) {
            size_t k = strlen(out);
            snprintf(out + k, MAX_PATH - k, "%s", full + strlen(p));
            return 1;
        }
        char *s = strrchr(p, '\\');
        if (!s || s <= p + 2) return 0;
        *s = 0;
    }
}

/* path -> relative lower-case path if it is inside the run folder, in any mix of long and 8.3 names.
 * gta2.exe runs from the launcher's path (8.3 when %TEMP% is, e.g. C:\Users\LONGNA~1\...\GTA2-run) and
 * starts GTA2 Manager (OPTIONS) with ShellExecute: the Manager gets the long module path but inherits the
 * current folder C:\Users\LONGNA~1\...\GTA2-run, neither V.run nor V.run_short (...\GTA2-R~1). */
static int vf_rel(const char *in, char *rel)
{
    char full[MAX_PATH], lng[MAX_PATH];
    if (!in || !*in || !GetFullPathNameA(in, sizeof full, full, NULL)) return 0;
    const char *r = vf_in_run(full);
    if (!r && strchr(full, '~') && vf_long_form(full, lng)) r = vf_in_run(lng);
    if (!r) return 0;
    if (*r == '\\') r++;
    size_t k = 0;
    for (; r[k] && k < MAX_PATH - 1; k++) rel[k] = r[k] == '/' ? '\\' : (char)tolower((unsigned char)r[k]);
    rel[k] = 0;
    while (k && rel[k - 1] == '\\') rel[--k] = 0;
    return 1;
}

static void vf_overlay(const char *rel, char *out) { snprintf(out, MAX_PATH, "%s%s%s", V.saves, *rel ? "\\" : "", rel); }

enum { R_PASS, R_PATH, R_ENTRY };
/* where a path really is; write: the caller creates or changes the file */
static int vf_resolve(const char *in, int write, char *path, int *entry)
{
    char rel[MAX_PATH], ov[MAX_PATH];
    if (!V.on || !vf_rel(in, rel) || !*rel) return R_PASS;
    vf_overlay(rel, ov);
    if (write || vf_exists(ov)) { lstrcpynA(path, ov, MAX_PATH); return R_PATH; }
    if (vf_exists(in)) return R_PASS;
    int e = vf_find_entry(rel);
    if (e >= 0) { *entry = e; return R_ENTRY; }
    return R_PASS;
}

static HANDLE vf_new(int type)
{
    for (int i = 0; i < VMAX; i++)
        if (V.obj[i].type == VO_FREE) { memset(&V.obj[i], 0, sizeof V.obj[i]); V.obj[i].type = type; return (HANDLE)(uintptr_t)(VBASE + i * 4); }
    return INVALID_HANDLE_VALUE;
}

static vobj *vf_get(HANDLE h)
{
    uint32_t d = (uint32_t)(uintptr_t)h - VBASE, i = d / 4;
    if (d % 4 || i >= VMAX || V.obj[i].type == VO_FREE) return NULL;
    return &V.obj[i];
}

static HANDLE vf_open_entry(int e)
{
    EnterCriticalSection(&V.cs);
    HANDLE h = vf_new(VO_FILE);
    vobj *o = vf_get(h);
    if (o) { o->off = V.ent[e].data_off; o->size = V.ent[e].size; }
    LeaveCriticalSection(&V.cs);
    if (h == INVALID_HANDLE_VALUE) SetLastError(ERROR_TOO_MANY_OPEN_FILES);
    return h;
}

/* writes an archive file to a real path */
static BOOL vf_extract(int e, const char *to)
{
    vf_mkdirs(to);
    HANDLE f = CreateFileA(to, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    uint8_t *buf = malloc(V.ent[e].size ? V.ent[e].size : 1);
    DWORD w = 0;
    BOOL ok = buf && vf_read_pak(V.ent[e].data_off, buf, V.ent[e].size) && WriteFile(f, buf, V.ent[e].size, &w, NULL);
    free(buf); CloseHandle(f);
    return ok;
}

/* copy-on-write: the game changes a file that exists only in the run folder or the archive */
static void vf_copy_to_overlay(const char *in, const char *ov)
{
    char rel[MAX_PATH];
    if (vf_exists(ov) || !vf_rel(in, rel)) return;
    vf_mkdirs(ov);
    if (vf_exists(in)) { CopyFileA(in, ov, TRUE); return; }
    int e = vf_find_entry(rel);
    if (e >= 0) vf_extract(e, ov);
}

/* ---------------------------------------------------------------- hooks */

static HANDLE WINAPI vf_CreateFileA(LPCSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD fl, HANDLE tmpl)
{
    int write = (acc & (GENERIC_WRITE | FILE_WRITE_DATA | FILE_APPEND_DATA)) || disp == CREATE_ALWAYS || disp == CREATE_NEW || disp == TRUNCATE_EXISTING;
    char path[MAX_PATH]; int e = -1;
    int r = vf_resolve(name, write, path, &e);
    if (r == R_PATH && write) {
        vf_mkdirs(path);
        if (disp == OPEN_EXISTING || disp == OPEN_ALWAYS || disp == TRUNCATE_EXISTING) vf_copy_to_overlay(name, path);
    }
    if (r == R_ENTRY) return vf_open_entry(e);
    return CreateFileA(r == R_PATH ? path : name, acc, share, sa, disp, fl, tmpl);
}

static BOOL WINAPI vf_ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov)
{
    vobj *o = vf_get(h);
    if (!o || o->type != VO_FILE) return ReadFile(h, buf, n, got, ov);
    uint32_t pos = ov ? ov->Offset : o->pos;
    DWORD k = pos >= o->size ? 0 : (o->size - pos < n ? o->size - pos : n);
    if (k && !vf_read_pak(o->off + pos, buf, k)) { if (got) *got = 0; return FALSE; }
    if (!ov) o->pos = pos + k;
    else { ov->Internal = 0; ov->InternalHigh = k; if (ov->hEvent) SetEvent(ov->hEvent); }   /* completed at once */
    if (got) *got = k;
    return TRUE;
}

static BOOL WINAPI vf_WriteFile(HANDLE h, LPCVOID buf, DWORD n, LPDWORD done, LPOVERLAPPED ov)
{
    if (vf_get(h)) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    return WriteFile(h, buf, n, done, ov);
}

static DWORD WINAPI vf_SetFilePointer(HANDLE h, LONG dist, PLONG high, DWORD method)
{
    vobj *o = vf_get(h);
    if (!o) return SetFilePointer(h, dist, high, method);
    int64_t base = method == FILE_BEGIN ? 0 : method == FILE_CURRENT ? o->pos : o->size;
    int64_t d = high ? ((int64_t)*high << 32) | (uint32_t)dist : dist;
    int64_t np = base + d;
    if (np < 0) { SetLastError(ERROR_NEGATIVE_SEEK); return INVALID_SET_FILE_POINTER; }
    o->pos = (uint32_t)np;
    if (high) *high = 0;
    return o->pos;
}

static DWORD WINAPI vf_GetFileSize(HANDLE h, LPDWORD high)
{
    vobj *o = vf_get(h);
    if (!o) return GetFileSize(h, high);
    if (high) *high = 0;
    return o->size;
}

static DWORD WINAPI vf_GetFileType(HANDLE h) { return vf_get(h) ? FILE_TYPE_DISK : GetFileType(h); }

static BOOL WINAPI vf_GetFileTime(HANDLE h, LPFILETIME c, LPFILETIME a, LPFILETIME w)
{
    if (!vf_get(h)) return GetFileTime(h, c, a, w);
    if (c) *c = V.pak_time;
    if (a) *a = V.pak_time;
    if (w) *w = V.pak_time;
    return TRUE;
}

static BOOL WINAPI vf_LockFile(HANDLE h, DWORD a, DWORD b, DWORD c, DWORD d) { return vf_get(h) ? TRUE : LockFile(h, a, b, c, d); }
static BOOL WINAPI vf_UnlockFile(HANDLE h, DWORD a, DWORD b, DWORD c, DWORD d) { return vf_get(h) ? TRUE : UnlockFile(h, a, b, c, d); }
static BOOL WINAPI vf_FlushFileBuffers(HANDLE h) { return vf_get(h) ? TRUE : FlushFileBuffers(h); }
static BOOL WINAPI vf_SetEndOfFile(HANDLE h)
{
    if (vf_get(h)) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    return SetEndOfFile(h);
}

static void vf_free(vobj *o)
{
    EnterCriticalSection(&V.cs);
    free(o->found);
    o->found = NULL;
    o->type = VO_FREE;
    LeaveCriticalSection(&V.cs);
}

static BOOL WINAPI vf_CloseHandle(HANDLE h)
{
    vobj *o = vf_get(h);
    if (!o) return CloseHandle(h);
    vf_free(o);
    return TRUE;
}

static int vf_is_dir_in_pak(const char *rel)
{
    size_t n = strlen(rel);
    for (int i = 0; i < V.n; i++) if (!strncmp(V.name[i], rel, n) && V.name[i][n] == '\\') return 1;
    return 0;
}

static DWORD WINAPI vf_GetFileAttributesA(LPCSTR name)
{
    char path[MAX_PATH], rel[MAX_PATH]; int e = -1;
    int r = vf_resolve(name, 0, path, &e);
    if (r == R_ENTRY) return FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_READONLY;
    DWORD a = GetFileAttributesA(r == R_PATH ? path : name);
    if (a == INVALID_FILE_ATTRIBUTES && V.on && vf_rel(name, rel) && vf_is_dir_in_pak(rel)) return FILE_ATTRIBUTE_DIRECTORY;
    return a;
}

static BOOL WINAPI vf_SetFileAttributesA(LPCSTR name, DWORD a)
{
    char path[MAX_PATH]; int e = -1;
    if (vf_resolve(name, 1, path, &e) == R_PATH) { vf_copy_to_overlay(name, path); return SetFileAttributesA(path, a); }
    return SetFileAttributesA(name, a);
}

static BOOL WINAPI vf_DeleteFileA(LPCSTR name)
{
    char path[MAX_PATH]; int e = -1;
    return DeleteFileA(vf_resolve(name, 1, path, &e) == R_PATH ? path : name);
}

static BOOL WINAPI vf_CopyFileA(LPCSTR from, LPCSTR to, BOOL fail_if_exists)
{
    char pf[MAX_PATH], pt[MAX_PATH]; int e = -1, e2 = -1;
    int rf = vf_resolve(from, 0, pf, &e), rt = vf_resolve(to, 1, pt, &e2);
    const char *dst = rt == R_PATH ? pt : to;
    if (rt == R_PATH) vf_mkdirs(pt);
    if (rf == R_ENTRY) {
        if (fail_if_exists && vf_exists(dst)) { SetLastError(ERROR_FILE_EXISTS); return FALSE; }
        return vf_extract(e, dst);
    }
    return CopyFileA(rf == R_PATH ? pf : from, dst, fail_if_exists);
}

static BOOL WINAPI vf_CreateDirectoryA(LPCSTR name, LPSECURITY_ATTRIBUTES sa)
{
    char path[MAX_PATH]; int e = -1;
    if (vf_resolve(name, 1, path, &e) == R_PATH) { vf_mkdirs(path); return CreateDirectoryA(path, sa); }
    return CreateDirectoryA(name, sa);
}

static HFILE WINAPI vf_OpenFile(LPCSTR name, LPOFSTRUCT of, UINT style)
{
    char path[MAX_PATH]; int e = -1;
    int write = (style & (OF_WRITE | OF_READWRITE | OF_CREATE | OF_DELETE)) != 0;
    int r = vf_resolve(name, write, path, &e);
    if (r == R_ENTRY) {
        if (of) { memset(of, 0, sizeof *of); of->cBytes = sizeof *of; lstrcpynA(of->szPathName, name, sizeof of->szPathName); }
        if (style & OF_EXIST) return 1;
        HANDLE h = vf_open_entry(e);
        return h == INVALID_HANDLE_VALUE ? HFILE_ERROR : (HFILE)(uintptr_t)h;
    }
    return OpenFile(r == R_PATH ? path : name, of, style);
}

/* directory listing: saves folder + run folder + archive, each name once */
static void vf_add_found(vobj *o, int *cap, const WIN32_FIND_DATAA *fd)
{
    for (int i = 0; i < o->nfound; i++) if (!_stricmp(o->found[i].cFileName, fd->cFileName)) return;
    if (o->nfound == *cap) { *cap = *cap ? *cap * 2 : 32; o->found = realloc(o->found, *cap * sizeof *o->found); }
    o->found[o->nfound++] = *fd;
}

static void vf_add_real(vobj *o, int *cap, const char *pattern)
{
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do vf_add_found(o, cap, &fd); while (FindNextFileA(h, &fd));
    FindClose(h);
}

static HANDLE WINAPI vf_FindFirstFileA(LPCSTR pattern, LPWIN32_FIND_DATAA fd)
{
    char rel[MAX_PATH], ov[MAX_PATH];
    if (!V.on || !vf_rel(pattern, rel) || !*rel) return FindFirstFileA(pattern, fd);
    EnterCriticalSection(&V.cs);
    HANDLE h = vf_new(VO_FIND);
    LeaveCriticalSection(&V.cs);
    vobj *o = vf_get(h);
    if (!o) return FindFirstFileA(pattern, fd);
    int cap = 0;
    vf_overlay(rel, ov);
    vf_add_real(o, &cap, ov);
    vf_add_real(o, &cap, pattern);
    char *slash = strrchr(rel, '\\');
    size_t dl = slash ? (size_t)(slash - rel) : 0, skip = dl ? dl + 1 : 0;
    const char *spec = slash ? slash + 1 : rel;
    for (int i = 0; i < V.n; i++) {
        const char *n = V.name[i];
        if (dl && (strncmp(n, rel, dl) || n[dl] != '\\')) continue;
        WIN32_FIND_DATAA f = { 0 };
        const char *sub = strchr(n + skip, '\\');
        if (sub) {                                   /* a folder inside this one */
            snprintf(f.cFileName, sizeof f.cFileName, "%.*s", (int)(sub - (n + skip)), n + skip);
            f.dwFileAttributes = FILE_ATTRIBUTE_DIRECTORY;
        } else {
            snprintf(f.cFileName, sizeof f.cFileName, "%s", n + skip);
            f.dwFileAttributes = FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_READONLY;
            f.nFileSizeLow = V.ent[i].size;
        }
        if (!PathMatchSpecA(f.cFileName, spec)) continue;
        f.ftCreationTime = f.ftLastAccessTime = f.ftLastWriteTime = V.pak_time;
        vf_add_found(o, &cap, &f);
    }
    if (!o->nfound) { vf_free(o); SetLastError(ERROR_FILE_NOT_FOUND); return INVALID_HANDLE_VALUE; }
    *fd = o->found[0];
    o->next = 1;
    return h;
}

static BOOL WINAPI vf_FindNextFileA(HANDLE h, LPWIN32_FIND_DATAA fd)
{
    vobj *o = vf_get(h);
    if (!o) return FindNextFileA(h, fd);
    if (o->next >= o->nfound) { SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
    *fd = o->found[o->next++];
    return TRUE;
}

static BOOL WINAPI vf_FindClose(HANDLE h)
{
    vobj *o = vf_get(h);
    if (!o) return FindClose(h);
    vf_free(o);
    return TRUE;
}

/* ini files (GTA2 Manager): changes go to the saves folder */
static const char *vf_ini(LPCSTR file, int write, char *path)
{
    int e = -1;
    int r = vf_resolve(file, write, path, &e);
    if (r == R_PATH && write) vf_copy_to_overlay(file, path);
    if (r == R_ENTRY) { char rel[MAX_PATH]; vf_rel(file, rel); vf_overlay(rel, path); vf_extract(e, path); return path; }
    return r == R_PATH ? path : file;
}

static DWORD WINAPI vf_GetPrivateProfileStringA(LPCSTR app, LPCSTR key, LPCSTR def, LPSTR out, DWORD n, LPCSTR file)
{
    char path[MAX_PATH];
    return GetPrivateProfileStringA(app, key, def, out, n, file ? vf_ini(file, 0, path) : NULL);
}

static BOOL WINAPI vf_WritePrivateProfileStringA(LPCSTR app, LPCSTR key, LPCSTR s, LPCSTR file)
{
    char path[MAX_PATH];
    return WritePrivateProfileStringA(app, key, s, file ? vf_ini(file, 1, path) : NULL);
}

/* ---------------------------------------------------------------- our own reads (datacheck.c)
 * A game file as the game itself gets it: saves folder, run folder, archive (single exe), or the plain file. */
BYTE *vfs_read_all(const char *path, DWORD *size)
{
    HANDLE h = vf_CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD n = vf_GetFileSize(h, NULL), got = 0, at = 0;
    BYTE *buf = n == INVALID_FILE_SIZE ? NULL : malloc(n ? n : 1);
    while (buf && at < n && vf_ReadFile(h, buf + at, n - at, &got, NULL) && got) at += got;
    vf_CloseHandle(h);
    if (buf && at != n) { free(buf); buf = NULL; }
    if (buf) *size = n;
    return buf;
}

/* the file names matching a pattern (folders left out); returns how many were stored */
int vfs_list(const char *pattern, char (*names)[MAX_PATH], int max)
{
    WIN32_FIND_DATAA fd;
    int n = 0;
    HANDLE h = vf_FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && n < max) lstrcpynA(names[n++], fd.cFileName, MAX_PATH);
    } while (vf_FindNextFileA(h, &fd));
    vf_FindClose(h);
    return n;
}

/* ---------------------------------------------------------------- setup */

/* Before the log is opened: the saves folder when running from GTA2.exe (log and settings go there). */
const char *vfs_saves_dir(void)
{
    if (!V.saves[0] && !GetEnvironmentVariableA("GTA2_SAVES", V.saves, sizeof V.saves)) V.saves[0] = 0;
    return V.saves[0] ? V.saves : NULL;
}

void vfs_init(void)
{
    char pakpath[MAX_PATH];
    if (!vfs_saves_dir() || !GetEnvironmentVariableA("GTA2_PAK", pakpath, sizeof pakpath)) return;
    InitializeCriticalSection(&V.cs);
    if (!GetLongPathNameA(g_game_dir, V.run, sizeof V.run)) lstrcpynA(V.run, g_game_dir, sizeof V.run);   /* the form vf_long_form gives */
    V.run_len = strlen(V.run);
    if (GetShortPathNameA(V.run, V.run_short, sizeof V.run_short)) V.run_short_len = strlen(V.run_short);
    V.pak = CreateFileA(pakpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, NULL);   /* DELETE: an update may rename the exe while it runs */
    if (V.pak == INVALID_HANDLE_VALUE) { gl_log("vfs: cannot open %s (error %lu)", pakpath, GetLastError()); return; }
    GetFileTime(V.pak, NULL, NULL, &V.pak_time);
    pak_footer ft;
    LARGE_INTEGER sz; GetFileSizeEx(V.pak, &sz);
    if (!vf_read_pak(sz.QuadPart - sizeof ft, &ft, sizeof ft) || memcmp(ft.magic, PAK_MAGIC, 8)) { gl_log("vfs: no archive in %s", pakpath); return; }
    V.n = (int)ft.count;
    V.ent = malloc(V.n * sizeof *V.ent); V.name = malloc(V.n * sizeof *V.name); V.order = malloc(V.n * sizeof *V.order);
    if (!vf_read_pak(ft.entries, V.ent, V.n * sizeof *V.ent)) { gl_log("vfs: archive damaged"); return; }
    uint32_t first = V.ent[0].name_off, len = (uint32_t)(ft.entries - first);
    char *names = malloc(len);
    if (!vf_read_pak(first, names, len)) { gl_log("vfs: archive damaged"); return; }
    for (int i = 0; i < V.n; i++) {
        V.name[i] = malloc(V.ent[i].name_len + 1);
        memcpy(V.name[i], names + (V.ent[i].name_off - first), V.ent[i].name_len);
        V.name[i][V.ent[i].name_len] = 0;
        V.order[i] = i;
    }
    free(names);
    qsort(V.order, V.n, sizeof *V.order, vf_cmp);
    V.on = 1;

    static const HookDef hooks[] = {
        { "kernel32.dll", "CreateFileA", (void *)vf_CreateFileA, 0 }, { "kernel32.dll", "ReadFile", (void *)vf_ReadFile, 0 },
        { "kernel32.dll", "WriteFile", (void *)vf_WriteFile, 0 }, { "kernel32.dll", "SetFilePointer", (void *)vf_SetFilePointer, 0 },
        { "kernel32.dll", "GetFileSize", (void *)vf_GetFileSize, 0 }, { "kernel32.dll", "GetFileType", (void *)vf_GetFileType, 0 },
        { "kernel32.dll", "GetFileTime", (void *)vf_GetFileTime, 0 }, { "kernel32.dll", "CloseHandle", (void *)vf_CloseHandle, 0 },
        { "kernel32.dll", "LockFile", (void *)vf_LockFile, 0 }, { "kernel32.dll", "UnlockFile", (void *)vf_UnlockFile, 0 },
        { "kernel32.dll", "FlushFileBuffers", (void *)vf_FlushFileBuffers, 0 }, { "kernel32.dll", "SetEndOfFile", (void *)vf_SetEndOfFile, 0 },
        { "kernel32.dll", "GetFileAttributesA", (void *)vf_GetFileAttributesA, 0 }, { "kernel32.dll", "SetFileAttributesA", (void *)vf_SetFileAttributesA, 0 },
        { "kernel32.dll", "DeleteFileA", (void *)vf_DeleteFileA, 0 }, { "kernel32.dll", "CopyFileA", (void *)vf_CopyFileA, 0 },
        { "kernel32.dll", "CreateDirectoryA", (void *)vf_CreateDirectoryA, 0 }, { "kernel32.dll", "OpenFile", (void *)vf_OpenFile, 0 },
        { "kernel32.dll", "FindFirstFileA", (void *)vf_FindFirstFileA, 0 }, { "kernel32.dll", "FindNextFileA", (void *)vf_FindNextFileA, 0 },
        { "kernel32.dll", "FindClose", (void *)vf_FindClose, 0 },
        { "kernel32.dll", "GetPrivateProfileStringA", (void *)vf_GetPrivateProfileStringA, 0 },
        { "kernel32.dll", "WritePrivateProfileStringA", (void *)vf_WritePrivateProfileStringA, 0 },
    };
    hooks_register(hooks, sizeof hooks / sizeof *hooks);
    gl_log("vfs: single exe, %d files in %s, saves in %s", V.n, pakpath, V.saves);
}
