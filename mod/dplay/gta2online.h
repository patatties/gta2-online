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
/* dgvoodoo: also patch dgVoodoo's DLLs; rtx: 1 = also the RTX mod's DLLs (gta2dx9*.dll), 2 = only those */
typedef struct HookDef { const char *dll; const char *func; void *hook; int dgvoodoo; int rtx; } HookDef;
void hooks_register(const HookDef *defs, int count);
void hooks_apply_all(void);
void *hooks_original(const char *dll, const char *func);

/* portreg.c */
void portreg_init(const char *game_dir);
void portreg_shutdown(void);
void portreg_override_dword(const char *key, const char *name, DWORD value);
void portreg_override_string(const char *key, const char *name, const char *value);
DWORD portreg_own_dword(const char *name, DWORD def);       /* our own settings (key "gta2-online" in the file) */
void portreg_set_own_dword(const char *name, DWORD value);  /* written to the file at once */
void portreg_set_volatile(void);

/* rtx.c: optional RTX path tracing (NVIDIA RTX Remix + the GTA2 RTX Remix Upgraded mod), single exe only */
BOOL rtx_relaunch(void);         /* gta2.exe outside the RTX folder with RTX on: started again from there */
void rtx_init(void);             /* gta2.exe in the RTX folder: renderer settings and the mod's hooks */
BOOL rtx_active(void);           /* this gta2.exe runs with the RTX renderer */
BOOL rtx_net_game(void);         /* network game (lockstep): settings that change the simulation stay neutral */
const char *rtx_dir(void);       /* Documents\My Games\GTA2\rtx; NULL in the folder build */
BOOL rtx_gpu(char *name, size_t cap);   /* an NVIDIA RTX graphics card is present */
BOOL rtx_installed(void);        /* Remix + mod unpacked */
BOOL rtx_voices_installed(void);
typedef void (*rtx_progress_fn)(void *ctx, const char *status);
BOOL rtx_install(BOOL voices, rtx_progress_fn progress, void *ctx, char *err, size_t errcap);

/* names.c: default multiplayer player names */
const char *criminal_name_random(const char *avoid);

/* patches.c */
void patches_apply(void);

void bink_init(void);

/* zoom.c: view-only camera zoom-out (mouse wheel, PageUp/PageDown) and Hor+ widescreen (gta2.exe only) */
void zoom_init(void);

/* fps.c: single player drawn at 60 fps with interpolated positions (the game itself stays at 30 ticks/s) */
void fps_init(void);

/* syncprobe.c: lockstep desync detector for tests (GTA2_SYNCPROBE=1 or =<ticks>; gta2.exe only, off otherwise) */
void syncprobe_init(void);

/* netnames.c: a player's new name (drop-in) written into GTA2's own name storage, cosmetic only (gta2.exe 9.6f) */
void netnames_set(DWORD id, const WCHAR *name);

/* vfs.c: single-exe build (GTA2.exe): game data read from the exe, writes go to the saves folder */
void vfs_init(void);
const char *vfs_saves_dir(void);   /* NULL in the folder build */

/* unlock.c: every singleplayer level opened in the player slots (gta2.exe only) */
void unlock_levels(const char *dir);

/* managerui.c */
void managerui_init(void);

/* improvements.c: GTA2 Manager's "Improvements" tab (what this mod adds, and what is on now) */
void improvements_add(HWND sheet);
BOOL patches_widescreen(void);     /* patches.c: GTA2 Manager's widescreen resolution patches are in place */
int fps_target(void);              /* fps.c: single-player draw rate from GTA2_FPS, 0 = original 30 fps loop */
BOOL ses_dropin_on(void);          /* session.c: joining running games allowed (GTA2_DROPIN) */

/* dplay.c */
extern const GUID GTA2_SP_LAN, GTA2_SP_STEAM;
HRESULT dp_create(REFIID iid, void **out, BOOL lobby);
void guid_to_str(const GUID *g, char *out);

/* net.c: LAN transport */
#define GTA2_LAN_PORT 24680
#define GTA2_LAN_PORTS 8
struct sockaddr_in;
BOOL net_lan_start(void);
void net_stop(void);
void net_close_peers(void);
void net_close_peer(int peer);
int net_connect(DWORD ip, WORD port);
BOOL net_send(int peer, const void *data, DWORD len);
void net_broadcast(const void *data, DWORD len);
void net_send_udp(const struct sockaddr_in *to, const void *data, DWORD len);
WORD net_tcp_port(void);
/* steam.c: Steam transport; Steam players are connections STEAM_PEER_BASE.. */
#define STEAM_PEER_BASE 16
BOOL steam_present(void);
BOOL steam_start(void);
int steam_connect(unsigned long long sid);
BOOL steam_send_peer(int peer, const void *data, DWORD len);
void steam_send_to(unsigned long long sid, const void *data, DWORD len);
void steam_close_peer(int peer);
void steam_close_peers(void);
void steam_query(const void *data, DWORD len);
void steam_host(BOOL on, const WCHAR *game_name);
void steam_joinable(BOOL joinable);
const char *steam_name(void);

/* session.c: called by the transport thread */
void net_on_steam(unsigned long long sid, int peer, const void *data, DWORD len);
void ses_set_steam(BOOL steam);
void ses_init(void);
void ses_fill_open_slots(int n);   /* host lobby: add n open slots (bots) */

/* lobbyui.c: Start with fewer players than the map, free places become open slots */
void lobbyui_init(void);
void net_on_udp(const struct sockaddr_in *from, const BYTE *data, DWORD len);
void net_on_tcp(int peer, const BYTE *data, DWORD len);
void net_on_peer_lost(int peer);
void net_on_tick(void);

/* testmode.c */
void testmode_init(void);
void testmode_input_device(void *dev);   /* called by inputgate.c for every DirectInput device the game creates */

/* inputgate.c: while blocked, the game sees no local input (keyboard, mouse, joystick); used by drop-in catch-up */
void inputgate_init(void);
void inputgate_block(BOOL block);

#endif
