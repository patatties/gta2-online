/* Crash fixes in GTA2 itself (gta2.exe 9.6f). Always on, in single player and network games: each one changes
 * the game only where the original would write out of bounds, read freed memory or crash on a NULL pointer, and
 * it is the same on every machine, so lockstep stays exact. The faults were found by reading the reG2 project's
 * reverse engineered game code (github.com/reG2-project/reG2, ideas and addresses only; this code is our own).
 *
 * 1. Respawn leak: Ped::ResetForPlayerRespawn (0x435FA0) calls Ped::Reset (0x435720), which clears the ped's slot
 *    in the ped reference table (Ped +0x267; the table has 254 slots, PedRefTable 0x4B98D0). The next shot
 *    takes a new slot (Ped::AllocForPed at the first attack) and the old one is never freed: after about 254
 *    respawns in one game every slot is taken and bullets, rockets and fists hit nobody. The call at 0x435FBF
 *    goes through respawn_reset, which keeps the slot (Reset does not change the ped's id, so the slot still
 *    names the same ped).
 * 2. Collision sound queue: CollisionSoundQueue (80 events, count at +0xC84) has three adders, AddCollision
 *    (0x410210, ret 8), AddBlockCollision (0x4102A0, ret 4) and AddFloorCollision (0x410370, ret 4), that never
 *    check the count. A pile of cars touching in one tick wrote past the queue into the heap, and the game
 *    crashed much later on whatever lived there. Past 80 events a tick the rest is now not heard (sound only).
 * 3. Stations: PublicTransport::SetupTrainAndBusStops (0x4B08A0, every level load) counts the stations in a
 *    static byte (0x66BB49) that is never set back to 0, so after about 10 level loads in one process
 *    GetBusStopOnScreen (0x4B0CF0) read past the station array. It is now cleared at the start of the setup.
 * 4. Radio car: sound_obj::InitMusicAndCopRadio (0x4B2F20, at the start of every game) clears "was in a radio
 *    car" (+0x54F4) but not "is in a radio car" (+0x54F5). A game that ended with the player in a car left it
 *    at 1 and the next game's first sound tick wrote through the last car, freed with the old game. Both are
 *    cleared now (in place, 0x4B2F6A).
 * 5. Car bomb in a truck: Car::FireCarBomb (0x4295C0) reads the bomber from the car's driver; a bomb fitted to
 *    a truck goes off in the trailer, which has no driver, and the game crashed on the NULL pointer. The bomber
 *    is now the truck cab's driver (no bomber at all: nobody gets the kill, as for a car without a driver).
 * 6. Flamethrower into a car: the flame's particle (Particle_4C collision burst, ped case at 0x4901C3) keeps the
 *    flamer's Char. A ped who gets into a car while firing gives his Char back to the pool and the next flame
 *    tick read his NULL Char. The flame now ends when the ped's Char is not that one any more.
 * 7. Two players through one door (network games): two players entering the same empty car by the same door in
 *    the same tick both finish the entry; the second becomes the driver and the first sits on in the car as
 *    neither driver nor passenger. The car doesn't know him: blown up it does not kill him, and he drives a
 *    wreck without physics (a crash). Right after every tick such a player is put out beside the car, the way
 *    the game's own WARP_FROM_CAR_TO_POINT does it.
 *
 * The map's block list overflow on wide screens (MapRenderer::AddToDrawList 0x46BB90, 1500 entries) was already
 * fixed in zoom.c (capped list). */
#include "gta2online.h"
#include <string.h>

#define G_NETGAME   (*(volatile int *)0x673E2C)
#define G_GAME      (*(BYTE *volatile *)0x5EB4FC)
#define GAME_PLAYERS  0x04
#define GAME_NPLAYERS 0x23
#define PL_IN_USE     0x8E
#define PL_PED        0x2C4

#define PED_CHAR      0x168            /* Char * (on foot) */
#define PED_CAR       0x16C            /* Car * */
#define PED_PASSENGER 0x248            /* entered as passenger */
#define PED_REFIDX    0x267            /* u8 slot in the ped reference table */
#define PED_STATE1    0x278            /* 10: in a car */
#define CAR_FIRST_PASSENGER 0x04       /* PedListNode *: ped +0, next +4 */
#define CAR_SPRITE    0x50
#define CAR_DRIVER    0x54
#define CAR_MODEL     0x84
#define SPR_X 0x14
#define SPR_Y 0x18
#define SPR_Z 0x1C

