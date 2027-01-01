/* hyb_movie.c: the game's movies (Sofdec on the PS2) from <NAME>.p4v (H.264 packets) + <NAME>.wav (IMA ADPCM), made by
   tools/make_movies.py. After persona4-psp port/video.c, video_nal.S and video_game.c (MIT, third_party/persona4-psp/LICENSE):
   the P4V1 file, the MPEG library fed with whole access units (no PSMF, no ring buffer), its buffers in the volatile block,
   the low block for the library, SAS released first, the watched thread, the path for PPSSPP without a firmware.
   Ours: the sound (hyb_wav.h) in a ring, late pictures left out, fades, the staff roll's text.
   The call blocks the game thread until the movie is over. */
#include <pspkernel.h>
#include <pspsysmem.h>
#include <pspmodulemgr.h>
#include <pspsuspend.h>
#include <pspctrl.h>
#include <pspaudio.h>
#include <pspdisplay.h>
#include <pspdmac.h>
#include <pspmpeg.h>
#include <pspmpegbase.h>
#include <psppower.h>
#include <psputility.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include "hyb_layout.h"
#include "hyb_wav.h"

void hyb_log(const char *fmt, ...);
const char *hyb_base_dir(void);
unsigned hyb_press_buttons(void); /* hyb_ee.c: scripted presses of the PC tests, 0 on the PSP */
int p4_video_renderer_begin(void);
void p4_video_renderer_end(void);
int p4_audio_suspend_for_video(void);
void *hyb_heap_take(unsigned align, size_t n); /* hyb_heap.c */
int p4_audio_resume_after_video(void);

enum { STRIDE = 512, PIC_BYTES = 512 * 272 * 4, MAX_PACKET = 256 * 1024, DDR_BYTES = 2 * 1024 * 1024, WORK_MAX = 0x10000 + 4096, SETS_MAX = 2048,
       BLOCK_FRAMES = 1024, BLOCKS = 24, RATE = 44100, WATCH_US = 5000000, LOW_HOLE = 256 * 1024 };
#define ERR_LOADED 0x80111102u
#define ERR_LOADED_AV 0x80110f02u
#define ERR_DECODE_FATAL 0x80628002u

typedef struct { /* the head of a .p4v; then SPS, PPS, and for every picture: bytes, 90 kHz time, the access unit (4-byte lengths) */
    char magic[4];
    unsigned version, width, height, fps_num, fps_den, frames, max_packet, sps_size, pps_size, rate, channels, samples, reserved[3];
} Head;
typedef struct { void *sps; int sps_size; void *pps; int pps_size; int prefix; void *data; int size; int mode; } Nal;
extern int sceMpegGetAvcNalAu(SceMpeg *, Nal *, SceMpegAu *); /* hyb_movie_nal.S */
typedef struct { const void *source; void *target; const void *next; int size; } HleBlock;
/* the library's workspace for an access unit is larger than pspsdk's record */
static union { SceMpegAu au; unsigned char raw[64]; } au __attribute__((aligned(64)));

/* persona4-psp b1402: sceMpegInit hung when the MPEG library was loaded above 0x0A000000. A low block taken before the
   heap is claimed (libcglue calls this weak hook first) is freed just before the library loads, and taken again after. */
static SceUID low_hole = -1;
static void low_hole_take(void)
{
    if (low_hole < 0)
        low_hole = sceKernelAllocPartitionMemory(2, "hyb_me_low", PSP_SMEM_Low, LOW_HOLE, NULL);
}
void pthread_init(void);
void __libpthreadglue_init(void)
{
    low_hole_take();
    pthread_init();
}

typedef struct {
    char path[256];          /* without the extension */
    unsigned skip;           /* buttons that end the movie */
    int fade_in;             /* pictures */
    int fade_out_at, fade_out; /* picture, pictures; fade_out 0: none */
    unsigned fade_colour;    /* what the fade-out ends on */
    int staff;               /* a staff roll: its text goes over the pictures */
} Request;
static Request rq;
static volatile int abort_play, active, progress;
static int me_dead, audio_dead;
/* Sleep in a movie: the open files and the Media Engine's state are gone when the PSP wakes. play() ends with ASLEEP and starts again at
   the last key picture (at most a second back). */
