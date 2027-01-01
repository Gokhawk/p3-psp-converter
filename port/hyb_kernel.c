/* hyb_kernel.c: the EE kernel's thread and semaphore calls on the PSP kernel. After persona4-psp port/ee.c (MIT,
   third_party/persona4-psp/LICENSE); P3 reaches them by the retail syscall stubs' addresses (li v1, N; syscall at
   0x502d40..0x5035d0, scanned from the retail ELF; a negative N is the interrupt-context i-variant). EE thread status
   bits (RUN 1, READY 2, WAIT 4, SUSPEND 8, DORMANT 0x10) are the PSP's. */
#include <pspkernel.h>
#include "hyb_layout.h"

#define MAX_THREADS 32
#define MIN_STACK (64 * 1024)

typedef struct { int status; void *func, *stack; int stackSize; void *gp; int initPriority, currentPriority; unsigned attr, option; } ThreadParam;
typedef struct { int count, maxCount, initCount, waitThreads; unsigned attr, option; } SemaParam;

void hyb_log(const char *fmt, ...);
static struct { SceUID id; void (*func)(void *); void *stack; int stackSize, priority; } threads[MAX_THREADS];

/* EE 0..127, 0 highest -> PSP 16..79 (user threads; the PSP main thread is 32 = EE 32) */
static int psp_priority(int ee)
{
    int p = 16 + ee / 2;
    return p < 16 ? 16 : p > 111 ? 111 : p;
}
static int ee_priority(int psp) { return (psp - 16) * 2; }

static int slot_of(SceUID id)
{
    for (int i = 0; i < MAX_THREADS; i++)
        if (threads[i].id == id)
            return i;
    return -1;
}

static int trampoline(SceSize size, void *arg)
{
    __asm__ volatile("move $gp, %0" : : "r"(HYB_GP));  /* the game's threads run with the image's gp like retail */
    __asm__ volatile("ctc1 $0, $31");                   /* FCR31 is per thread: no FPU traps (persona4-psp b494) */
    int i = slot_of(sceKernelGetThreadId());
    if (i >= 0)
        threads[i].func(*(void **)arg);
    return 0;
}

int CreateThread(ThreadParam *param)
{
    for (int i = 0; i < MAX_THREADS; i++)
        if (!threads[i].id) {
            int stack = param->stackSize < MIN_STACK ? MIN_STACK : param->stackSize;
            SceUID id = sceKernelCreateThread("ee", trampoline, psp_priority(param->initPriority), stack,
                                              PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, 0);
            if (id < 0) {
                hyb_log("CreateThread failed %x (stack %d)\n", id, stack);
                return -1;
            }
            threads[i].id = id;
            threads[i].func = param->func;
            threads[i].stack = param->stack;
            threads[i].stackSize = param->stackSize;
            threads[i].priority = param->initPriority;
            hyb_log("CreateThread %x func %p pri %d stack %d\n", id, param->func, param->initPriority, param->stackSize);
            return id;
        }
    return -1;
}
int StartThread(int id, void *arg) { return sceKernelStartThread(id, sizeof arg, &arg) >= 0 ? id : -1; }
int DeleteThread(int id)
{
    int i = slot_of(id);
    if (i >= 0)
        threads[i].id = 0;
    return sceKernelDeleteThread(id) < 0 ? -1 : id;
}
void ExitThread(void) { sceKernelExitThread(0); }
void ExitDeleteThread(void)
{
    int i = slot_of(sceKernelGetThreadId());
    if (i >= 0)
        threads[i].id = 0;
    sceKernelExitDeleteThread(0);
}
int TerminateThread(int id) { return sceKernelTerminateThread(id) < 0 ? -1 : id; }
void DisableDispatchThread(void) {}
void EnableDispatchThread(void) {}
int ChangeThreadPriority(int id, int priority)
{
    int i = slot_of(id);
    if (i >= 0)
        threads[i].priority = priority;
    return sceKernelChangeThreadPriority(id, psp_priority(priority)) < 0 ? -1 : id;
}
int RotateThreadReadyQueue(int priority) { return sceKernelRotateThreadReadyQueue(psp_priority(priority)) < 0 ? -1 : priority; }
int ReleaseWaitThread(int id) { return sceKernelReleaseWaitThread(id) < 0 ? -1 : id; }
int GetThreadId(void) { return sceKernelGetThreadId(); }
int ReferThreadStatus(int id, ThreadParam *out)
{
    SceKernelThreadInfo info;
    info.size = sizeof info;
    if (id == 0)
        id = sceKernelGetThreadId();
    if (sceKernelReferThreadStatus(id, &info) < 0)
        return -1;
    if (out) {
        int i = slot_of(id);
        out->status = info.status & 0x1f;
        out->func = i >= 0 ? (void *)threads[i].func : 0;
        out->stack = i >= 0 ? threads[i].stack : 0;
        out->stackSize = i >= 0 ? threads[i].stackSize : info.stackSize;
        out->gp = (void *)HYB_GP;
        out->initPriority = ee_priority(info.initPriority);
        out->currentPriority = ee_priority(info.currentPriority);
        out->attr = out->option = 0;
    }
    return id;
}
int SleepThread(void) { return sceKernelSleepThread() < 0 ? -1 : sceKernelGetThreadId(); }
int WakeupThread(int id) { return sceKernelWakeupThread(id) < 0 ? -1 : id; }
int CancelWakeupThread(int id) { return sceKernelCancelWakeupThread(id); }
/* The game stops its loader thread (hsfdAsyncWorkerMain) every frame while it draws. Here that thread shares locks with
   the game's own (newlib's heap, the disc files, the skin pack), which the PS2 did not have: stopped while it owns one,
   or while it waits for one (the kernel then hands the lock to a stopped thread), the game waits for it without end
   (PSP test 45, Velvet Room). So such a thread runs on until it is out of the lock and is stopped then. */
