/* hyb_save.c: the PSP's own save screen (sceUtilitySavedata) in place of the game's memory card window.
   p4_native_save 1: mcUpdateProcTask (patches.txt) calls hyb_save_window before the game's window loads anything. The game stands
   still while the screen is open, as in a movie; the music goes on (its threads are its own). The file holds the same save image
   as mc0/BASLUS-21621SaveN/BASLUS-21621SaveN. mc0 is only read: import_old copies each of its saves over once, never onto one that
   is there already.
   Folders: PSP/SAVEDATA/<SAVE_NAME>J00..15 (The Journey), A00..15 (The Answer), hyb_names.h, like the game's Save / SaveG names. */
#include "hyb_names.h"
#include <pspkernel.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspge.h>
#include <psputility.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include "hyb_layout.h"

/* 1: the PSP's screen, 0: the game's. The file <game dir>/oldsave.txt (convert.py --save-screen game) also chooses the game's. */
#if defined HYB_BTLTEST || defined HYB_PCS /* their button lists are made for the game's window */
int p4_native_save = 0;
#else
int p4_native_save = 1;
#endif

void hyb_log(const char *fmt, ...);
extern volatile unsigned hyb_wakes, hyb_sleeps; /* hyb_files.c */
extern volatile unsigned p4_audio_blocks; /* audio.c: blocks of 512 samples mixed since the start */
const char *hyb_base_dir(void);
void *hyb_heap_take(unsigned align, size_t n);
int p4_video_renderer_begin(void);
void p4_video_renderer_end(void);
/* the game */
unsigned datGetScenarioMode(void);
unsigned datGetFlag(int flag);
void *datBuildSaveImage(unsigned type, int *size);
int datVerifySaveImage(unsigned type, const void *stream, int size);
void datApplySaveImage(unsigned type, void *stream, int size);
int clndGetMonthFromDaysSinceApr5(int days), clndGetDayOfMonthFromDaysSinceApr5(int days);
const char *hyb_mc_place(int major, int minor); /* mc.c, patches.txt */
void hyb_mc_loaded(void);                       /* mc.c: gMcSaveLoaded = 1 */
void hyb_mc_free(void *p);                      /* mc.c: RwFree */

enum { SLOTS = 16, IMAGE = 0x20000, STRIDE = 512, PAGE = STRIDE * 272 * 4, NAVY = 0xff281f0f, FLAG_ALT_SAVE_ID = 5154 };
_Static_assert(sizeof(SceUtilitySavedataParam) == 1536, "the size the firmware knows (2.00 and later)");

typedef struct { /* DatSaveHeader, behind the type word */
    short days, time;
    unsigned frames;
    unsigned char level, difficulty, cycle, unused, first[0x12], second[0x12], major, minor;
    short sum;
} Header;
_Static_assert(sizeof(Header) == 0x34, "DatSaveHeader");

static volatile int active, close_now, writes; /* writes: this screen may be writing */
int hyb_save_active(void) { return active; }
void hyb_save_abort(void) /* HOME: the screen is closed first, a write that runs is finished */
{
    close_now = 1;
    int ms = 0;
    for (; active && ms < (writes ? 5000 : 1000); ms += 10)
        sceKernelDelayThread(10 * 1000);
    if (ms)
        hyb_log("HOME: waited %d ms for the save screen\n", ms);
}

/* The picture under the screen: one navy page (the colour of the game's window cover). The firmware draws its part with the frame
   buffer the GE has, so the list sets it too. */