#define VA_PED_RESET        0x435720   /* void __thiscall Ped::Reset(Ped *) */
#define VA_SET_OBJECTIVE    0x43BBC0   /* void __thiscall Ped::SetObjective(Ped *, int objective, short timer), ret 8 */
#define VA_SET_OBJECTIVE2   0x436920   /* the same for the internal objective */
#define VA_START_WALKING    0x43AD50   /* void __thiscall Ped::StartPedWalking(Ped *, Fix16 x, y, z), ret 0xC */

typedef void (__thiscall *PedFn_t)(void *);
typedef void (__thiscall *SetObj_t)(void *, int, int);
typedef void (__thiscall *Walk_t)(void *, int, int, int);

/* counted by the asm stubs (global: the asm names them), logged by after_tick */
volatile LONG g_cf_coll, g_cf_station, g_cf_bomb, g_cf_flame;
static LONG g_logged_coll, g_logged_station, g_logged_bomb, g_logged_flame;
static int g_door_out;

/* ---------------------------------------------------------------- patching */

static BOOL write_code(DWORD at, const BYTE *orig, const BYTE *repl, int n, const char *what)
{
    DWORD old;
    if (IsBadReadPtr((void *)at, n) || memcmp((void *)at, orig, n)) {
        gl_log("crashfix: %s not applied (unknown gta2.exe at %lx)", what, at);
        return FALSE;
    }
    VirtualProtect((void *)at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void *)at, repl, n);
    VirtualProtect((void *)at, n, old, &old);
    return TRUE;
}

/* op (0xE8 call / 0xE9 jmp) to target at `at`, the rest of the n original bytes nops */
static BOOL write_branch(DWORD at, const BYTE *orig, int n, BYTE op, void *target, const char *what)
{
    BYTE repl[16];
    DWORD rel = (DWORD)(ULONG_PTR)target - (at + 5);
    memset(repl, 0x90, sizeof repl);
    repl[0] = op;
    memcpy(repl + 1, &rel, 4);
    return write_code(at, orig, repl, n, what);
}

/* ---------------------------------------------------------------- 1. respawn keeps its ped reference slot */

static void __thiscall respawn_reset(BYTE *ped)
{
    BYTE slot = ped[PED_REFIDX];
    ((PedFn_t)VA_PED_RESET)(ped);
    ped[PED_REFIDX] = slot;
}

/* ---------------------------------------------------------------- 2. collision sound queue */

/* entries of the three adders: "mov al,[0x5EAD72]" (5 bytes) replaced by a jmp here; ecx = queue */
__attribute__((naked)) static void coll_add(void)
{
    __asm__ volatile(
        "cmpl $80, 0xC84(%ecx)\n\t"
        "jge 1f\n\t"
        "movb 0x5EAD72, %al\n\t"
        "pushl $0x410215\n\t"
        "ret\n"
        "1:\n\t"
        "lock incl _g_cf_coll\n\t"
        "ret $8\n\t");
}
__attribute__((naked)) static void coll_add_block(void)
{
    __asm__ volatile(
        "cmpl $80, 0xC84(%ecx)\n\t"
        "jge 1f\n\t"
        "movb 0x5EAD72, %al\n\t"
        "pushl $0x4102A5\n\t"
        "ret\n"
        "1:\n\t"
        "lock incl _g_cf_coll\n\t"
        "ret $4\n\t");
}
__attribute__((naked)) static void coll_add_floor(void)
{
    __asm__ volatile(
        "cmpl $80, 0xC84(%ecx)\n\t"
        "jge 1f\n\t"
        "movb 0x5EAD72, %al\n\t"
        "pushl $0x410375\n\t"
        "ret\n"
        "1:\n\t"
        "lock incl _g_cf_coll\n\t"
        "ret $4\n\t");
}

/* ---------------------------------------------------------------- 3. station count */

/* entry of SetupTrainAndBusStops: "sub esp,3Ch; mov al,[0x5EAD57]" (8 bytes) replaced by a jmp here */
__attribute__((naked)) static void stations_setup(void)
{
    __asm__ volatile(
        "cmpb $0, 0x66BB49\n\t"
        "je 1f\n\t"
        "lock incl _g_cf_station\n\t"
        "movb $0, 0x66BB49\n"
        "1:\n\t"
        "subl $0x3C, %esp\n\t"
        "movb 0x5EAD57, %al\n\t"
        "pushl $0x4B08A8\n\t"
        "ret\n\t");
}

