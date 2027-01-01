/* hyb_btltest.c (HYB_BTLTEST=1 builds only, PC tests): start a battle without playing to one. <game dir>/hybbattle.txt
   holds "SECONDS ENCOUNT_ID": once the game has run that long, the body of the script command CALL_BATTLE
   (decomp battle.c btlScrCmd_CALL_BATTLE) runs on the game thread from scePadRead, with the default arena. */
#include <pspkernel.h>
#include <stdio.h>

void hyb_log(const char *fmt, ...);
const char *hyb_base_dir(void);
void *btlFadeCreateTask(int fadeType);
void *datUnitCreatePc(unsigned short pcId);
void *datUnitCreateEc(unsigned short encountId);
unsigned short datGetPartyId(int index);
void adminiChangeSeq(signed char seqId, void *seqData, unsigned size, unsigned char isNotRestorable);
int adminiGetNowSeqId(void);

typedef struct {
    unsigned short openingFlags, pad;
    void *partyUnits[4];
    void *enmUnits;
    unsigned short fldMajorId, fldMinorId;
    struct { void *genus; float distance; } extraUnits[3];
} StartInfo;
_Static_assert(sizeof(StartInfo) == 0x34, "BtlStartInfo");

typedef struct { short v[4]; } CutInKey; /* MaestroStreamDimensions */
typedef struct { float x, y; } CutInPos;
void *kwlnTaskGetTaskByName(const char *name);
void *h_perefect2CreatePerEfect2DrawTask(void *parent, const unsigned *config);
unsigned h_perefect2IsPerEfect2Ready(void *task);
void h_perefect2StartPerEfect2(void *task);
void *H_Maestro_CreateCutInPlayerTask(void *parent, CutInKey key);
unsigned H_Maestro_IsCutInLoaded(void *task);
void H_Maestro_StartCutIn(void *task);
void mtMiscCreateKomaManagerTask(void *parent);
int mtMiscStartKoma(int slot, int x, int y, int a, int b, int c, int d);
unsigned mtMiscShowKoma(int slot);
unsigned mtMiscGetKomaState(int slot);
void mtMiscEndKoma(int slot);
static unsigned seconds, encount;
static int rich_battle, proc_pending = -1;
extern unsigned char *gBtl;
#include <malloc.h>
#include "hyb_layout.h"
void __malloc_lock(struct _reent *);
static int heap_dead(SceSize n, void *a) { __malloc_lock(0); return sceKernelSleepThread(); }
static volatile unsigned hammer_n;
static int heap_hammer(SceSize n, void *a)
{
    for (;;) {
        (void)mallinfo();
        if (!(++hammer_n & 16383)) hyb_log("btltest: heap lock taken %u times\n", hammer_n);
        if (!(hammer_n & 7)) sceKernelDelayThread(50);
    }
}
static void cutin_test(int *state)
{
    static void *task;
    static int wait;
    static const unsigned party[3] = { 1, 2, 5 };
    static const CutInKey koma = { { 4, 2, 2, 0 } };
    switch (*state) {
    case 10:
        if (encount == 10001) { /* the Tartarus call through the event's own picture manager: E139_001's first KOMA node */
            mtMiscCreateKomaManagerTask(kwlnTaskGetTaskByName("admini"));
            hyb_log("koma manager %p start %d\n", kwlnTaskGetTaskByName("koma_Manager"), mtMiscStartKoma(0, 0, 0, 4, 4, 2, 0));
            wait = 0, *state = 20;
            break;
        }
        task = h_perefect2CreatePerEfect2DrawTask(kwlnTaskGetTaskByName("admini"), party);
        *state = 11;
        break;
    case 11:
        if (h_perefect2IsPerEfect2Ready(task)) {
            hyb_log("cutin test: all-out start\n");
            h_perefect2StartPerEfect2(task);
            *state = 12, wait = 0;
        }
        break;
    case 12:
        if (++wait > 200) {
            task = H_Maestro_CreateCutInPlayerTask(kwlnTaskGetTaskByName("admini"), koma);
            *state = 13;
        }
        break;
    case 20: { /* frames 0x46 preload, 0x5a show, 0x5b (after the message) end */
        static unsigned last = 99;
        unsigned now = mtMiscGetKomaState(0);
        if (now != last)
            hyb_log("koma state %u at tick %d\n", now, wait);
        last = now;
        if (++wait == 20)
            mtMiscShowKoma(0);
        if (wait == 200)
            mtMiscEndKoma(0);
        break;
    }
    case 13:
        if (H_Maestro_IsCutInLoaded(task)) {
            hyb_log("cutin test: koma start\n");
            H_Maestro_StartCutIn(task);
            *state = 2;
        }
        break;
    }
}

static void mat_dump(const char *what, const float *m)
{
    hyb_log("btltest: %s r %d %d %d u %d %d %d a %d %d %d /1000 pos %d %d %d /10 fl %x\n", what, (int)(m[0] * 1000), (int)(m[1] * 1000), (int)(m[2] * 1000),
        (int)(m[4] * 1000), (int)(m[5] * 1000), (int)(m[6] * 1000), (int)(m[8] * 1000), (int)(m[9] * 1000), (int)(m[10] * 1000),
        (int)(m[12] * 10), (int)(m[13] * 10), (int)(m[14] * 10), ((const unsigned *)m)[3]);
}
/* target marker: where the selected unit is and where its marker was put */
static void bpc_probe(void)
{
    extern unsigned char *gBpcWork;
    extern char *bpMiscFindUnitById(unsigned id);
    extern int mdlGetHelperPosition(void *mdl, unsigned id, float *out);
    static int n;
    unsigned char *w = gBpcWork;
    int i, count;
    if (!w || (*(unsigned *)w & 0x21) == 0 || ++n % 10) return;
    count = *(int *)(w + 0xc);
    for (i = 0; i < count && i < 10; i++) {
        unsigned char *e = w + 0x40 + i * 0xa40;
        char *u = bpMiscFindUnitById(*(unsigned *)(e + 8));
        float h[3] = { 0, 0, 0 };
        int ok;
        if (!u) continue;
        if (n % 40 == 0) {
            extern int mdlComputeAttachMatrix(void *dst, void *table, unsigned id, void *clump);
            extern void *RwFrameGetLTM(void *frame);
            extern void func_004cb6e0(void *frame, void *cb, void *data);
            extern void *mdlFindFrameById(void *, void *);
            char *mdl = *(char **)(u + 0x9f4), *tab = *(char **)(mdl + 0x3f0), *clump = *(char **)(mdl + 0xdc);
            int k;
            hyb_log("btltest: unit %x table %p count %d\n", *(unsigned *)(e + 8), tab, tab ? *(unsigned short *)tab : -1);
            for (k = 0; tab && k < *(unsigned short *)tab && k < 3; k++) {
                char *me = *(char **)(tab + 4) + k * 0x50, *fr;
                float m[16] __attribute__((aligned(16)));
                struct { void *frame; int id; } q = { 0, *(int *)(me + 0x44) };
                func_004cb6e0(*(void **)(clump + 4), mdlFindFrameById, &q);
                fr = q.frame;
                hyb_log("btltest: helper %d id %d frame id %d = %p\n", k, *(int *)(me + 0x40), q.id, fr);
                mat_dump("entry", (float *)me);
                if (!fr) continue;
                mat_dump("ltm  ", RwFrameGetLTM(fr));
                mat_dump("model", (float *)(fr + 0x10));
                mdlComputeAttachMatrix(m, tab, *(int *)(me + 0x40), clump);
                mat_dump("out  ", m);
            }
        }
        ok = mdlGetHelperPosition(*(void **)(u + 0x9f4), 0, h);
        hyb_log("btltest: bpc w %x mode %d sel %x | unit %x fl %x f2 %x tab %p pos %d %d %d helper %d: %d %d %d sph %d %d %d sc %d/1000 | e %x at %d %d\n",
            *(unsigned *)w, *(int *)(w + 4), *(unsigned *)(w + 0x10), *(unsigned *)(e + 8), *(unsigned short *)u, *(unsigned *)(u + 0x98), *(void **)(u + 0x9f4),
            (int)*(float *)(u + 4), (int)*(float *)(u + 8), (int)*(float *)(u + 12), ok, (int)h[0], (int)h[1], (int)h[2],
            (int)*(float *)(u + 0x80), (int)*(float *)(u + 0x84), (int)*(float *)(u + 0x88), (int)(*(float *)(u + 0x2c) * 1000),
            *(unsigned *)e, (int)*(float *)(e + 0xa38), (int)*(float *)(e + 0xa3c));
    }
}