static unsigned __attribute__((aligned(64))) list_words[32];
static void page_begin(unsigned page)
{
    static const struct { short x, y, z; } full[2] __attribute__((aligned(16))) = { { 0, 0, 0 }, { 480, 272, 0 } };
    unsigned *p = (unsigned *)((unsigned)list_words | 0x40000000u), n = 0, at = (unsigned)full & 0x0fffffff;
    p[n++] = 0x9c000000 | page;                          /* frame buffer */
    p[n++] = 0x9d000000 | STRIDE;
    p[n++] = 0xd2000003;                                 /* 8888 */
    p[n++] = 0x15000000, p[n++] = 0x16000000 | 271 << 10 | 479; /* region */
    p[n++] = 0xd4000000, p[n++] = 0xd5000000 | 271 << 10 | 479; /* scissor */
    p[n++] = 0xe8000000, p[n++] = 0xe9000000;            /* write masks */
    p[n++] = 0xd3000301;                                 /* clear mode: colour and alpha */
    p[n++] = 0x1e000000;                                 /* no texture */
    p[n++] = 0x55000000 | (NAVY & 0xffffff), p[n++] = 0x580000ff; /* material: the colour without vertex colours */
    p[n++] = 0x17000000;                                 /* lighting off */
    p[n++] = 0x12000000 | 1 << 23 | 2 << 7;              /* 2D, 16 bit positions */
    p[n++] = 0x10000000 | (at >> 8 & 0x0f0000), p[n++] = 0x01000000 | (at & 0xffffff);
    p[n++] = 0x04000000 | 6 << 16 | 2;                   /* a rectangle */
    p[n++] = 0xd3000000;
    p[n++] = 0x0f000000, p[n++] = 0x0c000000;            /* finish, end */
    sceKernelDcacheWritebackRange(full, sizeof full);
    int id = sceGeListEnQueue(list_words, NULL, -1, NULL);
    if (id >= 0)
        sceGeListSync(id, 0);
}
/* At once, inside the blank: with NEXTFRAME the change came a picture later, and the page still on the screen was cleared and drawn again
   under the beam (PSP, 28 Dec 2026: no title bar, the top of the list cut off). */
static void page_show(unsigned page)
{
    sceDisplayWaitVblankStart();
    sceDisplaySetFrameBuf((void *)(0x04000000u + page), STRIDE, PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_IMMEDIATE);
}

/* While the old saves are copied the firmware shows nothing: two lines and a bar, drawn by the CPU (the page is cleared, the GE idle) */
extern const unsigned char msx[]; /* pspdebug's 8x8 letters */
static int import_at, import_all;
static void import_text(unsigned *v, int y, int scale, const char *t)
{
    for (int x = (480 - (int)strlen(t) * 8 * scale) / 2; *t; t++, x += 8 * scale)
        for (int i = 0; i < 64 * scale * scale; i++) {
            int px = i % (8 * scale), py = i / (8 * scale);
            if (msx[(unsigned char)*t * 8 + py / scale] & 128 >> px / scale)
                v[(y + py) * STRIDE + x + px] = 0xffffffff;
        }
}
static void import_page(unsigned page)
{
    unsigned *v = (unsigned *)(0x44000000u + page);
    char t[64];
    snprintf(t, sizeof t, "Copying old saves  %d / %d", import_at, import_all);
    import_text(v, 104, 2, t);
    import_text(v, 164, 1, "Only this once. Please do not switch off.");
    for (int y = 136; y < 144; y++)
        for (int x = 0; x < 320; x++)
            v[y * STRIDE + 80 + x] = x < 320 * import_at / import_all ? 0xffffe36f : 0xff632a10;
}

/* the firmware's screens have the same life: started, updated each picture, shut down */
typedef struct { int (*status)(void); void (*update)(int), (*stop)(void); } Screen;
static void save_stop(void) { sceUtilitySavedataShutdownStart(); }
static const Screen save_screen = { sceUtilitySavedataGetStatus, sceUtilitySavedataUpdate, save_stop },
                    message_screen = { sceUtilityMsgDialogGetStatus, sceUtilityMsgDialogUpdate, sceUtilityMsgDialogShutdownStart };

