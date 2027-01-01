/* Debug heap guard (link with HYB_HEAPGUARD=1): every block gets a header (magic, size, caller) and a 16-byte trailing
   canary, all live blocks are on one list; hyb_heapguard_check() walks the list and logs the first broken block with
   its allocating caller. Finds the code that writes past its allocation. */
#include <pspkernel.h>
#include <stdint.h>
#include <string.h>
#include <malloc.h>

extern void hyb_log(const char *fmt, ...);
void *__real_malloc(size_t n);
void __real_free(void *p);
void *__real_memalign(size_t a, size_t n);

#define MAGIC 0x48594247u
#define DEAD 0x46524545u
typedef struct Hdr { struct Hdr *prev, *next; void *raw; uint32_t size, ra, magic, pad[2]; } Hdr; /* 32 bytes */
static Hdr head = { &head, &head, 0, 0, 0, MAGIC, {0, 0} };
static unsigned blocks, bad_reported;
static const uint8_t CANARY[16] = { 0xA5, 0x5A, 0xC3, 0x3C, 0xA5, 0x5A, 0xC3, 0x3C, 0xA5, 0x5A, 0xC3, 0x3C, 0xA5, 0x5A, 0xC3, 0x3C };

static void report(const char *what, Hdr *h, uint32_t ra)
{
    if (bad_reported++ > 8)
        return;
    const uint8_t *u = (const uint8_t *)(h + 1);
    hyb_log("heapguard %s: block %p size %u alloc ra %08x magic %08x (caller %08x)\n", what, u, h->size, h->ra, h->magic, ra);
    if (h->magic == MAGIC) {
        const uint8_t *t = u + h->size;
        hyb_log("  tail %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x\n", t[0], t[1], t[2], t[3],
                t[4], t[5], t[6], t[7], t[8], t[9], t[10], t[11], t[12], t[13], t[14], t[15]);
        hyb_log("  last %08x %08x %08x %08x\n", ((const uint32_t *)t)[-4], ((const uint32_t *)t)[-3],
                ((const uint32_t *)t)[-2], ((const uint32_t *)t)[-1]);
    }
}

static void *wrap(void *raw, size_t off, size_t n, uint32_t ra)
{
    if (!raw)
        return 0;
    Hdr *h = (Hdr *)((char *)raw + off) - 1;
    h->raw = raw, h->size = n, h->ra = ra, h->magic = MAGIC;
    memcpy((char *)(h + 1) + n, CANARY, 16);
    int s = sceKernelCpuSuspendIntr();
    h->next = head.next, h->prev = &head, head.next->prev = h, head.next = h, blocks++;
    sceKernelCpuResumeIntr(s);
    return h + 1;
}

/* Quarantine: a freed block is filled with 0xDB and kept back (up to Q_BYTES / Q_COUNT); a changed byte when it leaves or
   at a check is a write after free, logged with the block's allocating and freeing callers. */
#define Q_COUNT 8192
#define Q_BYTES (6u << 20)
static Hdr *q_ring[Q_COUNT];
static unsigned q_head, q_tail, q_bytes;
static int q_scan(Hdr *h)
{
    const uint32_t *w = (const uint32_t *)(h + 1);
    for (unsigned i = 0; i < h->size / 4; i++)
        if (w[i] != 0xDBDBDBDBu) {
            if (bad_reported++ <= 12)
                hyb_log("heapguard WRITE AFTER FREE: block %p size %u alloc ra %08x free ra %08x: +%u = %08x %08x %08x %08x\n",
                        w, h->size, h->ra, h->pad[0], i * 4, w[i], i + 1 < h->size / 4 ? w[i + 1] : 0,
                        i + 2 < h->size / 4 ? w[i + 2] : 0, i + 3 < h->size / 4 ? w[i + 3] : 0);
            return 1;
        }
    return 0;
}
static void quarantine(Hdr *h)
{
    memset(h + 1, 0xDB, h->size & ~3u);
    Hdr *out[64];
    int n = 0;
    int s = sceKernelCpuSuspendIntr();
    q_ring[q_head++ % Q_COUNT] = h, q_bytes += h->size;
    while ((q_head - q_tail > Q_COUNT - 1 || q_bytes > Q_BYTES) && n < 64) {
        Hdr *o = q_ring[q_tail++ % Q_COUNT];
        q_bytes -= o->size;
        out[n++] = o;
    }
    sceKernelCpuResumeIntr(s);
    for (int i = 0; i < n; i++) {
        q_scan(out[i]);
        __real_free(out[i]->raw);
    }
}

