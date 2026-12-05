/* Default multiplayer player names: legendary criminals (see portreg.c).
 * Every name is plain ASCII and at most 15 characters, so it fits GTA2's name fields. */
#include "gta2online.h"
#include <string.h>

static const char *const g_names[] = {
    /* only the legends (user's wish: "echt beroemde criminelen, legendarisch") */
    "Al Capone", "Pablo Escobar", "El Chapo", "John Dillinger", "Bonnie Parker", "Clyde Barrow",
    "Lucky Luciano", "Bugsy Siegel", "Meyer Lansky", "John Gotti", "Whitey Bulger", "Frank Lucas",
    "Griselda Blanco", "Jesse James", "Billy the Kid", "Butch Cassidy", "Sundance Kid", "Ned Kelly",
    "Dick Turpin", "Ronnie Kray", "Reggie Kray", "Ronnie Biggs", "D.B. Cooper", "Charles Ponzi",
    "Frank Abagnale", "Bernie Madoff", "Jacques Mesrine", "Klaas Bruinsma", "Holleeder", "Cor van Hout",
};
#define NAME_COUNT (sizeof g_names / sizeof *g_names)

static DWORD mix(DWORD x)
{
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return x;
}

/* A random name from the list, never equal to avoid (the previous generated name, may be NULL). */
const char *criminal_name_random(const char *avoid)
{
    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    DWORD seed = mix(GetTickCount() ^ (GetCurrentProcessId() << 16) ^ qpc.LowPart ^ mix(qpc.HighPart));
    DWORD i = seed % NAME_COUNT;
    if (avoid && !_stricmp(g_names[i], avoid))
        i = (i + 1 + mix(seed) % (NAME_COUNT - 1)) % NAME_COUNT;
    return g_names[i];
}
