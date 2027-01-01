/* hyb_files.c: the game's disc on the PSP. Files inside the player's own .CVM containers (DATA, BTL, BGM), found
   through build/p3files.idx (tools/cvm_index.py). The game asks through CRI's ADXF calls (decomp h_cdvd.c names their
   P3 addresses) and H_Cdvd_SelectDirectory; those are replaced here. Design after persona4-psp port/files.c (MIT). */
#include <pspkernel.h>
#include <pspsdk.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>

#define SECTOR 0x800
#define NUM_CONTAINERS 3
#define NUM_HANDLES 16

void hyb_log(const char *fmt, ...);
const char *hyb_base_dir(void);

typedef struct { unsigned hash, where, size; } Row;
typedef struct { int used, container; long long offset; unsigned size; int stat; } Handle;

static const char *const containers[NUM_CONTAINERS] = { "DATA", "BTL", "BGM" };  /* tools/cvm_index.py order */
static SceUID fds[NUM_CONTAINERS];   /* fd + 1, opened on first read */
static Row *rows;
static int num_rows;
static char directory[256];
static Handle handles[NUM_HANDLES];
SceUID hyb_io_lock = -1;
volatile int hyb_io_owner; /* the thread inside: hyb_kernel.c SuspendThread */
static int io_take(void)
{
    if (sceKernelWaitSema(hyb_io_lock, 1, 0) < 0)
        return -1;
    hyb_io_owner = sceKernelGetThreadId();
    return 0;
}
static void io_give(void)
{
    hyb_io_owner = 0;
    sceKernelSignalSema(hyb_io_lock, 1);
}

/* FNV-1a over the upper-case path with forward slashes (tools/cvm_index.py) */
static unsigned path_hash(const char *dir, const char *name)
{
    unsigned h = 0x811C9DC5u;
    const char *parts[2] = { dir, name };
    for (int p = 0; p < 2; p++)
        for (const char *s = parts[p]; *s; s++) {
            char c = *s == '\\' ? '/' : *s;
            if (c >= 'a' && c <= 'z')
                c -= 32;
            h = (h ^ (unsigned char)c) * 0x01000193u;
        }
    return h;
}

