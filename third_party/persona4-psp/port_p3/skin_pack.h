/* skin_pack.h (P3FES hybrid, 2026-12-23), included by skin_disk.h. PSP test 31: a prepared model costs ~20 ms to read, most of it opening
   one of 222 files; 9 of them come with Paulownia Mall. skinpack.bin holds them one after another (each on a 512 byte boundary) and stays
   open; skinpack.idx says where. A model still read from its own file is added on the disk thread; the files stay as the fallback.
   tools/session/skinpack.py makes both on the PC from the skin folder.
   2026-12-24: the full pack (tools/session/skinall.py, every model of the disc made on the PC) is the same skinpack.bin with a head:
   SkinAllHead, then the first key of each index sector (kept in memory, ~0.5 KB), then the index (32 sorted rows a sector, one is read a
   look-up: 4400 rows would be 70 KB of heap), then the models. skinpack.idx holds only what the PSP added behind it. */
int p4_model_pack = 1;
typedef struct { unsigned key[2], at, size; } SkinPackRow;
enum { SKIN_PACK_ROWS = 1024 };
static SkinPackRow *spk_row; /* heap */
static int spk_n = -1, spk_fd = -1, spk_busy; /* -1: not looked at yet */
typedef struct { unsigned magic, version, rows, sectors, index, bytes; } SkinAllHead;
enum { SKIN_ALL_MAGIC = 0x41533450 /* 'P4SA' */ };
static SkinAllHead spk_all; /* rows 0: a pack without a head */
static unsigned *spk_fence; /* heap */
static unsigned spk_all_hits, spk_all_misses;
static unsigned spk_end, spk_hits, spk_added, spk_failed;
SceUID p4_spk_lock = -1;
volatile int p4_spk_owner; /* the thread inside: hyb_kernel.c SuspendThread */

static int spk_read_at(unsigned at, void *to, unsigned n)
{
    sceKernelWaitSema(p4_spk_lock, 1, 0), p4_spk_owner = sceKernelGetThreadId();
    int ok = 0;
    for (int tries = 0; tries < 2 && !ok; tries++) {
        if (tries) { /* a handle from before the PSP slept is dead */
            sceIoClose(spk_fd);
            spk_fd = sceIoOpen(p4_path("skinpack.bin"), PSP_O_RDWR, 0777);
        }
        ok = spk_fd >= 0 && sceIoLseek32(spk_fd, at, PSP_SEEK_SET) == (int)at && sceIoRead(spk_fd, to, n) == (int)n;
    }
    p4_spk_owner = 0, sceKernelSignalSema(p4_spk_lock, 1);
    return ok;
}
static void spk_all_open(unsigned bytes)
{
    SkinAllHead h;
    if (bytes < 1024 || !spk_read_at(0, &h, sizeof h) || h.magic != SKIN_ALL_MAGIC)
        return;
    if (h.version != 1 || h.bytes > bytes || !h.rows || h.sectors != (h.rows + 31) / 32 || h.sectors > 4096 ||
        !(spk_fence = malloc(h.sectors * 4)) || !spk_read_at(512, spk_fence, h.sectors * 4)) {
        p4_log("skin pack: head refused (rows %u, %u of %u bytes)\n", h.rows, bytes, h.bytes);
        free(spk_fence), spk_fence = 0;
        return;
    }
    spk_all = h;
}
static int spk_all_find(const unsigned key[2], SkinPackRow *out)
{
    static SkinPackRow row[32] __attribute__((aligned(64)));
    if (!spk_all.rows || key[0] < spk_fence[0])
        return 0;
    unsigned lo = 0, hi = spk_all.sectors; /* the last sector that starts at or below the key; equal first words never cross a sector (skinall.py) */
    while (hi - lo > 1) {
        unsigned mid = (lo + hi) / 2;
        if (spk_fence[mid] <= key[0])
            lo = mid;
        else
            hi = mid;
    }
    if (!spk_read_at(spk_all.index + lo * 512, row, 512))
        return 0;
    for (int i = 0; i < 32; i++)
        if (row[i].size && row[i].key[0] == key[0] && row[i].key[1] == key[1]) {
            *out = row[i];
            return row[i].size <= (4u << 20) && row[i].at <= spk_all.bytes && row[i].size <= spk_all.bytes - row[i].at;
        }
    return 0;
}

