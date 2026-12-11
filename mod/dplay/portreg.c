/* Portable registry for GTA2.
 *
 * gta2.exe, GTA2 Manager and the renderer DLLs keep their settings in
 * HKxx\SOFTWARE\DMA Design Ltd\GTA2\... . The Reg* imports of those modules are redirected here:
 * everything the game writes goes to gta2-settings.ini in the game folder (in .reg syntax), never
 * to the Windows registry. Reads look in that file first and fall back to the real registry
 * (read-only), so system keys the game only reads still work.
 */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>

typedef struct RegValue {
    char *name;            /* "" = default value */
    DWORD type;
    BYTE *data;
    DWORD size;
    struct RegValue *next;
} RegValue;

typedef struct RegKey {
    char *path;            /* "HKEY_CURRENT_USER\Software\DMA Design Ltd\GTA2\Screen" */
    RegValue *values;
    struct RegKey *next;
} RegKey;

#define VKEY_MAGIC 0x47524B59u
typedef struct VKey { DWORD magic; char path[512]; } VKey;
#define VKEY_POOL 1024
static VKey g_pool[VKEY_POOL];   /* virtual HKEYs point into this pool */

static RegKey *g_keys;
static CRITICAL_SECTION g_lock;
static char g_file[MAX_PATH];
static FILETIME g_loaded_time;
static BOOL g_dirty;

static LONG (WINAPI *real_RegOpenKeyExA)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
static LONG (WINAPI *real_RegQueryValueExA)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
static LONG (WINAPI *real_RegCloseKey)(HKEY);
static LONG (WINAPI *real_RegEnumKeyA)(HKEY, DWORD, LPSTR, DWORD);

/* ---------------------------------------------------------------- key/value store */

static RegKey *find_key(const char *path)
{
    for (RegKey *k = g_keys; k; k = k->next)
        if (!_stricmp(k->path, path)) return k;
    return NULL;
}

static RegKey *get_key(const char *path)
{
    RegKey *k = find_key(path);
    if (k) return k;
    k = calloc(1, sizeof *k);
    k->path = _strdup(path);
    RegKey **pp = &g_keys;                 /* keep the file sorted: append */
    while (*pp) pp = &(*pp)->next;
    *pp = k;
    /* parent keys exist implicitly; create them so enumeration and RegOpenKey of parents work */
    char parent[512];
    lstrcpynA(parent, path, sizeof parent);
    char *slash = strrchr(parent, '\\');
    if (slash && strchr(parent, '\\') != slash) { *slash = 0; get_key(parent); }
    return k;
}

static RegValue *find_value(RegKey *k, const char *name)
{
    if (!name) name = "";
    for (RegValue *v = k->values; v; v = v->next)
        if (!_stricmp(v->name, name)) return v;
    return NULL;
}

static void set_value(RegKey *k, const char *name, DWORD type, const BYTE *data, DWORD size)
{
    if (!name) name = "";
    RegValue *v = find_value(k, name);
    if (!v) {
        v = calloc(1, sizeof *v);
        v->name = _strdup(name);
        RegValue **pp = &k->values;
        while (*pp) pp = &(*pp)->next;
        *pp = v;
    }
    free(v->data);
    v->data = malloc(size ? size : 1);
    if (size && data) memcpy(v->data, data, size);
    v->size = size;
    v->type = type;
}

static void free_all(void)
{
    while (g_keys) {
        RegKey *k = g_keys; g_keys = k->next;
        while (k->values) { RegValue *v = k->values; k->values = v->next; free(v->name); free(v->data); free(v); }
        free(k->path); free(k);
    }
}

/* ---------------------------------------------------------------- file (REGEDIT4 syntax) */

