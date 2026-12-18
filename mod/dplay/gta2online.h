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
#define WSTR2(x) L## #x
#define WSTR(x) WSTR2(x)
#define GTA2_VERSION_W WSTR(GTA2_VERSION_RAW)

/* main.c */
extern char g_game_dir[MAX_PATH];
extern HMODULE g_self;
void gl_log(const char *fmt, ...);
/* rollback.c: game state save/restore and predicted ticks (GTA2_ROLLBACK) */
#define RB_STATE __attribute__((section(".data$rbst_b")))   /* our own per-tick state that changes the simulation */
extern volatile int g_rb_predicting;     /* nonzero while predicted ticks run: no network, no sound, no slot events */
void rollback_init(void);
BOOL rb_save(void);
BOOL rb_load(void);
int rb_proof(void);
BOOL ses_is_host(void);                 /* session.c */
BOOL ses_host_paced(void);
BOOL ses_input_ready(DWORD frame);
void ses_set_lead(int lead);             /* session.c, rollback.c clients: input aimed this many frames ahead */
int ses_lead(void);
BOOL ses_sent_input(DWORD target, DWORD *v);
void rb_proof_tick(DWORD tick);
void inlat_observe(void);               /* slots.c, tests (GTA2_TEST_INPUTLAT): key change sampled -> used */
int rb_active(void);                    /* rollback.c: prediction runs in this network game */
int rb_wanted(void);
int rb_setting(void);
void rb_tick_start(void);
void rb_tick_end(DWORD frame, BOOL exiting);
void rb_drop(void);
void rb_local_input(DWORD v);
/* smooth.c: other players glide over corrections of their predicted place (drawing only) */
void smooth_init(void);
void smooth_reset(void);
void smooth_frame(DWORD f, BYTE *game, int np, int last);
int smooth_draw(BYTE *spr, DWORD tick, int alpha, int blended, LONG pos[3], short *rot);
void smooth_log(void);
DWORD fps_tick(void);                  /* fps.c: our count of executed ticks */
/* rbinput.c: other players' input in predicted ticks */
void rbin_init(void);
DWORD rbin_guess(int i, BYTE *pl, DWORD old);
void rbin_log(void);
/* soundlog.c: one-shot sounds of predicted ticks played right away, once */
extern void *volatile g_snd_pass;      /* rollback.c makes the mss32 calls on this handle in predicted ticks too */
void snd_init(void);
void snd_log(void);
DWORD slots_last_frame(void);          /* slots.c: the frame of the last input read (network step) */
void gl_log_folder_apply(void);         /* main.c: log to the LogFolder setting (GTA2 Manager), else the default */
const char *gl_log_default_dir(void);
void gl_log_dir_now(char *out, size_t cap);   /* main.c: the folder gta2-online.log is written to now */
void gl_stack_scan(DWORD esp, char *line, size_t cap);   /* main.c: " module+offset" for return addresses on a stack */
/* debuglog.c: crash handler, and with the debug log on (GTA2 Manager > Welcome > Log file) crash/hang reports */
void debuglog_init(void);
void debuglog_exit(void);
BOOL gl_debug_on(void);
void gl_dbg(const char *fmt, ...);            /* a log line only with the debug log on */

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
const char *portreg_file(void);         /* the settings file (gta2-settings.ini; test runs: gta2-test-settings.ini) */
DWORD portreg_get_own(const char *name, DWORD def);   /* gta2-online switches: Smooth60fps, SmoothTextures */
DWORD portreg_get_dword(const char *key, const char *name, DWORD def);   /* any DWORD of the settings file (full key path) */
void portreg_set_own(const char *name, DWORD value);
void portreg_get_own_str(const char *name, char *out, size_t cap);   /* LogFolder */
void portreg_set_own_str(const char *name, const char *value);       /* NULL or "" removes it */
void portreg_set_value(const char *key, const char *name, DWORD type, const void *data, DWORD size);   /* any value (full key path) */
void portreg_get_str(const char *key, const char *name, char *out, size_t cap);
void portreg_player_name(char *out, size_t cap);   /* the name a network game uses (typed, or this session's criminal) */
#define GTA2_NETWORK_KEY "HKEY_LOCAL_MACHINE\\SOFTWARE\\DMA Design Ltd\\GTA2\\Network"

