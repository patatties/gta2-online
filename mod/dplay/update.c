/* Self-update of the public mod (gta2-online-<version>.zip installed into the player's own GTA2 folder).
 *
 * At start, one process asks GitHub for the latest release of patatties/gta2-online, in a background thread
 * (the game and GTA2 Manager never wait for it). A newer release's zip is downloaded and checked:
 *   - GitHub's SHA-256 digest of the asset, when the API gives one
 *   - every zip entry's CRC-32
 *   - its dplayx.dll is a 32-bit DLL that carries the marker "GTA2ONLINE-VERSION=<the release's version>"
 * Then the files of the zip that differ from ours are written as <name>.gta2online-new and swapped in. A
 * loaded DLL cannot be overwritten but can be renamed, so the current one becomes
 * <name>.<pid>.gta2online-old (deleted at a later start). The new version runs from the next start on;
 * GTA2 Manager shows "next start: <version>" next to its version label.
 *
 * Who checks: GTA2 Manager; gta2.exe only when it was not started by GTA2 Manager (GTA2_UPDATE_CHECKED is
 * inherited). A lock file keeps two processes from updating at once.
 * Never: in the one-file GTA2.exe (GTA2_PAK / saves folder: updated by its owner), in test mode
 * (GTA2_TEST=1), with GTA2_NOUPDATE=1, or when a file named "no-update" is in the game folder.
 * Tests: with GTA2_TEST=1, GTA2_UPDATE_URL=<url of a "latest release" JSON> (http allowed) points the check
 * at a local server instead of GitHub.
 */
#include "gta2online.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <stdio.h>
#include <string.h>

/* found in the new dplayx.dll before it is installed: proves the download is our DLL of that version */
__attribute__((used)) const char g_version_marker[] = "GTA2ONLINE-VERSION=" GTA2_VERSION;

#define UPDATE_API L"https://api.github.com/repos/patatties/gta2-online/releases/latest"
#define DOWNLOAD_PREFIX "https://github.com/patatties/gta2-online/releases/download/"
#define MAX_ZIP (32u << 20)

static char g_status[96] = "Off";
static char g_ready[32];                 /* version installed for the next start */
static BOOL g_test;

void update_status(char *out, size_t cap)
{
    if (g_ready[0]) snprintf(out, cap, "%s at next start", g_ready);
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

static int version_cmp(const char *a, const char *b)   /* "1.2.3", a leading 'v' is ignored */
{
    if (*a == 'v') a++;
    if (*b == 'v') b++;
    for (int i = 0; i < 3; i++) {
        long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
    return 0;
}

static BOOL version_ok(const char *v)   /* digits and dots only: it goes into a file name */
{
    if (!*v || strlen(v) > 20) return FALSE;
    for (; *v; v++) if (!(*v >= '0' && *v <= '9') && *v != '.') return FALSE;
    return TRUE;
}

/* GET a URL (https; http only in tests); returns a malloc'ed body with a 0 after it, or NULL */
static BYTE *http_get(const char *url8, DWORD *size, DWORD timeout_ms, DWORD max)
{
    WCHAR url[2048], host[256], path[2048];
    if (!MultiByteToWideChar(CP_UTF8, 0, url8, -1, url, 2048)) return NULL;
    URL_COMPONENTSW uc = { sizeof uc };
    uc.lpszHostName = host; uc.dwHostNameLength = 256; uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url, 0, 0, &uc)) return NULL;
    if (uc.nScheme != INTERNET_SCHEME_HTTPS && !g_test) return NULL;
    if (uc.dwExtraInfoLength && uc.lpszExtraInfo) wcsncat(path, uc.lpszExtraInfo, 2047 - wcslen(path));
    BYTE *body = NULL;
    DWORD len = 0, cap = 0;
    BOOL ok = FALSE;
    HINTERNET s = WinHttpOpen(L"gta2-online-updater/" GTA2_VERSION_W, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    if (!s) s = WinHttpOpen(L"gta2-online-updater/" GTA2_VERSION_W, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL, NULL, 0);   /* before Windows 8.1 */
    if (!s) return NULL;
    WinHttpSetTimeouts(s, timeout_ms, timeout_ms, timeout_ms, timeout_ms);
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0), r = NULL;
    if (c) r = WinHttpOpenRequest(c, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                  uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    DWORD status = 0, sl = sizeof status;
    if (r && WinHttpSendRequest(r, L"Accept: application/vnd.github+json\r\n", (DWORD)-1, NULL, 0, 0, 0) &&
        WinHttpReceiveResponse(r, NULL) &&
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &sl, NULL) && status == 200) {
        ok = TRUE;
        for (;;) {
            DWORD avail = 0, got = 0;
            if (!WinHttpQueryDataAvailable(r, &avail)) { ok = FALSE; break; }
            if (!avail) break;
            if (len + avail > max) { ok = FALSE; break; }
            if (len + avail + 1 > cap) {
                cap = (len + avail + 1) * 2;
                BYTE *nb = realloc(body, cap);
                if (!nb) { ok = FALSE; break; }
                body = nb;
            }
            if (!WinHttpReadData(r, body + len, avail, &got) || !got) { ok = FALSE; break; }
            len += got;
        }
    } else if (status) gl_log("update: %s answered HTTP %lu", url8, status);
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    if (!ok || !body) { free(body); return NULL; }
    body[len] = 0;
    *size = len;
    return body;
}

