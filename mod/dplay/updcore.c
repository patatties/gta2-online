/* What the two updaters share (see updcore.h): HTTPS download, GitHub's release JSON, SHA-256, a small inflate
 * and zip reader, and the check that a dplayx.dll is ours and of the expected version. */
#include "updcore.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <ctype.h>

static void log_none(const char *fmt, ...) { (void)fmt; }
void (*upd_log)(const char *fmt, ...) = log_none;
BOOL upd_allow_http;
const WCHAR *upd_agent = L"gta2-online-updater";

int upd_version_cmp(const char *a, const char *b)   /* "1.2.3", a leading 'v' is ignored */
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

BOOL upd_version_ok(const char *v)   /* digits and dots only: it goes into a file name */
{
    if (!*v || strlen(v) > 20) return FALSE;
    for (; *v; v++) if (!(*v >= '0' && *v <= '9') && *v != '.') return FALSE;
    return TRUE;
}

/* GET a URL (https; http only in tests); returns a malloc'ed body with a 0 after it, or NULL */
BYTE *upd_http_get(const char *url8, DWORD *size, DWORD timeout_ms, DWORD max) { return upd_http_get_p(url8, size, timeout_ms, max, NULL); }

/* with `progress`: called with bytes so far and the total (0 when the server gives no length) */
BYTE *upd_http_get_p(const char *url8, DWORD *size, DWORD timeout_ms, DWORD max, void (*progress)(DWORD done, DWORD total))
{
    WCHAR url[2048], host[256], path[2048];
    if (!MultiByteToWideChar(CP_UTF8, 0, url8, -1, url, 2048)) return NULL;
    URL_COMPONENTSW uc = { sizeof uc };
    uc.lpszHostName = host; uc.dwHostNameLength = 256; uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url, 0, 0, &uc)) return NULL;
    if (uc.nScheme != INTERNET_SCHEME_HTTPS && !upd_allow_http) return NULL;
    if (uc.dwExtraInfoLength && uc.lpszExtraInfo) wcsncat(path, uc.lpszExtraInfo, 2047 - wcslen(path));
    BYTE *body = NULL;
    DWORD len = 0, cap = 0;
    BOOL ok = FALSE;
    HINTERNET s = WinHttpOpen(upd_agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    if (!s) s = WinHttpOpen(upd_agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL, NULL, 0);   /* before Windows 8.1 */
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
        DWORD total = 0, tl = sizeof total;
        if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, NULL, &total, &tl, NULL)) total = 0;
        if (progress) progress(0, total);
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
            if (progress) progress(len, total);
        }
    } else if (status) upd_log("update: %s answered HTTP %lu", url8, status);
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    if (!ok || !body) { free(body); return NULL; }
    body[len] = 0;
    *size = len;
    return body;
}

/* "key": "value" in a JSON text, the first one in [from, end); FALSE when absent or not a string */
BOOL upd_json_str(const char *from, const char *end, const char *key, char *out, size_t n)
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

/* a JSON true/false value of `key` in [from, end) */
static BOOL upd_json_bool(const char *from, const char *end, const char *key, BOOL *out)
{
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(from, pat);
    if (!p || (end && p >= end)) return FALSE;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p++ != ':') return FALSE;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (!strncmp(p, "true", 4)) { *out = TRUE; return TRUE; }
    if (!strncmp(p, "false", 5)) { *out = FALSE; return TRUE; }
    return FALSE;
}

BOOL upd_sha256(const BYTE *data, DWORD len, BYTE out[32])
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

int upd_zip_read(const BYTE *z, DWORD n, ZFile *files)   /* allowed entries, CRC-checked; -1 on a bad zip */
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
        if (!ok || crc32(out, usize) != crc) { free(out); upd_log("update: %s in the zip is damaged", name); return -1; }
        lstrcpynA(files[nf].name, name, sizeof files[nf].name);
        files[nf].data = out;
        files[nf].size = usize;
        nf++;
    }
    return nf;
}