static int hexval(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

/* parses "...", unescaping \\ and \" ; returns pointer after the closing quote */
static const char *parse_quoted(const char *p, char *out, size_t cap)
{
    size_t n = 0;
    if (*p != '"') return NULL;
    for (p++; *p && *p != '"'; p++) {
        if (*p == '\\' && p[1]) p++;
        if (n + 1 < cap) out[n++] = *p;
    }
    out[n] = 0;
    return *p == '"' ? p + 1 : NULL;
}

static void load_file(void)
{
    free_all();
    FILE *f = fopen(g_file, "rb");
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExA(g_file, GetFileExInfoStandard, &fa)) g_loaded_time = fa.ftLastWriteTime;
    else memset(&g_loaded_time, 0, sizeof g_loaded_time);
    if (!f) return;
    static char line[65536];
    RegKey *cur = NULL;
    while (fgets(line, sizeof line, f)) {
        size_t len = strlen(line);
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
        /* continuation lines of hex data end with a backslash */
        while (len && line[len - 1] == '\\' && len + 2 < sizeof line) {
            line[--len] = 0;
            if (!fgets(line + len, (int)(sizeof line - len), f)) break;
            char *s = line + len; while (*s == ' ' || *s == '\t') memmove(s, s + 1, strlen(s));
            len = strlen(line);
            while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
        }
        if (line[0] == '[') {
            char *e = strrchr(line, ']');
            if (e) { *e = 0; cur = get_key(line + 1); }
            continue;
        }
        if (!cur || (line[0] != '"' && line[0] != '@')) continue;
        char name[512];
        const char *p;
        if (line[0] == '@') { name[0] = 0; p = line + 1; }
        else if (!(p = parse_quoted(line, name, sizeof name))) continue;
        if (*p++ != '=') continue;
        if (*p == '"') {
            static char s[65536];
            if (parse_quoted(p, s, sizeof s)) set_value(cur, name, REG_SZ, (BYTE *)s, (DWORD)strlen(s) + 1);
        } else if (!strncmp(p, "dword:", 6)) {
            DWORD d = strtoul(p + 6, NULL, 16);
            set_value(cur, name, REG_DWORD, (BYTE *)&d, 4);
        } else if (!strncmp(p, "hex", 3)) {
            DWORD type = REG_BINARY;
            p += 3;
            if (*p == '(') { type = strtoul(p + 1, (char **)&p, 16); if (*p == ')') p++; }
            if (*p++ != ':') continue;
            static BYTE buf[32768];
            DWORD n = 0;
            while (*p && n < sizeof buf) {
                int hi = hexval(p[0]), lo = hexval(p[1]);
                if (hi < 0 || lo < 0) break;
                buf[n++] = (BYTE)(hi * 16 + lo);
                p += 2;
                if (*p == ',') p++;
            }
            set_value(cur, name, type, buf, n);
        }
    }
    fclose(f);
}

static void write_quoted(FILE *f, const char *s, DWORD max)
{
    fputc('"', f);
    for (DWORD i = 0; i < max && s[i]; i++) {
        if (s[i] == '\\' || s[i] == '"') fputc('\\', f);
        fputc(s[i], f);
    }
    fputc('"', f);
}

static BOOL g_volatile;   /* test mode: changes stay in memory */
void portreg_set_volatile(void) { g_volatile = TRUE; }

static void save_file(void)
{
    if (!g_dirty || g_volatile) return;
    char tmp[MAX_PATH + 24];
    snprintf(tmp, sizeof tmp, "%s.%lu.tmp", g_file, GetCurrentProcessId());   /* the manager and the game may both save */
    FILE *f = fopen(tmp, "wb");
    if (!f) { gl_log("registry: cannot write %s", tmp); return; }
    fputs("REGEDIT4\r\n\r\n; GTA2 settings, kept in the game folder instead of the Windows registry (gta2-online).\r\n"
          "; GTA2 Manager writes this file; you can also edit it by hand while the game is closed.\r\n", f);
    for (RegKey *k = g_keys; k; k = k->next) {
        if (!k->values) continue;
        fprintf(f, "\r\n[%s]\r\n", k->path);
        for (RegValue *v = k->values; v; v = v->next) {
            if (v->name[0]) write_quoted(f, v->name, 0xFFFFFFFF); else fputc('@', f);
            fputc('=', f);
            if (v->type == REG_DWORD && v->size == 4) fprintf(f, "dword:%08lx", *(DWORD *)v->data);
            else if (v->type == REG_SZ && v->size && !memchr(v->data, '\n', v->size)) write_quoted(f, (char *)v->data, v->size);
            else {
                if (v->type == REG_BINARY) fputs("hex:", f); else fprintf(f, "hex(%lx):", v->type);
                for (DWORD i = 0; i < v->size; i++) {
                    fprintf(f, "%02x%s", v->data[i], i + 1 < v->size ? "," : "");
                    if (i % 24 == 23 && i + 1 < v->size) fputs("\\\r\n  ", f);
                }
            }
            fputs("\r\n", f);
        }
    }
    fclose(f);
    /* the file can be held for a moment by another process (OneDrive, the other GTA2 program) */
    BOOL ok = FALSE;
    for (int i = 0; i < 20 && !(ok = MoveFileExA(tmp, g_file, MOVEFILE_REPLACE_EXISTING)); i++) Sleep(50);
    if (!ok && CopyFileA(tmp, g_file, FALSE)) { DeleteFileA(tmp); ok = TRUE; }
    if (ok) {
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (GetFileAttributesExA(g_file, GetFileExInfoStandard, &fa)) g_loaded_time = fa.ftLastWriteTime;
        g_dirty = FALSE;
    } else gl_log("registry: cannot replace %s (%lu)", g_file, GetLastError());
}

