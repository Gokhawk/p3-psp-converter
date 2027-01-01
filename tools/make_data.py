#!/usr/bin/env python3
"""make_data.py ELF [NATIVE_MAP] [--break N]: the rebased data image hybdata.bin from the player's own executable
(game data: it never leaves this machine). Follows persona4-psp tools/psp_make_data.py (MIT).

Retail [START, END_DATA) -> image; every word of rebase_table.tsv (ptr_census.py) moves: data and string pointers by K,
function pointers to their native address (NATIVE_MAP: "retail_hex native_hex" lines from the link; without it they keep
the retail value and are counted). VU microcode is blanked (only the PS2 reads it).
Since 2026-12-25 the shipped hybdata.bin is made WITHOUT NATIVE_MAP: it is the same for every build, and the EBOOT puts its own
function addresses in at boot (link.py fixups.S, hyb_main.c apply_fixups).
Also writes hybstr.bin (image offsets of the string pointers: the boot check reads a few and expects text) and
build/hyb_layout.h. --break N leaves N string pointers unrebased, to prove the boot check fires.
Run from work/hybrid after ptr_census.py."""
import os, struct, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hostos  # noqa: F401  (\n in text files on Windows)
from layout import BASE, START, END_DATA, END, K, GP

args = sys.argv[1:]
broken = int(args[args.index('--break') + 1]) if '--break' in args else 0
args = [a for i, a in enumerate(args) if a != '--break' and (i == 0 or args[i - 1] != '--break')]
elf = Path(args[0]).read_bytes()
phoff, n = struct.unpack_from('<I', elf, 0x1c)[0], struct.unpack_from('<H', elf, 0x2c)[0]
img = bytearray(END_DATA - BASE)
for i in range(n):
    t, off, va, pa, fs, ms, fl, al = struct.unpack_from('<8I', elf, phoff + 32 * i)
    if t == 1 and va == BASE:
        img[:fs] = elf[off:off + fs]
data = bytearray(img[START - BASE:END_DATA - BASE])
native = {}
if len(args) > 1 and Path(args[1]).exists():
    for line in Path(args[1]).read_text().split('\n'):
        if line.strip():
            a, b = line.split()
            native[int(a, 16)] = int(b, 16)

# VU microcode (same detection as ptr_census.py)
VU_NOP = {0x000002FF, 0x8000033C}
hits = [va for va in range(START, END_DATA, 4) if struct.unpack_from('<I', data, va - START)[0] in VU_NOP]
vu, st, last = [], hits[0], hits[0]
for va in hits[1:]:
    if va - last > 0x400:
        vu.append((st, last + 4)); st = va
    last = va
vu.append((st, last + 4))
vu = [(a, b) for a, b in vu if b - a >= 0x800]
for a, b in vu:
    data[a - START:b - START] = bytes(b - a)

strings, unlinked, moved = [], 0, 0
for line in Path('rebase_table.tsv').read_text().split('\n'):
    if not line.strip():
        continue
    va, v, kind = line.split('\t')
    va, v = int(va, 16), int(v, 16)
    if any(a <= va < b for a, b in vu):
        continue
    assert struct.unpack_from('<I', data, va - START)[0] == v, f'{va:x} is not {v:x}'
    if kind == 'func':
        if v in native:
            struct.pack_into('<I', data, va - START, native[v])
        else:
            unlinked += 1
        continue
    if kind == 'string':
        strings.append(va - START)
        if len(strings) <= broken:
            continue
    struct.pack_into('<I', data, va - START, v + K)
    moved += 1
out = Path(os.environ.get('P3_BUILD', 'build'))
out.mkdir(parents=True, exist_ok=True)
(out / 'hybdata.bin').write_bytes(data)
# the EBOOT holds this sum (hyb_main.c): data of another layout is refused instead of crashing
sum_ = 0x811C9DC5
for w in struct.unpack(f'<{len(data) // 4}I', data):
    sum_ = ((sum_ ^ w) * 0x01000193) & 0xFFFFFFFF
(out / 'hybstr.bin').write_bytes(struct.pack(f'<{len(strings)}I', *strings))
(out / 'hyb_layout.h').write_text(
    '/* made by tools/make_data.py from tools/layout.py: do not edit */\n#pragma once\n'
    f'#define HYB_START 0x{START:08X}u\n#define HYB_END_DATA 0x{END_DATA:08X}u\n#define HYB_END 0x{END:08X}u\n'
    f'#define HYB_K 0x{K:08X}u\n#define HYB_IMAGE (HYB_START + HYB_K)\n#define HYB_IMAGE_FILE_SIZE {len(data)}u\n'
    f'#define HYB_DATA_SUM 0x{sum_:08X}u\n#define HYB_GP (0x{GP:08X}u + HYB_K)\n#define HYB_IMAGE_SIZE (HYB_END - HYB_START)\n#define HYB_IMAGE_SIZE_NUM {END - START}\n#define HYB_P(retail) ((void *)((unsigned)(retail) + HYB_K))\n')
print(f'hybdata.bin {len(data)} bytes ({sum(b - a for a, b in vu) // 1024} KB VU blanked), moved {moved}, '
      f'strings {len(strings)} ({broken} left broken), function pointers without native target {unlinked}, K={K:#x}')