/* ---------------------------------------------------------------- 5. car bomb in a truck's trailer */

/* replaces "mov ecx,[esi+54h]; call Ped::get_ped_ref_idx" (8 bytes) at 0x4295CB; esi = car. Returns the
   bomber's slot in al: the driver's, else (a trailer) the truck cab's driver's, else 0 (nobody) */
__attribute__((naked)) static void bomb_bomber(void)
{
    __asm__ volatile(
        "movl 0x54(%esi), %ecx\n\t"
        "testl %ecx, %ecx\n\t"
        "jnz 2f\n\t"
        "movl 0x64(%esi), %eax\n\t"          /* Trailer * */
        "testl %eax, %eax\n\t"
        "jz 1f\n\t"
        "cmpl %esi, 0xC(%eax)\n\t"           /* this car is the trailer */
        "jne 1f\n\t"
        "movl 0x8(%eax), %eax\n\t"           /* the truck cab */
        "testl %eax, %eax\n\t"
        "jz 1f\n\t"
        "movl 0x54(%eax), %ecx\n\t"
        "lock incl _g_cf_bomb\n\t"
        "testl %ecx, %ecx\n\t"
        "jz 1f\n"
        "2:\n\t"
        "movb 0x267(%ecx), %al\n\t"
        "ret\n"
        "1:\n\t"
        "xorl %eax, %eax\n\t"
        "ret\n\t");
}

/* ---------------------------------------------------------------- 6. flamethrower into a car */

/* replaces "mov ecx,ebp; call Ped::IsActive" (7 bytes) at 0x4901CE; ebp = ped, eax = the flame's Char.
   al = 0 (the particle ends) when the ped's Char is not this one any more */
__attribute__((naked)) static void flame_ped_active(void)
{
    __asm__ volatile(
        "cmpl %eax, 0x168(%ebp)\n\t"
        "jne 1f\n\t"
        "movl %ebp, %ecx\n\t"
        "pushl $0x433B40\n\t"                /* Ped::IsActive, returns to the caller */
        "ret\n"
        "1:\n\t"
        "lock incl _g_cf_flame\n\t"
        "xorl %eax, %eax\n\t"
        "ret\n\t");
}

/* ---------------------------------------------------------------- 7. two players through one door */

static BOOL in_passenger_list(BYTE *car, BYTE *ped)
{
    int guard = 0;
    for (BYTE *n = *(BYTE **)(car + CAR_FIRST_PASSENGER); n && guard < 64; n = *(BYTE **)(n + 4), guard++)
        if (*(BYTE **)n == ped) return TRUE;
    return FALSE;
}

static void after_tick(void)
{
    BYTE *game = G_GAME;
    if (g_cf_coll && !g_logged_coll) {        /* the first time, then every 1000 more */
        g_logged_coll = 1;
        gl_log("crashfix: collision sound queue full (80 a tick): sounds left out (%ld so far)", g_cf_coll);
    } else if (g_cf_coll >= g_logged_coll + 1000) {
        g_logged_coll = g_cf_coll;
        gl_log("crashfix: collision sounds left out: %ld so far", g_cf_coll);
    }
    if (g_cf_station != g_logged_station) {
        g_logged_station = g_cf_station;
        gl_log("crashfix: level load: old station count cleared (%ld times)", g_cf_station);
    }
    if (g_cf_bomb != g_logged_bomb) { g_logged_bomb = g_cf_bomb; gl_log("crashfix: car bomb went off in a trailer: bomber = truck cab's driver (%ld)", g_cf_bomb); }
    if (g_cf_flame != g_logged_flame && g_logged_flame < 20) { g_logged_flame = g_cf_flame; gl_log("crashfix: flame of a ped who got into a car ended (%ld)", g_cf_flame); }
    if (!G_NETGAME || !game) return;
    int np = game[GAME_NPLAYERS];
    for (int i = 0; i < np && i < 6; i++) {
        BYTE *pl = *(BYTE **)(game + GAME_PLAYERS + 4 * i);
        BYTE *ped = pl && pl[PL_IN_USE] ? *(BYTE **)(pl + PL_PED) : NULL;
        BYTE *car = ped ? *(BYTE **)(ped + PED_CAR) : NULL;
        if (!car || *(int *)(ped + PED_STATE1) != 10 || *(BYTE **)(car + CAR_DRIVER) == ped) continue;
        int model = *(int *)(car + CAR_MODEL);
        if (model == 59 || model == 60 || model == 61 || model == 6) continue;   /* trains: their own seats */
        if (*(int *)(ped + PED_PASSENGER) || *(void **)(ped + PED_CHAR) || in_passenger_list(car, ped)) continue;
        BYTE *spr = *(BYTE **)(car + CAR_SPRITE);
        if (!spr) continue;
        ((SetObj_t)VA_SET_OBJECTIVE)(ped, 0, 9999);
        ((SetObj_t)VA_SET_OBJECTIVE2)(ped, 0, 9999);
        ((Walk_t)VA_START_WALKING)(ped, *(int *)(spr + SPR_X) + 0x4000, *(int *)(spr + SPR_Y), *(int *)(spr + SPR_Z));
        if (g_door_out++ < 20) gl_log("crashfix: player %d sat in a car he does not drive (same door as the driver): put out beside it", i);
    }
}