/* Another process (GTA2 Manager <-> gta2.exe) may have written the file: reload when it changed. */
static void maybe_reload(void)
{
    if (g_dirty) return;
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExA(g_file, GetFileExInfoStandard, &fa)) return;
    if (CompareFileTime(&fa.ftLastWriteTime, &g_loaded_time) != 0) load_file();
}

/* ---------------------------------------------------------------- handles and paths */

static VKey *as_vkey(HKEY h)
{
    VKey *v = (VKey *)h;
    if (v < g_pool || v >= g_pool + VKEY_POOL || ((char *)v - (char *)g_pool) % sizeof *v) return NULL;
    return v->magic == VKEY_MAGIC ? v : NULL;
}

static const char *root_name(HKEY h)
{
    if (h == HKEY_CURRENT_USER) return "HKEY_CURRENT_USER";
    if (h == HKEY_LOCAL_MACHINE) return "HKEY_LOCAL_MACHINE";
    if (h == HKEY_CLASSES_ROOT) return "HKEY_CLASSES_ROOT";
    if (h == HKEY_USERS) return "HKEY_USERS";
    if (h == HKEY_CURRENT_CONFIG) return "HKEY_CURRENT_CONFIG";
    return NULL;
}

/* full path of (parent, sub); FALSE when the parent is not a key we know */
static BOOL make_path(HKEY parent, const char *sub, char *out, size_t cap)
{
    const char *base;
    VKey *v = as_vkey(parent);
    if (v) base = v->path;
    else if (!(base = root_name(parent))) return FALSE;
    lstrcpynA(out, base, (int)cap);
    if (sub && *sub) {
        while (*sub == '\\') sub++;
        size_t n = strlen(out);
        snprintf(out + n, cap - n, "\\%s", sub);
    }
    size_t n = strlen(out);                          /* "a\b\" -> "a\b" */
    while (n && out[n - 1] == '\\') out[--n] = 0;
    return TRUE;
}

/* GTA2's own keys live only in the settings file: an old installation on this PC must not leak in */
static BOOL store_only(const char *path)
{
    const char *p = path;
    for (; *p; p++) if (!_strnicmp(p, "\\DMA Design Ltd", 15) && (p[15] == 0 || p[15] == '\\')) return TRUE;
    return FALSE;
}

/* opens the real key for reading: root handle + rest of the path */
static HKEY open_real(const char *path)
{
    if (store_only(path)) return NULL;
    static const struct { const char *name; HKEY h; } roots[] = {
        { "HKEY_CURRENT_USER", HKEY_CURRENT_USER }, { "HKEY_LOCAL_MACHINE", HKEY_LOCAL_MACHINE },
        { "HKEY_CLASSES_ROOT", HKEY_CLASSES_ROOT }, { "HKEY_USERS", HKEY_USERS }, { "HKEY_CURRENT_CONFIG", HKEY_CURRENT_CONFIG } };
    for (size_t i = 0; i < sizeof roots / sizeof *roots; i++) {
        size_t n = strlen(roots[i].name);
        if (!_strnicmp(path, roots[i].name, n) && (path[n] == 0 || path[n] == '\\')) {
            HKEY h = NULL;
            if (real_RegOpenKeyExA(roots[i].h, path[n] ? path + n + 1 : NULL, 0, KEY_READ, &h) == ERROR_SUCCESS) return h;
            return NULL;
        }
    }
    return NULL;
}

static BOOL store_has_key_or_child(const char *path)
{
    size_t n = strlen(path);
    for (RegKey *k = g_keys; k; k = k->next)
        if (!_strnicmp(k->path, path, n) && (k->path[n] == 0 || k->path[n] == '\\')) return TRUE;
    return FALSE;
}

static HKEY new_vkey(const char *path)
{
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < VKEY_POOL; i++)
        if (g_pool[i].magic != VKEY_MAGIC) {
            g_pool[i].magic = VKEY_MAGIC;
            lstrcpynA(g_pool[i].path, path, sizeof g_pool[i].path);
            LeaveCriticalSection(&g_lock);
            return (HKEY)&g_pool[i];
        }
    LeaveCriticalSection(&g_lock);
    gl_log("registry: out of key handles");
    return NULL;
}