static const Row *find(unsigned hash)
{
    int lo = 0, hi = num_rows - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (rows[mid].hash == hash)
            return &rows[mid];
        if (rows[mid].hash < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

static int open_index(void)
{
    char path[320];
    snprintf(path, sizeof path, "%sp3files.idx", hyb_base_dir());
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return 0;
    int size = (int)sceIoLseek(fd, 0, PSP_SEEK_END);
    Row *index = 0;
    if (size > 0 && size % sizeof(Row) == 0 && sceIoLseek(fd, 0, PSP_SEEK_SET) == 0)
        index = malloc(size);
    int loaded = index && sceIoRead(fd, index, size) == size;
    sceIoClose(fd);
    if (!loaded) {
        static int logged;
        free(index);
        if (!logged++)
            hyb_log("disc index %s unreadable (%d bytes)\n", path, size);
        return 0;
    }
    num_rows = size / sizeof(Row);
    rows = index;
    hyb_log("disc index %d files\n", num_rows);
    return 1;
}

__attribute__((constructor)) static void io_lock_init(void) { hyb_io_lock = sceKernelCreateSema("hybio", 0, 1, 1, 0); }

/* "\\BATTLE\\" style, with an optional cdrom0: / volume prefix before the first backslash */
void H_Cdvd_SelectDirectory(const char *dir)
{
    const char *s = strchr(dir, '\\');
    if (!s)
        s = strchr(dir, '/');
    int state = pspSdkDisableInterrupts();
    strncpy(directory, s ? s + 1 : "", sizeof directory - 1);
    pspSdkEnableInterrupts(state);
}

/* CRI volume / directory calls: the containers are plain files here */
void cvFs_init_wrapper(unsigned value) {}
int cvFs_open_add_volume_wrapper(void *output, const void *data, unsigned value) { return 0; }
int func_00566b08(const void *volume, const char *command) { return 0; }   /* change directory on a volume */
void func_0053b4f8(void *volume) {}                                         /* default volume */

/* ADXF_Open(name, mode) */
Handle *func_0053c910(const char *name, int mode)
{
    if (!rows && !open_index())
        return 0;
    const char *base = strrchr(name, ':');
    base = base ? base + 1 : name;
    char selected[sizeof directory];
    if (strchr(base, '\\') || strchr(base, '/')) {  /* a full path: from the root, not the selected directory */
        while (*base == '\\' || *base == '/')
            base++;
        selected[0] = 0;
    } else {
        int state = pspSdkDisableInterrupts();
        memcpy(selected, directory, sizeof selected);
        pspSdkEnableInterrupts(state);
    }
    unsigned hash = path_hash(selected, base);
    const Row *row = find(hash);
    if (!row || (row->where & 7) >= NUM_CONTAINERS) {
        static unsigned last;  /* the request list retries every frame */
        if (hash != last)
            hyb_log("no file [%s][%s] from %s\n", selected, base, name);
        last = hash;
        return 0;
    }
    int state = pspSdkDisableInterrupts();
    for (int i = 0; i < NUM_HANDLES; i++)
        if (!handles[i].used) {
            Handle *h = &handles[i];
            h->used = 1;
            h->container = row->where & 7;
            h->offset = (long long)(row->where >> 3) * SECTOR;
            h->size = row->size;
            h->stat = 1;
            pspSdkEnableInterrupts(state);
            return h;
        }
    pspSdkEnableInterrupts(state);
    hyb_log("out of file handles\n");
    return 0;
}

/* ADXF_Close */
void func_0053cdd0(Handle *h)
{
    while (h && *(volatile int *)&h->stat == 2) /* never seen: the game closes finished reads only */
        sceKernelDelayThread(300);
    if (!h || io_take() < 0)
        return;
    h->used = 0;
    io_give();
}

/* ADXF_GetFsizeSct */
unsigned func_0053d968(Handle *h) { return h ? (h->size + SECTOR - 1) / SECTOR : 0; }

volatile unsigned hyb_sleeps;              /* times it went to sleep */
volatile unsigned hyb_wakes;               /* hyb_main.c power callback: times the PSP woke from sleep */
static unsigned wakes[NUM_CONTAINERS];     /* its value when fds[] was opened */
#ifdef HYB_BTLTEST
static int refuse_opens;                   /* test: the memory stick is not back yet */
void hyb_files_sleep_test(void)            /* what a sleep leaves behind: dead handles, opens failing for a while */
{
    /* PSP test 10: the old handle stays taken and reads 0 bytes. Only closing it here would free its number for the next
       file opened, and the game would read the wrong container. */
    char path[320];
    snprintf(path, sizeof path, "%shybbattle.txt", hyb_base_dir());
    for (int i = 0; i < NUM_CONTAINERS; i++)
        if (fds[i] > 0) {
            SceUID old = fds[i] - 1, dead = sceIoOpen(path, PSP_O_RDONLY, 0);
            if (dead < 0)
                continue;
            fds[i] = dead + 1;
            sceIoClose(old);
        }
    refuse_opens = 5;
}
#endif
/* No disc/ folder: the player's own disc image (any *.iso next to the EBOOT) holds the same containers in its root folder.
   For PPSSPP on a PC: the image is over 4 GB, a FAT32 memory stick cannot take it. */
static long long iso_at[NUM_CONTAINERS];   /* where the container starts in the image */
static long long in_file[NUM_CONTAINERS];  /* the same for the file that is open now: 0 for a .CVM */
static char iso_path[320];
static unsigned le32(const unsigned char *b) { return b[0] | b[1] << 8 | b[2] << 16 | (unsigned)b[3] << 24; }
static int iso_find(void) /* 1: iso_path and iso_at are set */
{
    static int state; /* 0 not looked yet, 1 found, 2 none */
    static unsigned char b[SECTOR] __attribute__((aligned(64)));
    static SceIoDirent e;
    if (state)
        return state == 1;
    state = 2;
    char dir[320];
    snprintf(dir, sizeof dir, "%s", hyb_base_dir());
    int l = strlen(dir);
    if (l > 1 && dir[l - 1] == '/' && dir[l - 2] != ':')
        dir[l - 1] = 0;
    SceUID d = sceIoDopen(dir);
    if (d < 0)
        return 0;
    while (state == 2 && (memset(&e, 0, sizeof e), sceIoDread(d, &e) > 0)) {
        int n = strlen(e.d_name), found = 0;
        if (n < 5 || strcasecmp(e.d_name + n - 4, ".iso"))
            continue;
        snprintf(iso_path, sizeof iso_path, "%s%s", hyb_base_dir(), e.d_name);
        SceUID fd = sceIoOpen(iso_path, PSP_O_RDONLY, 0);
        if (fd < 0)
            continue;
        if (sceIoLseek(fd, 16 * SECTOR, PSP_SEEK_SET) == 16 * SECTOR && sceIoRead(fd, b, SECTOR) == SECTOR && !memcmp(b, "\1CD001", 6)) {
            long long at = (long long)le32(b + 156 + 2) * SECTOR;
            unsigned left = (le32(b + 156 + 10) + SECTOR - 1) / SECTOR;
            for (; left && left < 64 && sceIoLseek(fd, at, PSP_SEEK_SET) == at && sceIoRead(fd, b, SECTOR) == SECTOR; left--, at += SECTOR)
                for (int i = 0; i + 33 < SECTOR && b[i] >= 34 && i + b[i] <= SECTOR; i += b[i])
                    for (int c = 0; c < NUM_CONTAINERS; c++) {
                        int k = strlen(containers[c]);
                        if (b[i + 32] >= k + 4 && !memcmp(b + i + 33, containers[c], k) && !memcmp(b + i + 33 + k, ".CVM", 4))
                            iso_at[c] = (long long)le32(b + i + 2) * SECTOR, found |= 1 << c;
                    }
        }
        sceIoClose(fd);
        if (found == (1 << NUM_CONTAINERS) - 1)
            state = 1;
    }
    sceIoDclose(d);
    hyb_log("disc image: %s\n", state == 1 ? iso_path : "none");
    return state == 1;
}
static int open_container(int c)
{
    char path[320];
    snprintf(path, sizeof path, "%sdisc/%s.CVM", hyb_base_dir(), containers[c]);
#ifdef HYB_BTLTEST
    if (refuse_opens > 0 && refuse_opens--)
        return 0;
#endif
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    in_file[c] = 0;
    if (fd < 0 && iso_find()) {
        SceUID image = sceIoOpen(iso_path, PSP_O_RDONLY, 0);
        if (image >= 0)
            fd = image, in_file[c] = iso_at[c];
    }
    if (fd < 0) {
        static unsigned reports;
        if (reports++ < 8)
            hyb_log("cannot open %s (%x)\n", path, fd);
        return 0;
    }
    fds[c] = fd + 1;
    return 1;
}

/* what a file access costs on the stick (measuring builds): a jump into a large file walks its cluster chain */
#ifdef HYB_PCS
unsigned sceKernelGetSystemTimeLow(void);
static unsigned iot_open, iot_seek;
#define IOT_NOW() sceKernelGetSystemTimeLow()
static unsigned iot_one(SceUID fd, long long at)
{
    static char b[SECTOR] __attribute__((aligned(64)));
    unsigned t = IOT_NOW();
    sceIoLseek(fd, at, PSP_SEEK_SET);
    unsigned s = IOT_NOW() - t;
    sceIoRead(fd, b, sizeof b);
    return s > 999999 ? 0 : s * 1000 + (IOT_NOW() - t - s) / 100; /* seek us, then read in 0.1 ms */
}
void hyb_io_probe(const char *name, const char *path)
{
    static const unsigned char part[8] = { 0, 50, 98, 50, 2, 98, 97, 0 }; /* per cent of the file, forward and back */
    unsigned t = IOT_NOW(), r[8];
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    t = IOT_NOW() - t;
    if (fd < 0)
        return;
    long long size = sceIoLseek(fd, 0, PSP_SEEK_END);
    for (int i = 0; i < 8; i++)
        r[i] = iot_one(fd, size / 100 * part[i] / SECTOR * SECTOR);
    sceIoClose(fd);
    hyb_log("IOP %s %u MB: open %u us; seek us*1000 + read 0.1 ms at 0 50 98 50 2 98 97 0 %%: %u %u %u %u %u %u %u %u\n", name, (unsigned)(size >> 20), t, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
}
#endif
/* whole sectors, now; more: the file goes on after them (read_main), so it is not finished yet */
static int read_part(Handle *h, int sectors, void *buffer, int more)
{
    if (!h || io_take() < 0)
        return 0;
    if (!h->used || sectors < 0 || sectors > 0x7fffffff / SECTOR) {
        io_give();
        return 0;
    }
    int c = h->container, want = sectors * SECTOR, got = 0;
    /* A handle opened before the PSP slept is dead after it wakes (PSP test 10: every read gave 0 bytes and the characters
       never came back), and the memory stick needs a moment: reopen and read again, for up to 6 seconds. */
    for (int tries = 0; tries < 60; tries++) {
        if (tries || wakes[c] != hyb_wakes) {
            wakes[c] = hyb_wakes;
            if (fds[c] > 0)
                sceIoClose(fds[c] - 1);
            fds[c] = 0;
            if (tries > 1)
                sceKernelDelayThread(100 * 1000);
        }
        if (fds[c] <= 0 && !open_container(c))
            continue;
        SceUID fd = fds[c] - 1;
        got = 0;
#ifdef HYB_PCS
        static int probed;
        if (!probed) {
            probed = 1;
            char p[320];
            snprintf(p, sizeof p, "%sSOUND/AUDIO.0", hyb_base_dir());
            hyb_io_probe("AUDIO.0", p);
            for (int i = 0; i < NUM_CONTAINERS; i++) {
                snprintf(p, sizeof p, "%sdisc/%s.CVM", hyb_base_dir(), containers[i]);
                hyb_io_probe(containers[i], p);
            }
        }
        iot_open = IOT_NOW();
        long long there = sceIoLseek(fd, h->offset + in_file[c], PSP_SEEK_SET) - in_file[c];
        iot_seek = IOT_NOW() - iot_open;
        if (there == h->offset)
#else
        if (sceIoLseek(fd, h->offset + in_file[c], PSP_SEEK_SET) == h->offset + in_file[c])
#endif
            while (got < want) {
                int n = sceIoRead(fd, (char *)buffer + got, want - got);
                if (n <= 0)
                    break;
                got += n;
            }
#ifdef HYB_PCS
        hyb_log("IOF %s at %u MB, %u KB: seek %u us, all %u us, thread %d\n", containers[c], (unsigned)(h->offset >> 20), want >> 10, iot_seek, IOT_NOW() - iot_open, sceKernelGetThreadCurrentPriority());
#endif
        if (got == want) {
            if (tries)
                hyb_log("disc %s reopened, read good at try %d\n", containers[c], tries + 1);
            break;
        }
    }
    if (got != want) {
        static unsigned reports;
        if (reports++ < 8)
            hyb_log("disc read incomplete: %s sector %u got %d of %d\n", containers[c], (unsigned)(h->offset / SECTOR), got, want);
        h->stat = 4;
        io_give();
        return 0;
    }
    h->offset += want;
    sceKernelDcacheWritebackRange(buffer, want);
    if (!more)
        h->stat = 3;
    io_give();
    return sectors;
}
static int read_now(Handle *h, int sectors, void *buffer) { return read_part(h, sectors, buffer, 0); }

/* ADXF_ReadNw. The game asks GetStat once a frame until the file is there, as on the PS2; until PSP test 31 the read was done here and
   the game stood still for it (~100 ms twice on entering Paulownia Mall). Large files are read on a thread of their own; a small one costs
   less than the frame its poll would take. H_Cdvd_ReadSync (patches.txt) sets hyb_read_wait: then nothing is left to the thread. */
int p4_read_async = 1, p4_read_async_min = 64 * 1024;
int hyb_read_wait;
/* Bytes a background read takes in one go, then a pause of so many us for the game's thread. A file (a character) comes later by the
   pauses: 0, off, is the user's choice (2026-12-24). */
int p4_read_piece = 0, p4_read_pause = 4000;
#ifdef HYB_BTLTEST
int hyb_read_slow; /* test: extra ms per MB, a slow memory stick */
#endif
enum { READ_BUSY = 2 };
typedef struct { Handle *h; int sectors; void *buffer; } ReadJob;
static ReadJob jobs[NUM_HANDLES];
static volatile unsigned jobs_in, jobs_out;
static SceUID jobs_sema = -1, jobs_thread = -1;
static unsigned read_n, read_kb;
static int read_main(SceSize args, void *argp)
{
    for (;;) {
        sceKernelWaitSema(jobs_sema, 1, 0);
        ReadJob j = jobs[jobs_out % NUM_HANDLES];
#ifdef HYB_BTLTEST
        if (hyb_read_slow)
            sceKernelDelayThread((unsigned)j.sectors * 2 * hyb_read_slow);
#endif
        int piece = p4_read_piece / SECTOR, ok = 1;
        while (ok && piece > 0 && j.sectors > piece && !hyb_read_wait) {
            ok = read_part(j.h, piece, j.buffer, 1) == piece;
            j.sectors -= piece, j.buffer = (char *)j.buffer + piece * SECTOR;
            if (ok && !hyb_read_wait)
                sceKernelDelayThread(p4_read_pause);
        }
        if (!ok || read_now(j.h, j.sectors, j.buffer) != j.sectors)
            j.h->stat = 4; /* the game asks again */
        jobs_out++;
    }
    return 0;
}
int func_0053d380(Handle *h, int sectors, void *buffer)
{
    if (!p4_read_async || hyb_read_wait || !h || !h->used || sectors < p4_read_async_min / SECTOR || ((unsigned)buffer & 63) || jobs_in - jobs_out >= NUM_HANDLES)
        return read_now(h, sectors, buffer);
    if (jobs_thread < 0) {
        if (jobs_sema < 0)
            jobs_sema = sceKernelCreateSema("hybread", 0, 0, 1 << 20, 0);
        jobs_thread = jobs_sema >= 0 ? sceKernelCreateThread("hyb_read", read_main, 0x1d, 8 * 1024, PSP_THREAD_ATTR_USER, 0) : -1;
        if (jobs_thread < 0 || sceKernelStartThread(jobs_thread, 0, 0) < 0) {
            hyb_log("background reads: no thread (%x)\n", jobs_thread);
            p4_read_async = 0, jobs_thread = -1;
            return read_now(h, sectors, buffer);
        }
    }
    h->stat = READ_BUSY;
    jobs[jobs_in % NUM_HANDLES] = (ReadJob){ h, sectors, buffer };
    __asm__ volatile("" ::: "memory");
    jobs_in++;
    read_kb += sectors * 2;
    if (++read_n == 1 || !(read_n & 15))
        hyb_log("background reads: %u files, %u KB\n", read_n, read_kb);
    sceKernelSignalSema(jobs_sema, 1);
    return sectors;
}

/* ADXF_GetStat: 3 finished, 4 error (h_cdvd.h HCDVD_ADXF_POLL_*), READ_BUSY: the game asks again next frame */
int func_0053db90(Handle *h)
{
    if (!h)
        return 4;
    while (hyb_read_wait && *(volatile int *)&h->stat == READ_BUSY)
        sceKernelDelayThread(300);
    return *(volatile int *)&h->stat;
}

/* AFS partitions (CRI ADXF_LoadPartitionNw 0x53b868 / ADXF_GetPtStat 0x53c268): only the voice banks use them, and
   they feed ADXT, which has no PSP side yet. The load is recorded and reports finished. */
static char afs_name[64][64];
void func_0053b868(int ptid, const char *fname, void *dir, void *ptinfo)
{
    if (ptid >= 0 && ptid < 64)
        strncpy(afs_name[ptid], fname ? fname : "", sizeof afs_name[0] - 1);
    hyb_log("AFS partition %d %s\n", ptid, fname ? fname : "-");
}
int func_0053c268(int ptid) { return 3; }
/* hyb_snd.c: the directory the last H_Cdvd_SelectDirectory named ("SOUND\\VOICE\\" form), and the AFS partitions */
const char *hyb_cdvd_directory(void) { return directory; }
const char *hyb_afs_partition(int ptid) { return ptid >= 0 && ptid < 64 ? afs_name[ptid] : ""; }
/* hyb_main.c, before the game: the index and the three containers can be opened. The handles are not kept (few at a time). */
int hyb_files_ready(void)
{
    int ok = rows || open_index();
    for (int i = 0; ok && i < NUM_CONTAINERS; i++) {
        ok = open_container(i);
        if (ok)
            sceIoClose(fds[i] - 1);
        fds[i] = 0;
    }
    return ok;
}