/* ---------------------------------------------------------------- init */

void crashfix_init(void)
{
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\') ? strrchr(exe, '\\') + 1 : exe;
    if (_stricmp(base, "gta2.exe")) return;
    int ok = 0;

    static const BYTE o_respawn[] = { 0xE8, 0x5C, 0xF7, 0xFF, 0xFF };                         /* call 0x435720 */
    ok += write_branch(0x435FBF, o_respawn, 5, 0xE8, (void *)respawn_reset, "respawn ped reference");

    static const BYTE o_coll[] = { 0xA0, 0x72, 0xAD, 0x5E, 0x00 };                           /* mov al,[0x5EAD72] */
    ok += write_branch(0x410210, o_coll, 5, 0xE9, (void *)coll_add, "collision sound queue");
    ok += write_branch(0x4102A0, o_coll, 5, 0xE9, (void *)coll_add_block, "collision sound queue (blocks)");
    ok += write_branch(0x410370, o_coll, 5, 0xE9, (void *)coll_add_floor, "collision sound queue (floor)");

    static const BYTE o_station[] = { 0x83, 0xEC, 0x3C, 0xA0, 0x57, 0xAD, 0x5E, 0x00 };     /* sub esp,3Ch; mov al,[0x5EAD57] */
    ok += write_branch(0x4B08A0, o_station, 8, 0xE9, (void *)stations_setup, "station count");

    static const BYTE o_radio[] = {
        0x88, 0x9E, 0xF4, 0x54, 0x00, 0x00,                   /* mov [esi+54F4h],bl */
        0xC6, 0x86, 0xF8, 0x54, 0x00, 0x00, 0x01,             /* mov byte [esi+54F8h],1 */
        0xC6, 0x86, 0xF7, 0x54, 0x00, 0x00, 0x01 };           /* mov byte [esi+54F7h],1 */
    static const BYTE n_radio[] = {
        0x66, 0x89, 0x9E, 0xF4, 0x54, 0x00, 0x00,             /* mov [esi+54F4h],bx (bx = 0): +54F4 and +54F5 */
        0x66, 0xC7, 0x86, 0xF7, 0x54, 0x00, 0x00, 0x01, 0x01, /* mov word [esi+54F7h],0101h */
        0x90, 0x90, 0x90, 0x90 };
    ok += write_code(0x4B2F6A, o_radio, n_radio, sizeof o_radio, "radio car flag");

    static const BYTE o_bomb[] = { 0x8B, 0x4E, 0x54, 0xE8, 0x7D, 0x75, 0xFF, 0xFF };        /* mov ecx,[esi+54h]; call 0x420B50 */
    ok += write_branch(0x4295CB, o_bomb, 8, 0xE8, (void *)bomb_bomber, "car bomb in a trailer");

    static const BYTE o_flame[] = { 0x8B, 0xCD, 0xE8, 0x6B, 0x39, 0xFA, 0xFF };              /* mov ecx,ebp; call 0x433B40 */
    ok += write_branch(0x4901CE, o_flame, 7, 0xE8, (void *)flame_ped_active, "flamethrower into a car");

    FlushInstructionCache(GetCurrentProcess(), NULL, 0);
    BOOL door = tick_add(NULL, after_tick);
    gl_log("crashfix: %d of 8 game fixes in place%s", ok, door ? ", door guard on" : "");
}