static int alive; /* given up while the firmware still had it: its memory must stay */
static int no_screen; /* the firmware did not start it (memory) or never showed it: the game's window is used instead */
/* runs until the screen is gone; the firmware's result: 0 done, 1 cancelled, else an error */
static int run(const Screen *screen, int rc, volatile int *result, volatile int *abort)
{
    static unsigned page;
    int seen = 0, stopping = 0;
    if (rc < 0) {
        hyb_log("save screen: start failed %08x\n", rc);
        no_screen = 1;
        return rc;
    }
    unsigned idle = sceKernelGetSystemTimeLow(), wakes = hyb_wakes;
    for (;;) {
        if (wakes != hyb_wakes) /* a sleep is no waiting time */
            wakes = hyb_wakes, idle = sceKernelGetSystemTimeLow();
        page_begin(page);
        if (import_all)
            import_page(page);
        int s = screen->status();
        if (s == PSP_UTILITY_DIALOG_VISIBLE) {
            seen = 1;
            if (close_now)
                *abort = 1, screen == &message_screen ? (void)sceUtilityMsgDialogAbort() : (void)0;
            screen->update(1);
            idle = sceKernelGetSystemTimeLow();
        } else if (s == PSP_UTILITY_DIALOG_QUIT) {
            if (!stopping++)
                screen->stop();
        } else if (s == PSP_UTILITY_DIALOG_FINISHED || (s == PSP_UTILITY_DIALOG_NONE && (seen || stopping)))
            break;
        else if (s < 0 || sceKernelGetSystemTimeLow() - idle > 20000000) {
            hyb_log("save screen: status %08x, given up\n", s);
            no_screen = 1, alive = 1;
            return s < 0 ? s : -1;
        }
        page_show(page);
        page ^= PAGE;
    }
    /* FINISHED is told once; until NONE the next screen is refused (80110001) */
    for (int i = 0; i < 120 && screen->status() != PSP_UTILITY_DIALOG_NONE; i++)
        sceDisplayWaitVblankStart();
    return *result;
}
static unsigned sum(const unsigned char *p, int n) /* in the log: a load must give what the save wrote */
{
    unsigned a = 1, b = 0;
    while (n-- > 0) a += *p++, b += a;
    return b << 16 ^ a;
}

static int asked_pad(int number, int other)
{
    int v = other;
    return sceUtilityGetSystemParamInt(number, &v) < 0 ? other : v;
}
static void common(pspUtilityDialogCommon *b, unsigned size)
{
    b->size = size;
    b->language = asked_pad(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, PSP_SYSTEMPARAM_LANGUAGE_ENGLISH);
    b->buttonSwap = PSP_UTILITY_ACCEPT_CROSS; /* the game's own confirm button */
    /* between the music (mixer 0x18, reader 0x1c) and the game (0x20): the usual 0x10-0x13 can hold the mixer up while a save is written */
    b->graphicsThread = 0x1d, b->accessThread = 0x1f, b->fontThread = 0x1e, b->soundThread = 0x1d;
}
static void message(const char *text)
{
    static pspUtilityMsgDialogParams m;
    static volatile int none;
    memset(&m, 0, sizeof m);
    common(&m.base, sizeof m);
    m.mode = PSP_UTILITY_MSGDIALOG_MODE_TEXT;
    m.options = PSP_UTILITY_MSGDIALOG_OPTION_TEXT;
    snprintf(m.message, sizeof m.message, "%s", text);
    int r = run(&message_screen, sceUtilityMsgDialogInitStart(&m), &m.base.result, &none);
    hyb_log("save screen: message shown %08x\n", r);
}

/* The game's letters are 80 xx, ASCII + 60h; others (Japanese names) are left out */
static int name_part(char *out, const unsigned char *in)
{
    int n = 0;
    for (int i = 0; i + 1 < 0x12 && in[i]; i += 2)
        if (in[i] == 0x80 && in[i + 1] >= 0x80 && in[i + 1] < 0xdf)
            out[n++] = in[i + 1] - 0x60;
    out[n] = 0;
    return n;
}

static void describe(PspUtilitySavedataSFOParam *sfo, const unsigned char *image, int answer)
{
    static const char *const when[] = { "Late Night", "Early Morning", "Morning", "Lunchtime", "Afternoon", "After School", "Evening", "Late Night", "Dark Hour" } /* CalendarTime */;
    static const char *const hard[] = { "Normal", "Easy", "Hard" };
    Header h;
    memcpy(&h, image + 4, sizeof h);
    const char *place = hyb_mc_place(h.major, h.minor);
    unsigned minutes = h.frames / 1800;
    char family[10], given[10] = "Aigis"; /* The Answer has no name in its header, its hero is always the same */
    int f = answer ? 0 : name_part(family, h.first), g = answer ? 5 : name_part(given, h.second);
    snprintf(sfo->title, sizeof sfo->title, "Persona 3 FES");
    snprintf(sfo->savedataTitle, sizeof sfo->savedataTitle, "%d/%d %s  Lv %d%s", clndGetMonthFromDaysSinceApr5(h.days),
             clndGetDayOfMonthFromDaysSinceApr5(h.days), (unsigned)h.time < 9 ? when[h.time] : "", h.level, h.cycle ? "  New Game+" : "");
    snprintf(sfo->detail, sizeof sfo->detail, "%s%s%s%s%s\n%s%s%s, play time %u:%02u", g ? given : "", f && g ? " " : "",
             f ? family : "", f || g ? ", " : "", answer ? "The Answer" : "The Journey", place ? place : "",
             place && *place ? "\n" : "", h.difficulty < 3 ? hard[h.difficulty] : "", minutes / 60, minutes % 60);
}

