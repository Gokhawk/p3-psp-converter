# Licences and origins

## Our own code

Copyright (C) 2026 Gokhawk. Free software: you can redistribute it and/or modify it under the terms of the GNU General Public License
as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version. It comes WITHOUT
ANY WARRANTY. The full text is in `LICENSE`.

Additional permission under section 7 of the GNU GPL, version 3: you may combine this code with the code and data of the user's own copy of
Persona 3 FES, with the output of p3fes-decomp and with the PSP system libraries, and convey the combination without the GPL
applying to those other parts. This gives no rights to Persona 3 FES, its code, data, name or pictures, which belong to their owners: a program or
game folder made with this converter contains the game, it is for your own use, do not share it.

This does not cover the folder `third_party/persona4-psp/`: it stays under the MIT licence, with our changes to it (Copyright (c) 2026 Gokhawk).
Files elsewhere that name persona4-psp contain parts of it: those parts keep its MIT notice.

## In this package

| Part | Origin | Licence |
| --- | --- | --- |
| `third_party/persona4-psp/`, `port/hyb_crash.c`, `port/hyb_movie*`, parts of `port/hyb_kernel.c`, `tools/link.py` and other files that name it | [persona4-psp](https://github.com/dreikk91/persona4-psp), changed for this port; it includes fixes from its fork [persona4-portable](https://github.com/MeMeNT0xMoRii/persona4-portable) | MIT for the persona4-psp parts, Copyright (c) 2026 Persona 4 for PSP contributors, `third_party/persona4-psp/LICENSE`; our changes inside `third_party/persona4-psp/` are MIT too |
| `tools/atracdenc_wav.cpp` | the interface of [atracdenc](https://github.com/dcherednik/atracdenc) by Daniil Cherednik | LGPL 2.1, `licenses/LGPL-2.1.txt` |
| `port/hyb_trig.c` | the arithmetic of fdlibm | Copyright (C) 1993 by Sun Microsystems, Inc., the notice is in the file |
| `p3_fn_starts.txt` | function addresses found by an analysis with [PS2RC](https://github.com/SandstoneDev/PS2RC) | addresses only, no code of PS2RC |
| `tools/psmf.py` | our own code; the PSMF layout was worked out from files made by the muxer of [PS2RC](https://github.com/SandstoneDev/PS2RC) and from its documentation | GPL 3.0 or later, no code of PS2RC |
| `P3-Converter.exe` | `tools/launcher/`, our own code, built with GCC and mingw-w64 | their runtime parts: GCC Runtime Library Exception, mingw-w64 runtime licence, `licenses/MinGW-w64-runtime.txt` |
| everything else | this project | GPL 3.0 or later, `LICENSE`, with the permission above |

The MIT licence of persona4-psp covers its contributors' own work, not Persona 4. Its files were compared with the public
decompilations of both games before the release. Three files with arithmetic modelled on routines of another game in the series
(`effect_math.h`, `particle_psp.h`, `particle_animated.h`), a task loop in `prof.h` and a sine/cosine helper in `ptank.h` were removed.

`patches.txt` holds our changes to the decompiled source as positions, checksums and our own text; it does not quote the source.
`rebase_table.tsv`, `bind_syms.txt` and `auto_protos.txt` hold addresses, names and declarations needed to build it. `prof/` holds
branch counters of our own test runs. No file of the game, nothing converted from it and no finished program is included.

## Downloaded by the converter from the projects' own pages, not included

| Project | Used for | Licence |
| --- | --- | --- |
| [p3fes-decomp](https://github.com/Megami-Decomps/p3fes-decomp) | the game's decompiled source | CC0 1.0 for the project's own work |
| [PSPDEV / PSPSDK](https://github.com/pspdev/pspdev) (for Windows: the build by persona4-psp) | compiler and libraries | GPL, BSD and others, see the project |
| [atracdenc and libgha](https://github.com/dcherednik/atracdenc) | menu music | LGPL 2.1 |
| [FFmpeg](https://ffmpeg.org/) (Windows build by gyan.dev) | movies and sound | GPL |
| [w64devkit](https://github.com/skeeto/w64devkit) by Chris Wellons | host compiler on Windows | see the project |
| [Python](https://www.python.org/) (portable build by Astral) | runs the converter on Windows | PSF and others |
| [PPSSPP](https://github.com/hrydgard/ppsspp) by Henrik Rydgård and contributors | prepares the character models | GPL 2 or later |