/* "SECONDS 4001N": a test save further in the story, made from a save at the Tartarus entrance (slot 8, 13 or 14): the game's own daily script
   (EVERYDAY.BF) runs for every day up to the date, the party gets its levels, skills and equipment from the game's own tables, the flags follow
   the developers' debug_mode_member_set (F032_001's script), the teleporters are open. Then the save window. */
typedef struct { short day, level, floor, warps, tier, party[3], attack, defense; unsigned short personas[12]; } Story;
static const Story stories[3] = {
    { 71 /* June 15 */, 22, 40, 5, 2, { 2, 5, 7 }, 110, 90, { 0x06, 0x07, 0x94, 0x14, 0x05, 0x73, 0x59, 0x82, 0x29, 0x2a, 0x2d, 0x96 } },
    { 193 /* October 15 */, 48, 139, 13, 3, { 3, 4, 7 }, 210, 170, { 0x1d, 0x3b, 0x09, 0x64, 0x63, 0x65, 0x67, 0x29, 0x7f, 0x6d, 0x20, 0x4e } },
    { 285 /* January 15 */, 76, 262, 27, 5, { 3, 4, 7 }, 330, 280, { 0x24, 0x1c, 0x4d, 0x30, 0x16, 0x0b, 0x62, 0x28, 0x2f, 0x08, 0x70, 0x87 } },
};
static int story_n = -1;
static int story_field = 21 + 200; /* the battle's field */
static int story_step(void) /* 1: done */
{
    typedef struct { unsigned short flags, id; unsigned char level, pad[3]; unsigned exp; } PersonaHead;
    typedef struct { unsigned short id, pad; unsigned type; unsigned char rest[12]; } Equipment;
    extern void *K_Fldrc_CreateEverydayScriptTask(void *parent);
    extern unsigned kwlnTaskExists(void *task);
    extern void datSetDaysSinceApr5(short), datSetFlag(int bit, unsigned on), datSetAuxData(int, int), datSetPartyId(int, short);
    extern short datGetDaysSinceApr5(void);
    extern void datSetHeroLevel(short, unsigned char), datSetHeroExp(short, unsigned), datSetMoney(unsigned), datSetHp(short, short), datSetSp(short, short);
    extern unsigned char datLevelFromExp(int), datGetLevel(short), datPersonaGetLevel(void *);
    extern short datGetMaxHp(short), datGetMaxSp(short);
    extern void datPersonaSetStockCapacityTier(unsigned), datPersonaClearHeroPersonas(void), datPersonaEquipHeroPersonaById(unsigned short);
    extern void *datPersonaTryAddHeroPersona(unsigned short), *datPersonaGetByPcId(unsigned short);
    extern int datPersonaRemoveHeroPersonaById(unsigned short);
    extern unsigned datPersonaGetExpForLevel(void *, unsigned short);
    extern void brfAddFriendExperience(int, int), brfApplyEquipmentPresets(unsigned);
    extern unsigned short datGetEquipmentId(short, int), datGetItemEquipMask(short);
    extern short datGetEquipmentIdx(short, short);
    extern void datSetEquipmentIdx(short, short, short);
    extern unsigned char *datGetWeaponRecord(short), *datGetArmorRecord(short);
    extern unsigned datCreateEquipmentPlain(short, Equipment *), datAddHeroEquipment(const Equipment *);
    static void *task;
    static int day = -1;
    const Story *t = &stories[story_n];
    if (day < 0)
        day = datGetDaysSinceApr5(), hyb_log("story: from day %d to %d\n", day, t->day);
    if (task && kwlnTaskExists(task))
        return 0;
    if (day < t->day) {
        datSetDaysSinceApr5(++day);
        task = K_Fldrc_CreateEverydayScriptTask(kwlnTaskGetTaskByName("admini"));
        return 0;
    }
    static const short warp[27] = { 3501, 3504, 3505, 3506, 3507, 3508, 3509, 3510, 3511, 3512, 3513, 3514, 3515, 3516, 3517, 3518, 3519,
                                    3528, 3529, 3530, 3531, 3532, 3533, 3534, 3535, 3500, 3499 };
    static const struct { short floor, on[6]; } steps[] = { /* debug_mode_member_set, every step up to the floor */
        { 0, { 336, 339 } }, { 10, { 4612 } }, { 16, { 4634, 341, 4614 } }, { 39, { 320, 2593, 4635, 79, 3123, 338 } }, { 39, { 340 } }, { 64, { 4637 } },
        { 85, { 337 } }, { 89, { 4638, 344 } }, { 98, { 342 } }, { 114, { 4636 } }, { 120, { 4617 } } };
    for (int i = 0; i < (int)(sizeof steps / sizeof *steps); i++)
        for (int k = 0; t->floor > steps[i].floor && k < 6 && steps[i].on[k]; k++)
            datSetFlag(steps[i].on[k], 1);
    datSetFlag(321, 0);
    for (int i = 0; i < t->warps; i++)
        datSetFlag(warp[i], 1);
    datSetAuxData(8, t->floor), datSetAuxData(12, t->floor);
    for (int i = 0; i < 8; i++) /* April 5, 2009 was a Sunday; the bits run Monday .. Sunday, day off */
        datSetFlag(2568 + i, i == (t->day + 6) % 7 || (i == 7 && t->day % 7 == 0));
    int exp = 0;
    while (datLevelFromExp(exp) < t->level)
        exp += 50;
    datSetHeroExp(1, exp), datSetHeroLevel(1, t->level), datSetMoney(900000);
    datPersonaSetStockCapacityTier(t->tier);
    datPersonaClearHeroPersonas();
    int first = 0;
    for (int i = 0; i < 12; i++) {
        void *p = datPersonaTryAddHeroPersona(t->personas[i]);
        int lv = p ? datPersonaGetLevel(p) : -1;
        if (lv > t->level + 2)
            datPersonaRemoveHeroPersonaById(t->personas[i]);
        else if (p && !first)
            datPersonaEquipHeroPersonaById(first = t->personas[i]);
        hyb_log("story: Persona %x level %d%s\n", t->personas[i], lv, lv > t->level + 2 ? " too high" : "");
    }
    for (int kind = 0; kind < 2; kind++) { /* a sword and an armour near the wanted strength */
        int best = -1, best_v = 0;
        for (int id = kind ? 1001 : 1; id < (kind ? 1128 : 255); id++) {
            unsigned char *r = kind ? datGetArmorRecord(id) : datGetWeaponRecord(id);
            int v = *(unsigned short *)(r + 8);
            if ((datGetItemEquipMask(id) & 0x20) && (kind || *(unsigned *)(r + 4) == *(unsigned *)(datGetWeaponRecord(1) + 4)) && v <= (kind ? t->defense : t->attack) && v > best_v)
                best = id, best_v = v;
        }
        Equipment e = { 0 };
        if (best < 0 || !datCreateEquipmentPlain(best, &e) || !datAddHeroEquipment(&e))
            continue;
        for (int slot = 0; slot < 300; slot++)
            if (datGetEquipmentId(1, slot) == best)
                datSetEquipmentIdx(1, kind, slot);
        hyb_log("story: hero equipment %d: id %d strength %d\n", kind, best, best_v);
    }
    for (int pc = 1; pc <= 10; pc++) {
        if (pc > 1 && pc != 6) {
            PersonaHead *p = datPersonaGetByPcId(pc);
            unsigned want = p ? datPersonaGetExpForLevel(p, t->level) : 0;
            if (p && want > p->exp)
                brfAddFriendExperience(pc, want - p->exp);
            brfApplyEquipmentPresets(pc);
        }
        datSetHp(pc, datGetMaxHp(pc)), datSetSp(pc, datGetMaxSp(pc));
        hyb_log("story: member %d level %d hp %d sp %d equipment %d/%d/%d/%d\n", pc, datGetLevel(pc), datGetMaxHp(pc), datGetMaxSp(pc),
                datGetEquipmentId(pc, 0), datGetEquipmentId(pc, 1), datGetEquipmentId(pc, 2), datGetEquipmentId(pc, 3));
        if (pc > 1)
            hyb_log("story: worn slots %d %d %d %d\n", datGetEquipmentIdx(pc, 0), datGetEquipmentIdx(pc, 1), datGetEquipmentIdx(pc, 2), datGetEquipmentIdx(pc, 3));
    }
    for (int i = 0; i < 3; i++)
        datSetPartyId(i, t->party[i]);
    hyb_log("story: ready, day %d\n", datGetDaysSinceApr5());
    return 1;
}