static void *icon_read(unsigned *size) /* ICON0.PNG out of our own EBOOT: no file more to install */
{
    char path[320];
    unsigned head[10];
    void *p = NULL;
    *size = 0;
    snprintf(path, sizeof path, "%sEBOOT.PBP", hyb_base_dir());
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return NULL;
    if (sceIoRead(fd, head, sizeof head) == sizeof head && head[0] == 0x50425000 && head[4] > head[3] && head[4] - head[3] <= 512 * 1024 &&
        (p = hyb_heap_take(64, head[4] - head[3]))) {
        *size = head[4] - head[3];
        if (sceIoLseek32(fd, head[3], PSP_SEEK_SET) != (int)head[3] || sceIoRead(fd, p, *size) != (int)*size)
            free(p), p = NULL, *size = 0;
    }
    sceIoClose(fd);
    return p;
}

#ifdef HYB_BTLTEST /* PC runs have no hands for the firmware's screen: <game dir>/hybsave.txt "SLOT" saves and loads there without it;
   "SLOT m": only saves there, a load uses the game's window */
static int auto_slot(int *old_load)
{
    char path[320], t[8] = "";
    int v = -1;
    snprintf(path, sizeof path, "%shybsave.txt", hyb_base_dir());
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return -1;
    sceIoRead(fd, t, sizeof t - 1);
    sceIoClose(fd);
    *old_load = strchr(t, 'm') != NULL;
    return sscanf(t, "%d", &v) == 1 ? v : -1;
}
#endif

/* size 0: a load. dataBuf has room for IMAGE bytes (datBuildSaveImage makes its buffer of this size too) */
static void fill(SceUtilitySavedataParam *d, int mode, int answer, int slot, unsigned char *image, int size, void *icon, unsigned icon_size)
{
    memset(d, 0, sizeof *d);
    common(&d->base, sizeof *d);
    d->mode = mode;
    d->overwrite = 1;
    snprintf(d->gameName, sizeof d->gameName, SAVE_NAME "%c", answer ? 'A' : 'J');
    snprintf(d->saveName, sizeof d->saveName, "%02d", slot);
    snprintf(d->fileName, sizeof d->fileName, "DATA.BIN");
    memcpy(d->key, "P3FES-PSP-HYBRID", 16);
    d->dataBuf = image;
    d->dataBufSize = IMAGE;
    d->dataSize = size ? size : IMAGE;
    if (!size)
        return;
    describe(&d->sfoParam, image, answer);
    d->sfoParam.parentalLevel = 1;
    d->icon0FileData.buf = icon, d->icon0FileData.bufSize = d->icon0FileData.size = icon_size;
}

/* The firmware closes its screen when the PSP goes to sleep (result 2). 1: it did, and the PSP is awake and reads the card again */
static int slept(unsigned sleeps)
{
    for (int i = 0; i < 50 && sleeps == hyb_sleeps; i++)
        sceKernelDelayThread(10 * 1000);
    if (sleeps == hyb_sleeps)
        return 0;
    for (int i = 0; i < 1000 && (int)(hyb_wakes - hyb_sleeps) < 0 && !close_now; i++) /* the clock stands still in the sleep */
        sceKernelDelayThread(10 * 1000);
    for (int i = 0; i < 60 && !close_now; i++) {
        char path[320];
        snprintf(path, sizeof path, "%sEBOOT.PBP", hyb_base_dir());
        SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
        if (fd >= 0) {
            sceIoClose(fd);
            return 1;
        }
        sceKernelDelayThread(100 * 1000);
    }
    return 0;
}

