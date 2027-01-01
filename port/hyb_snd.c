/* hyb_snd.c: the game's sound on the PSP through persona4-psp's SAS service (third_party/persona4-psp/port_p3/audio.c,
   MIT). The game's own channel logic (decomp h_snd.c) stays; what it drives is replaced at two seams:
   - streams: the ACSSND wrappers 0x54d030..0x54d3a8 (CRI ADX through the IOP on the PS2; meanings from their use in
     h_snd.c and the wrapped ACSSND calls, e.g. 0x54d208 -> ACSSND_SetLpFlg) become handles on audio.c's five streams;
   - effects: H_SndCom_* (h_sndcom.c, Sony Standard Kit banks HD/BD/SQ on the SPU2) become audio.c's banks and cues,
     the same API persona4-psp's audio_game.c gives P4's sdkSnd* layer (P4 and P3 share Atlus' sound design).
   The streams are pre-converted on the PC by tools/audio_prepare.py into <game dir>/SOUND (audio.idx, AUDIO.n, COMSE.*,
   BSE.*); without them every stream reports finished and the game runs silent, as with the stubs before. */
#include <pspkernel.h>
#include <stdio.h>
#include <string.h>
#include "port_p3/audio.h"

void hyb_log(const char *fmt, ...);
const char *hyb_base_dir(void);
const char *hyb_cdvd_directory(void);
const char *hyb_afs_partition(int ptid);

char p4_sound_dir[176];
char p4_save_dir[176];

static int snd_state; /* 0 not tried, 1 running, 2 failed (silent) */
static void hyb_snd_init(void)
{
    if (snd_state)
        return;
    snprintf(p4_sound_dir, sizeof p4_sound_dir, "%sSOUND/", hyb_base_dir());
    SceIoStat st;
    char marker[320];
    snprintf(marker, sizeof marker, "%sNOSOUND", hyb_base_dir());
    if (sceIoGetstat(marker, &st) >= 0) {
        hyb_log("sound off: NOSOUND present\n");
        snd_state = 2;
        return;
    }
    snd_state = p4_audio_init() == 0 ? 1 : 2;
    hyb_log("sound %s (%s)\n", snd_state == 1 ? "on" : "off", p4_sound_dir);
}

/* ---- streams ---- */
enum { HANDLES = 5, STAT_PLAYING = 2, STAT_FINISHED = 3 }; /* h_snd.c: 3 = HSND_PLAYBACK_INACTIVE, 4 = restart */
typedef struct { const void *buffer; int used, fade_frames, paused, loop; } Handle;
static Handle handles[HANDLES]; /* index = audio.c stream; one per channel work buffer (h_snd.c sChannelData0) */
static unsigned starts, misses;

static int stream_of(const void *h)
{
    const Handle *x = h;
    return x >= handles && x < handles + HANDLES ? (int)(x - handles) : -1;
}
static void start_path(void *h, const char *path)
{
    int s = stream_of(h);
    if (s < 0 || !path)
        return;
    starts++;
    if (starts <= 64)
        hyb_log("sound: stream %d start %s\n", s, path);
    if (!p4_audio_play_path(s, path) && snd_state == 1 && misses++ < 64)
        hyb_log("sound: stream %d %s not queued\n", s, path);
}

void func_0054cfe8(void) { hyb_snd_init(); }               /* ADX init (H_Snd_Init) */
unsigned func_0054d080(const void *control) { return 64; }  /* work size: distinct buffers per channel */
void *func_0054d030(const void *control, void *buffer, unsigned size)
{
    hyb_snd_init();
    int free_slot = -1;
    for (int i = 0; i < HANDLES; i++) {
        if (handles[i].buffer == buffer) { /* h_snd.c destroys and recreates a channel's handle on every start */
            handles[i].used = 1;
            return &handles[i];
        }
        if (!handles[i].used && !handles[i].buffer && free_slot < 0)
            free_slot = i;
    }
    if (free_slot < 0)
        for (int i = 0; i < HANDLES; i++)
            if (!handles[i].used) { free_slot = i; break; }
    if (free_slot < 0)
        return 0;
    Handle *x = &handles[free_slot];
    x->buffer = buffer, x->used = 1, x->fade_frames = 0, x->paused = 0;
    return x;
}
void func_0054d060(void *h) /* destroy: stops its stream */
{
    int s = stream_of(h);
    if (s < 0)
        return;
    p4_audio_stop(s, 0);
    handles[s].used = 0; /* the buffer stays: the channel's next create gets the same stream */
}
/* start by file name: "BGM:01.ADX" (audio.c maps to BGM/01.ADX) or a bare name in the directory
   H_Cdvd_StreamOpenHandle selected just before */
