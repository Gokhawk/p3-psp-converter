/* list_jobs.h (P3FES hybrid, 2026-12-24), included by static_list.h after sl_compile. Making a recorded list GE-native (sl_flatten,
   then sl_compile) is one piece of work: up to 15 of the 21 ms a large atomic's record takes in PPSSPP, and 85 ms was the longest
   frame's recording on the PSP although p4_sl_record_budget is 2 ms. The list is now drawn as recorded (indexed, float positions) and
   a thread below the game's makes the native one from it while the game waits for the GE or the vblank; it then takes the
   recorded one's place. The end state is the one of p4_sl_jobs 0. */
int p4_sl_jobs = 1;
int p4_sl_jobs_min = 64; /* indices: a smaller list is made at once */
enum { SLJ_JOBS = 64, SLJ_READY = 1, SLJ_DONE = 2 };
typedef struct {
    StaticList *e; /* 0: dropped meanwhile; the recorded blocks are buried when the thread is through with them */
    unsigned *list, *nlist;
    char *data, *ndata;
    int words, bytes, compile, nwords, nbytes;
    float centre[3], scale;
    volatile int state;
} SlJob;
static SlJob *slj; /* heap: .bss is full */
static volatile unsigned slj_in, slj_at; /* made by the game's thread; next one of the job thread */
static unsigned slj_out, slj_quiet, slj_n, slj_us, slj_lost, slj_kept, slj_waits, slj_peak;
static SceUID slj_sema = -1, slj_thread = -1;

static void slj_make(SlJob *j)
{
    int k = j->words - 1, bytes = j->bytes;
    unsigned *list = memalign(16, j->words * 4);
    if (!list)
        return;
    memcpy(list, j->list, j->words * 4);
    char *data = sl_flatten(list, k, &bytes);
    if (!data) {
        free(list);
        return;
    }
    if (!j->compile || !sl_compile(j->centre, &j->scale, &list, &k, &data, &bytes)) {
        unsigned end = (unsigned)(list + k); /* sl_keep's box test jumps to this copy's RET */
        list[4] = 0x10u << 24 | (end >> 8 & 0xf0000);
        list[5] = 0x09u << 24 | (end & 0xffffff);
    }
    sceKernelDcacheWritebackRange(data, bytes);
    sceKernelDcacheWritebackRange(list, (k + 1) * 4);
    j->nlist = list, j->ndata = data, j->nwords = k + 1, j->nbytes = bytes + (k + 1) * 4;
}
static int slj_main(SceSize args, void *argp)
{
    (void)args, (void)argp;
    for (;;) {
        sceKernelWaitSema(slj_sema, 1, 0);
        SlJob *j = &slj[slj_at % SLJ_JOBS];
        unsigned t0 = sceKernelGetSystemTimeLow();
        if (j->e)
            slj_make(j);
        slj_us += sceKernelGetSystemTimeLow() - t0; /* with the time the game's thread took meanwhile */
        __asm__ volatile("" ::: "memory");
        j->state = SLJ_DONE;
        slj_at++;
    }
    return 0;
}
/* 1: a list of this size is recorded now and made native later. 0: at once */
static int slj_wanted(const Geometry *g)
{
    if (!p4_sl_jobs || !p4_static_flat || g->mesh->totalIndices < (unsigned)p4_sl_jobs_min)
        return 0;
    if (slj_thread >= 0)
        return 1;
    if (!slj && !(slj = calloc(SLJ_JOBS, sizeof *slj)))
        return 0;
    if (slj_sema < 0)
        slj_sema = sceKernelCreateSema("p4list", 0, 0, SLJ_JOBS, 0);
    if (slj_sema >= 0)
        slj_thread = sceKernelCreateThread("p4list", slj_main, sceKernelGetThreadCurrentPriority() + 1, 8192, PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, 0);
    if (slj_thread < 0 || sceKernelStartThread(slj_thread, 0, 0) < 0) {
        p4_log("list jobs: no thread (%x)\n", (unsigned)slj_thread);
        p4_sl_jobs = 0, slj_thread = -1;
        return 0;
    }
    return 1;
}
static int slj_full(void) { return slj_in - slj_out >= SLJ_JOBS; }
static void slj_add(StaticList *e, int bytes, int compile)
{
    slj[slj_in % SLJ_JOBS] = (SlJob){ .e = e, .list = e->list, .data = e->data, .words = e->words, .bytes = bytes, .compile = compile, .state = SLJ_READY };
    __asm__ volatile("" ::: "memory");
    slj_in++, slj_n++;
    if (slj_in - slj_out > slj_peak)
        slj_peak = slj_in - slj_out;
    sceKernelSignalSema(slj_sema, 1);
}
/* sl_drop: 1 when the thread may still read this entry's blocks (they are buried later, by slj_frame) */
static int slj_orphan(const StaticList *e)
{
    for (unsigned i = slj_out; i != slj_in; i++) {
        SlJob *j = &slj[i % SLJ_JOBS];
        if (j->e == e && j->list == e->list) {
            j->e = 0, slj_lost++;
            return 1;
        }
    }
    return 0;
}
/* once a frame, on the game's thread, after its drawing */
static void slj_frame(void)
{
    clut32_job_frame();
    if (slj_in == slj_out)
        return;
    unsigned before = slj_out;
    for (int pass = 0; pass < 2; pass++) {
        while (slj_out != slj_in && slj[slj_out % SLJ_JOBS].state == SLJ_DONE) {
            SlJob *j = &slj[slj_out % SLJ_JOBS];
            StaticList *e = j->e;
            if (!e) {
                sl_bury(j->list), sl_bury(j->data);
                free(j->nlist), free(j->ndata); /* never drawn */
            } else if (j->nlist) {
                sl_bytes += j->nbytes - e->bytes;
                e->list = j->nlist, e->data = j->ndata, e->words = j->nwords, e->bytes = j->nbytes;
                memcpy(e->q_centre, j->centre, sizeof e->q_centre), e->q_scale = j->scale, e->indexed = 0;
                sl_flat_lists++;
                sl_bury(j->list), sl_bury(j->data);
            } else
                sl_flat_refused++, slj_kept++;
            j->state = 0, j->e = 0;
            slj_out++;
        }
        if (pass || slj_out != before || slj_out == slj_in)
            break;
        if (++slj_quiet < 4) /* the frames leave it no time: 2.5 ms every fourth one */
            return;
        slj_waits++;
        sceKernelDelayThread(2500);
    }
    slj_quiet = 0;
}
static void slj_report(void)
{
    if (slj_n || slj_in != slj_out)
        p4_log("list jobs per 256 frames: %u, %u us; waiting %u most %u, dropped %u, kept as recorded %u, frames that gave time %u\n", slj_n, slj_us, slj_in - slj_out, slj_peak, slj_lost, slj_kept, slj_waits);
    slj_n = slj_us = slj_peak = slj_lost = slj_kept = slj_waits = 0;
}