/* The saves of the game's own window (mc0, READ ONLY) as saves of this screen, slot N to slot N. Each is copied once: import.txt in the game folder
   has a 1 for every slot that was looked after ("J" slots, then "A" slots), so a copy deleted in the XMB stays deleted, and behind that
   the time and the sum of each. A slot with a 1 whose content changed later was saved in the game's window again (an older program, or no
   memory for this screen): it is copied too, into a free slot. The time alone proves nothing: it follows the PSP's time zone and copies.
   The oldest goes first, then the list opens on the newest. Screen idle, renderer idle. */
typedef struct { unsigned when, sum; } Seen;
static int save_there(char *path, int size, int device, const char *base, int kind, int slot)
{
    SceIoStat st;
    snprintf(path, size, "%.*s:/PSP/SAVEDATA/" SAVE_NAME "%c%02d", device, base, kind ? 'A' : 'J', slot);
    return sceIoGetstat(path, &st) >= 0;
}
static void old_path(char *out, int size, int kind, int slot)
{
    const char *g = kind ? "G" : "";
    snprintf(out, size, "%smc0/BASLUS-21621Save%s%d/BASLUS-21621Save%s%d", hyb_base_dir(), g, slot, g, slot);
}
static int image_good(const unsigned char *image, int size)
{
    unsigned type;
    if (size <= 4 + (int)sizeof(Header) || size >= IMAGE)
        return 0;
    memcpy(&type, image, 4);
    return type == 3 && datVerifySaveImage(type, image + 4, size - 4);
}
static unsigned long long when_of(const SceIoStat *st)
{
    const ScePspDateTime *t = &st->sce_st_mtime;
    return ((((t->year * 13ull + t->month) * 32 + t->day) * 24 + t->hour) * 60 + t->minute) * 60 + t->second;
}
/* The saves of builds up to 70 (P3HYB000J.., only read) under the present name, the oldest first, never onto one that is there.
   names.txt in the game folder: all were looked after, so a copy deleted in the XMB stays deleted. */