enum { ASLEEP = 3 };
extern volatile unsigned hyb_sleeps, hyb_wakes; /* hyb_main.c power callback */
static struct { unsigned picture; int offset; } key; /* where to start; the offset of its record in the .p4v, 0: the beginning */

static unsigned now_us(void) { return sceKernelGetSystemTimeLow(); }

/* ---- files ---- */
static int read_all(SceUID fd, void *to, unsigned n)
{
    for (unsigned done = 0; done < n;) {
        int r = sceIoRead(fd, (char *)to + done, n - done);
        if (r <= 0) return -1;
        done += r;
    }
    return 0;
}

/* ---- the sound: the player decodes ahead into a ring, a thread hands the blocks to the DAC. What the DAC has played is the
   movie's clock (persona4-psp movie_time) ---- */
static struct {
    short *ring;
    volatile unsigned made, given; /* blocks */
    volatile unsigned submitted, end_wall, dry;
    unsigned told; /* the last answer of movie_us */
    volatile int go, quit, last;   /* last: no more blocks will come */
    int channel, on;
    HybWav wav;
} snd;
static int sound_main(SceSize size, void *arg)
{
    int was_dry = 1;
    while (!snd.quit) {
        if (!snd.go || snd.given == snd.made) {
            if (snd.go && snd.last) break;
            if (snd.go && !was_dry) snd.dry++;
            was_dry = 1;
            sceKernelDelayThread(1000);
            continue;
        }
        was_dry = 0;
        if (sceAudioOutputPannedBlocking(snd.channel, PSP_AUDIO_VOLUME_MAX, PSP_AUDIO_VOLUME_MAX, snd.ring + snd.given % BLOCKS * BLOCK_FRAMES * 2) < 0) break;
        snd.submitted += BLOCK_FRAMES;
        snd.given = snd.given + 1;
    }
    while (!snd.quit && sceAudioGetChannelRestLen(snd.channel) > 0) sceKernelDelayThread(1000);
    snd.end_wall = now_us() | 1;
    return 0;
}
static void sound_fill(int most)
{
    while (snd.on && !snd.last && most-- > 0 && snd.made - snd.given < BLOCKS - 2) { /* two of them may still be with the DAC */
        short *b = snd.ring + snd.made % BLOCKS * BLOCK_FRAMES * 2;
        int n = hyb_wav_read(&snd.wav, b, BLOCK_FRAMES);
        if (n < BLOCK_FRAMES) {
            memset(b + 2 * (n > 0 ? n : 0), 0, (BLOCK_FRAMES - (n > 0 ? n : 0)) * 4);
            snd.last = 1;
        }
        if (n <= 0) return;
        sceKernelDcacheWritebackRange(b, BLOCK_FRAMES * 4);
        snd.made = snd.made + 1;
    }
}
static unsigned started; /* the first picture */
static unsigned movie_us(void)
{
    unsigned us, given;
    int rest;
    if (!snd.on)
        return now_us() - started;
    if (snd.end_wall)
        us = (unsigned)((unsigned long long)snd.submitted * 1000000 / RATE) + (now_us() - snd.end_wall);
    else {
        do {
            given = snd.submitted;
            rest = sceAudioGetChannelRestLen(snd.channel);
        } while (given != snd.submitted);
        us = rest < 0 || (unsigned)rest > given ? 0 : (unsigned)((unsigned long long)(given - rest) * 1000000 / RATE);
    }
    if ((int)(us - snd.told) > 0) snd.told = us; /* never back: the counter and the DAC's rest change one after the other */
    return snd.told;
}

/* ---- pictures ---- */
/* towards a colour; keep 0..256, 256 = the picture */
static void fade(unsigned *pic, unsigned keep, unsigned colour)
{
    unsigned char lut[3][256];
    if (keep > 256) keep = 256;
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < 256; i++)
            lut[c][i] = (i * keep + (colour >> 8 * c & 255) * (256 - keep)) >> 8;
    for (int y = 0; y < 272; y++) {
        unsigned *p = pic + y * STRIDE;
        for (int x = 0; x < 480; x++)
            p[x] = lut[0][p[x] & 255] | lut[1][p[x] >> 8 & 255] << 8 | lut[2][p[x] >> 16 & 255] << 16;
    }
}
static void show(void *pic, unsigned n)
{
    void *to = (void *)(0x04000000u + (n & 1) * PIC_BYTES);
    /* DMA, not a CPU copy: PPSSPP only sees the VRAM writes it is told about */
    sceKernelDcacheWritebackInvalidateRange(pic, PIC_BYTES);
    if (sceDmacMemcpy(to, pic, PIC_BYTES) < 0)
        memcpy((void *)((unsigned)to | 0x40000000u), pic, PIC_BYTES);
    sceDisplayWaitVblankStart();
    sceDisplaySetFrameBuf(to, STRIDE, PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_IMMEDIATE);
}

