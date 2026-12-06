/* Player names shown by GTA2 after a drop-in (cosmetic only).
 *
 * GTA2 copies every player's name once, when the network game starts, and ignores DPSYS_SETPLAYERORGROUPNAME
 * afterwards. A joiner who takes over an open slot (session.c "drop-in") would keep showing as "Open slot" on
 * the host and the other machines. netnames_set() writes the new name into the three places GTA2 keeps it.
 *
 * gta2.exe 9.6f (names from the gta2_re decompilation):
 *   1. NetPlay [0x674268], player table n2: count +0x758, entries +0x764 + i*0x2C (Network_Player: +0 in use,
 *      +0x10 DPID, +0x1C wchar_t *name, allocated with operator new 0x4D5DCA in AddPlayer 0x409389..0x4093FB:
 *      wcslen+1 chars, or 0x20 bytes and 15 chars + 0 for long names). Read by NetPlay::GetPlayerName 0x409DA0
 *      (mov ecx,[ecx+4*eax+0x780]: entry i*0x2C + 0x1C), used for the chat/ping/"has left the game" texts.
 *   2. Player +0x83C wchar_t[16]: filled in the player's constructor (0x4A85AD: GetPlayerName(this+0x83C,
 *      this->+0x2E index)). Drawn as the name label above the ped and in the kill messages (Hud).
 *   3. GameSession 0x5EC070 +0x4B4 + k*0x20 wchar_t[16]: copied once from Player +0x83C after the game object
 *      is made (0x461ED2: k counts the in-use players of the game's player list, SetPlayerName 0x45E770
 *      = wcsncpy 16). Read by the end screen (frags/kills table 0x458D25, GetPlayerName 0x45E7A0).
 * None of these is part of the simulation: names are never sent in the lockstep data (03 start block, 01/09
 * frames) and never read by Game::Update; the sync probe (syncprobe.c) does not hash them.
 *
 * Called on the thread that takes the message out of DirectPlay's queue (GTA2's own Receive), the same thread
 * GTA2 handles its other player messages on. The old n2 string is left alone (a few bytes per drop-in) so a
 * reader that still holds the old pointer never sees freed memory. */
#include "gta2online.h"
#include <string.h>

#define NETPLAY      ((BYTE *)0x674268)
#define NP_COUNT     0x758
#define NP_PLAYERS   0x764
#define NPL_SIZE     0x2C
#define NPL_IN_USE   0x00
#define NPL_ID       0x10
#define NPL_NAME     0x1C
#define G_GAME       (*(BYTE *volatile *)0x5EB4FC)
#define GAME_PLAYERS 0x04
#define GAME_NPLAYERS 0x23
#define PL_INDEX     0x2E
#define PL_IN_USE    0x8E
#define PL_NAME      0x83C
#define SESSION      ((BYTE *)0x5EC070)
#define SES_NAMES    0x4B4
#define NAME_CHARS   16                /* every GTA2 name buffer: 15 characters + 0 */
#define A_NEW        0x4D5DCA          /* operator new (cdecl, size) */

typedef void *(__cdecl *New_t)(size_t);

static int g_ok = -1;                  /* -1 not checked, 0 unknown exe, 1 gta2.exe 9.6f */

static BOOL code_is(DWORD at, const char *bytes, int n)
{
    return !IsBadReadPtr((void *)at, n) && !memcmp((void *)at, bytes, n);
}

static BOOL known_exe(void)
{
    if (g_ok < 0) {
        g_ok = code_is(0x409DC3, "\x8B\x8C\x81\x80\x07\x00\x00", 7)                 /* GetPlayerName: n2 name */
            && code_is(0x409DA9, "\x8B\x81\xD0\x05\x00\x00\xEB\x08\x39\x81\x58\x07\x00\x00", 14)
            && code_is(0x45E784, "\x8D\x84\x0A\xB4\x04\x00\x00", 7)                 /* SetPlayerName */
            && code_is(0x461EE3, "\x05\x3C\x08\x00\x00\xB9\x70\xC0\x5E\x00", 10)    /* names copied at start */
            && code_is(0x4A85AD, "\x8D\x96\x3C\x08\x00\x00\x8A\x4E\x2E", 9)         /* player ctor */
            && code_is(A_NEW, "\x6A\x01\xFF\x74\x24\x08", 6);
        if (!g_ok) gl_log("netnames: unknown gta2.exe, names are not updated");
    }
    return g_ok == 1;
}

