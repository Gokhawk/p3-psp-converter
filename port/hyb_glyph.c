/* Letters of the message font (2026-12-25). frFontRaster.c drops a letter's raster two frames after its last use onto a free list, and the next
   message unpacks the same letters again, bit by bit: 20-31 ms in one battle frame (samples of PSP test 55, 11 of 1373 frames). A raster on
   the free list is whole until its slot is needed (oldest first), so it is taken back instead. The lookup reads a table of 256 words, not
   the list (one cache miss an entry). Same pixels: a letter is only taken back for the same font data, glyph and palette. */
#include <string.h>
void hyb_log(const char *, ...);
typedef struct Entry { unsigned flags, key; short palette, age; unsigned char *bitmap; void *references, *texture; struct Entry *next; unsigned char pixels[0x200]; } Entry;
typedef struct { int count; Entry *entries, *activeHead, *activeTail, *freeHead, *freeTail; } Cache;
extern Cache *sFrFontRasterCache;
int p4_glyph_keep = 1; /* 0: as retail */
#define N 256
static unsigned tag[N];          /* key << 16 | palette; ~0: nothing */
static const void *font[N];      /* the font data the letter came from */
static unsigned char active[N];
static const Cache *tags_of;
unsigned hyb_glyph_hits, hyb_glyph_back, hyb_glyph_made_n;

static int slot(const Entry *e)
{
    unsigned i = (unsigned)(e - sFrFontRasterCache->entries);
    return i < N ? (int)i : -1;
}
/* font data loaded or freed, or a new cache: nothing on the free list may come back */
static void next8_forget(void);
void hyb_glyph_forget(void)
{
    next8_forget();
    for (int i = 0; i < N; i++)
        if (!active[i])
            tag[i] = ~0u;
        else
            font[i] = 0;
}
static int usable(void)
{
    if (!p4_glyph_keep || !sFrFontRasterCache || sFrFontRasterCache->count > N)
        return 0;
    if (tags_of != sFrFontRasterCache) {
        memset(active, 0, sizeof active);
        hyb_glyph_forget();
        tags_of = sFrFontRasterCache;
    }
    return 1;
}
/* frFontRasterFindEntry: -1: search the list */
int hyb_glyph_find(unsigned key, int palette)
{
    if (!usable())
        return -1;
    unsigned t = key << 16 | (palette & 0xffff);
    for (int i = 0; i < N; i++)
        if (tag[i] == t && active[i]) {
            Entry *e = &sFrFontRasterCache->entries[i];
            e->age = 1, e->flags |= 1;
            hyb_glyph_hits++;
            return (int)e;
        }
    return 0;
}
/* a letter not in use: back from the free list, as frFontRasterAllocEntry would leave it; 0: unpack it */
void *hyb_glyph_take(unsigned key, int palette, const void *data)
{
    if (!usable())
        return 0;
    unsigned t = key << 16 | (palette & 0xffff);
    Cache *c = sFrFontRasterCache;
    for (int i = 0; i < N; i++) {
        if (tag[i] != t || active[i] || font[i] != data)
            continue;
        Entry *e = &c->entries[i], *before = 0, *f = c->freeHead;
        while (f && f != e)
            before = f, f = f->next;
        if (!f)
            return 0;
        if (before)
            before->next = e->next;
        else
            c->freeHead = e->next;
        if (c->freeTail == e)
            c->freeTail = before;
        e->next = 0;
        if (c->activeTail)
            c->activeTail->next = e;
        else
            c->activeHead = e;
        c->activeTail = e;
        e->references = 0, e->age = 1, e->flags |= 1;
        active[i] = 1;
        hyb_glyph_back++;
        return e;
    }
    return 0;
}
/* just unpacked into an entry */
void hyb_glyph_made(void *entry, unsigned key, int palette, const void *data)
{
    hyb_glyph_made_n++;
    if (!usable() || !entry)
        return;
    int i = slot(entry);
    if (i >= 0)
        tag[i] = key << 16 | (palette & 0xffff), font[i] = data, active[i] = 1;
}
/* moved to the free list */
void hyb_glyph_freed(void *entry)
{
    if (!usable())
        return;
    int i = slot(entry);
    if (i >= 0) {
        active[i] = 0;
        if (!font[i])
            tag[i] = ~0u;
    }
}

/* fmGslContDecodeRun: the letter's bits (low bit first) through the code tree, 0x200 bytes out. A table of the next 8 bits gives up to 6 whole
   codes at once; longer codes and the last bits go through the tree as retail does. */
typedef struct { unsigned short unused, child[2]; } Node; /* child[0] 0: a leaf, its byte is child[1] */
static struct { unsigned char n, bits, sym[6]; } next8[256];
static const Node *next8_of;
static void next8_forget(void) { next8_of = 0; }
static void next8_build(const Node *nodes)
{
    for (int w = 0; w < 256; w++) {
        const unsigned short *c = nodes->child;
        next8[w].n = next8[w].bits = 0;
        for (int b = 0; b < 8 && next8[w].n < 6; b++) {
            c = nodes[c[w >> b & 1]].child;
            if (!c[0])
                next8[w].sym[next8[w].n++] = c[1], next8[w].bits = b + 1, c = nodes->child;
        }
    }
    next8_of = nodes;
}
int hyb_glyph_unpack(unsigned char *out, const unsigned short *codes, const void *tree, unsigned at, unsigned end)
{
    const Node *nodes = tree;
    const unsigned char *in = (const unsigned char *)codes;
    int n = 0;
    if (next8_of != nodes)
        next8_build(nodes);
    while (at < end) {
        unsigned w = (in[at >> 3] | in[(at >> 3) + 1] << 8) >> (at & 7) & 255;
        if (next8[w].n && at + next8[w].bits <= end) {
            for (int i = 0; i < next8[w].n; i++)
                out[n++] = next8[w].sym[i];
            at += next8[w].bits;
            continue;
        }
        const unsigned short *c = nodes->child;
        do {
            c = nodes[c[in[at >> 3] >> (at & 7) & 1]].child;
            at++;
        } while (c[0] && at < end);
        if (!c[0])
            out[n++] = c[1];
    }
    return n;
}
