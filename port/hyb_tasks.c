/* hyb_tasks.c: every task update of the game goes through hyb_task_update (patches.txt, kwlnTaskUpdate).
   HYB_TICKPROF=1 builds (PC): time per update function, drawn and undrawn ticks apart, logged every 512 ticks. */
#include <pspkernel.h>
#include <string.h>
void hyb_log(const char *fmt, ...);
int hyb_undrawn(void); /* rwsky.c: frameskip leaves this tick undrawn */
typedef void *(*Update)(void *task);
#ifdef HYB_TICKPROF
enum { SLOTS = 512 };
static struct { Update f; unsigned us[2], n[2]; } slot[SLOTS];
static unsigned ticks[2], last_f;
void hyb_tickprof_tick(void)
{
    ticks[hyb_undrawn() != 0]++;
    if (ticks[0] + ticks[1] < 512)
        return;
    unsigned all[2] = { 0, 0 };
    for (int i = 0; i < SLOTS; i++)
        all[0] += slot[i].us[0], all[1] += slot[i].us[1];
    hyb_log("tickprof: drawn %u ticks %u us each, undrawn %u ticks %u us each\n", ticks[0], all[0] / (ticks[0] + !ticks[0]), ticks[1], all[1] / (ticks[1] + !ticks[1]));
    for (int k = 0; k < 40; k++) {
        int best = -1;
        for (int i = 0; i < SLOTS; i++)
            if (slot[i].f && slot[i].us[1] && (best < 0 || slot[i].us[1] > slot[best].us[1]))
                best = i;
        if (best < 0)
            break;
        hyb_log("tickprof %08x undrawn %u drawn %u us a tick, calls %u %u\n", (unsigned)slot[best].f, slot[best].us[1] / (ticks[1] + !ticks[1]),
                slot[best].us[0] / (ticks[0] + !ticks[0]), slot[best].n[1], slot[best].n[0]);
        slot[best].us[1] = 0;
    }
    memset(slot, 0, sizeof slot);
    ticks[0] = ticks[1] = 0;
}
void *hyb_task_update(void *task, Update f)
{
    int u = hyb_undrawn() != 0;
    unsigned t = sceKernelGetSystemTimeLow();
    void *r = f(task);
    t = sceKernelGetSystemTimeLow() - t;
    unsigned i = ((unsigned)f >> 2) * 2654435761u >> 23;
    while (slot[i].f && slot[i].f != f)
        i = (i + 1) & (SLOTS - 1);
    slot[i].f = f, slot[i].us[u] += t, slot[i].n[u]++;
    return r;
}
#else
void *hyb_task_update(void *task, Update f) { return f(task); }
#endif

/* The look-at pose of a tick that is not drawn waits for the next drawn one, which then turns by all the steps it owes
   (persona4-psp p4_look_skip, hanim.h): the plain bone update is left out the same way. */
unsigned mdlHierarchyUpdateWithLookAt(void *hierarchy, void *slot, void *look, void *parent);
int p4_look_begin(unsigned char *look, float *keep);
void p4_look_end(unsigned char *look, float keep);
void hyb_look_update(void *hierarchy, void *slot, void *look)
{
    float keep;
    if (!p4_look_begin(look, &keep))
        return;
    mdlHierarchyUpdateWithLookAt(hierarchy, slot, look, 0);
    p4_look_end(look, keep);
}
