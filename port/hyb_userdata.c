/* The game looks a material's user data up by name for every material it draws (alpha, fog, wall, colour): about 5 % of a
   Tartarus battle's CPU (PSP tests 11, 12). The retail loop counts the whole list again at each step and calls strcmp;
   here the list is walked once without calls. Every name starts with "per3", so characters 4..7 are compared first.
   List: RenderWare's plugin block in the material, at the offset the $gp word -17680 holds: count, array pointer. */
#include <string.h>
#include "hyb_layout.h"
void hyb_log(const char *fmt, ...);
typedef struct { const char *name; int format, count; int *data; } UserData; /* RpUserDataArray */
typedef struct { int count; UserData *list; } UserDataList;
#define LIST_OFFSET (*(const int *)(HYB_GP - 17680))

typedef struct { unsigned v; } __attribute__((packed)) Any; /* unaligned word */

static const UserData *find_slow(const UserDataList *l, const char *name, int format)
{
    int n = 0;
    for (int i = 0; i < l->count; i++) /* RpMaterialGetUserDataArrayCount: the arrays that hold data */
        n += l->list[i].data != 0;
    if (!n)
        return 0;
    int quick = strlen(name) >= 8;
    unsigned key = quick ? ((const Any *)(name + 4))->v : 0;
    for (const UserData *u = l->list, *end = u + n; u < end; u++) {
        const char *s = u->name;
        /* bytes 4..7 may lie behind the end of a short name: harmless to read, and then strcmp decides */
        if (quick && ((const Any *)(s + 4))->v != key)
            continue;
        if (!strcmp(s, name) && (format < 0 || u->format == format))
            return u;
    }
    return 0;
}

/* The answers kept per list (tests 12, 14: the walk itself was still about 4 %: list, names and strings are all cache
   misses). One 64-byte line a list, keyed by the name's address. Every change of a list frees the old one or changes
   its count: H_ChkMem_RwFree tells (patches.txt); the game never adds an array to a living material. */
typedef struct { const UserData *list; int count; struct { unsigned key; const UserData *u; } e[7]; } Kept;
static Kept kept[256] __attribute__((aligned(64)));
static inline Kept *kept_of(const void *list) { return &kept[((unsigned)list >> 4 ^ (unsigned)list >> 12) & 255]; }
void hyb_userdata_freed(const void *memory)
{
    Kept *k = kept_of(memory);
    if (k->list == memory)
        k->list = 0;
}
static inline const UserData *find(const void *material, const char *name, int format)
{
    const UserDataList *l = (const UserDataList *)((const char *)material + LIST_OFFSET);
    const UserData *list = l->list;
    if (l->count <= 0 || !list)
        return 0;
    Kept *k = kept_of(list);
    unsigned key = (unsigned)name << 1 | (format < 0); /* addresses are below 0x10000000 */
    if (k->list != list || k->count != l->count) {
        memset(k, 0, sizeof *k);
        k->list = list, k->count = l->count;
    }
    int i = 0;
    for (; i < 7 && k->e[i].key; i++)
        if (k->e[i].key == key)
            return k->e[i].u;
    const UserData *u = find_slow(l, name, format);
    if (i < 7)
        k->e[i].u = u, k->e[i].key = key;
    return u;
}

#ifdef HYB_BTLTEST /* PC test: every answer against the retail accessors */
int RpMaterialGetUserDataArrayCount(const void *material);
UserData *RpMaterialGetUserDataArray(const void *material, int i);
static const UserData *check(const UserData *got, const void *material, const char *name, int format)
{
    static unsigned calls, found, wrong;
    const UserData *want = 0;
    for (int i = 0; i < RpMaterialGetUserDataArrayCount(material) && !want; i++) {
        UserData *u = RpMaterialGetUserDataArray(material, i);
        if (!strcmp(u->name, name) && (format < 0 || u->format == format))
            want = u;
    }
    found += want != 0;
    if (want != got && wrong++ < 8)
        hyb_log("userdata WRONG: %s in %p\n", name, material);
    if (!(++calls & 0x3fff))
        hyb_log("userdata check: %u calls, %u found, %u wrong\n", calls, found, wrong);
    return got;
}
#else
#define check(got, material, name, format) (got)
#endif

int K_Clump_MatUsrDataGetInt(const void *material, const char *name)
{
    const UserData *u = check(find(material, name, 1), material, name, 1); /* rpINTUSERDATA */
    return u ? u->data[0] : 0;
}
unsigned K_Clump_MatUsrDataHasData(const void *material, const char *name)
{
    return check(find(material, name, -1), material, name, -1) != 0;
}

/* mdlMatColorScaleCallback: every material of every drawn model, every frame: colour = stored colour x tint / 255, rounded. Retail goes
   through floats; the whole-number form gives the same byte for all 65536 pairs, rounding to nearest or to zero. The colour is only
   written when it changes, so an unchanged material's cache line need not go back to RAM. */
int p4_colour_int = 1; /* 0: retail's floats */
static inline unsigned scale8(unsigned c, unsigned t) { unsigned q = c * t + 128; return (q + (q >> 8)) >> 8; }
typedef struct { const unsigned char *tint; unsigned short flags; } ColourScale; /* MdlColorScale */
void *hyb_colour_scale(char *atomic, const ColourScale *s)
{
    char *geometry = *(char **)(atomic + 24);
    int n = *(int *)(geometry + 36);
    char **materials = *(char ***)(geometry + 32);
    unsigned r = s->tint[0], g = s->tint[1], b = s->tint[2], a = s->tint[3];
    if (!(*(unsigned *)(geometry + 8) & 0x40)) /* rpGEOMETRYMODULATEMATERIALCOLOR */
        *(unsigned *)(geometry + 8) |= 0x40;
    for (int i = 0; i < n; i++) {
        char *m = materials[i];
        unsigned c = K_Clump_MatUsrDataGetInt(m, "per3modelMatColor"); /* AARRGGBB */
        unsigned v = scale8(c >> 16 & 255, r) | scale8(c >> 8 & 255, g) << 8 | scale8(c & 255, b) << 16 |
                     (s->flags & 1 ? a : scale8(c >> 24, a)) << 24;
#ifdef HYB_BTLTEST
        static unsigned calls, wrong, tinted;
        const float k = 1.0f / 255.0f;
        float f[4] = { (float)(int)(c >> 16 & 255) * k * ((float)(int)r * k), (float)(int)(c >> 8 & 255) * k * ((float)(int)g * k),
                       (float)(int)(c & 255) * k * ((float)(int)b * k),
                       s->flags & 1 ? (float)(int)a * k : (float)(int)(c >> 24) * k * ((float)(int)a * k) };
        unsigned w = 0;
        for (int j = 0; j < 4; j++)
            w |= (unsigned)(unsigned char)(int)(0.5f + 255.0f * f[j]) << 8 * j;
        if (w != v && wrong++ < 8)
            hyb_log("COLOUR DIFF %08x x %02x%02x%02x%02x: %08x, retail %08x\n", c, a, b, g, r, v, w);
        tinted += (r & g & b & a) != 255;
        if (!(++calls & 0x3fff))
            hyb_log("colour check: %u materials, %u tinted, %u wrong\n", calls, tinted, wrong);
#endif
        if (*(unsigned *)(m + 4) != v)
            *(unsigned *)(m + 4) = v;
    }
    return atomic;
}