/* ---- the staff roll's text over its movie. The game scrolls it while the movie runs; here the movie blocks the game, so the
   text comes as one long picture (<NAME>.stf, tools/make_staff.py). Without the file: the movie, then the game's own scroll. */
typedef struct { unsigned rows, frames; const unsigned *pal, *at, *ptr; const unsigned char *alpha, *data; } Text;
static int text_over; /* the text was shown to its end */
static unsigned text_size(const unsigned char *h) /* of the file, from its first 16 bytes; 0: not one */
{
    unsigned v[4];
    memcpy(v, h, 16);
    if (memcmp(h, "STF1", 4) || v[1] > 20000 || v[2] > 20000 || v[3] > 1024 * 1024) return 0;
    return 16 + 1024 + v[2] * 4 + ((v[2] + 3) & ~3u) + (v[1] + 1) * 4 + v[3];
}
static void text_open(Text *t, const unsigned char *f)
{
    const unsigned *v = (const unsigned *)f;
    t->rows = v[1], t->frames = v[2], t->pal = v + 4, t->at = t->pal + 256;
    t->alpha = (const unsigned char *)(t->at + t->frames);
    t->ptr = (const unsigned *)(t->alpha + ((t->frames + 3) & ~3u));
    t->data = (const unsigned char *)(t->ptr + t->rows + 1);
}
static void text_row(const Text *t, int row, const unsigned *pal, unsigned *line, int *lo, int *hi)
{
    if (row < 0 || row >= (int)t->rows) return;
    const unsigned char *p = t->data + t->ptr[row], *end = t->data + t->ptr[row + 1];
    while (p < end) {
        int x = p[0] | p[1] << 8, n = p[2] | p[3] << 8;
        p += 4;
        if (x + n > 480) return;
        if (x < *lo) *lo = x;
        if (x + n > *hi) *hi = x + n;
        for (int i = 0; i < n; i++) line[x + i] += pal[p[i]];
        p += n + (n & 1);
    }
}
static void text_draw(const Text *t, unsigned *pic, unsigned frame)
{
    static unsigned line[480], near_pal[256], far_pal[256]; /* the two strip rows a screen row lies between */
    if (frame >= t->frames) return;
    unsigned part = t->at[frame] & 255, a = t->alpha[frame] + 1;
    int first = (int)(t->at[frame] >> 8) - 272;
    unsigned wf = part * a >> 8, wn = (256 - part) * a >> 8;
    for (int i = 1; i < 256; i++) {
        unsigned c = t->pal[i], rb = c & 0xff00ff, ag = c >> 8 & 0xff00ff;
        near_pal[i] = (rb * wn >> 8 & 0xff00ff) | (ag * wn & 0xff00ff00);
        far_pal[i] = (rb * wf >> 8 & 0xff00ff) | (ag * wf & 0xff00ff00);
    }
    for (int y = 0; y < 272; y++) {
        int lo = 480, hi = 0;
        text_row(t, first + y, near_pal, line, &lo, &hi);
        text_row(t, first + y + 1, far_pal, line, &lo, &hi);
        unsigned *d = pic + y * STRIDE;
        for (int x = lo; x < hi; x++) {
            unsigned c = line[x], k = 256 - (c >> 24);
            if (!c) continue;
            d[x] = c + ((d[x] & 0xff00ff) * k >> 8 & 0xff00ff) + ((d[x] >> 8 & 0xff) * k & 0xff00);
            line[x] = 0;
        }
    }
}

