/* gta2-online: dplayx.dll replacement for GTA2 (see goal.md). */
#ifndef GTA2ONLINE_H
#define GTA2ONLINE_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>

#define STR2(x) #x
#define STR(x) STR2(x)
#ifndef GTA2_VERSION_RAW
#define GTA2_VERSION_RAW 0.0.0
#endif
#define GTA2_VERSION STR(GTA2_VERSION_RAW)

/* main.c */
extern char g_game_dir[MAX_PATH];
extern HMODULE g_self;
void gl_log(const char *fmt, ...);

/* hooks.c: import-table hooks, applied to the game's own modules (exe + DLLs in the game folder) */
typedef struct HookDef { const char *dll; const char *func; void *hook; int dgvoodoo; } HookDef;   /* dgvoodoo: also patch dgVoodoo's DLLs */
void hooks_register(const HookDef *defs, int count);
void hooks_apply_all(void);
void *hooks_original(const char *dll, const char *func);

/* portreg.c */
void portreg_init(const char *game_dir);
void portreg_shutdown(void);
void portreg_override_dword(const char *key, const char *name, DWORD value);
void portreg_set_volatile(void);

/* patches.c */
void patches_apply(void);

/* managerui.c */
void managerui_init(void);

/* testmode.c */
void testmode_init(void);

#endif