/* "SECONDS 60000": every model named in <game dir>/skinall.bin (tools/session/skinlist.py: container, byte offset, size) is
   loaded and its prepared skins are written to skin/ (rwsky.c p4_skin_prebuild); then the program ends */
static int prebuild_step(void)
{
    typedef struct { unsigned container, at, size, id; } Row;
    extern void *mdlCreateFromRmdMemory(unsigned short type, unsigned short id, void *mem, unsigned size, unsigned mode);
    extern unsigned mdlStreamRead(void *mdl);
    extern void mdlDestroy(void *mdl);
    extern unsigned mdlFindFrameHierarchy(void *frame, unsigned *out);
    extern void func_004cb6e0(void *frame, void *cb, void *data);
    extern int p4_skin_prebuild(void *clump, const void *hierarchy, int fade, int *built);
    static const char *const names[2] = { "DATA", "BTL" };
    static SceUID list = -1, disc[2] = { -1, -1 };
    static Row r;
    static char *mem, *mdl;
    static int wait;
    char path[320];
    if (list < 0) {
        snprintf(path, sizeof path, "%sskinall.bin", hyb_base_dir());
        list = sceIoOpen(path, PSP_O_RDONLY, 0);
        for (int i = 0; i < 2; i++) {
            snprintf(path, sizeof path, "%sdisc/%s.CVM", hyb_base_dir(), names[i]);
            disc[i] = sceIoOpen(path, PSP_O_RDONLY, 0);
        }
        hyb_log("prebuild: list %x disc %x %x\n", list, disc[0], disc[1]);
    }
    if (!mdl) {
        if (list < 0 || sceIoRead(list, &r, sizeof r) != sizeof r) {
            extern void hyb_log_flush(void);
            hyb_log("prebuild: done\n");
            hyb_log_flush();
            sceKernelDelayThread(1000000);
            sceKernelExitGame();
            return 0;
        }
        mem = memalign(64, (r.size + 127) & ~63u);
        if (!mem) {
            hyb_log("PREB %u no memory for %u\n", r.id, r.size);
            return 1;
        }
        sceIoLseek(disc[r.container], (SceOff)r.at, PSP_SEEK_SET);
        if (sceIoRead(disc[r.container], mem, r.size) != (int)r.size)
            hyb_log("PREB %u short read\n", r.id);
        mdl = mdlCreateFromRmdMemory(5 /* MODEL_TYPE_NPC */, 0x7000, mem, r.size, 1);
        wait = 0;
    }
    if (!mdlStreamRead(mdl)) {
        if (++wait < 200)
            return 1;
        hyb_log("PREB %u never ready\n", r.id);
        mdl = 0; /* left behind */
        return 1;
    }
    char *clump = *(char **)(mdl + 0xdc);
    unsigned h = 0;
    int built[2] = { 0, 0 }, skins = 0;
    if (clump) {
        func_004cb6e0(*(void **)(clump + 4), mdlFindFrameHierarchy, &h);
        skins = p4_skin_prebuild(clump, (void *)h, 0, &built[0]);
        if (skins && encount == 60000)
            p4_skin_prebuild(clump, (void *)h, 1, &built[1]);
    }
    hyb_log("PREB %u clump %d hier %d skins %d built %d fade %d\n", r.id, clump != 0, h != 0, skins, built[0], built[1]);
    mdlDestroy(mdl), free(mem);
    mdl = mem = 0;
    return 1;
}