/* ---- the decoder's input ---- */
static unsigned mpeg_library_at(void) /* 0: PPSSPP's own sceMpeg */
{
    SceUID ids[64];
    int count = 0;
    if (sceKernelGetModuleIdList(ids, sizeof ids, &count) < 0) return 0;
    for (int i = 0; i < count && i < 64; i++) {
        SceKernelModuleInfo info;
        memset(&info, 0, sizeof info), info.size = sizeof info;
        if (sceKernelQueryModuleInfo(ids[i], &info) >= 0 && !strcmp(info.name, "sceMpeg_library")) return info.text_addr;
    }
    return 0;
}
/* PPSSPP without a firmware's modules stubs sceMpegGetAvcNalAu; raw H.264 through the PES copy is decoded (persona4-psp hle_feed) */
static int hle_feed(const Nal *nal)
{
    static const unsigned char code[4] = { 0, 0, 0, 1 };
    static HleBlock b[5];
    unsigned char *d = nal->data;
    int n = 0;
    for (unsigned at = 0, size = nal->size; at < size;) { /* lengths -> start codes, in place */
        unsigned len = size - at < 4 ? 0 : (unsigned)d[at] << 24 | d[at + 1] << 16 | d[at + 2] << 8 | d[at + 3];
        if (!len || len > size - at - 4) return -1;
        memcpy(d + at, code, 4), at += 4 + len;
    }
    if (nal->mode) {
        const void *p[4] = { code, nal->sps, code, nal->pps };
        int s[4] = { 4, nal->sps_size, 4, nal->pps_size };
        for (; n < 4; n++) b[n] = (HleBlock){ p[n], (void *)p[n], b + n + 1, s[n] };
    }
    b[n] = (HleBlock){ d, d, NULL, nal->size };
    return sceMpegBasePESpacketCopy((SceMpegLLI *)b);
}

static unsigned held; /* buttons */
static int ended_by_user(void)
{
    SceCtrlData pad;
    sceCtrlPeekBufferPositive(&pad, 1);
    unsigned b = pad.Buttons | hyb_press_buttons(), pressed = b & ~held;
    held = b;
    return (pressed & rq.skip) || abort_play;
}