static void unlink_free(void *p, uint32_t ra)
{
    if (!p)
        return;
    Hdr *h = (Hdr *)p - 1;
    if (h->magic != MAGIC) {
        report(h->magic == DEAD ? "double free" : "free of a bad header", h, ra);
        return;
    }
    if (memcmp((char *)p + h->size, CANARY, 16))
        report("overrun seen at free", h, ra);
    int s = sceKernelCpuSuspendIntr();
    h->prev->next = h->next, h->next->prev = h->prev, blocks--;
    sceKernelCpuResumeIntr(s);
    h->magic = DEAD;
    h->pad[0] = ra; /* who freed it */
    quarantine(h);
}

#define RA() ((uint32_t)__builtin_return_address(0))
void *__wrap_malloc(size_t n) { return wrap(__real_malloc(n + sizeof(Hdr) + 16), sizeof(Hdr), n, RA()); }
void *__wrap_calloc(size_t a, size_t b)
{
    size_t n = a * b;
    void *p = wrap(__real_malloc(n + sizeof(Hdr) + 16), sizeof(Hdr), n, RA());
    if (p)
        memset(p, 0, n);
    return p;
}
void *__wrap_memalign(size_t a, size_t n)
{
    if (a < 32)
        a = 32;
    return wrap(__real_memalign(a, n + a + 16), a, n, RA());
}
void __wrap_free(void *p) { unlink_free(p, RA()); }
void *__wrap_realloc(void *p, size_t n)
{
    if (!p)
        return wrap(__real_malloc(n + sizeof(Hdr) + 16), sizeof(Hdr), n, RA());
    Hdr *h = (Hdr *)p - 1;
    if (h->magic != MAGIC) {
        report("realloc of a bad header", h, RA());
        return 0;
    }
    void *q = wrap(__real_malloc(n + sizeof(Hdr) + 16), sizeof(Hdr), n, RA());
    if (q) {
        memcpy(q, p, h->size < n ? h->size : n);
        unlink_free(p, RA());
    }
    return q;
}

void hyb_heapguard_check(const char *where)
{
    int s = sceKernelCpuSuspendIntr();
    for (Hdr *h = head.next; h != &head; h = h->next) {
        if (h->magic != MAGIC || memcmp((char *)(h + 1) + h->size, CANARY, 16)) {
            sceKernelCpuResumeIntr(s);
            hyb_log("heapguard check at %s (%u blocks)\n", where, blocks);
            report(h->magic != MAGIC ? "header smashed" : "overrun", h, 0);
            if (h->magic != MAGIC)
                return; /* the list itself may be broken past here */
            memcpy((char *)(h + 1) + h->size, CANARY, 16); /* report each overrun once */
            s = sceKernelCpuSuspendIntr();
        }
    }
    sceKernelCpuResumeIntr(s);
    static unsigned tick;
    if ((++tick & 15) == 0) { /* every 16th call: the whole quarantine */
        s = sceKernelCpuSuspendIntr();
        unsigned a = q_tail, b = q_head;
        sceKernelCpuResumeIntr(s);
        for (unsigned i = a; i != b; i++) {
            Hdr *h = q_ring[i % Q_COUNT];
            if (h && h->magic == DEAD && q_scan(h))
                memset(h + 1, 0xDB, h->size & ~3u); /* once */
        }
    }
}