/* ---------------------------------------------------------------- hooks */

static LONG open_common(HKEY parent, LPCSTR sub, PHKEY out, BOOL create, LPDWORD disp)
{
    char path[512];
    if (!out) return ERROR_INVALID_PARAMETER;
    if (!make_path(parent, sub, path, sizeof path)) return ERROR_INVALID_HANDLE;
    EnterCriticalSection(&g_lock);
    maybe_reload();
    BOOL known = store_has_key_or_child(path);
    if (!known) {
        HKEY r = open_real(path);
        if (r) { real_RegCloseKey(r); known = TRUE; }
    }
    if (!known && create) { get_key(path); g_dirty = TRUE; }
    LeaveCriticalSection(&g_lock);
    if (disp) *disp = known ? REG_OPENED_EXISTING_KEY : REG_CREATED_NEW_KEY;
    if (!known && !create) return ERROR_FILE_NOT_FOUND;
    *out = new_vkey(path);
    return *out ? ERROR_SUCCESS : ERROR_OUTOFMEMORY;
}

static LONG WINAPI h_RegOpenKeyExA(HKEY parent, LPCSTR sub, DWORD opt, REGSAM sam, PHKEY out)
{
    (void)opt; (void)sam;
    return open_common(parent, sub, out, FALSE, NULL);
}

static LONG WINAPI h_RegOpenKeyA(HKEY parent, LPCSTR sub, PHKEY out)
{
    return open_common(parent, sub, out, FALSE, NULL);
}

static LONG WINAPI h_RegCreateKeyExA(HKEY parent, LPCSTR sub, DWORD res, LPSTR cls, DWORD opt, REGSAM sam,
                                     LPSECURITY_ATTRIBUTES sa, PHKEY out, LPDWORD disp)
{
    (void)res; (void)cls; (void)opt; (void)sam; (void)sa;
    return open_common(parent, sub, out, TRUE, disp);
}

static LONG WINAPI h_RegCreateKeyA(HKEY parent, LPCSTR sub, PHKEY out)
{
    return open_common(parent, sub, out, TRUE, NULL);
}

static LONG WINAPI h_RegCloseKey(HKEY h)
{
    VKey *v = as_vkey(h);
    if (!v) return root_name(h) ? ERROR_SUCCESS : real_RegCloseKey(h);
    EnterCriticalSection(&g_lock);
    save_file();
    LeaveCriticalSection(&g_lock);
    v->magic = 0;
    return ERROR_SUCCESS;
}

static LONG copy_out(DWORD type, const BYTE *data, DWORD size, LPDWORD ptype, LPBYTE out, LPDWORD psize)
{
    if (ptype) *ptype = type;
    if (!psize) return out ? ERROR_INVALID_PARAMETER : ERROR_SUCCESS;
    DWORD cap = *psize;
    *psize = size;
    if (!out) return ERROR_SUCCESS;
    if (cap < size) return ERROR_MORE_DATA;
    memcpy(out, data, size);
    return ERROR_SUCCESS;
}

/* values forced for this process only (test mode), never written */
typedef struct { char key[64], name[64]; DWORD value; } Override;
static Override g_over[8];
static int g_nover;

void portreg_override_dword(const char *key, const char *name, DWORD value)
{
    if (g_nover < 8) { lstrcpynA(g_over[g_nover].key, key, 64); lstrcpynA(g_over[g_nover].name, name, 64); g_over[g_nover++].value = value; }
}

/* Default player name: a random well-known criminal (names.c), one per session. GTA2 Manager and
   every gta2.exe it starts share it through GTA2_SESSION_NAME, which child processes inherit; a
   fresh start (launcher or Manager) picks a new one. The last generated name is kept in our own key
   of the settings file (never the real registry), so a name the player typed is told apart from it
   and kept forever. */
#define OWN_KEY "HKEY_LOCAL_MACHINE\\SOFTWARE\\DMA Design Ltd\\gta2-online"
static char g_session_name[16];   /* at most 15 characters: fits GTA2's name fields */
static BOOL g_name_logged;

/* REG_SZ value as a C string; "" when missing */
static void value_str(const RegValue *v, char *out, size_t cap)
{
    out[0] = 0;
    if (!v || v->type != REG_SZ || !v->size) return;
    size_t n = v->size < cap ? v->size : cap - 1;
    memcpy(out, v->data, n);
    out[n] = 0;
}

static void generated_name(char *out, size_t cap)
{
    RegKey *k = find_key(OWN_KEY);
    value_str(k ? find_value(k, "GeneratedPlayerName") : NULL, out, cap);
}