/* ---- one movie: 1 played to its end, 2 skipped, ASLEEP, -1 failed ---- */
static int play(void)
{
    static union { SceMpegRingbuffer head; unsigned char room[128]; } ring; /* the library also writes its gp behind the SDK's 44 bytes */
    static unsigned char sets[SETS_MAX] __attribute__((aligned(64)));
    const char *step = "open";
    Head h;
    Text text = { 0 };
    int r = 0, result = -1, codec = -1, base = -1, vol = 0, inited = 0, ring_built = 0, created = 0, decoding = 0, drained = 0, hle = 0;
    unsigned first = key.picture, sleeps = hyb_sleeps, base_us = 0, index = first, shown = 0, dropped = 0, drop_run = 0, decode_us = 0, worst_us = 0, power = 0, t0 = now_us();
    SceUID fd = -1, wfd = -1, thread = -1;
    SceMpeg mpeg = NULL;
    unsigned char *ddr = NULL, *out = NULL, *packet = NULL, *work = NULL, *text_mem = NULL, *own[4] = { 0 };
    void *stage = NULL;
    char path[272];

    memset(&snd, 0, sizeof snd), snd.channel = -1;
    snprintf(path, sizeof path, "%s.p4v", rq.path);
    fd = r = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (r < 0) goto done;
    step = "header";
    if (read_all(fd, &h, sizeof h) < 0 || memcmp(h.magic, "P4V1", 4) || h.version != 1 || h.width != 480 || h.height != 272 || !h.frames ||
        !h.fps_num || !h.fps_den || !h.max_packet || h.max_packet > MAX_PACKET || !h.sps_size || !h.pps_size ||
        h.sps_size > SETS_MAX / 2 || h.pps_size > SETS_MAX / 2 || read_all(fd, sets, h.sps_size + h.pps_size) < 0) goto done;
    base_us = (unsigned)((unsigned long long)first * h.fps_den * 1000000 / h.fps_num);
    if (key.offset && sceIoLseek32(fd, key.offset, PSP_SEEK_SET) < 0) goto done;

    step = "avcodec";
    codec = r = sceUtilityLoadModule(PSP_MODULE_AV_AVCODEC);
    if (r < 0 && (unsigned)r != ERR_LOADED && (unsigned)r != ERR_LOADED_AV) goto done;
    step = "mpegbase";
    if (low_hole >= 0 && sceKernelFreePartitionMemory(low_hole) >= 0) low_hole = -1;
    base = r = sceUtilityLoadModule(PSP_MODULE_AV_MPEGBASE);
    if (r < 0 && (unsigned)r != ERR_LOADED && (unsigned)r != ERR_LOADED_AV) goto done;
    hyb_log("movie: codec %08x mpegbase %08x, library at %08x, kernel free %d KB (largest %d)\n", codec, base, mpeg_library_at(),
            (int)sceKernelTotalFreeMemSize() / 1024, (int)sceKernelMaxFreeMemSize() / 1024);
    progress++;
    step = "init";
    if ((r = sceMpegInit()) < 0) goto done;
    inited = 1, progress++;

    step = "memory";
    int work_size = sceMpegQueryMemSize(4), vsize = 0;
    void *block = NULL;
    if (work_size <= 0) goto done;
    if (sceKernelVolatileMemTryLock(0, &block, &vsize) >= 0) vol = 1;
    if (vol && !((unsigned)block & 0x3fffff) && work_size <= WORK_MAX && vsize >= DDR_BYTES + 3 * PIC_BYTES + MAX_PACKET + WORK_MAX)
        ddr = block, out = ddr + DDR_BYTES, packet = out + 3 * PIC_BYTES, work = packet + MAX_PACKET;
    else {
        ddr = own[0] = memalign(4 * 1024 * 1024, DDR_BYTES), out = own[1] = hyb_heap_take(64, 3 * PIC_BYTES);
        packet = own[2] = hyb_heap_take(64, MAX_PACKET), work = own[3] = hyb_heap_take(64, work_size);
        if (!ddr || !out || !packet || !work) goto done;
    }
    if (rq.staff) {
        unsigned char head[16];
        unsigned n = 0;
        snprintf(path, sizeof path, "%s.stf", rq.path);
        SceUID t = sceIoOpen(path, PSP_O_RDONLY, 0);
        if (t >= 0 && !read_all(t, head, 16) && (n = text_size(head)) && (text_mem = hyb_heap_take(64, n)) &&
            sceIoLseek32(t, 0, PSP_SEEK_SET) == 0 && !read_all(t, text_mem, n)) text_open(&text, text_mem);
        if (t >= 0) sceIoClose(t);
        hyb_log("movie: staff roll text %u rows, %u pictures, %u bytes\n", text.rows, text.frames, n);
    }

    step = "create";
    memset(&ring, 0, sizeof ring);
    if ((r = sceMpegRingbufferConstruct(&ring.head, 0, NULL, 0, NULL, NULL)) < 0) goto done; /* packets do not go through it */
    ring_built = 1;
    if ((r = sceMpegCreate(&mpeg, work, work_size, &ring.head, STRIDE, 4, (int)ddr)) < 0) goto done;
    created = 1, progress++;
    memset(&au, 0xff, sizeof au);
    if ((r = sceMpegInitAu(&mpeg, ddr + 0x10000, &au.au)) < 0) goto done;
    SceMpegAvcMode mode = { -1, SCE_MPEG_AVC_FORMAT_8888 };
    if ((r = sceMpegAvcDecodeMode(&mpeg, &mode)) < 0) goto done;

    snprintf(path, sizeof path, "%s.wav", rq.path);
    wfd = sceIoOpen(path, PSP_O_RDONLY, 0);
    stage = hyb_heap_take(64, HYB_WAV_STAGE + BLOCKS * BLOCK_FRAMES * 4);
    if (wfd >= 0 && stage && !hyb_wav_open(&snd.wav, wfd, stage) && snd.wav.rate == RATE) {
        if (first) hyb_wav_skip(&snd.wav, (unsigned)((unsigned long long)first * h.fps_den * RATE / h.fps_num));
        snd.ring = (short *)((char *)stage + HYB_WAV_STAGE);
        snd.channel = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, BLOCK_FRAMES, PSP_AUDIO_FORMAT_STEREO);
        if (snd.channel >= 0) {
            thread = sceKernelCreateThread("hyb_movie_audio", sound_main, 0x10, 0x4000, PSP_THREAD_ATTR_USER, NULL);
            snd.on = thread >= 0 && sceKernelStartThread(thread, 0, NULL) >= 0;
        }
    }
    hyb_log("movie: %u pictures, sound %s (file %08x, channel %d)\n", h.frames, snd.on ? "on" : "off", wfd, snd.channel);
    sound_fill(BLOCKS);

    held = ~0u, ended_by_user(); /* a button held down from before does not count */
    for (unsigned packets = first; packets <= h.frames; packets++) {
        void *pic[4] = { out, out + PIC_BYTES, out + 2 * PIC_BYTES, out };
        unsigned record[2] = { 0, 0 };
        SceInt32 got = 0;
        step = "read";
        if (hyb_sleeps != sleeps) { result = ASLEEP; goto done; }
        int offset = sceIoLseek32(fd, 0, PSP_SEEK_CUR);
        if (packets < h.frames && (read_all(fd, record, 8) < 0 || !record[0] || record[0] > h.max_packet || read_all(fd, packet, record[0]) < 0)) {
            if (hyb_sleeps != sleeps) result = ASLEEP;
            goto done;
        }
        if (packets < h.frames && (packet[4] & 31) == 5) key.picture = packets, key.offset = offset;
        sound_fill(4);
        sceKernelDcacheWritebackInvalidateAll();
        unsigned t = now_us();
        if (packets < h.frames) {
            Nal nal = { sets, h.sps_size, sets + h.sps_size, h.pps_size, 4, packet, record[0], packets != first ? 0 : 3 };
            step = "access unit";
            if ((r = hle ? hle_feed(&nal) : sceMpegGetAvcNalAu(&mpeg, &nal, &au.au)) < 0) goto done;
            step = "decode", decoding = 1;
            r = sceMpegAvcDecode(&mpeg, &au.au, STRIDE, pic, &got);
            if (packets == first && (unsigned)r == ERR_DECODE_FATAL && !mpeg_library_at()) {
                hle = 1;
                if ((r = hle_feed(&nal)) >= 0) r = sceMpegAvcDecode(&mpeg, &au.au, STRIDE, pic, &got);
            }
        } else {
            step = "last pictures";
            r = sceMpegAvcDecodeStop(&mpeg, STRIDE, pic, &got);
            drained = r >= 0;
        }
        t = now_us() - t, decode_us += t;
        if (t > worst_us) worst_us = t;
        progress++;
        if (r < 0 || got < 0 || got > 3) goto done;
        if (got && !snd.go) started = now_us(), snd.go = 1;
        for (int k = 0; k < got; k++) {
            unsigned due = (unsigned)((unsigned long long)index * h.fps_den * 1000000 / h.fps_num) - base_us, at;
            int n = ++index;
            if (ended_by_user()) { result = 2; goto done; }
            if (now_us() - power > 1000000) scePowerTick(PSP_POWER_TICK_ALL), power = now_us();
            while ((int)(due - (at = movie_us())) > 0) {
                sound_fill(2);
                if (ended_by_user()) { result = 2; goto done; }
                int wait = due - at;
                sceKernelDelayThread(wait > 2000 ? 2000 : wait);
                progress++;
            }
            int over = rq.fade_out > 0 && n >= rq.fade_out_at + rq.fade_out; /* the original ends here */
            if (over) { result = 1; goto done; }
            if ((int)(at - due) > 66000 && drop_run < 4) { dropped++, drop_run++; continue; }
            drop_run = 0;
            if (text.frames) text_draw(&text, pic[k], n - 1);
            if (n < rq.fade_in) fade(pic[k], n * 256 / rq.fade_in, 0);
            if (rq.fade_out > 0 && n > rq.fade_out_at) fade(pic[k], 256 - (n - rq.fade_out_at) * 256 / rq.fade_out, rq.fade_colour);
            show(pic[k], shown++);
        }
    }
    snd.go = 1; /* also when no picture came */
    /* the last picture stays for its time, and the sound plays to its end */
    unsigned length = (unsigned)((unsigned long long)index * h.fps_den * 1000000 / h.fps_num) - base_us;
    while ((snd.on && !snd.end_wall) || (int)(length - movie_us()) > 0) {
        if (ended_by_user()) break;
        sound_fill(2);
        sceKernelDelayThread(2000);
        progress++;
    }
    result = 1;