/* our 32-bit DLL of exactly this version */
BOOL upd_dll_bytes_ok(const BYTE *p, DWORD size, const char *version)
{
    if (size < 4096 || p[0] != 'M' || p[1] != 'Z') return FALSE;
    DWORD pe = rd32(p + 0x3C);
    if (pe > size - 24 || rd32(p + pe) != 0x00004550 || rd16(p + pe + 4) != 0x14C || !(rd16(p + pe + 22) & 0x2000)) return FALSE;
    char marker[64];
    int ml = snprintf(marker, sizeof marker, "GTA2ONLINE-VERSION=%s", version) + 1;   /* with its 0 */
    for (DWORD i = 0; i + ml <= size; i++)
        if (p[i] == 'G' && !memcmp(p + i, marker, ml)) return TRUE;
    return FALSE;
}

BOOL upd_dll_ok(const ZFile *f, const char *version) { return upd_dll_bytes_ok(f->data, f->size, version); }

/* a launcher/stub exe for the one-file GTA2.exe: a small 32-bit GUI PE carrying `version` as a wide (resource)
 * string, and never the whole game in one exe (no appended G2PAK001 archive) */
BOOL upd_stub_bytes_ok(const BYTE *p, DWORD size, const char *version)
{
    if (size < 4096 || size > MAX_STUB || p[0] != 'M' || p[1] != 'Z') return FALSE;
    DWORD pe = rd32(p + 0x3C);
    if (pe > size - 24 || rd32(p + pe) != 0x00004550) return FALSE;
    if (rd16(p + pe + 4) != 0x14C) return FALSE;                 /* i386 */
    if (rd16(p + pe + 22) & 0x2000) return FALSE;                /* a DLL, not the launcher exe */
    if (rd16(p + pe + 24) != 0x10B) return FALSE;                /* PE32 */
    if (rd16(p + pe + 24 + 68) != 2) return FALSE;               /* GUI subsystem, no console window */
    if (size >= 24 && !memcmp(p + size - 24, "G2PAK001", 8)) return FALSE;   /* a full repack, not a stub */
    if (version && *version) {
        wchar_t wv[40];
        size_t n = strlen(version);
        if (n >= sizeof wv / sizeof *wv) return FALSE;
        for (size_t i = 0; i <= n; i++) wv[i] = (wchar_t)(unsigned char)version[i];
        const BYTE *needle = (const BYTE *)wv;
        DWORD nb = (DWORD)((n + 1) * sizeof(wchar_t));
        BOOL found = FALSE;
        for (DWORD i = 0; i + nb <= size; i++)
            if (p[i] == needle[0] && !memcmp(p + i, needle, nb)) { found = TRUE; break; }
        if (!found) return FALSE;
    }
    return TRUE;
}

/* ---------------------------------------------------------------- the whole check */

typedef struct { char zip_url[1024], zip_digest[96], stub_url[1024], stub_digest[96], sums_url[1024], sums_digest[96]; } RelAssets;

static const char *url_base(const char *u)
{
    const char *s = strrchr(u, '/');
    return s ? s + 1 : u;
}

static void to_hex(const BYTE h[32], char out[65])
{
    for (int i = 0; i < 32; i++) snprintf(out + i * 2, 3, "%02x", h[i]);
    out[64] = 0;
}

static BOOL digest_hex(const char *digest, char out[65])   /* "sha256:<64 hex>" -> lower-case hex */
{
    out[0] = 0;
    if (!digest || _strnicmp(digest, "sha256:", 7)) return FALSE;
    const char *h = digest + 7;
    if (strlen(h) != 64) return FALSE;
    for (int i = 0; i < 64; i++) if (!isxdigit((unsigned char)h[i])) return FALSE;
    for (int i = 0; i < 64; i++) out[i] = (char)tolower((unsigned char)h[i]);
    out[64] = 0;
    return TRUE;
}

