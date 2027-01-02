/* Exercise the real environment parser with an in-memory settings sink. Build
 * with i686 clang -O2 -ffunction-sections -Wl,--gc-sections netlimits.c. */
#include "../dplay/netauto.c"
#include <stdio.h>
static DWORD points, frags;
void online_write_protocol(int conn) {}
void ses_target_set(const char *target) {}
BOOL ses_target_active(void) { return FALSE; }
int ses_target_found(void) { return 0; }
void passui_notice(const WCHAR *title, const WCHAR *text) {}
void gl_log(const char *fmt, ...) {}
DWORD portreg_get_dword(const char *key, const char *name, DWORD def) { return def; }
void portreg_set_own(const char *name, DWORD value) {}
BOOL online_map_lookup(const char *v, DWORD *index) { return FALSE; }
void portreg_set_value(const char *key, const char *name, DWORD type, const void *data, DWORD size) {
    if (!strcmp(name, "s_limit")) points = *(const DWORD *)data;
    if (!strcmp(name, "f_limit")) frags = *(const DWORD *)data;
}
static int check(const char *mode, const char *limit, DWORD p, DWORD f) {
    points = frags = 0;
    SetEnvironmentVariableA("GTA2_NET_TYPE", mode);
    SetEnvironmentVariableA("GTA2_NET_LIMIT", limit);
    take_host_settings();
    printf("%s %s: points=%lu frags=%lu\n", mode, limit, points, frags);
    return points == p && frags == f && !GetEnvironmentVariableA("GTA2_NET_LIMIT", NULL, 0);
}
int main(void) {
    return !(check("points", "20000", 20000, 0) && check("points", "1000000", 0, 0) &&
             check("frags", "20000", 0, 0) && check("frags", "10", 0, 10) && check("tag", "10", 0, 0));
}