/* names.c: default multiplayer player names */
const char *criminal_name_random(const char *avoid);

/* patches.c */
void patches_apply(void);

void bink_init(void);

/* zoom.c: view-only camera zoom-out (mouse wheel, PageUp/PageDown) and Hor+ widescreen (gta2.exe only) */
void zoom_init(void);
LONG zoom_world_scale(void);
void widehud_init(void);
void __stdcall widehud_text(DWORD str, LONG x, LONG y, DWORD font, DWORD a5, DWORD a6, DWORD a7, DWORD a8);   /* HUD text (as 0x4C7280) placed for wide screens */       /* widehud.c: the HUD at the screen height's scale, anchored to the edges, on wide screens */   /* Fix16 screen pixels per original 640-wide pixel of the drawn world (ui scale x zoom-out x Hor+) */

/* police.c: cop cars, pursuit crews and roadblocks appear far outside the picture (gta2.exe 9.6f) */
void police_init(void);
BOOL police_seen_by_any(LONG x, LONG y, LONG m);   /* could any player see (x, y): largest picture plus m (Fix16) */

/* persist.c: cars, wrecks, peds and bodies outside the view are kept until the room is needed (gta2.exe 9.6f) */
void persist_init(void);
/* pickups.c: read-only monitor of the respawning pickups (script generators) */
void pickups_init(void);
extern LONG g_persist_kept_walking;   /* persist.c: kept off-screen pedestrians on foot (type 3) */
LONG zoom_dummy_limit(int wanted);     /* zoom.c: the dummy pedestrian limit (adds the kept peds and more) */
BOOL zoom_dummy_limit_patched(void);   /* zoom.c: the pedestrian limit patch that adds g_persist_kept_walking */

/* fps.c: single player drawn at 60 fps with interpolated positions (the game itself stays at 30 ticks/s) */
void fps_init(void);

/* tick.c: the one shared per-tick hook (gta2.exe 9.6f): before/after every simulated game tick */
typedef void (*TickFn)(void);
BOOL tick_add(TickFn before, TickFn after);   /* while the DLL loads; FALSE: unknown gta2.exe */

/* slots.c: dynamic player slots in network games (6 places, a place without a human has no ped) */
void slots_init(void);
BOOL slots_on(void);                          /* on (gta2.exe 9.6f, GTA2_DYNSLOTS not 0) */
void slots_reset(void);                       /* new session / game: no pending events */
void slots_event(DWORD tick, int idx, BOOL occupied);   /* apply right before the tick with this counter */
DWORD slots_now(void);                        /* the game's tick counter (finished ticks) */
int slots_index_of(DWORD id);                 /* GTA2's player number of a player id in the running game, -1 */
BOOL ses_replay_input(DWORD frame, DWORD *input);   /* session.c, drop-in joiner: recorded input of its place */
BOOL ses_live_input(DWORD frame, DWORD real, DWORD *input);   /* session.c, host-paced client: the host's input for its place */
void fps_net_wait(void);                      /* fps.c: an extra draw while the game thread waits for the network */

/* bots.c: computer players in the places nobody plays (host option); session.c sends their buttons */
void bots_init(void);
int bots_wanted(void);                        /* the host's setting: 0..5 bots */
void bots_ai_set(int idx, BOOL on);           /* session.c (host): a bot plays place idx / stops playing it */
void bots_ai_reset(void);
DWORD bots_ai_input(int idx);                 /* the buttons place idx sends with the host's next frame */

/* syncprobe.c: lockstep desync detector for tests (GTA2_SYNCPROBE=1 or =<ticks>; gta2.exe only, off otherwise) */
void syncprobe_init(void);

