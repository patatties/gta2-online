/* Game file check for network games: every machine must simulate from the same files.
 *
 * GTA2's network game is input lockstep (and our rollback on top of it): the same inputs give the same game only
 * when the map, the style and the script are the same bytes on every machine. They are not always: the 1999 CD
 * and Rockstar's later free download differ in the Residential multiplayer scripts (res-2p..res-6p.scr: two
 * weapon generators), and a player can have a changed map, script or car file. Such a game starts fine and goes
 * out of sync the moment the difference matters.
 *
 * This file hashes (CRC-32) what a network game is simulated from:
 *   - every data\*.mmp (a multiplayer map: its [MapFiles] name a .gmp map, a .sty style and a .scr script) and
 *     the three files each one names;
 *   - data\nyc.gci (the cars' handling);
 *   - gta2.exe itself.
 * session.c sends the table (file id + CRC) with a JOIN; the host refuses a joiner who has a file of the same
 * name with other contents and tells which files (lobby joins and joins of a running game alike). A file only
 * one side has is not a difference: that map can't be chosen by both anyway.
 *
 * The files are read the way the game reads them (vfs.c: saves folder, run folder, archive of the single exe).
 * Hashing takes a fraction of a second and happens once per process, in the background when a network game is
 * coming (datacheck_start), otherwise at the first use.
 *
 * Test mode only: GTA2_TEST_FAKEDATA=<file name> gives that file another CRC on this machine. */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#define MAX_FILES 384

static DataFile g_file[MAX_FILES];
static int g_n;
static volatile LONG g_state;                  /* 0 not started, 1 hashing, 2 done */
static CRITICAL_SECTION g_cs;
static volatile LONG g_cs_state;               /* 0 none, 1 being made, 2 ready */

DWORD datacheck_crc(const void *p, size_t n, DWORD crc)
{
    static DWORD table[256];
    static volatile LONG made;
    if (!made) {
        for (DWORD i = 0; i < 256; i++) {
            DWORD c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;                      /* two threads at once write the same values */
        }
        made = 1;
    }
    const BYTE *b = p;
    crc = ~crc;
    while (n--) crc = table[(crc ^ *b++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

static void lower(char *s) { for (; *s; s++) *s = (char)tolower((unsigned char)*s); }

static BOOL have(const char *name)
{
    for (int i = 0; i < g_n; i++) if (!strcmp(g_file[i].name, name)) return TRUE;
    return FALSE;
}

/* hash <game folder>\<dir>\<name> once; the entry is named by the file name alone (lower case) */
static void add(const char *dir, const char *name, const char *fake)
{
    char low[MAX_PATH], path[MAX_PATH];
    lstrcpynA(low, name, sizeof low);
    lower(low);
    if (!low[0] || strlen(low) >= sizeof g_file[0].name || strpbrk(low, "\\/:") || have(low) || g_n >= MAX_FILES) return;
    snprintf(path, sizeof path, "%s%s%s\\%s", g_game_dir, *dir ? "\\" : "", dir, name);
    DWORD size = 0;
    BYTE *d = vfs_read_all(path, &size);
    if (!d) return;                            /* not here: no entry (the other side's file has nothing to differ from) */
    DataFile *f = &g_file[g_n++];
    lstrcpynA(f->name, low, sizeof f->name);
    f->id = datacheck_crc(low, strlen(low), 0);
    f->crc = datacheck_crc(d, size, 0);
    if (fake && !_stricmp(fake, low)) {
        f->crc ^= 0x5A5A5A5A;
        gl_log("data check: test: %s gets another CRC on this machine", low);
    }
    gl_dbg("data check: %s %lu bytes crc %08lX", low, (unsigned long)size, (unsigned long)f->crc);
    free(d);
}

/* the value of `key = value` in an .mmp (an ini text), "" when absent */
static void mmp_value(const char *text, DWORD n, const char *key, char *out, int cap)
{
    size_t kl = strlen(key);
    out[0] = 0;
    for (DWORD at = 0; at < n; ) {
        DWORD end = at;
        while (end < n && text[end] != '\n' && text[end] != '\r') end++;
        DWORD p = at;
        while (p < end && (text[p] == ' ' || text[p] == '\t')) p++;
        if (end - p > kl && !_strnicmp(text + p, key, kl)) {
            p += (DWORD)kl;
            while (p < end && (text[p] == ' ' || text[p] == '\t')) p++;
            if (p < end && text[p] == '=') {
                p++;
                while (p < end && (text[p] == ' ' || text[p] == '\t')) p++;
                DWORD e = end;
                while (e > p && (text[e - 1] == ' ' || text[e - 1] == '\t')) e--;
                int k = (int)(e - p) < cap - 1 ? (int)(e - p) : cap - 1;
                memcpy(out, text + p, k);
                out[k] = 0;
                return;
            }
        }
        at = end + 1;
    }
}

static int by_id(const void *a, const void *b)
{
    const DataFile *x = a, *y = b;
    return x->id < y->id ? -1 : x->id > y->id;
}

static void hash_all(void)
{
    DWORD t0 = GetTickCount();
    char fake[64] = "", t[4];
    if (!(GetEnvironmentVariableA("GTA2_TEST", t, sizeof t) && t[0] == '1' && GetEnvironmentVariableA("GTA2_TEST_FAKEDATA", fake, sizeof fake) < sizeof fake)) fake[0] = 0;
    static char maps[128][MAX_PATH];
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof pattern, "%s\\data\\*.mmp", g_game_dir);
    int nm = vfs_list(pattern, maps, 128);
    for (int i = 0; i < nm; i++) {
        char path[MAX_PATH], v[MAX_PATH];
        DWORD size = 0;
        snprintf(path, sizeof path, "%s\\data\\%s", g_game_dir, maps[i]);
        BYTE *d = vfs_read_all(path, &size);
        if (!d) continue;
        static const char *const keys[] = { "GMPFile", "STYFile", "SCRFile" };
        for (int k = 0; k < 3; k++) {
            mmp_value((const char *)d, size, keys[k], v, sizeof v);
            if (v[0]) add("data", v, fake);
        }
        free(d);
        add("data", maps[i], fake);
    }
    add("data", "nyc.gci", fake);
    add("", "gta2.exe", fake);
    qsort(g_file, g_n, sizeof *g_file, by_id);
    DWORD all = 0;
    for (int i = 0; i < g_n; i++) { all = datacheck_crc(&g_file[i].id, 4, all); all = datacheck_crc(&g_file[i].crc, 4, all); }
    gl_log("data check: %d game files of %d multiplayer maps hashed in %lu ms (all together %08lX)", g_n, nm, (unsigned long)(GetTickCount() - t0), (unsigned long)all);
}

static void lock(void)
{
    if (InterlockedCompareExchange(&g_cs_state, 1, 0) == 0) { InitializeCriticalSection(&g_cs); g_cs_state = 2; }
    while (g_cs_state != 2) Sleep(0);
    EnterCriticalSection(&g_cs);
}

int datacheck_table(const DataFile **out)
{
    if (g_state != 2) {
        lock();
        if (g_state != 2) { g_state = 1; hash_all(); g_state = 2; }
        LeaveCriticalSection(&g_cs);
    }
    if (out) *out = g_file;
    return g_n;
}

static DWORD WINAPI hash_thread(void *unused)
{
    datacheck_table(NULL);
    return 0;
}

void datacheck_start(void)
{
    static volatile LONG started;
    if (g_state || InterlockedExchange(&started, 1)) return;
    HANDLE h = CreateThread(NULL, 0, hash_thread, NULL, 0, NULL);
    if (h) CloseHandle(h);
}