static void names_old(SceUtilitySavedataParam *d, void *icon, unsigned icon_size)
{
    enum { ALL = 2 * SLOTS };
    static struct { unsigned long long when; unsigned char id; } todo[ALL];
    char path[320], mark[320];
    SceIoStat st;
    int count = 0, copied = 0, failed = 0;
    const char *base = hyb_base_dir(), *colon = strchr(base, ':');
    int device = colon ? (int)(colon - base) : 3;
    if (!colon)
        base = "ms0";
    snprintf(mark, sizeof mark, "%snames.txt", hyb_base_dir());
    if (sceIoGetstat(mark, &st) >= 0)
        return;
    for (int id = 0; id < ALL; id++) {
        snprintf(path, sizeof path, "%.*s:/PSP/SAVEDATA/" SAVE_NAME_70 "%c%02d/DATA.BIN", device, base, id / SLOTS ? 'A' : 'J', id % SLOTS);
        if (sceIoGetstat(path, &st) < 0)
            continue;
        if (save_there(path, sizeof path, device, base, id / SLOTS, id % SLOTS))
            continue;
        unsigned long long when = when_of(&st);
        int at = count++;
        for (; at > 0 && todo[at - 1].when > when; at--)
            todo[at] = todo[at - 1];
        todo[at].when = when, todo[at].id = id;
    }
    unsigned char *image = count ? hyb_heap_take(64, IMAGE) : NULL;
    if (count && !image) {
        hyb_log("save names: no memory\n");
        return;
    }
    for (int i = 0; i < count && !close_now && !no_screen; i++) {
        int kind = todo[i].id / SLOTS, slot = todo[i].id % SLOTS;
        import_at = i + 1, import_all = count;
        fill(d, PSP_UTILITY_SAVEDATA_AUTOLOAD, kind, slot, image, 0, NULL, 0);
        snprintf(d->gameName, sizeof d->gameName, SAVE_NAME_70 "%c", kind ? 'A' : 'J');
        int r = run(&save_screen, sceUtilitySavedataInitStart(d), &d->base.result, &d->abortStatus), size = d->dataSize;
        if (r != 0 || !image_good(image, size)) {
            hyb_log("save names: %c%02d not read, result %08x, %d bytes\n", kind ? 'A' : 'J', slot, r, size);
            failed += r != 0; /* a damaged one is not tried again */
            continue;
        }
        unsigned was = sum(image, size);
        fill(d, PSP_UTILITY_SAVEDATA_AUTOSAVE, kind, slot, image, size, icon, icon_size);
        r = run(&save_screen, sceUtilitySavedataInitStart(d), &d->base.result, &d->abortStatus);
        hyb_log("save names: %c%02d result %08x, %d bytes sum %08x\n", kind ? 'A' : 'J', slot, r, size, was);
        if (r != 0) { /* the card is full or the like */
            failed++;
            break;
        }
        copied++;
    }
    import_all = 0;
    if (!alive)
        free(image);
    if (count)
        hyb_log("save names: %d of %d copied\n", copied, count);
    if (!failed && !close_now && !no_screen) {
        SceUID fd = sceIoOpen(mark, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
        if (fd >= 0)
            sceIoClose(fd);
    } else if (failed && !close_now && !no_screen)
        message("Some old saves could not be copied.\nThey are still on the card.");
}
static void import_old(SceUtilitySavedataParam *d, void *icon, unsigned icon_size)
{
    enum { ALL = 2 * SLOTS };
    static struct { unsigned long long when; unsigned char id; } todo[ALL];
    static struct { char mark[ALL]; Seen seen[ALL]; } file; /* an older import.txt ends behind the marks */
    char *mark = file.mark, path[320], mark_path[320];
    int count = 0, copied = 0, failed = 0, changed = 0, no_slot = 0;
    memset(&file, 0, sizeof file), memset(mark, '0', ALL);
    snprintf(mark_path, sizeof mark_path, "%simport.txt", hyb_base_dir());
    SceUID fd = sceIoOpen(mark_path, PSP_O_RDONLY, 0);
    if (fd >= 0) {
        int n = sceIoRead(fd, &file, sizeof file);
        if (n != (int)sizeof file)
            memset(file.seen, 0, sizeof file.seen);
        if (n < ALL)
            memset(mark, '0', ALL);
        sceIoClose(fd);
    }
    for (int id = 0; id < ALL; id++) {
        SceIoStat st;
        old_path(path, sizeof path, id / SLOTS, id % SLOTS);
        if (sceIoGetstat(path, &st) < 0)
            continue;
        unsigned long long when = when_of(&st);
        if (mark[id] == '1' && (file.seen[id].when == (unsigned)when || !file.seen[id].when)) {
            if (!file.seen[id].when)
                file.seen[id].when = (unsigned)when, changed = 1;
            continue;
        }
        int at = count++;
        for (; at > 0 && todo[at - 1].when > when; at--)
            todo[at] = todo[at - 1];
        todo[at].when = when, todo[at].id = id;
    }
    if (!count && !changed)
        return;
    unsigned t0 = sceKernelGetSystemTimeLow();
    unsigned char *image = count ? hyb_heap_take(64, IMAGE) : NULL;
    if (count && !image) {
        hyb_log("save import: no memory\n");
        return;
    }
    const char *base = hyb_base_dir(), *colon = strchr(base, ':');
    int device = colon ? (int)(colon - base) : 3;
    if (!colon)
        base = "ms0";
    for (int i = 0; i < count && !close_now; i++) {
        int id = todo[i].id, kind = id / SLOTS, slot = id % SLOTS, size = -1, again = mark[id] == '1', there = !again && save_there(path, sizeof path, device, base, kind, slot);
        if (there)
            hyb_log("save import: %s is there already, left alone\n", path);
        old_path(path, sizeof path, kind, slot);
        fd = sceIoOpen(path, PSP_O_RDONLY, 0);
        if (fd >= 0) {
            size = sceIoRead(fd, image, IMAGE);
            sceIoClose(fd);
        }
        if (!image_good(image, size)) { /* not marked: looked at again the next time */
            hyb_log("save import: %s not copied, %d bytes, not a good save\n", path, size);
            failed++;
            continue;
        }
        Seen now = { (unsigned)todo[i].when, sum(image, size) };
        if (there || (again && now.sum == file.seen[id].sum)) { /* the same save with another time */
            mark[id] = '1', file.seen[id] = now, changed = 1;
            continue;
        }
        if (again) {
            for (slot = 0; slot < SLOTS && save_there(path, sizeof path, device, base, kind, slot); slot++) {}
            hyb_log("save import: %c%02d was saved again in the game's window, copied to slot %d\n", kind ? 'A' : 'J', id % SLOTS, slot);
            if (slot == SLOTS) { /* looked at again the next time */
                no_slot++;
                continue;
            }
        }
        fill(d, PSP_UTILITY_SAVEDATA_AUTOSAVE, kind, slot, image, size, icon, icon_size);
        import_at = i + 1, import_all = count;
        int r = run(&save_screen, sceUtilitySavedataInitStart(d), &d->base.result, &d->abortStatus);
        hyb_log("save import: slot %c%02d result %08x, %d bytes sum %08x\n", kind ? 'A' : 'J', slot, r, size, sum(image, size));
        if (r != 0) { /* the card is full or the like: the others would fail too */
            failed++;
            break;
        }
        mark[id] = '1', file.seen[id] = now, copied++, changed = 1;
    }
    import_all = 0;
    if (!alive)
        free(image);
    if (changed && (fd = sceIoOpen(mark_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777)) >= 0) {
        sceIoWrite(fd, &file, sizeof file);
        sceIoClose(fd);
    }
    hyb_log("save import: %d copied, %d not, %u ms\n", copied, failed, (sceKernelGetSystemTimeLow() - t0) / 1000);
    if (no_slot && !close_now && !no_screen)
        message("A newer save of the game's own window\nfinds no free slot in this list.\nIt is still in the game's folder.");
    if (failed && copied + changed && !close_now && !no_screen)
        message("Some old saves could not be copied.\nThey are still in the game's folder.");
}

/* mcUpdateProcTask, first step. -1: use the game's own window; 0: left without a save or load; 1: done */
static void choice_load(void)
{
    static int asked;
    char path[320];
    SceIoStat st;
    if (asked++)
        return;
    snprintf(path, sizeof path, "%soldsave.txt", hyb_base_dir());
    if (sceIoGetstat(path, &st) >= 0)
        p4_native_save = 0;
    hyb_log("save screen: the %s\n", p4_native_save ? "PSP's" : "game's");
}

int hyb_save_window(int save)
{
    static char names[SLOTS + 1][20];
    choice_load();
    if (!p4_native_save || close_now || datGetFlag(FLAG_ALT_SAVE_ID))
        return -1;
#ifdef HYB_BTLTEST
    int old_load = 0, slot = auto_slot(&old_load);
    if (!save && old_load)
        return -1;
#endif
    int answer = datGetScenarioMode() != 0, size = IMAGE, done = -1;
    unsigned icon_size = 0;
    unsigned char *image = NULL;
    void *icon = NULL;
    SceUtilitySavedataParam *d = hyb_heap_take(64, sizeof *d);
    PspGeContext *ge = hyb_heap_take(64, sizeof *ge);
    PspUtilitySavedataListSaveNewData fresh;
    if (save) {
        image = datBuildSaveImage(3, &size);
    } else
        image = hyb_heap_take(64, IMAGE);
    icon = icon_read(&icon_size);
    if (!d || !ge || !image || size <= 0 || size > IMAGE) {
        hyb_log("save screen: no memory, the game's window instead\n");
        goto out;
    }
    active = 1;
    if (p4_video_renderer_begin() < 0) {
        hyb_log("save screen: the GE did not drain, the game's window instead\n");
        goto out;
    }
    void *display = NULL;
    int stride = 0, format = 0;
    sceDisplayGetFrameBuf(&display, &stride, &format, PSP_DISPLAY_SETBUF_IMMEDIATE);
    int kept = sceGeSaveContext(ge);
    for (int i = 0; i < SLOTS; i++)
        snprintf(names[i], sizeof names[i], "%02d", i);
    names[SLOTS][0] = 0;
    no_screen = alive = 0;
    writes = 1; /* the import */
    names_old(d, icon, icon_size);
    if (!no_screen)
        import_old(d, icon, icon_size);

    while (!no_screen) { /* again after a load whose image is not good */
        fill(d, save ? PSP_UTILITY_SAVEDATA_LISTSAVE : PSP_UTILITY_SAVEDATA_LISTLOAD, answer, 0, image, save ? size : 0, icon, icon_size);
        d->focus = PSP_UTILITY_SAVEDATA_FOCUS_LATEST;
        d->saveNameList = names;
        if (save) {
            memset(&fresh, 0, sizeof fresh);
            fresh.title = "New Save";
            d->newData = &fresh;
        }
#ifdef HYB_BTLTEST
        if (slot >= 0) {
            d->mode = save ? PSP_UTILITY_SAVEDATA_AUTOSAVE : PSP_UTILITY_SAVEDATA_AUTOLOAD;
            snprintf(d->saveName, sizeof d->saveName, "%02d", slot);
        }
#endif
        writes = save;
        unsigned t0 = sceKernelGetSystemTimeLow(), sleeps = hyb_sleeps, mixed = p4_audio_blocks;
        int r = run(&save_screen, sceUtilitySavedataInitStart(d), &d->base.result, &d->abortStatus);
        /* fewer mixed than the time asks for: the music stood still (86 a second); a sleep counts too */
        hyb_log("save screen: %u of %u sound blocks mixed\n", p4_audio_blocks - mixed, (sceKernelGetSystemTimeLow() - t0) / 11610);
        hyb_log("save screen: %s %s%s result %08x, %u bytes sum %08x, %u ms, kernel free %u\n", save ? "save" : "load", d->gameName, d->saveName, r,
                (unsigned)d->dataSize, r ? 0 : sum(image, d->dataSize), (sceKernelGetSystemTimeLow() - t0) / 1000, sceKernelTotalFreeMemSize());
        done = 0;
        if (r == 2 && !no_screen && !close_now && slept(sleeps)) {
            hyb_log("save screen: opened again after the sleep\n");
            continue;
        }
        if (r != 0)
            break;
        if (save) {
            done = 1;
            break;
        }
        /* as mcStepLoadOperation, H_MEMCARD_RESULT_DONE */
        unsigned type;
        int unused, got = d->dataSize;
        hyb_mc_free(datBuildSaveImage(3, &unused));
        memcpy(&type, image, 4);
        if (got > 4 && got <= IMAGE && datVerifySaveImage(type, image + 4, got - 4)) {
            datApplySaveImage(type, image + 4, got - 4);
            hyb_mc_loaded();
            done = 1;
            break;
        }
        hyb_log("save screen: the image is not good\n");
#ifdef HYB_BTLTEST
        if (slot >= 0)
            break;
#endif
        if (close_now)
            break;
        message("This save is damaged and cannot be loaded.\nChoose another one.");
    }

    if (no_screen && done <= 0 && !close_now) {
        hyb_log("save screen: the game's window instead\n");
        done = -1;
    }
    /* the game must not see the button that closed the screen */
    SceCtrlData pad;
    for (int i = 0; i < 60 && sceCtrlPeekBufferPositive(&pad, 1) > 0 && (pad.Buttons & 0xf3f9); i++)
        sceDisplayWaitVblankStart();
    if (kept >= 0)
        sceGeRestoreContext(ge);
    if (display && stride > 0 && format == PSP_DISPLAY_PIXEL_FORMAT_8888) {
        unsigned *v = (unsigned *)((unsigned)display | 0x44000000u);
        for (int i = 0; i < stride * 272; i++)
            v[i] = NAVY;
        sceDisplaySetFrameBuf(display, stride, format, PSP_DISPLAY_SETBUF_NEXTFRAME);
    }
    p4_video_renderer_end();
out:
    if (alive) { /* lost, but nobody writes into memory of the game */
        hyb_log("save screen: its memory is kept\n");
        active = 0;
        return done;
    }
    if (save) {
        if (image) hyb_mc_free(image);
    } else
        free(image);
    free(icon), free(ge), free(d);
    active = 0;
    return done;
}