/* netnames.c: a player's new name (drop-in) written into GTA2's own name storage, cosmetic only (gta2.exe 9.6f) */
void netnames_set(DWORD id, const WCHAR *name);
BOOL netnames_refresh(int idx);                /* player number idx's NetPlay name into its label and end screen row */
BOOL netnames_get(int idx, WCHAR *out, int cap);   /* netnames.c: GTA2's name of player number idx */
void chat_notice(const WCHAR *text);              /* chat.c: a line without a sender, this machine only */

/* vfs.c: single-exe build (GTA2.exe): game data read from the exe, writes go to the saves folder */
void vfs_init(void);
const char *vfs_saves_dir(void);   /* NULL in the folder build */
BYTE *vfs_read_all(const char *path, DWORD *size);   /* a game file as the game reads it, malloc'd; NULL: none */
int vfs_list(const char *pattern, char (*names)[MAX_PATH], int max);

/* datacheck.c: the game files every machine in a network game must have the same */
typedef struct { DWORD id, crc; char name[48]; } DataFile;   /* id: CRC-32 of the lower-case name */
void datacheck_start(void);                    /* hash in the background (a network game is coming) */
int datacheck_table(const DataFile **out);     /* the hashed files; waits for the hashing the first time */
DWORD datacheck_crc(const void *p, size_t n, DWORD crc);

/* randlog.c */
void randlog_init(void);

/* unlock.c: every singleplayer level opened in the player slots (gta2.exe only) */
void unlock_levels(const char *dir);

/* managerui.c */
void managerui_init(void);
void managerui_update_notice(void);   /* update.c: its state changed (the update button shows it) */
void managerui_update_progress(int pct);   /* update.c: download progress 0-100 (progress bar) */
void managerui_update_close(void);    /* update.c: the new version starts, GTA2 Manager closes */

/* update.c: the public mod updates itself from the latest GitHub release (background thread, next start) */
void update_init(void);
void update_status(char *out, size_t cap);
const char *update_ready(void);       /* newer version ready ("Install update"), or NULL */
BOOL update_on(void);                 /* the mod updates itself at a next start (not switched off) */
BOOL update_install_now(void);         /* "Install update" pressed: TRUE when GTA2 Manager should close */
void update_button_text(char *out, size_t cap);   /* GTA2 Manager's update button */
BOOL update_button_pressed(void);      /* look, download (progress bar), then start the new version; FALSE: nothing started */

/* improvements.c: GTA2 Manager's "Improvements" tab (what this mod adds, and what is on now) */
void improvements_add(HWND sheet);
void feedback_open(HWND owner);          /* feedback.c: the "Send feedback" window (Improvements tab) */
BOOL patches_widescreen(void);     /* patches.c: GTA2 Manager's widescreen resolution patches are in place */
int fps_target(void);              /* fps.c: single-player draw rate from GTA2_FPS, 0 = original 30 fps loop */
int fps_draw_alpha(void);          /* fps.c: 0..256 between the previous and the current tick during a blended draw, else -1 */
void fps_rb_hold(void);            /* fps.c: no draws until the next network tick has predicted again (rollback.c) */
/* explo.c: smoother explosions (local drawing only) */
void explo_init(void);
int explo_uploading(void);         /* 0: no; 1: an explosion frame drawn additive; 2: one drawn with transparent pixels */
BOOL ses_dropin_on(void);          /* session.c: joining running games allowed (GTA2_DROPIN) */
int ses_catchup_progress(void);    /* session.c: drop-in joiner catching up: 0..99, else -1 */
void catchup_begin(void);          /* catchup.c: catch-up screen and mute on (drop-in joiner) */
void catchup_end(void);            /* catchup.c: off again, sound back */
void catchup_overlay_dc(HDC dc, int w, int h);   /* catchup.c: paint the catch-up screen (no-op when not catching up) */

