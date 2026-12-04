/* All singleplayer levels open from the start.
 *
 * GTA2 keeps the progress of each player slot in player\plyslot<0-7>.dat (126 bytes): the name (18 bytes),
 * then 12 records of 9 bytes, 4 per district (main level, bonus 1-3): [u8 opened][u32][u32]
 * (written by gta2.exe at 0x4A89E0). A new slot has only district 1 opened. Before the game reads the
 * slots, the "opened" byte of every record is set; missing slot files are created that way. Names, scores
 * and everything else stay as they are.
 */
#include "gta2online.h"
#include <stdio.h>
#include <string.h>

#define SLOT_SIZE 126
#define RECORDS   12

void unlock_levels(const char *dir)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s\\player", dir);
    CreateDirectoryA(path, NULL);
    int changed = 0;
    for (int s = 0; s < 8; s++) {
        snprintf(path, sizeof path, "%s\\player\\plyslot%d.dat", dir, s);
        BYTE b[SLOT_SIZE] = { 0 };
        DWORD got = 0;
        HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            BOOL ok = ReadFile(f, b, SLOT_SIZE, &got, NULL) && got == SLOT_SIZE && GetFileSize(f, NULL) == SLOT_SIZE;
            CloseHandle(f);
            if (!ok) continue;                       /* not the format we know: leave it alone */
        }
        int need = got == 0;
        for (int r = 0; r < RECORDS; r++) if (b[18 + r * 9] != 1) { b[18 + r * 9] = 1; need = 1; }
        if (!need) continue;
        f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE) continue;
        DWORD w; WriteFile(f, b, SLOT_SIZE, &w, NULL); CloseHandle(f);
        changed++;
    }
    if (changed) gl_log("unlock: all levels opened in %d player slot(s)", changed);
}