/* every unit's action state of a battle: a line when something changes; "stuck" when nothing changed for 20 s, again every 20 s */
static void battle_watch(void)
{
    typedef struct { unsigned flags; unsigned short reward, count, enemy[5], major, minor, bgm; unsigned rank; } Row;
    extern Row *gEncountTbl;
    static unsigned last, since, told;
    static int listed;
    if (!gBtl)
        return;
    if (!listed && gEncountTbl) {
        listed = 1;
        for (int i = 0; i < 700; i++)
            if (gEncountTbl[i].enemy[0])
                hyb_log("enc %d field %d/%d enemies %x %x %x %x %x fl %x\n", i, gEncountTbl[i].major, gEncountTbl[i].minor, gEncountTbl[i].enemy[0], gEncountTbl[i].enemy[1], gEncountTbl[i].enemy[2], gEncountTbl[i].enemy[3], gEncountTbl[i].enemy[4], gEncountTbl[i].flags);
    }
    extern unsigned short datCalcGetHp(void *), datCalcGetMaxHp(void *);
    extern void datCalcSetHp(void *, unsigned short);
    for (char *a = *(char **)(gBtl + 0x148); a; a = *(char **)(a + 0x4a4)) { /* nobody dies */
        if (((unsigned)a & 3) || (unsigned)a - 0x08800000u >= 0x03800000u)
            return;
        /* nobody dies: many turns in one run */
        char *u0 = *(char **)(a + 0x30);
        if (!u0)
            continue;
        if (((unsigned)u0 & 3) || (unsigned)u0 - 0x08800000u >= 0x03800000u) /* the list of a battle that is just ending */
            break;
        void *d = *(void **)(u0 + 0xa2c);
        if (d && datCalcGetHp(d) && datCalcGetHp(d) < datCalcGetMaxHp(d) * 3 / 4)
            datCalcSetHp(d, datCalcGetMaxHp(d));
    }
    if (story_field == 223)
        *(unsigned *)(gBtl + 0xc) |= 0x2000; /* auto battle: everybody attacks */
    unsigned now = sceKernelGetSystemTimeLow(), sum = 0;
    for (char *a = *(char **)(gBtl + 0x148); a; a = *(char **)(a + 0x4a4)) /* a battle being set up or ending: no list yet */
        if (((unsigned)a & 3) || (unsigned)a - 0x08800000u >= 0x03800000u)
            return;
    for (char *a = *(char **)(gBtl + 0x148); a; a = *(char **)(a + 0x4a4))
        sum = sum * 31 + *(unsigned *)(a + 8) * 64 + *(unsigned short *)(a + 0xc) + *(unsigned *)(a + 0x20) * 7;
    if (sum != last)
        last = sum, since = now, told = 0;
    else if (now - since < 20000000u * (told + 1))
        return;
    else
        told++;
    char line[256]; int n = 0;
    for (char *a = *(char **)(gBtl + 0x148); a && n < 200; a = *(char **)(a + 0x4a4))
        n += snprintf(line + n, sizeof line - n, " %x:%d<%d t%u", *(unsigned *)(a + 8), *(unsigned short *)(a + 0xc), *(unsigned short *)(a + 0x10), *(unsigned *)(a + 0x1c));
    hyb_log("battle%s%s\n", told ? " STUCK" : "", line);
    if (!told)
        return;
    for (char *a = *(char **)(gBtl + 0x148); a; a = *(char **)(a + 0x4a4)) {
        char *u = *(char **)(a + 0x30);
        if (!u)
            continue;
        float *f = (float *)(u + 4), *g = (float *)(u + 0xdc);
        hyb_log("  unit %x char %x uid %x:%x packets %d move %x step %d/1000 pos %d %d to %d %d\n", *(unsigned *)(a + 8), *(unsigned short *)(u + 0xa4), *(unsigned *)a, *(unsigned *)(a + 4), *(unsigned short *)(u + 0xa0), *(unsigned short *)(u + 0xc8), (int)(*(float *)(u + 0xcc) * 1000), (int)f[0], (int)f[2], (int)g[0], (int)g[2]);
    }
    for (int k = 0; k < 4; k++)
        for (char *q = *(char **)(gBtl + 0x170 + 8 * k); q; q = *(char **)(q + 0x7c))
            hyb_log("  packet id %x list %d state %d fl %x frames %d failed %d wait %d %x:%x post %d uid %x:%x action %x:%x update %p\n", *(unsigned *)(q + 0x40), k, q[0x45], q[0x47], *(int *)(q + 0x4c), *(int *)(q + 0x50), q[0], *(unsigned *)(q + 8), *(unsigned *)(q + 12), q[0x20],
                    *(unsigned *)(q + 0x58), *(unsigned *)(q + 0x5c), *(unsigned *)(q + 0x60), *(unsigned *)(q + 0x64), *(void **)(q + 0x6c));
}

/* <game dir>/hybchain.txt: "START SLOT" (seconds), then a line "EVENT VARIANT SUB" for each event: one after the other, SLOT seconds each.
   EVENT below 0: -1 DAY 0: go to that day (0 = April 5) and to its next time slot; -2: the calendar's next time slot; -3: the evening's
   phone calls (first day from VARIANT on that has some); -4: cancelled plans' mail; -5: the staff roll */
static int chain_credits;
static void chain_special(int e, int v)
{
    extern void datSetDaysSinceApr5(short), clndReqSkip(void), datSetSocialLinkLevel(short, signed char), datStartSocialLink(short), datStampSocialLinkCancellationDate(int);
    extern int Comu_CollectCallLinks(unsigned *);
    extern unsigned edSrRunCredits(void);
    void *comuTimerCreateRevMailSeqTask(void *, unsigned short), *evtCustomEventCreateHanDenwaTask(void *, unsigned short);
    unsigned links[32];
    int n = 0, d = v;
    if (e == -1 || e == -2) {
        if (e == -1)
            datSetDaysSinceApr5(v);
        clndReqSkip();
        return;
    }
    if (e == -5) {
        chain_credits = 1, edSrRunCredits();
        return;
    }
    for (int i = 1; i < 22; i++)
        datStartSocialLink(i), datSetSocialLinkLevel(i, 4);
    if (e == -4) {
        datStampSocialLinkCancellationDate(3), datStampSocialLinkCancellationDate(7);
        comuTimerCreateRevMailSeqTask(NULL, 0xc00);
        return;
    }
    for (; d < 300 && !n; d++)
        datSetDaysSinceApr5(d), n = Comu_CollectCallLinks(links);
    hyb_log("chain: phone on day %d: %d links, first %u\n", d - 1, n, n ? links[0] : 0);
    evtCustomEventCreateHanDenwaTask(NULL, 0xc00);
}
/* -6 DAY N: N real days from DAY on. The game's own calendar runs (date change, scheduled events, school, phone ...) and the pad
   presses X; only walking around freely (8 s), a dungeon or battle (12 s) or one scene longer than 150 s is left with clndReqSkip. */