done:
    snd.quit = 1;
    if (thread >= 0) {
        if (snd.on) sceKernelWaitThreadEnd(thread, NULL);
        sceKernelDeleteThread(thread);
    }
    if (snd.channel >= 0) {
        for (int i = 0; i < 40 && sceAudioGetChannelRestLen(snd.channel) > 0; i++) sceKernelDelayThread(5000);
        sceAudioChRelease(snd.channel);
    }
    progress++;
    if (created) {
        if (decoding && !drained) {
            void *pic[4] = { out, out + PIC_BYTES, out + 2 * PIC_BYTES, out };
            SceInt32 got = 0;
            sceMpegAvcDecodeStop(&mpeg, STRIDE, pic, &got);
        }
        sceMpegDelete(&mpeg);
    }
    if (ring_built) sceMpegRingbufferDestruct(&ring.head);
    if (inited) sceMpegFinish();
    progress++;
    if (base >= 0) sceUtilityUnloadModule(PSP_MODULE_AV_MPEGBASE);
    if (codec >= 0) sceUtilityUnloadModule(PSP_MODULE_AV_AVCODEC);
    low_hole_take();
    /* the buffers stay valid until the MPEG library is gone */
    for (int i = 0; i < 4; i++) free(own[i]);
    free(stage), free(text_mem);
    if (vol) sceKernelVolatileMemUnlock(0);
    text_over = text.frames && result == 1;
    if (wfd >= 0) sceIoClose(wfd);
    if (fd >= 0) sceIoClose(fd);
    hyb_log("movie: %s%s (%08x), shown %u dropped %u of %u, decode %u us (most %u), sound blocks %u ran dry %u, %u ms, buffers %s%s, low block %s\n",
            result == 1 ? "played" : result == 2 ? "skipped" : result == ASLEEP ? "slept at " : "FAILED at ", result < 0 || result == ASLEEP ? step : "", r, shown, dropped, index,
            index > first ? decode_us / (index - first) : 0, worst_us, snd.given, snd.dry, (now_us() - t0) / 1000, own[1] ? "heap" : "volatile",
            hle ? ", emulated library" : "", low_hole >= 0 ? "back" : "LOST");
    return result;
}

