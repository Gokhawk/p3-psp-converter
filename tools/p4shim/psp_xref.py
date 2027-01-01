"""P3 stand-in for persona4-psp tools/psp_xref.py: the helpers psp_reasm.py imports, over p3fes-decomp's files.
s16 / MEM / JUMP_REG_SAFE are persona4-psp's (MIT)."""
import re
from pathlib import Path
from psp_data_census import DECOMP, FUNC

MEM = {0x14, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E,
       0x31, 0x36, 0x37, 0x39, 0x3E, 0x3F}
JUMP_REG_SAFE = {0x21, 0x2D, 0x25}  # addu, daddu, or: a base register keeps its hi through indexing
SYMBOL = re.compile(r"^\s*(\S+)\s*=\s*0x([0-9A-Fa-f]+)\s*;", re.M)
STUB = re.compile(r'INCLUDE_ASM\("[^"]*",\s*([A-Za-z_0-9]+)\)')
MARK = re.compile(r"//\s*FUN_([0-9A-Fa-f]{8})")


def s16(v):
    return v - 0x10000 if v & 0x8000 else v


def symbol_addresses():
    names = {}
    for f in sorted((DECOMP / 'config').glob('symbol*.txt'), key=lambda p: p.as_posix()):
        for n, a in SYMBOL.findall(f.read_text(encoding='utf-8', errors='replace')):
            names.setdefault(n, int(a, 16))
    names.update((n, int(a, 16)) for n, a in FUNC.findall((DECOMP / 'config' / 'symbol_addrs.txt').read_text(encoding='utf-8', errors='replace')))
    return names


def sdk_functions():
    """Sony's libraries (p3fes-decomp src/sce markers and symbols named sce*/Sif*): never reassembled, HLE'd natively."""
    out = {}
    for p in sorted((DECOMP / 'src' / 'sce').rglob('*.c'), key=lambda p: p.as_posix()):
        for a in MARK.findall(p.read_text(errors='replace')):
            out[int(a, 16)] = 'src/sce'
    for n, a in symbol_addresses().items():
        if re.match(r'(sce|Sif|_sce|isce|Gs[A-Z]|SifRpc|_Sif)', n) and a < 0x5A1D80:
            out.setdefault(a, n)
    # p3fes-decomp files the C runtime (newlib: malloc, printf, memcpy, __sbrk ...) under src/sce/libmc2.c and
    # src/libc_core.c: 0x51F690 (exit) up to the Sony libraries at 0x528AE0 is plain C, reassembled like the game
    return {a: n for a, n in out.items() if not MW_RUNTIME[0] <= a < MW_RUNTIME[1]}


MW_RUNTIME = (0x51F690, 0x528AE0)


def stub_address(name, names):
    m = re.search(r'([0-9A-Fa-f]{8})$', name)
    return int(m[1], 16) if m else names.get(name)


def sources():
    stubs, c_funcs = {}, {}
    for p in sorted((DECOMP / 'src').rglob('*.c'), key=lambda p: p.as_posix()):
        rel = p.relative_to(DECOMP / 'src').as_posix()
        top = rel.split('/')[0] if '/' in rel else 'root'
        text = p.read_text(encoding='utf-8', errors='replace')
        for n in STUB.findall(text):
            stubs[n] = top
        for a in MARK.findall(text):
            c_funcs[int(a, 16)] = top
    names = symbol_addresses()
    stub_addr = {stub_address(n, names): top for n, top in stubs.items()}
    stub_addr.pop(None, None)
    return stubs, stub_addr, {a: top for a, top in c_funcs.items() if a not in stub_addr}
