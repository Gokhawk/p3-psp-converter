/* hyb_freeze.c: when the game reads no pad for 4 s (PSP test 45: the Velvet Room stood still, HOME worked), say in the
   log what every user thread waits on, who owns the heap lock, and the return addresses on the main thread's stack.
   Two reports 1 s apart: the clocks show a thread that runs without end. Nothing here allocates or takes a lock. */
#include <pspkernel.h>
#include "hyb_layout.h"
void hyb_log(const char *fmt, ...);
extern volatile unsigned hyb_alive;    /* hyb_ee.c: pad reads since the start */
int hyb_movie_active(void), hyb_save_active(void);
extern SceLwMutexWorkarea __lock___malloc_recursive_mutex; /* newlib's heap lock (libcglue: the work area itself) */
extern char __executable_start[], _etext[];
int p4_freeze_watch = 1;
static SceUID game_thread;
extern volatile int hyb_log_urgent;

static void report(int n)
{
    static SceUID ids[64];
    int count = 0;
    const SceLwMutexWorkarea *m = &__lock___malloc_recursive_mutex;
    hyb_log("FREEZE %d: pad reads %u; heap lock %x level %d owner %x waiting %d\n", n, hyb_alive, m->uid, m->lockLevel,
            m->lockThread, m->numWaitThreads);
    if (sceKernelGetThreadmanIdList(SCE_KERNEL_TMID_Thread, ids, 64, &count) < 0)
        return;
    for (int i = 0; i < count && i < 64; i++) {
        SceKernelThreadInfo t;
        t.size = sizeof t;
        if (sceKernelReferThreadStatus(ids[i], &t) < 0)
            continue;
        hyb_log("FREEZE thread %x %.20s pri %x status %x wait %x on %x clocks %u entry %p\n", ids[i], t.name, t.currentPriority,
                t.status, t.waitType, t.waitId, t.runClocks.low, (void *)t.entry);
        if (ids[i] != game_thread || n != 1)
            continue;
        /* from the outermost caller inwards; the last ones may be left from calls that returned */
        const unsigned *low = t.stack, *at = (const unsigned *)((char *)t.stack + t.stackSize);
        for (int k = 0; k < 96 && at > low;) {
            unsigned w = *--at;
            if ((w & 3) || w < (unsigned)__executable_start + 8 || w >= (unsigned)_etext)
                continue;
            unsigned op = *(const unsigned *)(w - 8);
            if (op >> 26 == 3 || (op & 0xfc00003f) == 9) /* behind a jal / jalr */
                hyb_log("FREEZE stack %p %08x\n", (void *)at, w), k++;
        }
    }
}
static int watch(SceSize size, void *arg)
{
    (void)size, (void)arg;
    unsigned seen = 0, still = 0, reports = 0;
    for (;;) {
        sceKernelDelayThread(500000);
        if (seen != hyb_alive || !seen || hyb_movie_active() || hyb_save_active() || !p4_freeze_watch) {
            if (still >= 8)
                hyb_log("FREEZE over after %u ms\n", still * 500);
            seen = hyb_alive, still = 0;
            continue;
        }
        still++;
        if ((still == 8 || still == 10) && reports < 6)
            reports++, report(still == 8 ? 1 : 2), hyb_log_urgent = 1;
    }
    return 0;
}
void hyb_freeze_init(void) /* on the game's thread */
{
    game_thread = sceKernelGetThreadId();
    SceUID id = sceKernelCreateThread("hybwatch", watch, 0x12, 8 * 1024, PSP_THREAD_ATTR_USER, 0);
    if (id < 0 || sceKernelStartThread(id, 0, 0) < 0)
        hyb_log("freeze watch: no thread (%x)\n", id);
}