/* ---- run it in a watched thread: a Media Engine call that never answers must not freeze the game (persona4-psp b485) */
static volatile int done_flag, done_result;
static int play_main(SceSize size, void *arg)
{
    key.picture = 0, key.offset = 0;
    while ((done_result = play()) == ASLEEP && !abort_play) {
        for (int i = 0; i < 500 && (int)(hyb_wakes - hyb_sleeps) < 0; i++) sceKernelDelayThread(10000), progress++;
        for (int i = 0; i < 100; i++) { /* the card answers a little later than the program */
            char path[272];
            SceIoStat st;
            snprintf(path, sizeof path, "%s.p4v", rq.path);
            if (sceIoGetstat(path, &st) >= 0) break;
            sceKernelDelayThread(50000), progress++;
        }
        hyb_log("movie: on after the sleep, from picture %u\n", key.picture);
    }
    done_flag = 1;
    return 0;
}
static int resume_main(SceSize size, void *arg) { done_result = p4_audio_resume_after_video(); done_flag = 1; return 0; }
static int watched(const char *name, int (*fn)(SceSize, void *)) /* 0: gave up (or no thread) */
{
    done_flag = 0, done_result = -1;
    SceUID t = sceKernelCreateThread(name, fn, sceKernelGetThreadCurrentPriority(), 64 * 1024, PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, NULL);
    if (t < 0 || sceKernelStartThread(t, 0, NULL) < 0) {
        hyb_log("movie: no thread %s (%08x)\n", name, t);
        if (t >= 0) sceKernelDeleteThread(t);
        return 1;
    }
    int last = progress;
    unsigned since = now_us();
    while (!done_flag) {
        sceKernelDelayThread(5000);
        if (progress != last) last = progress, since = now_us();
        else if (now_us() - since > WATCH_US) {
            hyb_log("movie: %s stopped answering, left waiting; the game goes on\n", name);
            return 0;
        }
    }
    sceKernelWaitThreadEnd(t, NULL);
    sceKernelDeleteThread(t);
    return 1;
}

/* HOME during a movie: end it first, so the exit does not find the Media Engine busy */
int hyb_movie_active(void) { return active; }
void hyb_movie_abort(void)
{
    abort_play = 1;
    for (int i = 0; active && !me_dead && i < 200; i++) sceKernelDelayThread(10000);
}