/* once per process, at load: the name of the session, or a new one */
static void pick_session_name(void)
{
    char e[64];
    DWORD n = GetEnvironmentVariableA("GTA2_SESSION_NAME", e, sizeof e);
    if (n && n < sizeof e) {
        int j = 0;
        for (int i = 0; e[i] && j < (int)sizeof g_session_name - 1; i++)
            if (e[i] >= 0x20 && e[i] < 0x7f) g_session_name[j++] = e[i];
        while (j && g_session_name[j - 1] == ' ') j--;
        g_session_name[j] = 0;
        if (j) return;
    }
    char prev[64];
    generated_name(prev, sizeof prev);
    lstrcpynA(g_session_name, criminal_name_random(prev), sizeof g_session_name);
    SetEnvironmentVariableA("GTA2_SESSION_NAME", g_session_name);
}

/* TRUE when the player never typed a name of their own (lock held): missing, empty, the computer
   name (GTA2 Manager's default), the Steam name earlier versions put there, or our last generated name */
static BOOL name_is_default(const RegValue *v)
{
    char cur[256], s[64];
    value_str(v, cur, sizeof cur);
    if (!cur[0]) return TRUE;
    DWORD sn = sizeof s;
    if (GetComputerNameA(s, &sn) && !_stricmp(cur, s)) return TRUE;
    generated_name(s, sizeof s);
    if (s[0] && !_stricmp(cur, s)) return TRUE;
    const char *steam = steam_name();      /* only to recognise the old default, never used as the name */
    if (steam) {
        WCHAR w[64];
        if (!MultiByteToWideChar(CP_UTF8, 0, steam, -1, w, 64)) w[0] = 0;
        w[63] = 0;
        if (!WideCharToMultiByte(CP_ACP, 0, w, -1, s, sizeof s, NULL, NULL)) s[0] = 0;
        s[19] = 0;                         /* earlier versions cut it to 19 characters */
        if (s[0] && !_stricmp(cur, s)) return TRUE;
    }
    return FALSE;
}

/* stores this session's name as PlayerName and GeneratedPlayerName (lock held), so the file stays
   consistent even when GTA2 Manager does not write the name back */
static void set_session_name(const char *network_key)
{
    DWORD len = (DWORD)strlen(g_session_name) + 1;
    char s[64];
    RegKey *k = find_key(network_key);
    value_str(k ? find_value(k, "PlayerName") : NULL, s, sizeof s);
    if (strcmp(s, g_session_name)) { set_value(get_key(network_key), "PlayerName", REG_SZ, (BYTE *)g_session_name, len); g_dirty = TRUE; }
    generated_name(s, sizeof s);
    if (strcmp(s, g_session_name)) { set_value(get_key(OWN_KEY), "GeneratedPlayerName", REG_SZ, (BYTE *)g_session_name, len); g_dirty = TRUE; }
}

static LONG WINAPI h_RegQueryValueExA(HKEY h, LPCSTR name, LPDWORD res, LPDWORD type, LPBYTE data, LPDWORD size)
{
    (void)res;
    char path[512];
    if (!make_path(h, NULL, path, sizeof path)) return ERROR_INVALID_HANDLE;
    for (int i = 0; i < g_nover; i++) {
        size_t pl = strlen(path), kl = strlen(g_over[i].key);
        if (name && !_stricmp(name, g_over[i].name) && pl > kl && path[pl - kl - 1] == '\\' && !_stricmp(path + pl - kl, g_over[i].key))
        {
            gl_log("registry: %s : %s forced to %lu (test)", path, name, g_over[i].value);
            return copy_out(REG_DWORD, (BYTE *)&g_over[i].value, 4, type, data, size);
        }
    }
    EnterCriticalSection(&g_lock);
    RegKey *k = find_key(path);
    RegValue *v = k ? find_value(k, name) : NULL;
    LONG r = ERROR_FILE_NOT_FOUND;
    if (name && !_stricmp(name, "PlayerName") && strlen(path) > 8 && !_stricmp(path + strlen(path) - 8, "\\Network")) {
        /* the game reads the name before it picks the connection: start Steam now when it is the
           protocol chosen in GTA2 Manager (UseProtocold = the Steam service provider) */
        RegValue *proto = k ? find_value(k, "UseProtocold") : NULL;
        if (proto && proto->size == sizeof(GUID) && dp_is_steam_sp((GUID *)proto->data)) {
            LeaveCriticalSection(&g_lock);
            steam_start();
            EnterCriticalSection(&g_lock);
            k = find_key(path);
            v = k ? find_value(k, name) : NULL;
        }
        /* the player never typed a name of their own: this session's random criminal name */
        if (g_session_name[0] && name_is_default(v)) {
            set_session_name(path);
            if (!g_name_logged) { g_name_logged = TRUE; gl_log("registry: player name = random criminal '%s'", g_session_name); }
            LeaveCriticalSection(&g_lock);
            return copy_out(REG_SZ, (BYTE *)g_session_name, (DWORD)strlen(g_session_name) + 1, type, data, size);
        }
    }
    if (v) r = copy_out(v->type, v->data, v->size, type, data, size);
    LeaveCriticalSection(&g_lock);
    if (v) return r;
    HKEY real = open_real(path);
    if (!real) return ERROR_FILE_NOT_FOUND;
    r = real_RegQueryValueExA(real, name, NULL, type, data, size);
    real_RegCloseKey(real);
    return r;
}

