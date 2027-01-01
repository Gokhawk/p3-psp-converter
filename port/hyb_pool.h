/* hyb_pool.h: the renderer's caches in one block of their own (hyb_heap.c hyb_cache_alloc). Allocator: two-level segregated fit
   after persona4-psp's arena.h (MIT); its arena is not switched on itself, because the renderer changes other behaviour with it.
   Why: caches and the game's small blocks lay mixed in malloc's arena. Given back, the caches left it 16-20 MB long with 4.4 MB of
   the game's in it (heap maps, 2026-12-27), and the room of the large blocks shrank with every hour. What does not fit here goes
   to malloc as before, below the caches' limit.
   A block: 8 bytes of head, then the payload, 16-byte aligned; free ones hold their list links in the payload. */
typedef struct PoolBlock { unsigned prev, size; struct PoolBlock *next, *back; } PoolBlock; /* prev: size of the block before */
enum { POOL_FL = 24, POOL_MIN = 32, PB_FREE = 1 };
static unsigned pool_from, pool_to;     /* payload addresses in [from, to); 0: no pool */
static unsigned pool_fl, pool_sl[POOL_FL];
static PoolBlock *pool_list[POOL_FL][8];
unsigned hyb_pool_used, hyb_pool_peak, hyb_pool_over; /* bytes, bytes, requests that went to malloc */
static unsigned pool_size(const PoolBlock *b) { return b->size & ~15u; }
static PoolBlock *pool_after(PoolBlock *b) { return (PoolBlock *)((char *)b + pool_size(b)); }
static int pool_address(const void *p) { return (unsigned)p - pool_from < pool_to - pool_from; }
static void pool_class(unsigned size, unsigned *f, unsigned *s)
{
    if (size < 128) { *f = 0, *s = size / 16; return; }
    unsigned top = 31 - __builtin_clz(size);
    *f = top - 6, *s = (size >> (top - 3)) & 7;
}
static void pool_put(PoolBlock *b)      /* into its list, marked free */
{
    unsigned f, s;
    pool_class(pool_size(b), &f, &s);
    b->size |= PB_FREE, b->back = 0;
    if ((b->next = pool_list[f][s])) b->next->back = b;
    pool_list[f][s] = b, pool_fl |= 1u << f, pool_sl[f] |= 1u << s;
}
static void pool_out(PoolBlock *b)      /* out of its list, marked used */
{
    unsigned f, s;
    pool_class(pool_size(b), &f, &s);
    if (b->next) b->next->back = b->back;
    if (b->back) b->back->next = b->next;
    else if (!(pool_list[f][s] = b->next) && !(pool_sl[f] &= ~(1u << s))) pool_fl &= ~(1u << f);
    b->size &= ~PB_FREE;
}
static PoolBlock *pool_find(unsigned size)
{
    unsigned f, s, up = size;
    if (size >= 128) up += (1u << (31 - __builtin_clz(size) - 3)) - 1; /* the first class whose every block is large enough */
    pool_class(up, &f, &s);
    if (f >= POOL_FL) return 0;
    unsigned m = pool_sl[f] & (~0u << s);
    if (!m) {
        unsigned g = pool_fl & (~0u << (f + 1));
        if (g) f = __builtin_ctz(g), m = pool_sl[f];
    }
    if (m) return pool_list[f][__builtin_ctz(m)];
    pool_class(size, &f, &s);
    for (PoolBlock *b = pool_list[f][s]; b; b = b->next)
        if (pool_size(b) >= size) return b;
    return 0;
}
static void pool_cut(PoolBlock *b, unsigned size) /* b used; its end goes back */
{
    unsigned rest = pool_size(b) - size;
    if (rest < POOL_MIN) return;
    PoolBlock *n = (PoolBlock *)((char *)b + size);
    b->size = size, n->prev = size, n->size = rest;
    pool_after(n)->prev = rest;
    pool_put(n);
}
static void pool_start(void *mem, unsigned bytes) /* mem 16-byte aligned */
{
    unsigned a = (unsigned)mem + 8;
    unsigned size = (bytes - 24) & ~15u; /* the last head is a used block of size 0 */
    PoolBlock *b = (PoolBlock *)a, *end = (PoolBlock *)(a + size);
    b->prev = 0, b->size = size, end->prev = size, end->size = 0;
    pool_put(b);
    pool_to = a + size, pool_from = a + 8;
}
static void *pool_take(unsigned align, unsigned n)
{
    if (!pool_from || n > pool_to - pool_from || align > 4096) return 0;
    unsigned size = (n + 8 + 15) & ~15u, pad = align > 16 ? align + POOL_MIN : 0;
    if (size < POOL_MIN) size = POOL_MIN;
    int intr = sceKernelCpuSuspendIntr();
    PoolBlock *b = pool_find(size + pad);
    if (!b) { sceKernelCpuResumeIntr(intr); return 0; }
    pool_out(b);
    if (pad) {
        unsigned p = (unsigned)b + 8, q = (p + align - 1) & ~(align - 1);
        if (q != p) {
            if (q - p < POOL_MIN) q += align;
            unsigned gap = q - p, all = pool_size(b);
            PoolBlock *c = (PoolBlock *)((char *)b + gap);
            b->size = gap, c->prev = gap, c->size = all - gap;
            pool_after(c)->prev = all - gap;
            pool_put(b), b = c;
        }
    }
    pool_cut(b, size);
    if ((hyb_pool_used += pool_size(b)) > hyb_pool_peak) hyb_pool_peak = hyb_pool_used;
    sceKernelCpuResumeIntr(intr);
    return (char *)b + 8;
}
static unsigned pool_block(const void *p) /* payload bytes of a used block, 0: not one */
{
    const PoolBlock *b = (const PoolBlock *)((const char *)p - 8);
    unsigned size = (unsigned)p & 15 ? 0 : pool_size(b);
    if (size < POOL_MIN || (b->size & 15) || size > pool_to - (unsigned)b || pool_after((PoolBlock *)b)->prev != size) return 0;
    return size - 8;
}
static int pool_free(void *p)           /* 0: refused, not a used block */
{
    PoolBlock *b = (PoolBlock *)((char *)p - 8);
    int intr = sceKernelCpuSuspendIntr();
    if (!pool_block(p)) { sceKernelCpuResumeIntr(intr); return 0; }
    hyb_pool_used -= pool_size(b);
    PoolBlock *n = pool_after(b);
    if (n->size & PB_FREE) { pool_out(n); unsigned all = pool_size(n); n->size = 0, b->size += all; }
    if (b->prev) {
        PoolBlock *a = (PoolBlock *)((char *)b - b->prev);
        if (a->size & PB_FREE) { pool_out(a); unsigned all = pool_size(b); b->size = 0, a->size += all, b = a; }
    }
    pool_after(b)->prev = pool_size(b);
    pool_put(b);
    sceKernelCpuResumeIntr(intr);
    return 1;
}
static unsigned pool_room(void) { return pool_from ? pool_to - pool_from - hyb_pool_used : 0; }