/* h_sfdply.c H_SfdPlay_UpdateTask, once the fade is down. Always over at the return: played, skipped or not there. */
void hyb_movie_play(int id)
{
    typedef struct { short kind, pad; const char *path; int unused8, width, height, loop, unused18, timed_fade;
                     short fade_start, fade_out, fade_in, pad26; } Row; /* gSfdMovieTable */
    const Row *row = (const Row *)HYB_P(0x5d4b70) + id;
    if (id < 0 || id >= 44) { hyb_log("movie %d: not in the table\n", id); return; }
    const char *stem = row->path;
    for (const char *p = row->path; *p; p++) if (*p == '/' || *p == '\\') stem = p + 1;
    char name[40];
    int n = 0;
    for (; stem[n] && stem[n] != '.' && n < (int)sizeof name - 1; n++) name[n] = toupper((unsigned char)stem[n]);
    name[n] = 0;
    SceIoStat st;
    char full[272];
    snprintf(rq.path, sizeof rq.path, "%smovies/%s", hyb_base_dir(), name);
    snprintf(full, sizeof full, "%s.p4v", rq.path);
    int found = sceIoGetstat(full, &st) >= 0;
    if (!found || me_dead) { hyb_log("movie %d %s: %s\n", id, name, found ? "skipped, the Media Engine stopped answering earlier" : "no file, skipped"); return; }
    const unsigned any = PSP_CTRL_CROSS | PSP_CTRL_CIRCLE | PSP_CTRL_SQUARE | PSP_CTRL_TRIANGLE | PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER | PSP_CTRL_START | PSP_CTRL_SELECT;
    rq.skip = id == 1 || id == 35 ? any : id == 32 || id == 33 || id == 42 ? 0 : PSP_CTRL_START; /* retail: staff rolls run */
    rq.staff = id == 32 || id == 33 || id == 42, text_over = 0;
    rq.fade_in = row->fade_in;
    rq.fade_out_at = row->fade_start, rq.fade_out = row->timed_fade ? row->fade_out : 0;
    rq.fade_colour = id == 24 || id == 28 || id == 41 ? 0xffffff : id == 23 || id == 10 || id == 15 ? 0x281f0f : 0;
    hyb_log("movie %d %s: fade in %d, out %d at %d\n", id, name, rq.fade_in, rq.fade_out, rq.fade_out_at);
    active = 1;
    if (p4_video_renderer_begin() < 0) { hyb_log("movie: the GE did not drain, skipped\n"); active = 0; return; }
    void *display = NULL;
    int stride = 0, format = 0;
    sceDisplayGetFrameBuf(&display, &stride, &format, PSP_DISPLAY_SETBUF_IMMEDIATE);
    if (p4_audio_suspend_for_video() < 0)
        hyb_log("movie: the sound could not be released, skipped\n");
    else if (!watched("hyb_movie", play_main))
        me_dead = 1;
    if (!audio_dead && !watched("hyb_movie_resume", resume_main))
        audio_dead = 1;
    if (display && stride > 0) {
        /* the movie used the VRAM: a black page until the game draws (a white one after a movie that ends white) */
        unsigned *v = (unsigned *)((unsigned)display | 0x44000000u);
        unsigned c = format == PSP_DISPLAY_PIXEL_FORMAT_8888 || rq.fade_colour != 0x281f0f ? rq.fade_colour | (rq.fade_colour ? 0xff000000u : 0) : 0;
        for (int i = 0, words = stride * 272 / (format == PSP_DISPLAY_PIXEL_FORMAT_8888 ? 1 : 2); i < words; i++) v[i] = c;
        sceDisplaySetFrameBuf(display, stride, format, PSP_DISPLAY_SETBUF_NEXTFRAME);
    }
    p4_video_renderer_end();
    active = 0;
    if (text_over) { /* the game's own scroll (started just before the movie) is over too; ed_scroll.c ends it like this */
        extern unsigned *gEdScrollWork;
        void kwlnSetClearColor(unsigned char, unsigned char, unsigned char, unsigned char);
        if (gEdScrollWork) gEdScrollWork[0] &= ~1u;
        kwlnSetClearColor(0, 0, 0, 0xff);
    }
}