/* "key": "value" in a JSON text, the first one in [from, end); FALSE when absent or not a string */
static BOOL json_str(const char *from, const char *end, const char *key, char *out, size_t n)
{
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(from, pat);
    if (!p || (end && p >= end)) return FALSE;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p++ != ':') return FALSE;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p++ != '"') return FALSE;
    size_t k = 0;
    while (*p && *p != '"' && *p != '\\' && k + 1 < n) out[k++] = *p++;
    out[k] = 0;
    return *p == '"';
}

static BOOL sha256(const BYTE *data, DWORD len, BYTE out[32])
{
    BCRYPT_ALG_HANDLE alg;
    BCRYPT_HASH_HANDLE h;
    BOOL ok = FALSE;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0) return FALSE;
    if (BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) == 0) {
        ok = BCryptHashData(h, (PUCHAR)data, len, 0) == 0 && BCryptFinishHash(h, out, 32, 0) == 0;
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

static DWORD crc32(const BYTE *p, DWORD n)
{
    static DWORD table[256];
    if (!table[1])
        for (DWORD i = 0; i < 256; i++) {
            DWORD c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    DWORD c = 0xFFFFFFFFu;
    while (n--) c = table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* ---------------------------------------------------------------- inflate (RFC 1951, after zlib's puff.c) */

typedef struct {
    const BYTE *in; DWORD in_len, in_pos;
    BYTE *out; DWORD out_len, out_pos;
    DWORD bitbuf; int bitcnt;
    int err;
} Inf;
typedef struct { short count[16], symbol[288]; } Huff;

static int inf_bits(Inf *s, int need)
{
    DWORD v = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->in_pos >= s->in_len) { s->err = 1; return 0; }
        v |= (DWORD)s->in[s->in_pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = v >> need;
    s->bitcnt -= need;
    return (int)(v & ((1u << need) - 1));
}

static int inf_decode(Inf *s, const Huff *h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        code |= inf_bits(s, 1);
        if (s->err) return -1;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    s->err = 1;
    return -1;
}

static int inf_build(Huff *h, const short *length, int n)   /* 0: ok (incomplete codes allowed) */
{
    short offs[16];
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[length[i]]++;
    if (h->count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len < 16; len++) { left <<= 1; left -= h->count[len]; if (left < 0) return -1; }
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = offs[len] + h->count[len];
    for (int i = 0; i < n; i++) if (length[i]) h->symbol[offs[length[i]]++] = (short)i;
    return 0;
}

static int inf_codes(Inf *s, const Huff *lit, const Huff *dist)
{
    static const short lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const short lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const short dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static const short dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
    for (;;) {
        int sym = inf_decode(s, lit);
        if (sym < 0 || s->err) return -1;
        if (sym < 256) {
            if (s->out_pos >= s->out_len) return -1;
            s->out[s->out_pos++] = (BYTE)sym;
        } else if (sym == 256) return 0;
        else {
            sym -= 257;
            if (sym >= 29) return -1;
            int len = lbase[sym] + inf_bits(s, lext[sym]);
            int ds = inf_decode(s, dist);
            if (ds < 0 || ds >= 30 || s->err) return -1;
            DWORD d = (DWORD)(dbase[ds] + inf_bits(s, dext[ds]));
            if (s->err || d > s->out_pos || s->out_pos + len > s->out_len) return -1;
            for (; len; len--, s->out_pos++) s->out[s->out_pos] = s->out[s->out_pos - d];
        }
    }
}

static BOOL inflate_raw(const BYTE *in, DWORD in_len, BYTE *out, DWORD out_len)
{
    Inf s = { in, in_len, 0, out, out_len, 0, 0, 0, 0 };
    static const BYTE order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    Huff lit, dist;
    short len[320];
    int last;
    do {
        last = inf_bits(&s, 1);
        int type = inf_bits(&s, 2);
        if (s.err) return FALSE;
        if (type == 0) {                                   /* stored */
            s.bitbuf = 0; s.bitcnt = 0;
            if (s.in_pos + 4 > s.in_len) return FALSE;
            DWORD n = s.in[s.in_pos] | s.in[s.in_pos + 1] << 8;
            if ((n ^ (s.in[s.in_pos + 2] | s.in[s.in_pos + 3] << 8)) != 0xFFFF) return FALSE;
            s.in_pos += 4;
            if (s.in_pos + n > s.in_len || s.out_pos + n > s.out_len) return FALSE;
            memcpy(s.out + s.out_pos, s.in + s.in_pos, n);
            s.in_pos += n; s.out_pos += n;
            continue;
        }
        if (type == 1) {                                   /* fixed codes */
            int i = 0;
            for (; i < 144; i++) len[i] = 8;
            for (; i < 256; i++) len[i] = 9;
            for (; i < 280; i++) len[i] = 7;
            for (; i < 288; i++) len[i] = 8;
            inf_build(&lit, len, 288);
            for (i = 0; i < 30; i++) len[i] = 5;
            inf_build(&dist, len, 30);
        } else if (type == 2) {                            /* dynamic codes */
            int nlen = inf_bits(&s, 5) + 257, ndist = inf_bits(&s, 5) + 1, ncode = inf_bits(&s, 4) + 4;
            if (s.err || nlen > 286 || ndist > 30) return FALSE;
            memset(len, 0, sizeof len);
            for (int i = 0; i < ncode; i++) len[order[i]] = (short)inf_bits(&s, 3);
            if (s.err || inf_build(&lit, len, 19)) return FALSE;
            int i = 0;
            while (i < nlen + ndist) {
                int sym = inf_decode(&s, &lit);
                if (sym < 0 || s.err) return FALSE;
                if (sym < 16) { len[i++] = (short)sym; continue; }
                short v = 0;
                int rep;
                if (sym == 16) { if (!i) return FALSE; v = len[i - 1]; rep = 3 + inf_bits(&s, 2); }
                else if (sym == 17) rep = 3 + inf_bits(&s, 3);
                else rep = 11 + inf_bits(&s, 7);
                if (s.err || i + rep > nlen + ndist) return FALSE;
                while (rep--) len[i++] = v;
            }
            if (!len[256] || inf_build(&lit, len, nlen) || inf_build(&dist, len + nlen, ndist)) return FALSE;
        } else return FALSE;
        if (inf_codes(&s, &lit, &dist)) return FALSE;
    } while (!last);
    return s.out_pos == s.out_len;
}

/* ---------------------------------------------------------------- zip */

#define MAX_FILES 16
typedef struct { char name[64]; BYTE *data; DWORD size; } ZFile;

static DWORD rd16(const BYTE *p) { return p[0] | p[1] << 8; }
static DWORD rd32(const BYTE *p) { return p[0] | p[1] << 8 | p[2] << 16 | (DWORD)p[3] << 24; }

/* files of the release that may replace ours: plain names in the game folder, never Rockstar's files,
 * dgVoodoo or the player's settings */
static BOOL name_allowed(const char *n)
{
    static const char *deny[] = { "ddraw.dll", "d3dimm.dll", "3dfx.dll", "d3dpoly.dll", "dmaglide.dll", "dmavideo.dll",
                                  "polygon.dll", "binkw32.dll", "d3ddll.dll", "mss32.dll", "readme.txt", "license.txt" };
    if (!*n || strpbrk(n, "/\\:") || strstr(n, "..") || n[0] == '.') return FALSE;
    for (size_t i = 0; i < sizeof deny / sizeof *deny; i++) if (!_stricmp(n, deny[i])) return FALSE;
    if (!_stricmp(n, "LICENSE")) return TRUE;
    const char *ext = strrchr(n, '.');
    return ext && (!_stricmp(ext, ".dll") || !_stricmp(ext, ".ps1") || !_stricmp(ext, ".cmd") || !_stricmp(ext, ".txt") || !_stricmp(ext, ".md"));
}

static int zip_read(const BYTE *z, DWORD n, ZFile *files)   /* allowed entries, CRC-checked; -1 on a bad zip */
{
    if (n < 22) return -1;
    DWORD e = n - 22;
    for (DWORD stop = n > 65557 ? n - 65557 : 0; e > stop && rd32(z + e) != 0x06054b50; e--) ;
    if (rd32(z + e) != 0x06054b50) return -1;
    DWORD count = rd16(z + e + 10), cd = rd32(z + e + 16);
    int nf = 0;
    for (DWORD i = 0; i < count; i++) {
        if (cd + 46 > n || rd32(z + cd) != 0x02014b50) return -1;
        const BYTE *h = z + cd;
        DWORD flags = rd16(h + 8), method = rd16(h + 10), crc = rd32(h + 16), csize = rd32(h + 20), usize = rd32(h + 24);
        DWORD nlen = rd16(h + 28), xlen = rd16(h + 30), clen = rd16(h + 32), loc = rd32(h + 42);
        if (cd + 46 + nlen > n) return -1;
        char name[64];
        BOOL fits = nlen < sizeof name;
        if (fits) { memcpy(name, h + 46, nlen); name[nlen] = 0; }
        cd += 46 + nlen + xlen + clen;
        if (!fits || !name_allowed(name)) continue;
        if ((flags & 1) || (method != 0 && method != 8) || usize > MAX_ZIP || nf >= MAX_FILES) return -1;
        if (loc + 30 > n || rd32(z + loc) != 0x04034b50) return -1;
        DWORD data = loc + 30 + rd16(z + loc + 26) + rd16(z + loc + 28);
        if (data > n || csize > n - data) return -1;
        BYTE *out = malloc(usize ? usize : 1);
        if (!out) return -1;
        BOOL ok = method == 0 ? (csize == usize && (memcpy(out, z + data, usize), TRUE)) : inflate_raw(z + data, csize, out, usize);
        if (!ok || crc32(out, usize) != crc) { free(out); gl_log("update: %s in the zip is damaged", name); return -1; }
        lstrcpynA(files[nf].name, name, sizeof files[nf].name);
        files[nf].data = out;
        files[nf].size = usize;
        nf++;
    }
    return nf;
}

/* our 32-bit DLL of exactly this version */
static BOOL dll_ok(const ZFile *f, const char *version)
{
    const BYTE *p = f->data;
    if (f->size < 4096 || p[0] != 'M' || p[1] != 'Z') return FALSE;
    DWORD pe = rd32(p + 0x3C);
    if (pe > f->size - 24 || rd32(p + pe) != 0x00004550 || rd16(p + pe + 4) != 0x14C || !(rd16(p + pe + 22) & 0x2000)) return FALSE;
    char marker[64];
    int ml = snprintf(marker, sizeof marker, "GTA2ONLINE-VERSION=%s", version) + 1;   /* with its 0 */
    for (DWORD i = 0; i + ml <= f->size; i++)
        if (p[i] == 'G' && !memcmp(p + i, marker, ml)) return TRUE;
    return FALSE;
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
    char api[1024];
    if (g_test) GetEnvironmentVariableA("GTA2_UPDATE_URL", api, sizeof api);
    else WideCharToMultiByte(CP_UTF8, 0, UPDATE_API, -1, api, sizeof api, NULL, NULL);

    DWORD n = 0;
    char *json = (char *)http_get(api, &n, 4000, 1u << 20);
    if (!json) { gl_log("update: no answer from %s (offline?)", api); lstrcpynA(g_status, "On (no answer)", sizeof g_status); return; }
    char tag[32] = "", version[32], url[1024] = "", want[64], digest[96] = "";
    json_str(json, NULL, "tag_name", tag, sizeof tag);
    lstrcpynA(version, tag[0] == 'v' ? tag + 1 : tag, sizeof version);
    if (!version_ok(version)) { gl_log("update: no usable release (tag '%s')", tag); free(json); lstrcpynA(g_status, "On", sizeof g_status); return; }
    if (version_cmp(version, GTA2_VERSION) <= 0) {
        gl_log("update: up to date (%s, latest release %s)", GTA2_VERSION, version);
        free(json);
        lstrcpynA(g_status, "On (up to date)", sizeof g_status);
        return;
    }
    /* the asset gta2-online-<version>.zip; its digest is between the previous asset's URL and its own */
    snprintf(want, sizeof want, "/gta2-online-%s.zip", version);
    const char *prev = strstr(json, "\"assets\"");
    BOOL found = FALSE;
    for (const char *a = prev ? strstr(prev, "\"browser_download_url\"") : NULL; a; a = strstr(a + 1, "\"browser_download_url\"")) {
        size_t ul, wl = strlen(want);
        if (json_str(a, NULL, "browser_download_url", url, sizeof url) && (ul = strlen(url)) > wl && !strcmp(url + ul - wl, want)) {
            char d[96];
            for (const char *p = strstr(prev, "\"digest\""); p && p < a; p = strstr(p + 1, "\"digest\""))
                if (json_str(p, a, "digest", d, sizeof d)) lstrcpynA(digest, d, sizeof digest); else digest[0] = 0;
            found = TRUE;
            break;
        }
        prev = a + 1;
    }
    free(json);
    if (!found) { gl_log("update: release %s has no gta2-online-%s.zip", tag, version); return; }
    if (!g_test && strncmp(url, DOWNLOAD_PREFIX, strlen(DOWNLOAD_PREFIX))) { gl_log("update: unexpected download address %s", url); return; }

    gl_log("update: %s -> %s, downloading %s", GTA2_VERSION, version, url);
    BYTE *zip = http_get(url, &n, 20000, MAX_ZIP);
    if (!zip) { gl_log("update: download failed"); return; }
    if (!_strnicmp(digest, "sha256:", 7)) {
        BYTE h[32];
        char hex[65];
        if (!sha256(zip, n, h)) { gl_log("update: SHA-256 failed"); free(zip); return; }
        for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", h[i]);
        if (_stricmp(hex, digest + 7)) { gl_log("update: the download's SHA-256 %s is not GitHub's %s, not installed", hex, digest + 7); free(zip); return; }
        gl_log("update: SHA-256 matches GitHub's digest");
    } else gl_log("update: GitHub gave no digest for the asset; checking the zip's contents only");

    ZFile files[MAX_FILES];
    int nf = zip_read(zip, n, files);
    free(zip);
    if (nf < 0) { gl_log("update: the download is not a usable zip, not installed"); return; }
    BOOL dll = FALSE;
    for (int i = 0; i < nf; i++) if (!_stricmp(files[i].name, "dplayx.dll")) dll = dll_ok(&files[i], version);
    if (!dll) gl_log("update: the zip has no dplayx.dll of version %s, not installed", version);
    else if (install(files, nf)) {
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
    check();
    CloseHandle(lock);
    return 0;
}

/* DllMain: decides whether this process checks (the check itself runs in its own thread) */
void update_init(void)
{
    if (vfs_saves_dir() || GetEnvironmentVariableA("GTA2_PAK", NULL, 0)) {
        lstrcpynA(g_status, "Off (GTA2.exe)", sizeof g_status);
        gl_log("update: off in the one-file GTA2.exe");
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
    g_test = env_is("GTA2_TEST", "1");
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