/* -7 DAY T: the same, but it stops at the first free walk of day T / 10, time T % 10, with the pad off; -8: the save window there */
static int days_left, days_last, days_stop;
int hyb_press_mute; /* no pad while the player walks freely: X would talk to people */
static int window_open(void)
{
    const unsigned char *mm = (const unsigned char *)HYB_P(0x959ec0); /* gItfMesManager, as in hyb_game.c */
    for (int i = 0; i < 0x40; i++) {
        const unsigned *o = *(const unsigned *const *)(mm + 0x20 + 0x34 * i + 0xc);
        if (o && (*o & 0x300)) /* the frame opens, is open or closes */
            return 1;
    }
    return 0;
}
static void days_walk(void)
{
    extern short datGetDaysSinceApr5(void); extern unsigned char datGetTime(void); extern void clndReqSkip(void);
    static int key = -1, quiet; static long long since;
    if (!days_left)
        return;
    int seq = adminiGetNowSeqId(), day = datGetDaysSinceApr5(), k = day << 16 | (datGetTime() & 0xff) << 8 | (seq & 0xff);
    long long now = sceKernelGetSystemTimeWide();
    if (k != key)
        key = k, since = now;
    if (days_stop && seq == 2 && day == days_stop / 10 && (datGetTime() & 0xff) == days_stop % 10 && now - since > 3000000 && !kwlnTaskGetTaskByName("(ZikkiPlayMode)EventVie") && !window_open()) {
        hyb_log("days: stopped on day %d time %d\n", day, datGetTime() & 0xff), days_left = days_stop = 0, hyb_press_mute = 1;
        return;
    }
    if (day >= days_last) {
        hyb_log("days: the walk ended on day %d\n", day), days_left = hyb_press_mute = 0;
        return;
    }
    int s = (int)((now - since) / 1000000), most = seq == 2 ? 8 : seq == 5 || seq == 6 ? 12 : 200; /* the calendar's own scenes run in sequence 0: leaving one half way would leave its tasks behind */
    int free_walk = seq == 2 && !kwlnTaskGetTaskByName("(ZikkiPlayMode)EventVie") && !window_open();
    if (seq == 2 && !free_walk)
        most = 150;
    if ((seq == 5 || seq == 6) && window_open()) /* leaving under an open message leaves the window with freed text */
        most = 150;
    static long long walk0; static int walking;
    if (free_walk != walking)
        walking = free_walk, walk0 = now;
    hyb_press_mute = free_walk;
    if (free_walk)
        s = (int)((now - walk0) / 1000000);
    if (s >= most && seq != 2 && seq != 5 && seq != 6) {
        hyb_log("days: STUCK on day %d time %d sequence %d for %d s\n", day, datGetTime() & 0xff, seq, s), days_left = 0;
        return;
    }
    if (s >= most)
        hyb_log("days: day %d time %d sequence %d left after %d s\n", day, datGetTime() & 0xff, seq, s), since = walk0 = now, quiet++, clndReqSkip();
}
static void *script_task;
static unsigned script_nop(void) { hyb_log("chain: script battle passed\n"); return 1; }
static void chain_tick(void)
{
    extern unsigned kwlnTaskExists(void *task);
    if (script_task && !kwlnTaskExists(script_task))
        script_task = 0, hyb_log("chain: script ended\n");
    static int n = -1, at, start, slot;
    static struct { short e, v, s; } *ev;
    static long long t0;
    static int over;
    if (n < 0) {
        n = 0, t0 = sceKernelGetSystemTimeWide();
        char path[320]; static char text[2048];
        snprintf(path, sizeof path, "%shybchain.txt", hyb_base_dir());
        SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
        if (fd < 0)
            return;
        int len = sceIoRead(fd, text, sizeof text - 1), used = 0, e, v, sub;
        sceIoClose(fd);
        text[len > 0 ? len : 0] = 0;
        ev = malloc(128 * sizeof *ev);
        if (!ev || sscanf(text, "%d %d%n", &start, &slot, &used) < 2)
            return;
        for (char *l = text + used; n < 128 && sscanf(l, "%d %d %d%n", &e, &v, &sub, &used) == 3; l += used)
            ev[n].e = e, ev[n].v = v, ev[n].s = sub, n++;
        hyb_log("chain: %d events from %d s, %d s each\n", n, start, slot);
    }
    if (!n)
        return;
    extern int adminiGetNextSeqId(void);
    int sec = (int)((sceKernelGetSystemTimeWide() - t0) / 1000000);
    days_walk();
    if (chain_credits) {
        extern unsigned edSrRunCredits(void);
        if (edSrRunCredits())
            chain_credits = 0, hyb_log("chain: the staff roll ended at %d s\n", sec);
    }
    extern short datGetDaysSinceApr5(void); extern unsigned char datGetTime(void);
    static int day = -1, tod = -1, seq = -9;
    if (day != datGetDaysSinceApr5() || tod != (datGetTime() & 0xff) || seq != adminiGetNowSeqId())
        day = datGetDaysSinceApr5(), tod = datGetTime() & 0xff, seq = adminiGetNowSeqId(), hyb_log("chain: %d s day %d time %d sequence %d\n", sec, day, tod, seq);
    if (at && !over && adminiGetNowSeqId() == 0 && adminiGetNextSeqId() == -1)
        over = 1, hyb_log("chain: event %d/%d/%d ended by itself after %d s\n", ev[at - 1].e, ev[at - 1].v, ev[at - 1].s, sec - start - (at - 1) * slot);
    if (at < n && sec >= start + at * slot) {
        unsigned req[7] = { 0, 0, 0, ev[at].e, ev[at].v, ev[at].s, 0 };
        hyb_log("chain: %d event %d/%d/%d at %d s, sequence %d next %d\n", at, ev[at].e, ev[at].v, ev[at].s, sec, adminiGetNowSeqId(), adminiGetNextSeqId());
        if (ev[at].e < 0)
            if (ev[at].e <= -10 && ev[at].e >= -13) { /* scripts with their scenes and movies: -10 P: procedure P of SiteibiEvent.BF, -11 P: of the present field, -12 MAJOR MINOR: go there, -13: script battles are won at once */
                extern void *Comu_StartSiteibiEventProcedure(unsigned, unsigned), *scrCreateTaskFromScriptMemory(unsigned, void *, unsigned, unsigned), *dds3GetProcessWorkData(void *);
                extern char *K_Field_Get(void);
                if (ev[at].e == -13) {
                    unsigned *cmd = (unsigned *)HYB_P(0x7ba000 - 8 * 426); /* gScrCmdTable rows: function, parameters */
                    cmd[2 * 148] = cmd[2 * 166] = (unsigned)script_nop;
                } else if (ev[at].e == -12) {
                    unsigned short field[14] = { ev[at].v, ev[at].s, 0, 0, 0 };
                    adminiChangeSeq(2, field, sizeof field, 0);
                } else {
                    char *own = ev[at].e == -11 ? *(char **)(K_Field_Get() + 0x1048) : 0;
                    script_task = ev[at].e == -10 ? Comu_StartSiteibiEventProcedure(15, ev[at].v) : own ? scrCreateTaskFromScriptMemory(10, own, ((unsigned *)own)[1], ev[at].v) : 0; /* a copy: the field may go */
                    if (script_task && ev[at].s) /* start at this instruction */
                        *(int *)((char *)dds3GetProcessWorkData(script_task) + 0x18) = ev[at].s;
                    hyb_log("chain: script procedure %d task %p\n", ev[at].v, script_task);
                }
            } else if (ev[at].e == -14) { /* -14 DAY TIME: only the date */
                extern void datSetDaysSinceApr5(short), datSetTime(unsigned char);
                datSetDaysSinceApr5(ev[at].v), datSetTime(ev[at].s);
            } else if (ev[at].e == -15) { /* -15 LINK RANK */
                extern void datSetSocialLinkLevel(short, signed char);
                datSetSocialLinkLevel(ev[at].v, ev[at].s);
            } else if (ev[at].e == -9) { /* -9 FLAG ON */
                extern void datSetFlag(int, unsigned);
                datSetFlag(ev[at].v, ev[at].s), hyb_log("chain: flag %d = %d\n", ev[at].v, ev[at].s);
            } else if (ev[at].e == -8) {
                void *mcCreateProcTask(void *parent, unsigned mode);
                hyb_press_mute = 0, hyb_log("chain: save window %p\n", mcCreateProcTask(0, 1));
            } else if (ev[at].e == -6 || ev[at].e == -7) {
                extern void datSetDaysSinceApr5(short), clndReqSkip(void), datSetSkipToTarget(unsigned), datSetTime(unsigned char);
                datSetSkipToTarget(0), datSetDaysSinceApr5(ev[at].v), datSetTime(8), days_stop = ev[at].e == -7 ? ev[at].s : 0, days_last = days_stop ? days_stop / 10 + 1 : ev[at].v + 1 + ev[at].s, days_left = 1, clndReqSkip();
            } else
                chain_special(ev[at].e, ev[at].v);
        else
            adminiChangeSeq(3 /* ADMINI_SEQ_FIELD2 */, req, sizeof req, 0);
        at++, over = 0;
    }
}
/* The game's own checks: retail's K_Assert(file, line) and K_AbortStub(text, file, line) are empty functions. Here both jump to a
   counter: each place is logged at its 1st, 10th, 100th ... call. A failed check is not always a fault: retail runs on too. */