/* name into a 16-character GTA2 buffer, zero-padded (a reader on another thread never misses the 0) */
static void put(WCHAR *dst, const WCHAR *src)
{
    WCHAR tmp[NAME_CHARS] = { 0 };
    for (int i = 0; i < NAME_CHARS - 1 && src[i]; i++) tmp[i] = src[i];
    memcpy(dst, tmp, sizeof tmp);
}

void netnames_set(DWORD id, const WCHAR *name)
{
    if (!name || !name[0] || !known_exe()) return;
    DWORD n = *(DWORD *)(NETPLAY + NP_COUNT);
    if (n > 6) n = 6;
    int idx = -1;
    for (DWORD i = 0; i < n; i++) {
        BYTE *p = NETPLAY + NP_PLAYERS + i * NPL_SIZE;
        if (*(DWORD *)(p + NPL_IN_USE) && *(DWORD *)(p + NPL_ID) == id) { idx = (int)i; break; }
    }
    if (idx < 0) return;                       /* not a player of the running game */

    BYTE *np = NETPLAY + NP_PLAYERS + idx * NPL_SIZE;
    WCHAR *old = *(WCHAR **)(np + NPL_NAME);
    WCHAR want[NAME_CHARS];
    put(want, name);
    if (old && !wcscmp(old, want)) return;     /* already shown */
    WCHAR *s = ((New_t)A_NEW)(sizeof want);    /* GTA2's heap: GTA2 frees it when the player goes */
    if (!s) return;
    memcpy(s, want, sizeof want);
    *(WCHAR *volatile *)(np + NPL_NAME) = s;
    gl_log("netnames: player %lX (number %d) is now '%ls' (%d of 3 places)", id, idx, s, 1 + 2 * netnames_refresh(idx));
}

/* the name of GTA2's player number idx from the NetPlay table into the player's label and the end screen; also
 * called when a place gets its ped (slots.c): the name of a drop-in joiner usually arrives while its place is
 * still empty (it is occupied two ticks later), and the label must not stay "Open slot" (the user, 2026-12-06) */
BOOL netnames_refresh(int idx)
{
    if (idx < 0 || idx >= 6 || !known_exe()) return FALSE;
    DWORD n = *(DWORD *)(NETPLAY + NP_COUNT);
    if ((DWORD)idx >= n) return FALSE;
    BYTE *np = NETPLAY + NP_PLAYERS + idx * NPL_SIZE;
    const WCHAR *name = *(DWORD *)(np + NPL_IN_USE) ? *(WCHAR **)(np + NPL_NAME) : NULL;
    BYTE *game = G_GAME;
    if (!name || !name[0] || !game || IsBadReadPtr(game, 0x40)) return FALSE;
    int np_ = game[GAME_NPLAYERS], k = 0;
    if (np_ > 6) np_ = 6;
    for (int j = 0; j < np_; j++) {
        BYTE *pl = *(BYTE **)(game + GAME_PLAYERS + 4 * j);
        if (!pl || IsBadReadPtr(pl, PL_NAME + NAME_CHARS * 2)) continue;
        /* with dynamic player slots every place is in use when the names are copied at the start (open slots
         * empty later), so the end screen row is the player's number; else it counts the in-use players */
        if (pl[PL_INDEX] == idx) {
            int row = slots_on() ? idx : k;
            if (!slots_on() && !pl[PL_IN_USE]) return FALSE;
            put((WCHAR *)(pl + PL_NAME), name);                       /* name label, kill messages */
            put((WCHAR *)(SESSION + SES_NAMES + row * 0x20), name);   /* end screen */
            gl_log("netnames: player %d label and end screen row %d: '%ls'", idx, row, (WCHAR *)(pl + PL_NAME));
            return TRUE;
        }
        if (pl[PL_IN_USE]) k++;
    }
    return FALSE;
}

/* GTA2's name of player number idx (the NetPlay table), FALSE if none */
BOOL netnames_get(int idx, WCHAR *out, int cap)
{
    if (cap < 1 || idx < 0 || idx >= 6 || !known_exe()) return FALSE;
    out[0] = 0;
    if ((DWORD)idx >= *(DWORD *)(NETPLAY + NP_COUNT)) return FALSE;
    BYTE *np = NETPLAY + NP_PLAYERS + idx * NPL_SIZE;
    const WCHAR *name = *(DWORD *)(np + NPL_IN_USE) ? *(WCHAR **)(np + NPL_NAME) : NULL;
    if (!name || !name[0]) return FALSE;
    int i = 0;
    for (; i < cap - 1 && i < NAME_CHARS - 1 && name[i]; i++) out[i] = name[i];
    out[i] = 0;
    return TRUE;
}
