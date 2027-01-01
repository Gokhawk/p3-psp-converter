"""P3 stand-in for persona4-psp tools/psp_data_census.py: the names psp_reasm.py imports, with P3FES values."""
import struct, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from layout import BASE, START, END_DATA, END

ROOT = Path(__file__).resolve().parent.parent.parent          # work/hybrid
DECOMP = ROOT.parent.parent / 'refs' / 'p3fes-decomp'
ELF = ROOT.parent.parent / 'disc' / 'SLUS_216.21'
CODE = [(0x100000, START)]
DATA = [(START, END_DATA)]
NEAR = 8
import re
FUNC = re.compile(r"^\s*(\S+)\s*=\s*0x([0-9A-Fa-f]+);.*type:func", re.M)


def inside(ranges, v):
    return any(a <= v < b for a, b in ranges)


def load():
    elf = ELF.read_bytes()
    phoff = struct.unpack_from('<I', elf, 28)[0]
    phnum = struct.unpack_from('<H', elf, 44)[0]
    load_ = [struct.unpack_from('<8I', elf, phoff + i * 32) for i in range(phnum)]
    seg = next(p for p in load_ if p[0] == 1 and p[2] == BASE)
    return elf[seg[1]:seg[1] + seg[4]], load_, {}


def is_string(image, v):
    o = v - BASE
    text = lambda c: 32 <= c < 127 or c in (9, 10, 13) or c >= 0x80
    if image[o - 1]:
        return False
    n = high = 0
    while n < 400 and text(image[o + n]):
        high += image[o + n] >= 0x80
        n += 1
    if n < 4 or image[o + n] or high % 2:
        return False
    return high * 2 <= n or image[o] >= 0x81