void K_Assert(const char *file, int line);
void K_AbortStub(const char *text, const char *file, int line);
/* return addresses on the stack above a failed check (words that follow a jal / jalr), newest first */
static void stack_note(void)
{
    extern char _ftext[], etext[];
    unsigned here; char line[160]; int n = 0;
    for (unsigned *w = &here, i = 0; i < 400 && n < 120; i++, w++) {
        unsigned v = *w;
        if ((v & 3) || v < (unsigned)_ftext + 8 || v >= (unsigned)etext)
            continue;
        unsigned op = ((unsigned *)v)[-2];
        if (op >> 26 == 3 || (op & 0xfc1f07ff) == 0x0000f809)
            n += snprintf(line + n, sizeof line - n, " %08x", v - 8);
    }
    hyb_log("  calls%s\n", n ? line : ""), printf("  calls%s\n", n ? line : "");
}
static void assert_note(const char *text, const char *file, int line, unsigned ra)
{
    static struct { const char *file; int line; unsigned n, next; } seen[96];
    for (int i = 0; i < 96; i++) {
        if (seen[i].n && (seen[i].file != file || seen[i].line != line))
            continue;
        if (!seen[i].n)
            seen[i].file = file, seen[i].line = line, seen[i].next = 1;
        if (++seen[i].n == seen[i].next) {
            seen[i].next *= 10;
            hyb_log("game check failed: %s:%d from %08x, call %u%s%s\n", file ? file : "?", line, ra - 8, seen[i].n, text ? " " : "", text ? text : "");
            printf("game check failed: %s:%d from %08x, call %u%s%s\n", file ? file : "?", line, ra - 8, seen[i].n, text ? " " : "", text ? text : ""); /* the log is lost in a crash */
            stack_note();
        }
        return;
    }
}
/* The compiler knows that the empty functions change no register and the callers rely on it: keep all of them. */
__attribute__((used)) void assert_c(const char *file, int line, unsigned ra) { assert_note(0, file, line, ra); }
__attribute__((used)) void abort_c(const char *text, const char *file, int line, unsigned ra) { assert_note(text, file, line, ra); }
#define KEEP_ALL(name, to, move_ra) \
    void name(void); \
    __asm__(".pushsection .text\n.align 2\n.globl " #name "\n.ent " #name "\n" #name ":\n.set push\n.set noreorder\n.set noat\n" \
            "addiu $sp,$sp,-184\nsw $ra,164($sp)\n" \
            "sw $at,16($sp)\nsw $v0,20($sp)\nsw $v1,24($sp)\nsw $a0,28($sp)\nsw $a1,32($sp)\nsw $a2,36($sp)\nsw $a3,40($sp)\nsw $t0,44($sp)\nsw $t1,48($sp)\nsw $t2,52($sp)\nsw $t3,56($sp)\nsw $t4,60($sp)\nsw $t5,64($sp)\nsw $t6,68($sp)\nsw $t7,72($sp)\nsw $t8,76($sp)\nsw $t9,80($sp)\nmfhi $t0\nmflo $t1\nsw $t0,168($sp)\nsw $t1,172($sp)\nswc1 $f0,84($sp)\nswc1 $f1,88($sp)\nswc1 $f2,92($sp)\nswc1 $f3,96($sp)\nswc1 $f4,100($sp)\nswc1 $f5,104($sp)\nswc1 $f6,108($sp)\nswc1 $f7,112($sp)\nswc1 $f8,116($sp)\nswc1 $f9,120($sp)\nswc1 $f10,124($sp)\nswc1 $f11,128($sp)\nswc1 $f12,132($sp)\nswc1 $f13,136($sp)\nswc1 $f14,140($sp)\nswc1 $f15,144($sp)\nswc1 $f16,148($sp)\nswc1 $f17,152($sp)\nswc1 $f18,156($sp)\nswc1 $f19,160($sp)\n" \
            move_ra "\njal " #to "\nnop\n" \
            "lwc1 $f0,84($sp)\nlwc1 $f1,88($sp)\nlwc1 $f2,92($sp)\nlwc1 $f3,96($sp)\nlwc1 $f4,100($sp)\nlwc1 $f5,104($sp)\nlwc1 $f6,108($sp)\nlwc1 $f7,112($sp)\nlwc1 $f8,116($sp)\nlwc1 $f9,120($sp)\nlwc1 $f10,124($sp)\nlwc1 $f11,128($sp)\nlwc1 $f12,132($sp)\nlwc1 $f13,136($sp)\nlwc1 $f14,140($sp)\nlwc1 $f15,144($sp)\nlwc1 $f16,148($sp)\nlwc1 $f17,152($sp)\nlwc1 $f18,156($sp)\nlwc1 $f19,160($sp)\nlw $t0,168($sp)\nlw $t1,172($sp)\nmthi $t0\nmtlo $t1\nlw $at,16($sp)\nlw $v0,20($sp)\nlw $v1,24($sp)\nlw $a0,28($sp)\nlw $a1,32($sp)\nlw $a2,36($sp)\nlw $a3,40($sp)\nlw $t0,44($sp)\nlw $t1,48($sp)\nlw $t2,52($sp)\nlw $t3,56($sp)\nlw $t4,60($sp)\nlw $t5,64($sp)\nlw $t6,68($sp)\nlw $t7,72($sp)\nlw $t8,76($sp)\nlw $t9,80($sp)\n" \
            "lw $ra,164($sp)\njr $ra\naddiu $sp,$sp,184\n.set pop\n.end " #name "\n.popsection\n")
KEEP_ALL(assert_seen, assert_c, "move $a2,$ra");
KEEP_ALL(abort_seen, abort_c, "move $a3,$ra");
static void assert_hook(void)
{
    static int done;
    if (done)
        return;
    done = 1;
    unsigned *at[2] = {(unsigned *)K_Assert, (unsigned *)K_AbortStub}, to[2] = {(unsigned)assert_seen, (unsigned)abort_seen};
    for (int i = 0; i < 2; i++) {
        if (at[i][0] != 0x03e00008 || at[i][1])
            continue; /* not the empty function */
        at[i][0] = 0x08000000 | (to[i] >> 2 & 0x3ffffff);
        sceKernelDcacheWritebackRange(at[i], 8);
        sceKernelIcacheInvalidateRange(at[i], 8);
    }
    hyb_log("game checks counted: %08x %08x\n", at[0][0], at[1][0]);
}

void hyb_btltest_tick(void)
{
    assert_hook();
    chain_tick();
    battle_watch();
    bpc_probe();
    static int state; /* 0 unread, 1 armed, 2 done */
    static long long t0;
    if (state == 0) {
        state = 2;
        char path[320], text[64] = {0};
        snprintf(path, sizeof path, "%shybbattle.txt", hyb_base_dir());
        SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
        if (fd < 0)
            return;
        sceIoRead(fd, text, sizeof text - 1);
        sceIoClose(fd);
        extern int p4_slow_us; /* a third number: every drawn frame waits this many us */
        if (sscanf(text, "%u %u %d", &seconds, &encount, &p4_slow_us) >= 2)
            state = 1, t0 = sceKernelGetSystemTimeWide();
        hyb_log("btltest: encounter %u at %u s\n", encount, seconds);
        return;
    }
    if (proc_pending >= 0 && (sceKernelGetSystemTimeWide() - t0) / 1000000 >= 15) {
        extern char *K_Field_Get(void);
        void *scrCreateTaskFromHeader(unsigned priority, void *header, unsigned proc);
        extern char *K_FldDungeon_GetScrMemory(void);
        char *script = adminiGetNowSeqId() == 5 ? K_FldDungeon_GetScrMemory() : *(char **)(K_Field_Get() + 0x1048); /* fieldBuffer: the field's BF */
        hyb_log("btltest: script %p procedure %d\n", script, proc_pending);
        extern char *MT_Scene_GetResListHead(int type); /* the floor's marker points: id, position (ResrcVecParam vec100) */
        for (char *r = MT_Scene_GetResListHead(14); r; r = *(char **)(r + 0xf8))
            hyb_log("btltest: marker %d at %d %d\n", *(unsigned short *)(r) & 0x3ff, (int)*(float *)(r + 0x100), (int)*(float *)(r + 0x108));
        if (script)
            hyb_log("btltest: task %p\n", scrCreateTaskFromHeader(10, script, proc_pending));
        proc_pending = -1;
    }
    if (rich_battle && gBtl) { /* "SECONDS 43EEE": encounter EEE ends with Shuffle Time and level-ups (BtlResult at 0xbdc: flags, +0x20 experience) */
        *(unsigned *)(gBtl + 0xbdc) |= 1;
        if (*(unsigned *)(gBtl + 0xbfc) - 1u < 19999u)
            *(unsigned *)(gBtl + 0xbfc) = 20000;
    }
    if (state == 3) { /* like the game's scripts (scrComuCommand.c): wait for the empty sequence, then open a field */
        extern int adminiGetNextSeqId(void);
        if (adminiGetNowSeqId() == 0 && adminiGetNextSeqId() == -1) {
            unsigned short field[14] = { 7, 9, 0, 0, 0 }; /* f007_009, the dorm entrance */
            state = 2;
            hyb_log("btltest: over, back to field %d/%d\n", field[0], field[1]);
            adminiChangeSeq(2 /* ADMINI_SEQ_FIELD */, field, sizeof field, 0);
        }
        return;
    }
    if (state >= 10) {
        cutin_test(&state);
        return;
    }
    if (state != 1 || (sceKernelGetSystemTimeWide() - t0) / 1000000 < seconds)
        return;
    if (encount == 60000 || encount == 60001) { /* 60001: solid materials only */
        prebuild_step();
        return;
    }
    if (encount >= 100000 && encount < 200000) { /* "SECONDS 1TMMNN": time of day T, then field MM/NN (140801: the station after school) */
        unsigned short field[14] = { encount % 10000 / 100, encount % 100, 0, 0, 0 };
        extern void datSetTime(unsigned char);
        datSetTime(encount / 10000 % 10);
        state = 2;
        hyb_log("btltest: open field %d/%d from sequence %d\n", field[0], field[1], adminiGetNowSeqId());
        adminiChangeSeq(2 /* ADMINI_SEQ_FIELD */, field, sizeof field, 0);
        return;
    }
    if (encount >= 20000000) { /* "SECONDS 2EEEVVSS DAY": event EEE, variant VV, sub variant SS (the school mornings of comuTimerSequence.c); DAY: 0 = April 5 */
        extern int p4_slow_us;
        extern void datSetTime(unsigned char);
        extern void datSetDaysSinceApr5(short);
        unsigned req[7] = {0}, e = encount % 10000000;
        datSetTime(1);
        if (p4_slow_us)
            datSetDaysSinceApr5(p4_slow_us), p4_slow_us = 0;
        req[3] = e / 10000, req[4] = e / 100 % 100, req[5] = e % 100;
        state = 2;
        hyb_log("btltest: event %u/%u/%u\n", req[3], req[4], req[5]);
        adminiChangeSeq(3 /* ADMINI_SEQ_FIELD2 */, req, sizeof req, 0);
        return;
    }
    if (encount >= 42000 && encount < 42020) { /* "SECONDS 420NN": screens the game's scripts open */
        void *evtCardEffectCreateTask(void *parent, int link, int kind, unsigned short actor);
        unsigned Y_TimeLimit_CreateMNameEntryTask(void);
        void *Y_StParts_CreateStratumPartsProcTask(void *parent, unsigned char mode, unsigned char flag);
        void *brRootCreateShuffleRootTask(const unsigned *params);
        void *comuTimerCreateRevMailSeqTask(void *, unsigned short), *evtCustomEventCreateHanDenwaTask(void *, unsigned short);
        static const unsigned cards[5] = { 0, 1, 3, 10, 10 };
        state = 2;
        hyb_log("btltest: screen %u\n", encount - 42000);
        switch (encount - 42000) {
        case 0: case 1: case 2: evtCardEffectCreateTask(NULL, 1, encount - 42000, 0x400); break; /* social link: new, rank up, max */
        case 3: Y_TimeLimit_CreateMNameEntryTask(); break;
        case 4: case 5: { /* Tartarus floor choice (4) and block change (5), with the list a script makes (YStratumCfg) */
            void Y_StParts_InitStratumCfg(void);
            extern unsigned char *gYStratumCfg;
            static const short floors[4][2] = { { 1, 2 }, { 1, 5 }, { 1, 10 }, { 2, 17 } };
            Y_StParts_InitStratumCfg();
            for (int i = 0; i < 4; i++) {
                gYStratumCfg[4 + 4 * i] = floors[i][0];
                *(short *)(gYStratumCfg + 6 + 4 * i) = floors[i][1];
            }
            gYStratumCfg[0xa0] = 4;
            *(short *)(gYStratumCfg + 0xa2) = 2; /* the floor it opens on, block 1 is the default */
            Y_StParts_CreateStratumPartsProcTask(NULL, encount == 42004, 0);
            break;
        }
        case 6: brRootCreateShuffleRootTask(cards); break;
        case 7: comuTimerCreateRevMailSeqTask(NULL, 0xc00); break;
        case 8: evtCustomEventCreateHanDenwaTask(NULL, 0xc00); break;
        }
        return;
    }
    if (encount >= 43000 && encount < 44000)
        rich_battle = 1, encount -= 43000;
    if (encount >= 45000 && encount < 46000) { /* "SECONDS 45MPP": field 51/M (Tartarus tutorial floors), then procedure PP of its script (20 check_deploy) */
        unsigned short field[14] = { 51, encount / 100 % 10, 0, 0, 0 };
        proc_pending = encount % 100;
        t0 = sceKernelGetSystemTimeWide();
        state = 2;
        hyb_log("btltest: field 51/%d, procedure %d later\n", field[1], proc_pending);
        adminiChangeSeq(2 /* ADMINI_SEQ_FIELD */, field, sizeof field, 0);
        return;
    }
    if (encount >= 5000000 && encount < 6000000) { /* "SECONDS 5FFFEEE": Tartarus floor FFF, then encounter EEE 14 s later */
        static unsigned fl2[2];
        fl2[0] = encount / 1000 % 1000;
        encount %= 1000, seconds += 14;
        story_field = 223;
        hyb_log("btltest: floor %u, then encounter %u\n", fl2[0], encount);
        adminiChangeSeq(5, fl2, sizeof fl2, 0);
        return;
    }
    if (encount >= 44000 && encount < 45000) { /* "SECONDS 44FFF": Tartarus floor FFF with the loaded game's party */
        static unsigned fl[2];
        fl[0] = encount - 44000;
        state = 99;
        hyb_log("btltest: Tartarus floor %u\n", fl[0]);
        adminiChangeSeq(5, fl, sizeof fl, 0);
        return;
    }
    if (encount >= 49100 && encount < 49200) { /* "SECONDS 491PP": procedure PP of the present field's script (32/2: 14 the teleporter) */
        extern char *K_Field_Get(void);
        void *scrCreateTaskFromHeader(unsigned priority, void *header, unsigned proc);
        char *script = *(char **)(K_Field_Get() + 0x1048);
        state = 99;
        hyb_log("btltest: script %p procedure %d\n", script, encount - 49100);
        if (script)
            scrCreateTaskFromHeader(10, script, encount - 49100);
        return;
    }
    if (encount == 49001 || encount == 49002) { /* freeze watch check: a dead owner of the heap lock / an endless loop */
        hyb_log("btltest: freeze %d\n", encount);
        state = 99;
        if (encount == 49002)
            for (;;) __asm__ volatile("");
        SceUID id = sceKernelCreateThread("heapdead", heap_dead, 0x1f, 16384, 0, 0);
        sceKernelStartThread(id, 0, 0);
        return;
    }
    if (encount >= 48000 && encount < 49000) { /* 48MMN: 47MMN while a low thread takes the heap lock all the time */
        SceUID id = sceKernelCreateThread("heaphammer", heap_hammer, 0x70, 16384, 0, 0);
        sceKernelStartThread(id, 0, 0);
        encount -= 1000;
    }
    if (encount >= 47000 && encount < 48000) { /* "SECONDS 47MMN": field MM/N, its own start script (47083 Velvet Room) */
        unsigned short field[14] = { encount / 10 % 100, encount % 10, 0, 0, 0 };
        state = 99;
        hyb_log("btltest: field %d/%d\n", field[0], field[1]);
        adminiChangeSeq(2 /* ADMINI_SEQ_FIELD */, field, sizeof field, 0);
        return;
    }
    if (encount >= 46000 && encount < 47000) { /* "SECONDS 46FPP": the same through the Tartarus sequence, floor F (its rooms show and hide) */
        unsigned fl[2] = { encount / 100 % 10, 0 };
        proc_pending = encount % 100;
        t0 = sceKernelGetSystemTimeWide();
        state = 2;
        hyb_log("btltest: Tartarus floor %u, procedure %d later\n", fl[0], proc_pending);
        adminiChangeSeq(5, fl, sizeof fl, 0);
        return;
    }
    if (encount >= 40011 && encount <= 40013) {
        story_n = encount - 40011;
        if (!story_step())
            return;
        encount = 40001;
    }
    if (encount == 40003) { /* "SECONDS 40003": a test save for All-Out Attacks: level 6, 500000 yen, weak Personas of other elements; then the save window */
        unsigned char datGetLevel(short), datPersonaGetLevel(void *), datLevelFromExp(int);
        void datSetHeroLevel(short, unsigned char), datSetHeroExp(short, unsigned), datSetMoney(unsigned), datSetHp(short, short), datSetSp(short, short);
        short datGetMaxHp(short), datGetMaxSp(short);
        void datPersonaSetStockCapacityTier(unsigned mode), *datPersonaTryAddHeroPersona(unsigned short personaId);
        static const unsigned short ids[] = { 0x02e, 0x00e, 0x03d }; /* Pixie, Apsaras, Angel */
        int exp = 0;
        for (int i = 1; i < 6; i++)
            hyb_log("btltest: member %d level %d hp %d\n", i, datGetLevel(i), datGetMaxHp(i));
        while (datLevelFromExp(exp) < 6)
            exp += 5;
        datSetHeroExp(1, exp), datSetHeroLevel(1, 6), datSetMoney(500000);
        datSetHp(1, datGetMaxHp(1)), datSetSp(1, datGetMaxSp(1));
        datPersonaSetStockCapacityTier(2);
        for (int i = 0; i < 3; i++) {
            void *p = datPersonaTryAddHeroPersona(ids[i]);
            hyb_log("btltest: Persona %d added %d level %d\n", ids[i], p != 0, p ? datPersonaGetLevel(p) : 0);
        }
        hyb_log("btltest: test save, level %d exp %d hp %d\n", datGetLevel(1), exp, datGetMaxHp(1));
        encount = 40001;
    }
    if (encount == 40002) { /* "SECONDS 40002": a test save: level 40, 500000 yen, six Personas; then the save window */
        void datSetHeroLevel(short, unsigned char), datSetHeroExp(short, unsigned), datSetMoney(unsigned), datSetHp(short, short), datSetSp(short, short);
        unsigned char datLevelFromExp(int);
        short datGetMaxHp(short), datGetMaxSp(short);
        void datPersonaSetStockCapacityTier(unsigned mode), *datPersonaTryAddHeroPersona(unsigned short personaId);
        int exp = 0, added = 0;
        while (datLevelFromExp(exp) < 40)
            exp += 50;
        datSetHeroExp(1, exp), datSetHeroLevel(1, 40), datSetMoney(500000);
        datSetHp(1, datGetMaxHp(1)), datSetSp(1, datGetMaxSp(1));
        datPersonaSetStockCapacityTier(2);
        for (int id = 11; id < 90 && added < 5; id += 9)
            added += datPersonaTryAddHeroPersona(id) != 0;
        hyb_log("btltest: test save, exp %d, %d more personas\n", exp, added);
        encount = 40001;
    }
    if (encount == 40001) { /* "SECONDS 40001": the save window, as the script command of a save point (clndScrCmdStartSaveWindow) */
        void *mcCreateProcTask(void *parent, unsigned mode);
        state = 2;
        hyb_log("btltest: save window %p\n", mcCreateProcTask(0, 1));
        return;
    }
    if (encount >= 41100 && encount < 41110) { /* "SECONDS 4110M": shop M (fclRound2Ids.h FclShopMode: 0 police, 1 Be Blue V, 2 pharmacy, 3 school store, 4 antiques, 5 souvenir, 6 lot) */
        void fclShopStart(int mode);
        state = 2;
        hyb_log("btltest: shop %u\n", encount - 41100);
        if (encount == 41107) { /* 7: the Velvet Room's fusion menu */
            void fclCombineStart(void);
            void datSetHeroLevel(short pcId, unsigned char level);
            void datPersonaSetStockCapacityTier(unsigned mode);
            void *datPersonaTryAddHeroPersona(unsigned short personaId);
            int added = 0;
            datSetHeroLevel(1, 60);
            datPersonaSetStockCapacityTier(2);
            for (int id = 2; id < 60 && added < 5; id += 9)
                added += datPersonaTryAddHeroPersona(id) != 0;
            hyb_log("btltest: fusion with %d more personas\n", added);
            fclCombineStart();
        } else {
            fclShopStart(encount - 41100);
            if (encount <= 41104 && encount != 41103)
                state = 3; /* these replace the field: go back to one when the shop closes */
        }
        return;
    }
    if (encount == 40000) { /* "SECONDS 40000": the disc handles die, as after a sleep */
        void hyb_files_sleep_test(void);
        state = 2;
        hyb_files_sleep_test();
        hyb_log("btltest: disc handles closed\n");
        return;
    }
    if (encount == 30000) { /* "SECONDS 30000": census of the 2D draws (texture, blend, screens covered per frame) */
        extern int p4_probe_2d;
        state = 2, p4_probe_2d = 1;
        return;
    }
    if (encount >= 20000) { /* "SECONDS 2AABB": movies AA .. AA+BB-1 one after the other, each to its end */
        void hyb_movie_play(int id);
        int first = (encount - 20000) / 100, count = encount % 100;
        state = 2;
        for (int i = first; i < first + count; i++) hyb_movie_play(i);
        hyb_log("btltest: movies done\n");
        return;
    }
    if (encount >= 10000) { /* "SECONDS 10000": no battle, only the All-Out portraits and one event picture (koma) */
        state = 10;
        return;
    }
    state = 2;
    StartInfo info = {0};
    btlFadeCreateTask(1);
    info.partyUnits[0] = datUnitCreatePc(1); /* PC_HERO */
    for (int i = 0; i < 3; i++) {
        unsigned short id = datGetPartyId(i);
        if (id)
            info.partyUnits[i + 1] = datUnitCreatePc(id);
    }
    info.enmUnits = datUnitCreateEc(encount);
    info.fldMajorId = story_field; /* FLD_MAJOR_THEBEL + FLD_MAJOR_BATTLE_FIELD_BASE */
    info.fldMinorId = 1;
    /* the title and loading screens take a random number every frame, so one frame more or less at the start gave other cards after
       the battle: the same numbers from here on, or pictures of two builds cannot be compared */
    { void RpRandomSeed(unsigned), RpRandomSeedMT(unsigned); RpRandomSeed(0x1234); RpRandomSeedMT(0x1234); }
    hyb_log("btltest: battle %u from sequence %d\n", encount, adminiGetNowSeqId());
    adminiChangeSeq(6 /* ADMINI_SEQ_BATTLE */, &info, sizeof info, 0); /* as CALL_BATTLE: the empty sequence follows, a script opens the next one */
    state = 3;
}