/* "<64 hex>  <name>" or "<64 hex> *<name>" lines of a checksums.txt */
static BOOL checksum_lookup(const char *txt, DWORD n, const char *name, char out[65])
{
    out[0] = 0;
    const char *p = txt, *end = txt + n;
    while (p < end) {
        const char *e = p;
        while (e < end && *e != '\n') e++;
        char line[256];
        size_t len = (size_t)(e - p);
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, p, len); line[len] = 0;
        while (len && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t')) line[--len] = 0;
        char *t = line;
        while (*t == ' ' || *t == '\t') t++;
        if (*t && *t != '#') {
            char *sp = t;
            while (*sp && *sp != ' ' && *sp != '\t') sp++;
            if (*sp) {
                *sp++ = 0;
                while (*sp == ' ' || *sp == '\t') sp++;
                if (*sp == '*') sp++;
                if (!_stricmp(sp, name) && strlen(t) == 64) {
                    BOOL hex = TRUE;
                    for (int i = 0; i < 64; i++) { if (!isxdigit((unsigned char)t[i])) { hex = FALSE; break; } out[i] = (char)tolower((unsigned char)t[i]); }
                    if (hex) { out[64] = 0; return TRUE; }
                }
            }
        }
        p = e < end ? e + 1 : end;
    }
    return FALSE;
}

/* the zip, stub and checksums.txt URLs and GitHub digests of one release object */
static void scan_assets(const char *rel, const char *end, const char *v, RelAssets *ra)
{
    memset(ra, 0, sizeof *ra);
    const char *as = strstr(rel, "\"assets\"");
    if (!as || (end && as >= end)) return;
    char zipname[64], stubname[64];
    snprintf(zipname, sizeof zipname, "gta2-online-%s.zip", v);
    snprintf(stubname, sizeof stubname, "gta2-repack-stub-%s.exe", v);
    const char *prev = as;
    for (const char *a = strstr(as, "\"browser_download_url\""); a && (!end || a < end); a = strstr(a + 1, "\"browser_download_url\"")) {
        char u[1024], d[96];
        if (!upd_json_str(a, end, "browser_download_url", u, sizeof u)) { prev = a + 1; continue; }
        /* an asset's "digest" lies between the previous asset's URL and its own */
        d[0] = 0;
        for (const char *p = strstr(prev, "\"digest\""); p && p < a && (!end || p < end); p = strstr(p + 1, "\"digest\"")) {
            char x[96];
            if (upd_json_str(p, a, "digest", x, sizeof x)) lstrcpynA(d, x, sizeof d); else d[0] = 0;
        }
        const char *base = url_base(u);
        if (!_stricmp(base, "checksums.txt")) { lstrcpynA(ra->sums_url, u, sizeof ra->sums_url); lstrcpynA(ra->sums_digest, d, sizeof ra->sums_digest); }
        else if (!_stricmp(base, zipname)) { lstrcpynA(ra->zip_url, u, sizeof ra->zip_url); lstrcpynA(ra->zip_digest, d, sizeof ra->zip_digest); }
        else if (!_stricmp(base, stubname)) { lstrcpynA(ra->stub_url, u, sizeof ra->stub_url); lstrcpynA(ra->stub_digest, d, sizeof ra->stub_digest); }
        prev = a + 1;
    }
}

int upd_fetch(const char *api, const char *current, char version[32], ZFile files[MAX_FILES], int *nf,
              DWORD api_timeout_ms, BOOL (*found_cb)(const char *version), void (*progress)(DWORD done, DWORD total))
{
    return upd_fetch_ex(api, current, version, files, nf, api_timeout_ms, found_cb, progress, NULL);
}

