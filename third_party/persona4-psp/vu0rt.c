/* VU0 state and the helpers psp_vu0.py's output calls, for the hybrid build.
   Pieces of persona4-psp port/rwmath.c and port/main.c (MIT, see LICENSE in this folder), cut down: no VFPU path,
   no profile table yet. */
#include "vu0.h"

/* p4vu, p4_vu0_profile, p4_vu0_site and p4_particle_matrix now come from the retargeted rwmath.c (port_p3/). */

/* The statement is skipped; each one is reported once through hyb_log (the hybrid runtime provides it). */
void hyb_log(const char *fmt, ...);
void p4_ee_asm_trap(const char *file, int line)
{
    static const char *seen[64];
    static int seen_line[64], count;
    int i;
    for (i = 0; i < count; i++)
        if (seen_line[i] == line && seen[i] == file)
            return;
    hyb_log("skipped asm %s:%d\n", file, line);
    if (count < 64) { seen[count] = file; seen_line[count++] = line; }
}