static void spk_open(void)
{
    spk_n = 0;
    if (!p4_model_pack || !(spk_row = malloc(SKIN_PACK_ROWS * sizeof *spk_row)))
        return;
    p4_spk_lock = sceKernelCreateSema("skinpack", 0, 1, 1, 0);
    spk_fd = p4_spk_lock >= 0 ? sceIoOpen(p4_path("skinpack.bin"), PSP_O_RDWR | PSP_O_CREAT, 0777) : -1;
    if (spk_fd < 0) {
        p4_log("skin pack: cannot open (%x)\n", spk_fd);
        return;
    }
    unsigned bytes = sceIoLseek32(spk_fd, 0, PSP_SEEK_END);
    SceUID fd = sceIoOpen(p4_path("skinpack.idx"), PSP_O_RDONLY, 0);
    int got = fd >= 0 ? sceIoRead(fd, spk_row, SKIN_PACK_ROWS * sizeof *spk_row) : 0;
    if (fd >= 0)
        sceIoClose(fd);
    for (int i = 0; i < got / (int)sizeof *spk_row; i++) { /* a row past the end of the pack: its write was cut off */
        SkinPackRow r = spk_row[i];
        if ((r.at & 511) || r.size > (4u << 20) || r.at > bytes || r.size > bytes - r.at)
            continue;
        spk_row[spk_n++] = r;
    }
    spk_end = (bytes + 511) & ~511u;
    spk_all_open(bytes);
    p4_log("skin pack: %d models, %u KB, from the PC %u\n", spk_n, bytes >> 10, spk_all.rows);
}
/* the model's file image, malloc'ed; 0: not in the pack */
static unsigned char *spk_read(const unsigned key[2], int *size)
{
    if (spk_n < 0)
        spk_open();
    SkinPackRow r;
    int i = 0;
    while (i < spk_n && (spk_row[i].key[0] != key[0] || spk_row[i].key[1] != key[1]))
        i++;
    if (i < spk_n)
        r = spk_row[i];
    else if (!spk_all_find(key, &r)) {
        spk_all_misses += spk_all.rows != 0;
        return 0;
    }
    unsigned char *file = memalign(64, (r.size + 63) & ~63u);
    if (!file)
        return 0;
    const unsigned *head = (const unsigned *)file; /* SkinDiskHead: magic, version, key */
    if (spk_read_at(r.at, file, r.size) && head[0] == SKIN_DISK_MAGIC && head[2] == key[0] && head[3] == key[1]) {
        *size = r.size;
        spk_hits += i < spk_n, spk_all_hits += i >= spk_n;
        return file;
    }
    free(file);
    spk_failed++;
    if (i < spk_n)
        spk_row[i] = spk_row[--spk_n]; /* read from its own file from now on */
    return 0;
}
typedef struct { unsigned char *file; SkinPackRow row; int ok; char idx[160]; } SkinPackAdd;
static void spk_add_work(void *arg)
{
    SkinPackAdd *a = arg;
    sceKernelWaitSema(p4_spk_lock, 1, 0), p4_spk_owner = sceKernelGetThreadId();
    a->ok = sceIoLseek32(spk_fd, a->row.at, PSP_SEEK_SET) == (int)a->row.at && sceIoWrite(spk_fd, a->file, a->row.size) == (int)a->row.size;
    p4_spk_owner = 0, sceKernelSignalSema(p4_spk_lock, 1);
    if (a->ok) { /* closed at once: on the stick before the next one */
        SceUID fd = sceIoOpen(a->idx, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
        a->ok = fd >= 0 && sceIoWrite(fd, &a->row, sizeof a->row) == sizeof a->row;
        if (fd >= 0)
            sceIoClose(fd);
    }
}
static void spk_add_finish(void *arg)
{
    SkinPackAdd *a = arg;
    if (a->ok)
        spk_row[spk_n++] = a->row, spk_end = (a->row.at + a->row.size + 511) & ~511u, spk_added++;
    else
        spk_failed++;
    spk_busy = 0;
    free(a->file);
    free(a);
}
/* takes over file (malloc'ed). One at a time: the next one's place is known when this one is written */
static void spk_add(unsigned char *file, int size, const unsigned key[2])
{
    SkinPackAdd *a = spk_fd >= 0 && !spk_busy && spk_n < SKIN_PACK_ROWS ? malloc(sizeof *a) : 0;
    if (!a) {
        free(file);
        return;
    }
    *a = (SkinPackAdd){ file, { { key[0], key[1] }, spk_end, (unsigned)size }, 0, "" };
    snprintf(a->idx, sizeof a->idx, "%s", p4_path("skinpack.idx"));
    spk_busy = 1;
    disk_job_post(spk_add_work, spk_add_finish, a);
}
static void skin_pack_report(void)
{
    p4_log("skin pack %d: hits %u added %u failed %u, models %d; from the PC: hits %u misses %u\n", p4_model_pack, spk_hits, spk_added, spk_failed, spk_n,
           spk_all_hits, spk_all_misses);
    spk_all_hits = spk_all_misses = spk_hits = spk_added = spk_failed = 0;
}