extern SceLwMutexWorkarea __lock___malloc_recursive_mutex;
extern SceUID hyb_io_lock, p4_spk_lock;
extern volatile int hyb_io_owner, p4_spk_owner;
int p4_suspend_safe = 1; /* 0: stopped where it is, as before */
unsigned hyb_suspend_later, hyb_suspend_worst; /* times put off; the longest, us */
static int in_lock(int id)
{
    const volatile SceLwMutexWorkarea *heap = &__lock___malloc_recursive_mutex;
    SceKernelThreadInfo t;
    if (heap->lockThread == id || hyb_io_owner == id || p4_spk_owner == id)
        return 1;
    t.size = sizeof t;
    if (sceKernelReferThreadStatus(id, &t) < 0 || !(t.status & PSP_THREAD_WAITING))
        return 0;
    if (t.waitType == 13 || t.waitType == 14) /* any mutex, lightweight mutex */
        return 1;
    return t.waitId > 0 && (t.waitId == heap->uid || t.waitId == hyb_io_lock || t.waitId == p4_spk_lock);
}
int SuspendThread(int id)
{
    if (sceKernelSuspendThread(id) < 0)
        return -1;
    if (!p4_suspend_safe || !in_lock(id)) /* looked at while it stands still */
        return id;
    unsigned from = sceKernelGetSystemTimeLow(), us;
    do {
        sceKernelResumeThread(id);
        sceKernelDelayThread(100);
        us = sceKernelGetSystemTimeLow() - from;
        if (sceKernelSuspendThread(id) < 0)
            return -1;
    } while (in_lock(id) && us < 8000000); /* a read may wait 6 s for the stick after a sleep */
    if (us > hyb_suspend_worst)
        hyb_suspend_worst = us;
    if (++hyb_suspend_later <= 4 || !(hyb_suspend_later & (hyb_suspend_later - 1)))
        hyb_log("loader stopped later: %u times, now %u us, longest %u us\n", hyb_suspend_later, us, hyb_suspend_worst);
    return id;
}
int ResumeThread(int id) { return sceKernelResumeThread(id) < 0 ? -1 : id; }

int CreateSema(SemaParam *param)
{
    SceUID id = sceKernelCreateSema("ee", 0, param->initCount, param->maxCount > 0 ? param->maxCount : 1, 0);
    return id < 0 ? -1 : id;
}
int DeleteSema(int id) { return sceKernelDeleteSema(id) < 0 ? -1 : id; }
int SignalSema(int id) { return sceKernelSignalSema(id, 1) < 0 ? -1 : id; }
int WaitSema(int id) { return sceKernelWaitSema(id, 1, 0) < 0 ? -1 : id; }
int PollSema(int id) { return sceKernelPollSema(id, 1) < 0 ? -1 : id; }
int ReferSemaStatus(int id, SemaParam *out)
{
    SceKernelSemaInfo info;
    info.size = sizeof info;
    if (sceKernelReferSemaStatus(id, &info) < 0)
        return -1;
    if (out) {
        out->count = info.currentCount;
        out->maxCount = info.maxCount;
        out->initCount = info.initCount;
        out->waitThreads = info.numWaitThreads;
        out->attr = out->option = 0;
    }
    return id;
}

/* the retail syscall stubs (address: syscall number) */
#define AT(address, name) __typeof__(name) func_##address __attribute__((alias(#name)));
AT(00502f60, CreateThread)          /* 32 */
AT(00502f70, DeleteThread)          /* 33 */
AT(00502f80, StartThread)           /* 34 */
AT(005042a0, StartThread)           /* libkernl StartThread (checks, then syscall 34) */
AT(00502f90, ExitThread)            /* 35 */
AT(00502fa0, ExitDeleteThread)      /* 36 */
AT(00502fb0, TerminateThread)       /* 37 */
AT(00502fc0, TerminateThread)       /* -38 iTerminateThread */
AT(00502fd0, DisableDispatchThread) /* 39 */
AT(00502fe0, EnableDispatchThread)  /* 40 */
AT(00502ff0, ChangeThreadPriority)  /* 41 */
AT(00503000, ChangeThreadPriority)  /* -42 */
AT(00503010, RotateThreadReadyQueue) /* 43 */
AT(00503020, RotateThreadReadyQueue) /* -44 */
AT(00503030, ReleaseWaitThread)     /* 45 */
AT(00503040, ReleaseWaitThread)     /* -46 */
AT(00503050, GetThreadId)           /* 47 */
AT(00503060, ReferThreadStatus)     /* 48 */
AT(00503070, ReferThreadStatus)     /* -49 */
AT(00503080, SleepThread)           /* 50 */
AT(00503090, WakeupThread)          /* 51 */
AT(005030a0, WakeupThread)          /* -52 */
AT(005030b0, CancelWakeupThread)    /* 53 */
AT(005030c0, CancelWakeupThread)    /* -54 */
AT(005030d0, SuspendThread)         /* 55 */
AT(005030e0, SuspendThread)         /* -56 */
AT(005030f0, ResumeThread)          /* 57 */
AT(00503100, ResumeThread)          /* -58 */
AT(00503160, CreateSema)            /* 64 */
AT(00503170, DeleteSema)            /* 65 */
AT(00503180, SignalSema)            /* 66 */
AT(00503190, SignalSema)            /* -67 iSignalSema */
AT(005031a0, WaitSema)              /* 68 */
AT(005031b0, PollSema)              /* 69 */
AT(005031c0, PollSema)              /* -70 */
AT(005031d0, ReferSemaStatus)       /* 71 */
AT(005031e0, ReferSemaStatus)       /* -72 */