int upd_fetch_ex(const char *api, const char *current, char version[32], ZFile files[MAX_FILES], int *nf,
                 DWORD api_timeout_ms, BOOL (*found_cb)(const char *version), void (*progress)(DWORD done, DWORD total),
                 ZFile *stub)
{
    *nf = 0;
    version[0] = 0;
    if (stub) { stub->name[0] = 0; stub->data = NULL; stub->size = 0; }
    DWORD n = 0;
    char *json = (char *)upd_http_get(api, &n, api_timeout_ms, 4u << 20);
    if (!json) { upd_log("update: no answer from %s (offline?)", api); return UPD_OFFLINE; }

    /* every release in the answer: from its "tag_name" to the next one (GitHub puts "assets" after
     * "tag_name"); drafts and prereleases are skipped; the newest version above `current` with our zip wins */
    char best_tag[32] = "";
    RelAssets best;
    memset(&best, 0, sizeof best);
    for (const char *t = strstr(json, "\"tag_name\""); t; ) {
        const char *next = strstr(t + 1, "\"tag_name\"");
        char tag[32] = "", v[32];
        upd_json_str(t, next, "tag_name", tag, sizeof tag);
        lstrcpynA(v, tag[0] == 'v' ? tag + 1 : tag, sizeof v);
        BOOL draft = FALSE, pre = FALSE;
        if (upd_json_bool(t, next, "draft", &draft) && draft) { t = next; continue; }
        if (upd_json_bool(t, next, "prerelease", &pre) && pre) { t = next; continue; }
        if (upd_version_ok(v) && upd_version_cmp(v, current) > 0 && (!version[0] || upd_version_cmp(v, version) > 0)) {
            RelAssets ra;
            scan_assets(t, next, v, &ra);
            if (ra.zip_url[0]) {
                lstrcpynA(version, v, 32);
                lstrcpynA(best_tag, tag, sizeof best_tag);
                best = ra;
            }
        }
        t = next;
    }
    free(json);
    if (!version[0]) { upd_log("update: up to date (%s)", current); return UPD_CURRENT; }
    if (!upd_allow_http && strncmp(best.zip_url, UPD_DOWNLOAD_PREFIX, strlen(UPD_DOWNLOAD_PREFIX))) {
        upd_log("update: unexpected download address %s", best.zip_url);
        return UPD_FAILED;
    }
    if (found_cb && !found_cb(version)) { upd_log("update: %s -> %s (%s) found", current, version, best_tag); return UPD_FOUND; }

    /* checksums.txt of the release, when it has one: its SHA-256 entries beside GitHub's asset digests */
    char *sums = NULL;
    DWORD sums_n = 0;
    if (best.sums_url[0]) {
        char want[65];
        DWORD sn = 0;
        char *s = (char *)upd_http_get(best.sums_url, &sn, 15000, 256u << 10);
        if (!s) upd_log("update: could not download checksums.txt");
        else if (digest_hex(best.sums_digest, want)) {
            BYTE h[32]; char got[65]; got[0] = 0;
            if (upd_sha256((const BYTE *)s, sn, h)) to_hex(h, got);
            if (_stricmp(got, want)) {
                upd_log("update: checksums.txt SHA-256 %s is not GitHub's %s, not installed", got, want);
                free(s); return UPD_FAILED;
            }
            upd_log("update: checksums.txt matches GitHub's digest");
            sums = s; sums_n = sn;
        } else { sums = s; sums_n = sn; }
    }

    char zip_name[64];
    snprintf(zip_name, sizeof zip_name, "gta2-online-%s.zip", version);
    char zip_sum[65] = "", zip_dg[65] = "";
    if (sums) checksum_lookup(sums, sums_n, zip_name, zip_sum);
    digest_hex(best.zip_digest, zip_dg);
    if (zip_sum[0] && zip_dg[0] && _stricmp(zip_sum, zip_dg)) {
        upd_log("update: checksums.txt SHA-256 %s disagrees with GitHub's digest %s, not installed", zip_sum, zip_dg);
        free(sums); return UPD_FAILED;
    }
    if (!zip_sum[0] && !zip_dg[0]) {
        upd_log("update: no SHA-256 digest or checksum for %s, not installed", zip_name);
        free(sums); return UPD_FAILED;
    }
    const char *zip_expect = zip_sum[0] ? zip_sum : zip_dg;
    const char *zip_source = zip_sum[0] ? "checksums.txt" : "GitHub's digest";

    upd_log("update: %s -> %s (%s), downloading %s", current, version, best_tag, best.zip_url);
    BYTE *zip = upd_http_get_p(best.zip_url, &n, 30000, MAX_ZIP, progress);
    if (!zip) { upd_log("update: download failed"); free(sums); return UPD_FAILED; }
    BYTE h[32];
    char hex[65]; hex[0] = 0;
    if (!upd_sha256(zip, n, h)) { upd_log("update: SHA-256 failed"); free(zip); free(sums); return UPD_FAILED; }
    to_hex(h, hex);
    if (_stricmp(hex, zip_expect)) {
        upd_log("update: the download's SHA-256 %s is not %s's %s, not installed", hex, zip_source, zip_expect);
        free(zip); free(sums); return UPD_FAILED;
    }
    upd_log("update: SHA-256 matches %s", zip_source);

    /* optional launcher/stub asset: used only with a matching SHA-256 and a valid small GUI PE of this version */
    if (stub && best.stub_url[0]) {
        char stub_name[64];
        snprintf(stub_name, sizeof stub_name, "gta2-repack-stub-%s.exe", version);
        char stub_sum[65] = "", stub_dg[65] = "";
        if (sums) checksum_lookup(sums, sums_n, stub_name, stub_sum);
        digest_hex(best.stub_digest, stub_dg);
        if (stub_sum[0] && stub_dg[0] && _stricmp(stub_sum, stub_dg))
            upd_log("update: checksums.txt disagrees with GitHub's digest for %s, keeping the current launcher", stub_name);
        else if (!stub_sum[0] && !stub_dg[0])
            upd_log("update: no SHA-256 digest or checksum for %s, keeping the current launcher", stub_name);
        else {
            const char *want = stub_sum[0] ? stub_sum : stub_dg;
            const char *src = stub_sum[0] ? "checksums.txt" : "GitHub's digest";
            DWORD sn = 0;
            BYTE *s = upd_http_get(best.stub_url, &sn, 30000, MAX_STUB);
            if (!s) upd_log("update: download of %s failed, keeping the current launcher", stub_name);
            else {
                BYTE sh[32]; char shx[65]; shx[0] = 0;
                if (upd_sha256(s, sn, sh)) to_hex(sh, shx);
                if (_stricmp(shx, want))
                    upd_log("update: %s SHA-256 %s is not %s's %s, keeping the current launcher", stub_name, shx, src, want);
                else if (!upd_stub_bytes_ok(s, sn, version))
                    upd_log("update: %s is not a valid GTA2 launcher stub for %s, keeping the current launcher", stub_name, version);
                else {
                    lstrcpynA(stub->name, "stub.exe", sizeof stub->name);
                    stub->data = s; stub->size = sn;
                    s = NULL;
                    upd_log("update: launcher stub %s verified (SHA-256 matches %s)", stub_name, src);
                }
                free(s);
            }
        }
    }
    free(sums);

    int k = upd_zip_read(zip, n, files);
    free(zip);
    if (k < 0) { upd_log("update: the download is not a usable zip, not installed"); if (stub) { free(stub->data); stub->data = NULL; stub->size = 0; stub->name[0] = 0; } return UPD_FAILED; }
    BOOL dll = FALSE;
    for (int i = 0; i < k; i++) if (!_stricmp(files[i].name, "dplayx.dll")) dll = upd_dll_ok(&files[i], version);
    if (!dll) {
        upd_log("update: the zip has no dplayx.dll of version %s, not installed", version);
        for (int i = 0; i < k; i++) free(files[i].data);
        if (stub) { free(stub->data); stub->data = NULL; stub->size = 0; stub->name[0] = 0; }
        return UPD_FAILED;
    }
    *nf = k;
    return UPD_GOT;
}

