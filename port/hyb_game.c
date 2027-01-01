/* hyb_game.c: game functions whose PS2 body is hardware work with a plain meaning on the PSP. Each replaces the
   decomp's C of the same name (tools/link.py weakens the game's copy). */
#include <string.h>

/* h_sndcom.c tmxCopyViaScratchpad: copies size bytes (whole quadwords) from source to destination through the
   scratchpad, 16 KB at a time, with DMA channels 9 (to SPR) and 8 (from SPR). */
void tmxCopyViaScratchpad(void *destination, const void *source, unsigned size)
{
    memmove(destination, source, size & ~15u);
}

void hyb_log(const char *fmt, ...);

/* Debug census: every 5 s the running kwln tasks by name (sRunningTaskHead retail 0x7ce07c, KwlnTask.next at 0x40) */
#include <pspkernel.h>
#include <stdio.h>
#include <malloc.h>
#include "hyb_layout.h"
static int task_census_main(SceSize size, void *arg)
{
    for (;;) {
        sceKernelDelayThread(5000000);
        char line[1024];
        int n = 0, count = 0;
        const unsigned char *t = *(const unsigned char *const *)HYB_P(0x7ce07c);
        while (t && count < 400 && n < (int)sizeof line - 32) {
            if (count < 20) /* hyb_log lines are short: the rest only counted */
                n += snprintf(line + n, sizeof line - n, "%.24s ", (const char *)t);
            t = *(const unsigned char *const *)(t + 0x40);
            count++;
        }
        line[n] = 0;
        const int *op = *(const int *const *)HYB_P(0x7ce388);  /* sOpRoot: OpRootWork.mode at +4 */
        hyb_log("tasks %d op mode %d: %s\n", count, op ? op[1] : -1, line);
#ifdef HYB_TASKS /* PC test builds: every task with its state, flags and the first words of its work data */
        for (t = *(const unsigned char *const *)HYB_P(0x7ce07c), count = 0; t && count < 400; count++) {
            const unsigned *w = *(const unsigned *const *)(t + 0x3c);
            hyb_log("task %d %.24s sf %x timer %u work %x %x %x %x\n", count, (const char *)t, *(const unsigned *)(t + 0x1c),
                    *(const unsigned *)(t + 0x28), w ? w[0] : 0, w ? w[1] : 0, w ? w[2] : 0, w ? w[3] : 0);
            t = *(const unsigned char *const *)(t + 0x40);
        }
#endif
        void hyb_clock(void);
        hyb_clock();
        void hyb_snd_census(char *line, unsigned size);
        hyb_snd_census(line, sizeof line);
        hyb_log("%s\n", line);
        {   /* input and message windows: is the game reading the pad, which window is it waiting on */
            extern volatile unsigned hyb_pad_reads, hyb_pad_seen;
            unsigned reads = hyb_pad_reads, seen = hyb_pad_seen;
            hyb_pad_reads = 0, hyb_pad_seen = 0;
            const unsigned char *mm = (const unsigned char *)HYB_P(0x959ec0); /* gItfMesManager */
            n = snprintf(line, sizeof line, "pad reads %u buttons %04x; windows %d:", reads, seen, *(const int *)mm);
            for (int i = 0; i < 0x40 && n < (int)sizeof line - 40; i++) {
                const unsigned char *o = *(const unsigned char *const *)(mm + 0x20 + 0x34 * i + 0xc);
                if (o)
                    n += snprintf(line + n, sizeof line - n, " %d:%x/%d/%d", i, *(const unsigned *)o, (signed char)o[0x34],
                                  *(const short *)(o + 0x3c));
            }
            hyb_log("%s\n", line);
            void hyb_chrdsp_census(char *line, unsigned size);
            hyb_chrdsp_census(line, sizeof line);
            hyb_log("%s\n", line);
        }
        struct mallinfo mi = mallinfo(); /* the one heap (newlib): game, RenderWare and driver */
        unsigned hyb_heap_untaken(void);
        { extern unsigned hyb_glyph_hits, hyb_glyph_back, hyb_glyph_made_n; unsigned hyb_log_commits(void); hyb_log("letters: found %u taken back %u unpacked %u; log writes %u\n", hyb_glyph_hits, hyb_glyph_back, hyb_glyph_made_n, hyb_log_commits()); { extern unsigned hyb_frame_hits, hyb_frame_walks; hyb_log("bone look-ups: kept %u walked %u\n", hyb_frame_hits, hyb_frame_walks); } }
        { /* stamina left / at the start of the day, party ids 1..10 (3 for everybody until build 39: s64 / u16 prototype) */
          unsigned short datGetFatigueCounter(short), datGetOldFatigueCounter(short); char st[128]; int n = 0;
          for (int i = 1; i < 11; i++) n += snprintf(st + n, sizeof st - n, " %u/%u", datGetFatigueCounter(i), datGetOldFatigueCounter(i));
          hyb_log("stamina%s\n", st); }
        hyb_log("heap arena %u KB used %u KB free-in-arena %u KB, not taken %u KB; kernel free %u KB (largest %u KB)\n", mi.arena >> 10,
                mi.uordblks >> 10, mi.fordblks >> 10, hyb_heap_untaken() >> 10, sceKernelTotalFreeMemSize() >> 10, sceKernelMaxFreeMemSize() >> 10);
        { unsigned hyb_heap_largest(unsigned *), gap, most = hyb_heap_largest(&gap); /* one large request: a hole of the arena or the gap */
          extern unsigned hyb_pool_used, hyb_pool_peak, hyb_pool_over, hyb_pool_small; unsigned hyb_pool_room(void);
          hyb_log("heap one block: arena %u KB, gap to the high region %u KB; caches' block used %u KB (most %u) free %u KB, went to malloc %u, small refused %u\n", most >> 10, gap >> 10,
                  hyb_pool_used >> 10, hyb_pool_peak >> 10, hyb_pool_room() >> 10, hyb_pool_over, hyb_pool_small); }
        { extern unsigned hyb_cache_refused, hyb_hi_used, hyb_hi_peak, hyb_hi_spilled; unsigned hyb_hi_free(unsigned *), most, holes = hyb_hi_free(&most);
          hyb_log("heap high: used %u KB (most %u), holes %u KB (largest %u), did not fit %u; caches refused %u\n", hyb_hi_used >> 10, hyb_hi_peak >> 10, holes >> 10, most >> 10, hyb_hi_spilled, hyb_cache_refused); }
    }
    return 0;
}
__attribute__((constructor)) static void task_census_start(void)
{
    SceUID id = sceKernelCreateThread("hybtasks", task_census_main, 0x70, 0x2000, PSP_THREAD_ATTR_USER, 0);
    if (id >= 0)
        sceKernelStartThread(id, 0, 0);
}

/* the last node of the live sprite list, NULL = not known (patches.txt, h_cutin.c) */
void *hyb_sprite_tail;

/* A save made by a build before 40 holds stamina 3 of 3 for all ten party ids (the s64 / u16 fault in btlRollPartyFatigue; the game's
 * own lowest value is 10). It stays until the next morning, so a save inside Tartarus tires everybody after 2 or 3 battles: roll
 * today's values again when such a save is loaded. The save file itself is not written. */
void hyb_save_repair_stamina(void)
{
    unsigned short datGetOldFatigueCounter(short), datGetPhysicalCondition(short);
    void datSetPhysicalCondition(short, unsigned short), btlRollPartyFatigue(void);
    for (int i = 1; i < 11; i++)
        if (datGetOldFatigueCounter(i) != 3)
            return;
    for (int i = 2; i < 11; i++)
        if (datGetPhysicalCondition(i) == 3) /* PHYSICAL_CONDITION_TIRED, through the fault; the hero's can be the story's */
            datSetPhysicalCondition(i, 0);
    btlRollPartyFatigue();
    hyb_log("stamina: an old save with 3 of 3 for everybody, today's values rolled again\n");
}