static LONG WINAPI h_RegQueryValueA(HKEY h, LPCSTR sub, LPSTR data, PLONG size)
{
    HKEY k;
    LONG r = open_common(h, sub, &k, FALSE, NULL);
    if (r) return r;
    DWORD sz = size ? (DWORD)*size : 0, type;
    r = h_RegQueryValueExA(k, NULL, NULL, &type, (LPBYTE)data, size ? &sz : NULL);
    if (r == ERROR_FILE_NOT_FOUND) { if (data && size && *size) data[0] = 0; sz = 1; r = ERROR_SUCCESS; }
    if (size) *size = (LONG)sz;
    h_RegCloseKey(k);
    return r;
}

static LONG WINAPI h_RegSetValueExA(HKEY h, LPCSTR name, DWORD res, DWORD type, const BYTE *data, DWORD size)
{
    (void)res;
    char path[512];
    if (!make_path(h, NULL, path, sizeof path)) return ERROR_INVALID_HANDLE;
    if (type == REG_SZ && data && size == 0) size = (DWORD)strlen((const char *)data) + 1;
    EnterCriticalSection(&g_lock);
    set_value(get_key(path), name, type, data, size);
    g_dirty = TRUE;
    LeaveCriticalSection(&g_lock);
    return ERROR_SUCCESS;
}

static LONG WINAPI h_RegSetValueA(HKEY h, LPCSTR sub, DWORD type, LPCSTR data, DWORD size)
{
    HKEY k;
    (void)size;
    LONG r = open_common(h, sub, &k, TRUE, NULL);
    if (r) return r;
    r = h_RegSetValueExA(k, NULL, 0, type, (const BYTE *)data, (DWORD)strlen(data) + 1);
    h_RegCloseKey(k);
    return r;
}

static LONG WINAPI h_RegDeleteValueA(HKEY h, LPCSTR name)
{
    char path[512];
    if (!make_path(h, NULL, path, sizeof path)) return ERROR_INVALID_HANDLE;
    if (!name) name = "";
    LONG r = ERROR_FILE_NOT_FOUND;
    EnterCriticalSection(&g_lock);
    RegKey *k = find_key(path);
    if (k) {
        for (RegValue **pp = &k->values; *pp; pp = &(*pp)->next)
            if (!_stricmp((*pp)->name, name)) {
                RegValue *v = *pp; *pp = v->next;
                free(v->name); free(v->data); free(v);
                g_dirty = TRUE; r = ERROR_SUCCESS;
                break;
            }
    }
    LeaveCriticalSection(&g_lock);
    return r;
}

static LONG WINAPI h_RegDeleteKeyA(HKEY h, LPCSTR sub)
{
    char path[512];
    if (!make_path(h, sub, path, sizeof path)) return ERROR_INVALID_HANDLE;
    LONG r = ERROR_FILE_NOT_FOUND;
    EnterCriticalSection(&g_lock);
    for (RegKey **pp = &g_keys; *pp; pp = &(*pp)->next)
        if (!_stricmp((*pp)->path, path)) {
            RegKey *k = *pp; *pp = k->next;
            while (k->values) { RegValue *v = k->values; k->values = v->next; free(v->name); free(v->data); free(v); }
            free(k->path); free(k);
            g_dirty = TRUE; r = ERROR_SUCCESS;
            break;
        }
    if (r == ERROR_SUCCESS) save_file();
    LeaveCriticalSection(&g_lock);
    return r;
}