/* testmode.c: DirectDraw vtable hooks shared with texup.c */
void dd_vpatch(void *obj, int slot, void *hook);
void *dd_vorig(void *obj, int slot);
/* texup.c: textures scaled up 4x with a pixel-art scaler as the renderer uploads them (gta2.exe) */
void texup_init(void);
BOOL texup_on(void);
BOOL texup_wanted(void);                     /* the setting (any process): on at the next game start */
void *texup_before_create(void *desc, DWORD *copy, size_t cap);
void texup_after_create(void *desc, void *used, void **out, HRESULT r);

/* dplay.c */
extern const GUID GTA2_SP_LAN, GTA2_SP_STEAM, GTA2_SP_STEAM_FRIENDS;   /* Steam (everyone) / Steam (friends only) */
BOOL dp_is_steam_sp(const GUID *sp);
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
DWORD net_pending(int peer);           /* bytes waiting to go to a connection (drop-in feed pacing) */
void net_broadcast(const void *data, DWORD len);
void net_send_udp(const struct sockaddr_in *to, const void *data, DWORD len);
WORD net_tcp_port(void);
void net_query_ip(DWORD ip, const void *data, DWORD len);   /* "find games" to one address, every discovery port */
void net_browse_send(const void *data, DWORD len, const DWORD *ips, int nips);   /* GTA2 Manager's own game list */
int net_browse_recv(struct sockaddr_in *from, BYTE *buf, int cap);
void net_browse_stop(void);
DWORD net_resolve(const char *host);   /* "1.2.3.4" or a host name -> IPv4 (0: unknown) */
/* steam.c: Steam transport; Steam players are connections STEAM_PEER_BASE.. */
#define STEAM_PEER_BASE 16
BOOL steam_present(void);
const char *steam_unavailable_why(void);   /* NULL when Steam can be offered */
BOOL steam_start(void);
int steam_connect(unsigned long long sid);
BOOL steam_send_peer(int peer, const void *data, DWORD len);
DWORD steam_pending(int peer);
void steam_send_to(unsigned long long sid, const void *data, DWORD len);
void steam_close_peer(int peer);
void steam_close_peers(void);
void steam_query(const void *data, DWORD len);
void steam_host(BOOL on, const WCHAR *game_name);
void steam_set_public(BOOL everyone);   /* host: public lobby (everyone finds it) or friends only */
const char *steam_name(void);
void steam_add_target(unsigned long long sid);   /* "find games" also goes to this host (a favourite) */

/* A hosted game as others see it: what the host answers to "find games" and what its Steam lobby data says
 * (lobby browser). Filled by the host (ses_advert), and by a joiner from a public lobby's data (ses_found_lobby). */
typedef struct {
    GUID inst, app;
    DWORD flags, max, cur, user[4];
    WCHAR name[64];                    /* game name */
    BOOL haspass, started, joinable;   /* started: the game runs (joinable then only through an open slot) */
    int open_slots;                    /* running game: free open slots */
    DWORD people;                      /* players, without free open slots */
    WCHAR map[64], mode[32];           /* host lobby's map and game type, as shown in GTA2's host dialog */
} SesAdvert;