void func_0054d0a0(void *h, const char *name)
{
    if (!name)
        return;
    if (!strncmp(name, "BGM:", 4) || strchr(name, '/') || strchr(name, '\\')) {
        start_path(h, name);
        return;
    }
    const char *colon = strchr(name, ':'); /* H_Cdvd_SplitPath keeps the CVM volume: "VOL:EVE_004.ADX" */
    if (colon)
        name = colon + 1;
    char path[256];
    snprintf(path, sizeof path, "%s%s", hyb_cdvd_directory(), name);
    start_path(h, path);
}
void func_0054d0b8(void *h, int ptid, int id) /* AFS partition member (voices): tools/audio_prepare.py key PATH#NNNN */
{
    const char *name = hyb_afs_partition(ptid);
    const char *colon = strchr(name, ':'); /* H_Cdvd_SplitPath keeps the CVM volume: "VOL:V104001.AFS" */
    if (colon)
        name = colon + 1;
    if (!name[0])
        return;
    char path[256];
    snprintf(path, sizeof path, strchr(name, '/') || strchr(name, '\\') ? "%s#%04d" : "SOUND/%s#%04d", name, id);
    start_path(h, path);
}
void func_0054d0d0(void *h, const void *data, unsigned size) /* in-memory ADX */
{
    int s = stream_of(h);
    if (s >= 0 && size >= 24 && size < 16u << 20 && !p4_audio_play_memory(s, data, size) && misses++ < 64)
        hyb_log("sound: memory stream %d (%u bytes) unknown\n", s, size);
}
static unsigned be32(const unsigned char *p) { return (unsigned)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
void func_0054d0e8(void *h, const void *source, int index) /* in-memory ACX member (persona4-psp sdkSndStartSourceStream) */
{
    int s = stream_of(h);
    const unsigned char *p = source;
    if (s < 0 || !p || (unsigned)p < 0x08800000u || (unsigned)p > 0x0c000000u - 8 || index < 0)
        return;
    unsigned count = be32(p + 4);
    if (be32(p) != 0 || count > 10000 || (unsigned)index >= count) {
        if (misses++ < 64)
            hyb_log("sound: memory index %d of %02x%02x%02x%02x%02x%02x%02x%02x: not ACX\n", index, p[0], p[1], p[2], p[3],
                    p[4], p[5], p[6], p[7]);
        return;
    }
    unsigned offset = be32(p + 8 + index * 8), size = be32(p + 12 + index * 8);
    if (offset < 8 + count * 8 || offset > 16u << 20 || size > 16u << 20)
        return;
    if (!p4_audio_play_memory(s, p + offset, size) && misses++ < 64)
        hyb_log("sound: ACX member %d (%u bytes) unknown\n", index, size);
}
void func_0054d100(void *h) /* stop, with the fade time set before */
{
    int s = stream_of(h);
    if (s >= 0)
        p4_audio_stop(s, handles[s].fade_frames > 0 ? (unsigned)handles[s].fade_frames * 1000 / 30 : 0);
}
void func_0054d118(void *h, int pause) { int s = stream_of(h); if (s >= 0) handles[s].paused = pause; }
int func_0054d130(void *h) { int s = stream_of(h); return s >= 0 ? handles[s].paused : 0; }
int func_0054d148(void *h)
{
    int s = stream_of(h);
    return s >= 0 && p4_audio_playing(s) ? STAT_PLAYING : STAT_FINISHED;
}
void func_0054d208(void *h, int loop) { int s = stream_of(h); if (s >= 0) handles[s].loop = loop; } /* SetLpFlg: P4A keeps its own loop */
void func_0054d220(void *h, int frames) { int s = stream_of(h); if (s >= 0) handles[s].fade_frames = frames; }
/* volume, output and per-frame calls the SAS mix does not use */
void func_0054d1a8(void *h, int db10) {}
void func_0054d238(void *h, int v) {}
void func_0054d250(void *h, int v) {}
void func_0054d2b0(void *h, int v) {}
void func_0054d2e0(void *h, int v) {}
void func_0054d328(void *h) {}
void func_0054d3a8(void *h, int v) {}
void func_0054d468(void) {}
void func_0054d4b8(int v) {}
void func_0054d4f0(int v) {}
void func_0054d528(int v) {}
void func_005497b0(int frames) {}

/* ---- effects: sound banks and cues (h_sndcom.c replaced) ---- */
enum { SLOTS = 6, SLOT_IDLE = 0, SLOT_READY = 1, SLOT_LOADING = 2 };
static int slot_state[SLOTS];
static unsigned cues;

void H_SndCom_Init(void)
{
    hyb_snd_init();
    for (int i = 0; i < SLOTS; i++)
        slot_state[i] = SLOT_READY;
}
void H_SndCom_UpdateBankSlots(void)
{
    for (int i = 0; i < SLOTS; i++)
        if (slot_state[i] == SLOT_LOADING && p4_audio_bank_ready(i))
            slot_state[i] = SLOT_READY;
}
void H_SndCom_RequestBankFile(short slot, short file) /* file 1 COMSE, 2 BSE (sSndBankFilePaths) = audio.c's defaults */
{
    if (slot < 0 || slot >= SLOTS || slot_state[slot] != SLOT_READY)
        return;
    if (p4_audio_bank_file(slot, file))
        slot_state[slot] = SLOT_LOADING;
}
void H_SndCom_RequestBankMemory(short slot, short file, void *hd, unsigned hs, void *bd, unsigned bs, void *sq, unsigned ss)
{
    if (slot < 0 || slot >= SLOTS || slot_state[slot] != SLOT_READY)
        return;
    if (p4_audio_bank_memory(slot, hd, hs, bd, bs, sq, ss))
        slot_state[slot] = SLOT_LOADING;
}
unsigned H_SndCom_IsBankSlotReady(short slot) { return slot >= 0 && slot < SLOTS && slot_state[slot] == SLOT_READY; }
void H_SndCom_ReleaseBankSlot(short slot) {} /* audio.c frees a bank when the slot gets the next */
void H_SndCom_StopCue(short slot, short cue) { p4_audio_effect_stop(cue); }
void H_SndCom_PlayCue(short slot, short cue, short set, short sequence)
{
    extern volatile unsigned p4_audio_errors;
    extern volatile unsigned p4_audio_fail[32], p4_audio_fail_n;
    static unsigned last_errors, seen, known[64], known_n;
    if (p4_audio_errors != last_errors && cues < 2000) /* an error since the last cue: name the previous one's neighbourhood */
        hyb_log("sound: errors %u before cue %u\n", p4_audio_errors, cues);
    last_errors = p4_audio_errors;
    for (unsigned n = p4_audio_fail_n; seen != n; seen++) { /* each kind once */
        static const char *const what[] = { "?", "cue not started", "bank not ready", "bad note", "bad sequence", "bank copy failed" };
        unsigned f = p4_audio_fail[seen & 31], i = 0;
        while (i < known_n && known[i] != f)
            i++;
        if (i < known_n || known_n == 64)
            continue;
        known[known_n++] = f;
        hyb_log("sound: %s, slot %u group %u item %u\n", what[f >> 24 < 6 ? f >> 24 : 0], f >> 16 & 255, f >> 8 & 255, f & 255);
    }
    cues++;
    /* The IOP modules take the low byte of both (SKSESQ.IRX 0xe54, MODSESQ.IRX 0x230c). The enemies' cue rows leave their bank
       flag 0x2000 in the sequence number: without this the bosses' own animation sounds were refused. */
    p4_audio_effect(slot, cue, set & 0xff, sequence & 0xff);
}

/* census line (hyb_game.c) */
void hyb_snd_census(char *line, unsigned size)
{
    extern volatile unsigned p4_audio_started, p4_audio_finished, p4_audio_errors, p4_audio_underruns, p4_audio_dropped, p4_audio_held;
    extern volatile int p4_audio_voice_rc;
    extern volatile unsigned p4_audio_voice_busy;
    unsigned p4_audio_heard(void);
    snprintf(line, size, "sound %d: starts %u cues %u; audio started %u finished %u errors %u underruns %u dropped %u; voices refused %u last %08x; playing %x held %u ms",
             snd_state, starts, cues, p4_audio_started, p4_audio_finished, p4_audio_errors, p4_audio_underruns,
             p4_audio_dropped, p4_audio_voice_busy, (unsigned)p4_audio_voice_rc, p4_audio_heard(), p4_audio_held * 512 / 44 /* a grain is 512 samples */);
}