static LONG WINAPI h_RegEnumKeyA(HKEY h, DWORD index, LPSTR name, DWORD cap)
{
    char path[512];
    if (!make_path(h, NULL, path, sizeof path)) return ERROR_INVALID_HANDLE;
    size_t n = strlen(path);
    DWORD i = 0;
    EnterCriticalSection(&g_lock);
    for (RegKey *k = g_keys; k; k = k->next) {
        if (_strnicmp(k->path, path, n) || k->path[n] != '\\' || strchr(k->path + n + 1, '\\')) continue;
        if (i++ == index) {
            LONG r = strlen(k->path + n + 1) < cap ? (lstrcpynA(name, k->path + n + 1, cap), ERROR_SUCCESS) : ERROR_MORE_DATA;
            LeaveCriticalSection(&g_lock);
            return r;
        }
    }
    LeaveCriticalSection(&g_lock);
    HKEY real = open_real(path);           /* then the real subkeys (read-only) */
    if (!real) return ERROR_NO_MORE_ITEMS;
    LONG r = real_RegEnumKeyA(real, index - i, name, cap);
    real_RegCloseKey(real);
    return r;
}

/* ---------------------------------------------------------------- setup */

/* The intro movie is off by default (GTA2 Manager > Video > Play Movie): it crashed for a player (0.4.56, see
 * bink.c) and adds nothing to a game start. Once per settings file, also for files of older versions that have
 * it on; a player who ticks the box again afterwards keeps the movie. */
static void movie_default_off(void)
{
    RegKey *own = find_key(OWN_KEY);
    if (own && find_value(own, "MovieDefaultOff")) return;
    DWORD off = 0, done = 1;
    set_value(get_key("HKEY_LOCAL_MACHINE\\SOFTWARE\\DMA Design Ltd\\GTA2\\Screen"), "do_play_movie", REG_DWORD, (const BYTE *)&off, 4);
    set_value(get_key(OWN_KEY), "MovieDefaultOff", REG_DWORD, (const BYTE *)&done, 4);
    g_dirty = TRUE;
    save_file();
}

const char *portreg_file(void) { return g_file; }

void portreg_init(const char *game_dir)
{
    InitializeCriticalSection(&g_lock);
    snprintf(g_file, sizeof g_file, "%s\\gta2-settings.ini", game_dir);
    char t[4];
    if (GetEnvironmentVariableA("GTA2_TEST", t, sizeof t) && t[0] == '1') {
        /* test runs use their own copy, shared by GTA2 Manager and the game it starts */
        char real[MAX_PATH];
        lstrcpynA(real, g_file, sizeof real);
        snprintf(g_file, sizeof g_file, "%s\\gta2-test-settings.ini", game_dir);
        if (GetFileAttributesA(g_file) == INVALID_FILE_ATTRIBUTES) CopyFileA(real, g_file, TRUE);
    }
    HMODULE adv = LoadLibraryA("advapi32.dll");
    real_RegOpenKeyExA = (void *)GetProcAddress(adv, "RegOpenKeyExA");
    real_RegQueryValueExA = (void *)GetProcAddress(adv, "RegQueryValueExA");
    real_RegCloseKey = (void *)GetProcAddress(adv, "RegCloseKey");
    real_RegEnumKeyA = (void *)GetProcAddress(adv, "RegEnumKeyA");
    load_file();
    movie_default_off();
    pick_session_name();

    static const HookDef hooks[] = {
        { "advapi32.dll", "RegOpenKeyExA", (void *)h_RegOpenKeyExA },
        { "advapi32.dll", "RegOpenKeyA", (void *)h_RegOpenKeyA },
        { "advapi32.dll", "RegCreateKeyExA", (void *)h_RegCreateKeyExA },
        { "advapi32.dll", "RegCreateKeyA", (void *)h_RegCreateKeyA },
        { "advapi32.dll", "RegCloseKey", (void *)h_RegCloseKey },
        { "advapi32.dll", "RegQueryValueExA", (void *)h_RegQueryValueExA },
        { "advapi32.dll", "RegQueryValueA", (void *)h_RegQueryValueA },
        { "advapi32.dll", "RegSetValueExA", (void *)h_RegSetValueExA },
        { "advapi32.dll", "RegSetValueA", (void *)h_RegSetValueA },
        { "advapi32.dll", "RegDeleteValueA", (void *)h_RegDeleteValueA },
        { "advapi32.dll", "RegDeleteKeyA", (void *)h_RegDeleteKeyA },
        { "advapi32.dll", "RegEnumKeyA", (void *)h_RegEnumKeyA },
    };
    hooks_register(hooks, sizeof hooks / sizeof *hooks);
}

