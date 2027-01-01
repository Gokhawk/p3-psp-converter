"""layout.py: the hybrid build's memory layout (one place; tools import it, the C side gets hyb_layout.h from make_data.py).

Retail [START, END) moves to [START + K, END + K) on the PSP: retail data + bss (the image), then the game's own heap
(SetupHeap(0x9ACC80, -1): it ends where the main stack began, 0x1F60000; docs/p3fes_ref/01_kimlik_elf_bellek.md).
K is 64 KB aligned, so reassembled code only moves the hi half (lui) of a data address (persona4-psp's rule).
Native code, its data and the PSP heap live outside: code below START + K, PSP heap above END + K (64 MB mode ends near
0x0BB00000 on hardware, persona4-psp port/main.c). Raise or lower K in steps of 0x10000 when the link says so.
"""
BASE = 0x100000                 # retail load address
START = 0x5A1D80                # first data byte (VU1 microcode band, then data); code ends at 0x5A1D80
END_DATA = 0x9ACC80             # end of the file image (data + bss as zeros, filesz == memsz)
END = END_DATA                  # the game's heap is the PSP heap (retail malloc/free/realloc -> newlib, tools/link.py
                                # ALLOCATOR, as persona4-psp does); retail SetupHeap(0x9ACC80, -1) ran to 0x1F60000
K = 0x08C60000                  # image at 0x09201D80 .. 0x0960CC80; 10 MB below for code, the PSP heap above
assert K & 0xFFFF == 0
CODE = [(0x100000, 0x5A1D80)]
KERNEL_PATCH = (0x77F568, 0x780B48)   # libkernel's kernel-patch payloads inside the data band: never run on the PSP
GP = 0x7D2CF0