/* session.c: called by the transport thread */
BOOL ses_advert(SesAdvert *a);          /* host: the game hosted here, FALSE when none */
void ses_found_lobby(const SesAdvert *a, unsigned long long host_sid);   /* joiner: a public game from the lobby list */
void ses_set_details(const WCHAR *map, const WCHAR *mode);   /* host lobby dialog (lobbyui.c): map and game type */
void net_on_steam(unsigned long long sid, int peer, const void *data, DWORD len);
void ses_set_steam(BOOL steam);
/* Online tab of GTA2 Manager (onlineui.c) and the game it starts (netauto.c) */
typedef struct {
    char target[96];                  /* "lan:1.2.3.4" or "steam:<id>": how the game finds this host again */
    WCHAR name[64], map[64];
    DWORD people, max; BOOL started, haspass, joinable, other_ver;
} SesBrowse;
int ses_browse_lan(SesBrowse *out, int max, const DWORD *ips, int nips);   /* GTA2 Manager: ask (LAN + these addresses) and list */
void ses_target_set(const char *target);  /* game: list only this host's games ("" = all) */
BOOL ses_target_active(void);
int ses_target_found(void);               /* games of the target host in the list now */
void netauto_tick(HWND dlg);              /* netauto.c: lobbyui.c's timer on "Network GTA2" (every 250 ms) */
void netauto_init(void);
void online_write_protocol(int conn);   /* onlineui.c: 0 LAN, 1 Steam (everyone), 2 Steam (friends only) */
BOOL online_map_lookup(const char *v, DWORD *index);   /* onlineui.c: GTA2_NET_MAP -> Network\\map_index */
void onlineui_add(HWND sheet);            /* onlineui.c: the "Online" tab */
void ses_init(void);
void ses_fill_open_slots(int n);   /* host lobby: add n open slots (bots) */

/* lobbyui.c: Start with fewer players than the map, free places become open slots */
void lobbyui_init(void);

/* passui.c: game password: a "Password" field next to Name in "Network GTA2" (host), asked when joining a password game */
void passui_init(void);
BOOL passui_ask(const WCHAR *game, BOOL wrong, WCHAR *out, int count);   /* FALSE: cancelled */
void passui_notice(const WCHAR *title, const WCHAR *text);   /* a message with OK, in the same style (other mod version) */
void ses_set_host_password(const WCHAR *pw);   /* session.c: password for the next game created here */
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
BOOL inputgate_blocked(void);
BOOL inputgate_key_down(int dik);           /* the game got this key's press and not yet its release */
/* keys2.c: W A S D + F and the mouse next to GTA2 Manager's keys (control bits, like the pad) */
void keys2_init(void);
DWORD keys2_bits(DWORD others);
void keys2_mouse(LONG dx, LONG dy, DWORD buttons, BOOL ok);

/* pad.c: Xbox controller (XInput) mapped onto the game's control bits, rumble; keys for the menus */
void pad_init(void);
int pad_heading_of(float x, float y);
DWORD pad_turn_towards(BYTE *player, int cur, int target, int *diff_out);

/* gameplay.c: "2027 gameplay": longer slides, faster pistols and shotgun (simulation; always on in network games) */
void gameplay_init(void);
void crashfix_init(void);                     /* crashfix.c: fixes of crashes in gta2.exe 9.6f itself (always on) */
void fpscounter_init(void);
void arrows_init(void);
void perdraw_init(void);    /* perdraw.c: light transition and exploding scores once per tick, scores smooth and screen-sized */
void pools_init(void);
BOOL gameplay_wanted(void);
BOOL gameplay_active(void);   /* 2027 gameplay applied for this tick */
void pad_kbd_state(BYTE *keys, DWORD size);
void pad_kbd_data(void *data, DWORD cb, DWORD *count, DWORD flags);
/* chat.c: in-game chat for network games, beside the lockstep */
void chat_init(void);
void chat_show(const WCHAR *name, const WCHAR *text);
HRESULT chat_get_data(HRESULT (WINAPI *real)(void *, DWORD, void *, DWORD *, DWORD), void *self, DWORD cb, void *data, DWORD *count, DWORD flags);
BOOL chat_pad(WORD buttons, SHORT ly);
void scoreboard_init(void);              /* scoreboard.c: hold Tab / the pad's Back in network games */
void scoreboard_draw(void);
void scoreboard_key(DWORD dik, BOOL down);
void scoreboard_pad(WORD buttons);
void tagtime_init(void);                 /* tagtime.c: "it" time counts in tag games without a time limit */
int ses_ping_of_index(int idx);          /* session.c: ms, 0 the host, -2 an open slot, -1 unknown */
BOOL chat_blocks_input(void);
void ses_game_chat(const WCHAR *text);   /* session.c: send a chat line to every player */

#endif