void portreg_shutdown(void)
{
    EnterCriticalSection(&g_lock);
    save_file();
    LeaveCriticalSection(&g_lock);
}

/* gta2-online's own switches (GTA2 Manager's Video tab, managerui.c), DWORDs in our own key of the settings file */
DWORD portreg_get_own(const char *name, DWORD def)
{
    DWORD r = def;
    EnterCriticalSection(&g_lock);
    RegKey *k = find_key(OWN_KEY);
    RegValue *v = k ? find_value(k, name) : NULL;
    if (v && v->type == REG_DWORD && v->size == 4) memcpy(&r, v->data, 4);
    LeaveCriticalSection(&g_lock);
    return r;
}

void portreg_set_own(const char *name, DWORD value)
{
    EnterCriticalSection(&g_lock);
    set_value(get_key(OWN_KEY), name, REG_DWORD, (const BYTE *)&value, 4);
    g_dirty = TRUE;
    save_file();
    LeaveCriticalSection(&g_lock);
}

/* text settings in the same key (LogFolder); "" when not set */
void portreg_get_own_str(const char *name, char *out, size_t cap)
{
    if (!cap) return;
    out[0] = 0;
    EnterCriticalSection(&g_lock);
    maybe_reload();
    RegKey *k = find_key(OWN_KEY);
    RegValue *v = k ? find_value(k, name) : NULL;
    if (v && v->type == REG_SZ && v->size) {
        size_t n = v->size < cap ? v->size : cap - 1;
        memcpy(out, v->data, n);
        out[n] = 0;
    }
    LeaveCriticalSection(&g_lock);
}

void portreg_set_own_str(const char *name, const char *value)
{
    EnterCriticalSection(&g_lock);
    RegKey *k = get_key(OWN_KEY);
    if (value && value[0]) set_value(k, name, REG_SZ, (const BYTE *)value, (DWORD)strlen(value) + 1);
    else {                                       /* back to the default: drop the value */
        for (RegValue **pp = &k->values; *pp; pp = &(*pp)->next)
            if (!_stricmp((*pp)->name, name)) {
                RegValue *v = *pp;
                *pp = v->next;
                free(v->name); free(v->data); free(v);
                break;
            }
    }
    g_dirty = TRUE;
    save_file();
    LeaveCriticalSection(&g_lock);
}

/* any DWORD of the settings file, e.g. GTA2 Manager's key bindings (keys2.c) */
DWORD portreg_get_dword(const char *key, const char *name, DWORD def)
{
    DWORD r = def;
    EnterCriticalSection(&g_lock);
    RegKey *k = find_key(key);
    RegValue *v = k ? find_value(k, name) : NULL;
    if (v && v->type == REG_DWORD && v->size == 4) memcpy(&r, v->data, 4);
    LeaveCriticalSection(&g_lock);
    return r;
}

/* any value of the settings file (full key path), written at once: GTA2 Manager's Online tab (onlineui.c) sets the
 * host lobby's defaults (Network\map_index, game_type, ...) and the protocol before it starts the game */
void portreg_set_value(const char *key, const char *name, DWORD type, const void *data, DWORD size)
{
    EnterCriticalSection(&g_lock);
    maybe_reload();
    set_value(get_key(key), name, type, (const BYTE *)data, size);
    g_dirty = TRUE;
    save_file();
    LeaveCriticalSection(&g_lock);
}

/* a text value of any key ("" when not set) */
void portreg_get_str(const char *key, const char *name, char *out, size_t cap)
{
    if (!cap) return;
    out[0] = 0;
    EnterCriticalSection(&g_lock);
    maybe_reload();
    RegKey *k = find_key(key);
    RegValue *v = k ? find_value(k, name) : NULL;
    if (v && v->type == REG_SZ && v->size) {
        size_t n = v->size < cap ? v->size : cap - 1;
        memcpy(out, v->data, n);
        out[n] = 0;
    }
    LeaveCriticalSection(&g_lock);
}

/* the player name a network game will use: the one the player typed, else this session's criminal name */
void portreg_player_name(char *out, size_t cap)
{
    if (!cap) return;
    EnterCriticalSection(&g_lock);
    maybe_reload();
    RegKey *k = find_key("HKEY_LOCAL_MACHINE\\SOFTWARE\\DMA Design Ltd\\GTA2\\Network");
    RegValue *v = k ? find_value(k, "PlayerName") : NULL;
    if (g_session_name[0] && name_is_default(v)) lstrcpynA(out, g_session_name, (int)cap);
    else value_str(v, out, cap);
    LeaveCriticalSection(&g_lock);
}
