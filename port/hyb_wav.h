/* hyb_wav.h: a movie's sound, <NAME>.wav: 4-bit IMA ADPCM (RIFF format 0x11) as ffmpeg's adpcm_ima_wav writes it, out as 16-bit stereo.
   A block: per channel its first sample (s16), the step index (u8) and a zero; then for each channel in turn 4 bytes = 8 samples, low
   nibble first. Tables and arithmetic: the IMA's public recommendation of 1992. */
#ifndef HYB_WAV_H
#define HYB_WAV_H
enum { HYB_WAV_BLOCK_MAX = 4096, HYB_WAV_STAGE = 32768 };
typedef struct {
    SceUID fd;
    unsigned rate, channels, align, left;   /* left: bytes of the data chunk not read yet */
    unsigned frames;                        /* not given out yet */
    unsigned char *stage;
    unsigned have, at;                      /* bytes in the stage, the next one */
    short pcm[(HYB_WAV_BLOCK_MAX * 2) + 2]; /* one block, decoded */
    unsigned pcm_n, pcm_at;                 /* frames */
} HybWav;
static int hyb_wav_get(SceUID fd, void *to, unsigned n)
{
    unsigned done = 0;
    while (done < n) {
        int r = sceIoRead(fd, (char *)to + done, n - done);
        if (r <= 0) break;
        done += r;
    }
    return done;
}
/* 0: open. stage: HYB_WAV_STAGE bytes, 64-byte aligned */
static int hyb_wav_open(HybWav *w, SceUID fd, void *stage)
{
    unsigned head[3], chunk[2], samples = 0;
    int known = 0;
    memset(w, 0, sizeof *w);
    w->fd = fd, w->stage = stage;
    if (hyb_wav_get(fd, head, 12) != 12 || memcmp(head, "RIFF", 4) || memcmp(head + 2, "WAVE", 4)) return -1;
    while (hyb_wav_get(fd, chunk, 8) == 8) {
        unsigned skip = chunk[1] + (chunk[1] & 1);
        if (!memcmp(chunk, "data", 4)) {
            if (!known) return -1;
            unsigned per = (w->align - 4 * w->channels) * 2 / w->channels + 1;
            w->left = chunk[1];
            w->frames = chunk[1] / w->align * per;
            if (samples && samples < w->frames) w->frames = samples;
            return 0;
        }
        if (!memcmp(chunk, "fmt ", 4) && chunk[1] >= 20) {
            unsigned short f[10];
            if (hyb_wav_get(fd, f, 20) != 20) return -1;
            skip -= 20;
            w->channels = f[1], w->rate = f[2] | f[3] << 16, w->align = f[6];
            known = f[0] == 0x11 && f[7] == 4 && (f[1] == 1 || f[1] == 2) && f[6] > 4 * f[1] && f[6] <= HYB_WAV_BLOCK_MAX && f[6] % (4 * f[1]) == 0;
            if (!known) return -1;
        } else if (!memcmp(chunk, "fact", 4) && chunk[1] >= 4) {
            if (hyb_wav_get(fd, &samples, 4) != 4) return -1;
            skip -= 4;
        }
        if (skip && sceIoLseek32(fd, skip, PSP_SEEK_CUR) < 0) return -1;
    }
    return -1;
}
static void hyb_wav_block(HybWav *w, const unsigned char *b)
{
    static const signed char turn[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
    static const short steps[89] = {
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
        157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552,
        1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
        12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
    unsigned ch = w->channels, groups = (w->align - 4 * ch) / (4 * ch);
    for (unsigned c = 0; c < ch; c++) {
        int value = (short)(b[4 * c] | b[4 * c + 1] << 8), index = b[4 * c + 2];
        const unsigned char *p = b + 4 * ch + 4 * c;
        short *o = w->pcm + c;
        if (index > 88) index = 88;
        *o = value, o += 2;
        for (unsigned g = 0; g < groups; g++, p += 4 * ch)
            for (int i = 0; i < 8; i++, o += 2) {
                int code = p[i >> 1] >> (i & 1) * 4 & 15, step = steps[index], d = step >> 3;
                if (code & 4) d += step;
                if (code & 2) d += step >> 1;
                if (code & 1) d += step >> 2;
                value += code & 8 ? -d : d;
                value = value > 32767 ? 32767 : value < -32768 ? -32768 : value;
                index += turn[code & 7];
                index = index < 0 ? 0 : index > 88 ? 88 : index;
                *o = value;
            }
    }
    w->pcm_n = groups * 8 + 1, w->pcm_at = 0;
    if (ch == 1)
        for (unsigned i = 0; i < w->pcm_n; i++) w->pcm[2 * i + 1] = w->pcm[2 * i];
}
/* frames written, 0 at the end */
static int hyb_wav_read(HybWav *w, short *to, int frames)
{
    int done = 0;
    while (done < frames && w->frames) {
        if (w->pcm_at == w->pcm_n) {
            if (w->have - w->at < w->align) { /* whole blocks only */
                unsigned n = HYB_WAV_STAGE / w->align * w->align;
                if (n > w->left) n = w->left;
                w->have = hyb_wav_get(w->fd, w->stage, n), w->at = 0, w->left -= n;
                if (w->have < w->align) { w->frames = 0; break; }
            }
            hyb_wav_block(w, w->stage + w->at), w->at += w->align;
        }
        unsigned n = w->pcm_n - w->pcm_at;
        if (n > (unsigned)(frames - done)) n = frames - done;
        if (n > w->frames) n = w->frames;
        memcpy(to + 2 * done, w->pcm + 2 * w->pcm_at, n * 4);
        done += n, w->pcm_at += n, w->frames -= n;
    }
    return done;
}
/* on by so many frames, from the start of the sound */
static void hyb_wav_skip(HybWav *w, unsigned frames)
{
    unsigned per = (w->align - 4 * w->channels) * 2 / w->channels + 1, blocks = frames / per;
    short some[128];
    if (blocks > w->left / w->align) blocks = w->left / w->align;
    if (blocks * per >= w->frames || sceIoLseek32(w->fd, blocks * w->align, PSP_SEEK_CUR) < 0) { w->frames = 0; return; }
    w->left -= blocks * w->align, w->frames -= blocks * per, frames -= blocks * per;
    while (frames) {
        int n = hyb_wav_read(w, some, frames < 64 ? frames : 64);
        if (n <= 0) return;
        frames -= n;
    }
}
#endif