/* ---------------------------------------------------------------- the one-file GTA2.exe's cache */

static BOOL write_whole(const char *path, const BYTE *data, DWORD n)
{
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    DWORD w = 0;
    BOOL ok = WriteFile(h, data, n, &w, NULL) && w == n && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) DeleteFileA(path);
    return ok;
}

BOOL upd_cache_store(const char *root, const char *version, const ZFile *files, int nf, const ZFile *stub)
{
    char tmp[MAX_PATH], dst[MAX_PATH], p[MAX_PATH];
    CreateDirectoryA(root, NULL);
    snprintf(dst, sizeof dst, "%s\\%s", root, version);
    if (upd_cache_version_ok(root, version)) return TRUE;          /* another start got it already */
    snprintf(tmp, sizeof tmp, "%s\\%s.%lu.tmp", root, version, GetCurrentProcessId());
    CreateDirectoryA(tmp, NULL);
    BOOL ok = TRUE;
    for (int i = 0; i < nf && ok; i++) {
        if (_stricmp(files[i].name, "dplayx.dll") && _stricmp(files[i].name, "steam_api.dll")) continue;
        snprintf(p, sizeof p, "%s\\%s", tmp, files[i].name);
        ok = write_whole(p, files[i].data, files[i].size);
    }
    if (ok && stub && stub->data && stub->size) {
        snprintf(p, sizeof p, "%s\\stub.exe", tmp);
        ok = write_whole(p, stub->data, stub->size);
    }
    if (ok) {
        /* a damaged folder of that version (no usable dplayx.dll) makes way */
        snprintf(p, sizeof p, "%s\\dplayx.dll", dst); DeleteFileA(p);
        snprintf(p, sizeof p, "%s\\steam_api.dll", dst); DeleteFileA(p);
        snprintf(p, sizeof p, "%s\\stub.exe", dst); DeleteFileA(p);
        RemoveDirectoryA(dst);
        ok = MoveFileExA(tmp, dst, 0);
    }
    if (!ok) {
        upd_log("update: cannot store version %s in %s (error %lu)", version, root, GetLastError());
        snprintf(p, sizeof p, "%s\\dplayx.dll", tmp); DeleteFileA(p);
        snprintf(p, sizeof p, "%s\\steam_api.dll", tmp); DeleteFileA(p);
        snprintf(p, sizeof p, "%s\\stub.exe", tmp); DeleteFileA(p);
        RemoveDirectoryA(tmp);
        return upd_cache_version_ok(root, version);
    }
    upd_log("update: version %s stored in %s", version, dst);
    return TRUE;
}

BOOL upd_cache_version_ok(const char *root, const char *version)
{
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s\\%s\\dplayx.dll", root, version);
    HANDLE h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    DWORD size = GetFileSize(h, NULL), got = 0;
    BOOL ok = FALSE;
    if (size != INVALID_FILE_SIZE && size <= MAX_ZIP) {
        BYTE *b = malloc(size ? size : 1);
        ok = b && ReadFile(h, b, size, &got, NULL) && got == size && upd_dll_bytes_ok(b, size, version);
        free(b);
    }
    CloseHandle(h);
    return ok;
}

BOOL upd_cache_best(const char *root, const char *current, char version[32])
{
    char pat[MAX_PATH];
    snprintf(pat, sizeof pat, "%s\\*", root);
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA(pat, &fd);
    version[0] = 0;
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !upd_version_ok(fd.cFileName)) continue;
        if (upd_version_cmp(fd.cFileName, current) <= 0) continue;
        if (version[0] && upd_version_cmp(fd.cFileName, version) <= 0) continue;
        if (upd_cache_version_ok(root, fd.cFileName)) lstrcpynA(version, fd.cFileName, 32);
    } while (FindNextFileA(f, &fd));
    FindClose(f);
    return version[0] != 0;
}
