#!/usr/bin/env python3
"""link.py [LIST]: link the hybrid EBOOT (M2b). After m1.sh (objects in obj/) and ptr_census.py (rebase_table.tsv).
Follows persona4-psp tools/psp_link.py (MIT): retail data symbols at image + K, retail code without C reassembled
(psp_reasm.py), a logging stub for everything still missing, the data image rebuilt with native function addresses.
LIST: the function starts for the reassembly; default p3_fn_starts.txt (the old PS2RC build is not needed any more).
Writes build/: hyb.elf, EBOOT.PBP, hybdata.bin, hybstr.bin, missing.txt, reasm_refused.txt, link_report.txt.
Nothing is copied anywhere else. Run from work/hybrid."""
import json, os, re, shutil, struct, subprocess, sys
from collections import Counter
from pathlib import Path
HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path[:0] = [str(HERE / 'p4shim'), str(ROOT / 'third_party' / 'persona4-psp'), str(HERE)]
import psp_reasm as R
from psp_xref import sources, symbol_addresses, sdk_functions, stub_address
import prof_flags
from hostos import EXE, PYTHON, link_folder, slashes
import fold_switches
from layout import START, END, END_DATA, K, GP

PSPDEV = Path(os.environ.get('P3_PSPDEV') or Path.home() / 'pspdev')
NO_PATHS = f'-ffile-prefix-map={slashes(ROOT)}=.'  # __FILE__ and debug names: the same program in every folder
BIN, SDK = PSPDEV / 'bin', PSPDEV / 'psp' / 'sdk'
# the default link script as a file: the one inside the linker for Windows sorts .ctors into .init_array, which the PSP's start code never runs
LINK_SCRIPT = PSPDEV / 'psp' / 'lib' / 'ldscripts' / 'elf_mipsallegrexel_psp.x'
OUT = ROOT / 'build'
VENDOR = ('src__rw__', 'src__cri__', 'src__sce__', 'src__lib__', 'src__crt0', 'src__libc_core')
LIBS = ['-lpspmpeg', '-lpspmpegbase', '-lpspdmac', '-lpspsascore', '-lpspgum', '-lpspgu', '-lpspdebug', '-lpspdisplay',
        '-lpspge', '-lpspctrl', '-lpsppower', '-lpspaudio', '-Wl,-u,sceUtilityGetSystemParamInt', '-lpsputility', '-lm']
# libc, pspuser/pspkernel and modinfo come from psp-gcc's specs in their own order (persona4-psp's list): naming them
# again here made two stub tables for ThreadManForUser and broke the imports (heap allocation failed at boot)
LIB_SCAN = ['-lc', '-lpspuser', '-lpspkernel', '-lpspmodinfo', '-lpspsdk']
R.CRI = START
LIBC_SAME = ['memset', 'memcpy', 'memmove', 'memcmp', 'strlen', 'strcpy', 'strncpy', 'strcmp', 'strncmp', 'strcat',
             'strncat', 'strchr', 'strrchr', 'strstr', 'strcasecmp', 'strncasecmp', 'sprintf', 'vsprintf', 'snprintf',
             'vsnprintf', 'sscanf', 'printf', 'puts', 'qsort', 'ldexp', 'copysign', 'copysignf', 'scalbnf', 'atoi',
             'atof', 'strtol', 'strtoul', 'strtod', 'toupper', 'tolower', 'sqrtf', 'sinf', 'cosf', 'atan2f', 'acosf',
             'asinf', 'tanf', 'powf', 'fabsf', 'floorf', 'ceilf', 'fmodf', 'expf', 'logf']
# persona4-psp driver wrappers of PSPSDK calls (its tools/psp_link.py list, the ones the retargeted driver defines)
# persona4-psp driver functions it defines by RenderWare name (P4's decomp names them; p3fes-decomp does not): P3
# addresses as facts from P3FES-Decompilation symbols/function_chunks.txt, each a PS2RC function start (p3_fn_starts.txt)
DRIVER_NAMES = {'SkyIm2DRenderLine': 0x4ECA60, 'SkyIm2DRenderTriangle': 0x4ECCE0, 'SkyIm2DRenderPrimitive': 0x4EDBA0,
                'SkyIm2DRenderIndexedPrimitive': 0x4EEB50,
                # a P4 driver name the P3 decomp calls only by address: the PS2 body works on the PS2 raster extension
                # (0x4f1780 (raster, lock) from k_spipe/k_shadow/mdlEffect/h_sfdply; it wrote through a stale PS2 cache
                # entry: crash in K_SPipe_DestroyRenderTexForShadowTask). 0x4e3630 is bound in hyb_p4rt.c.
                'RpSkyTexCacheRasterLock': 0x4F1780}
SDK_WRAP = ['sceGuGetMemory', 'sceGuDrawArray', 'sceGeListUpdateStallAddr', 'acosf', 'asinf', 'acos']  # the last three: port/hyb_libm.c
HEAP_WRAP = ['_sbrk', 'free', 'realloc', 'malloc_usable_size']  # port/hyb_heap.c: the region of the large blocks
# HYB_HEAPGUARD=1: debug heap guard (port_debug/hyb_heapguard.c) wraps the heap calls
HEAPGUARD = os.environ.get('HYB_HEAPGUARD') == '1'
# HYB_BTLTEST=1: PC test build, port_debug/hyb_btltest.c starts a battle at the time <game dir>/hybbattle.txt names
BTLTEST = os.environ.get('HYB_BTLTEST') == '1'
# HYB_PCS=1: measuring build, program counter samples of the drawing thread (port_debug/hyb_pcs.c) into pcs.bin
PCS = os.environ.get('HYB_PCS') == '1'
if HEAPGUARD:
    SDK_WRAP += ['malloc', 'free', 'realloc', 'calloc', 'memalign']
ALLOCATOR = {0x520728: 'hyb_game_malloc', 0x520748: 'free', 0x522F98: 'realloc'}
R.NOT_32_BIT = 0x4F9000
# the retail allocator (newlib malloc in p3fes-decomp's libmc2.c / libc_core.c): its dsll32/dsrl32 pairs extend 32-bit
# pointers and sizes; the reassembler still refuses any shift it cannot prove 32-bit
R.WIDE_OK = {0x520728, 0x520748, 0x520768, 0x5209C0, 0x51FBB0, 0x5214C8, 0x521520, 0x522F98, 0x522FC0, 0x523930}



def fn_list_lines(exe):
    """PS2RC function starts: a host build's fn_ symbols, or the saved list (work/hybrid/p3_fn_starts.txt) when exe is it"""
    from pathlib import Path as _P
    import subprocess as _s
    if exe.endswith('.txt'):
        return _P(exe).read_text().split('\n')
    return _s.run(['nm', exe], capture_output=True, text=True).stdout.split('\n')

def run(*cmd, ok=False, env=None, cwd=None):
    cmd = [slashes(c) for c in cmd]
    if cmd[0].startswith(BIN.as_posix() + '/'):
        cmd[0] += EXE
    r = subprocess.run(cmd, env=env, cwd=cwd, capture_output=True, text=True, errors='replace')
    if r.returncode and not ok:
        raise SystemExit(f'{cmd[0]} failed:\n{r.stdout[-4000:]}{r.stderr[-6000:]}')
    return r.stdout + r.stderr


def symbols(path):
    out = run(BIN / 'psp-nm', path)
    defs, undefs = [], []
    for line in out.split('\n'):
        p = line.split()
        if len(p) == 2 and p[0] == 'U':
            undefs.append(p[1])
        elif len(p) == 3:
            defs.append((p[1], p[2]))
    return defs, undefs


def library_names():
    found = set()
    libs = [PSPDEV / 'psp' / 'lib' / 'libc.a', PSPDEV / 'psp' / 'lib' / 'libm.a', next((PSPDEV / 'lib' / 'gcc' / 'psp').rglob('libgcc.a'))]
    libs += [SDK / 'lib' / f'lib{n[2:]}.a' for n in LIBS + LIB_SCAN if n.startswith('-l') and (SDK / 'lib' / f'lib{n[2:]}.a').exists()]
    for lib in libs:
        for line in run(BIN / 'psp-nm', lib, ok=True).split('\n'):
            p = line.split()
            if len(p) == 3 and p[1] in 'TDBRW':
                found.add(p[2])
    return found


KEYWORDS = {'if', 'while', 'for', 'switch', 'return', 'sizeof', 'asm', '__asm__', 'defined'}


def check_import_ranges(elf):
    """persona4-psp psp_link.py's check (MIT): two .lib.stub entries whose stub ranges overlap break the imports"""
    out = run(BIN / 'psp-objdump', '-h', elf)
    m = re.search(r'\.lib\.stub\s+([0-9a-f]+)\s+([0-9a-f]+)\s+[0-9a-f]+\s+([0-9a-f]+)', out)
    if not m:
        return 0
    size, vma, off = int(m.group(1), 16), int(m.group(2), 16), int(m.group(3), 16)
    data = Path(elf).read_bytes()[off:off + size]
    ranges = []
    for o in range(0, len(data), 20):
        _, _, counts, _, start = struct.unpack_from('<5I', data, o)
        ranges.append((start, start + (counts >> 16) * 8))
    ranges.sort()
    for a, b in zip(ranges, ranges[1:]):
        if a[1] > b[0]:
            raise SystemExit(f'overlapping PSP import stubs at {a[0]:#x} and {b[0]:#x}: check the library order')
    return len(ranges)


def data_stubs(stubs):
    """a stub is a function: a variable of that name would read code bytes, and the link says nothing (hyb_pcs_kernel, 2026-12-25)"""
    stubs, bad = set(stubs), []
    for d in ('port', 'third_party/persona4-psp/port_p3'):
        for f in sorted((ROOT / d).glob('*.[ch]'), key=lambda p: p.name):
            for m in re.finditer(r'^[^\n"]*?\bextern\s+([^;(){}"]+);', f.read_text(errors='replace'), re.M):
                bad += [f'{f.name}: {n}' for n in re.findall(r'[A-Za-z_]\w*', m[1]) if n in stubs and not n.endswith('_P4UNMAPPED')]
    if bad:
        raise SystemExit('variables without a definition: ' + ', '.join(sorted(set(bad))))


def linker_names():
    """symbols the default PSP link script defines (_gp, __lib_stub_top, _end, ...): never stubs, never retail data"""
    text = LINK_SCRIPT.read_text()
    return set(re.findall(r'\b([A-Za-z_.$][\w.$]*)\s*=(?!=)', text)) | {'_gp', '_gp_disp'}  # _mips_gp0_value stays: the game hands it to new threads as their gp (h_sfdply.c)


def markers(past_fwd=False):
    """retail address -> C function name, from the decomp's // FUN_ markers sitting on definitions (line scan)"""
    out = {}
    mark = re.compile(r'//\s*FUN_([0-9A-Fa-f]{8})')
    for p in sorted((ROOT / 'dec' / 'src').rglob('*.c'), key=lambda p: p.as_posix()):
        lines = p.read_text(errors='surrogateescape').split('\n')
        for i, line in enumerate(lines):
            m = mark.search(line)
            if not m:
                continue
            head = []
            fwd = False
            for nxt in lines[i + 1:i + 12]:
                t = nxt.strip()
                # past_fwd: also markers with a mirror.py prototype between them and the definition
                if past_fwd and t.startswith('/* mirror.py fwd */'):
                    fwd = True
                elif fwd and not head and t.endswith(';') and '{' not in t:
                    continue
                if not t or t.startswith(('//', '#', '/*', '*')):
                    continue
                head.append(t)
                if '{' in t or ';' in t:
                    break
            text = ' '.join(head)
            if '{' not in text or ';' in text.split('{')[0]:
                continue
            for n in re.findall(r'\b(\w+)\s*\(', text.split('{')[0]):
                if n not in KEYWORDS:
                    out.setdefault(int(m.group(1), 16), n)
                    break
    return out


def weak_units(ours):
    """A port function replacing a game function must also take the game unit's own calls: weakening the symbol
    after the compile (below) leaves calls GCC already bound inside the unit (inlined copies, .part/.isra clones; the
    font glyph upload frFontRasterUploadGlyph.part.0 was one). Such a unit is compiled with weak/<obj>.h forced in
    (#pragma weak per replaced name: GCC then treats it as interposable, census.py -include). Recompiles only the
    units whose header changed."""
    wdir = ROOT / 'weak'
    wdir.mkdir(exist_ok=True)
    want = {}
    for p in sorted((ROOT / 'obj').glob('*.o'), key=lambda p: p.name):
        if p.name.startswith(VENDOR):
            continue
        replaced = sorted(n for k, n in symbols(p)[0] if k in 'TW' and n in ours)
        if replaced:
            want[p.name[:-2]] = '/* link.py weak_units: functions the port replaces */\n' + ''.join(f'#pragma weak {n}\n' for n in replaced)
    redo = []
    for h in wdir.glob('*.h'):
        if h.stem not in want:
            h.unlink()
            redo.append(h.stem)
    for stem, text in want.items():
        h = wdir / (stem + '.h')
        if not h.exists() or h.read_text() != text:
            h.write_text(text)
            redo.append(stem)
    if redo:
        env = dict(os.environ, HYB_ONLY=','.join(redo))
        r = subprocess.run([*PYTHON, str(HERE / 'census.py'), 'dec', '.', 'shim0'], cwd=ROOT, env=env,
                           capture_output=True, text=True)
        print(f'weak units: recompiled {len(redo)}: {r.stdout.strip()[-300:]}')
        if r.returncode:
            sys.exit('weak unit recompile failed: ' + r.stderr[-2000:])


def write_fixups(elf, at, room, rows):
    """hyb_fixups in the linked file: count, then (offset in the data image, address) pairs"""
    assert len(rows) <= room
    b = bytearray(elf.read_bytes())
    ph, n = struct.unpack_from('<I', b, 0x1c)[0], struct.unpack_from('<H', b, 0x2c)[0]
    for i in range(n):
        t, off, va, _, size = struct.unpack_from('<5I', b, ph + 32 * i)
        if t == 1 and va <= at and at + 4 + 8 * room <= va + size:
            body = struct.pack('<I', len(rows)) + b''.join(struct.pack('<2I', *r) for r in sorted(rows.items()))
            assert not any(b[off + at - va:off + at - va + 4 + 8 * room]), 'hyb_fixups is not the empty table'
            b[off + at - va:off + at - va + len(body)] = body
            elf.write_bytes(b)
            return
    raise AssertionError('hyb_fixups is in no loaded part')


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else str(ROOT / 'p3_fn_starts.txt')
    OUT.mkdir(exist_ok=True)
    lobj = OUT / 'obj'
    if lobj.exists():
        shutil.rmtree(lobj)
    lobj.mkdir()
    # the layout header the port code includes (the data image is remade after the link with the native addresses)
    run(*PYTHON, HERE / 'make_data.py', ROOT.parent.parent / 'disc' / 'SLUS_216.21')

    steps = json.loads((HERE / 'data_versions.json').read_text())['steps']  # what converted data this EBOOT wants
    (OUT / 'hyb_dataver.h').write_text('/* made by tools/link.py from tools/data_versions.json */\nstatic const struct { const char *step, *what; int version, own_check; } data_versions[] = {\n' +
                                       ''.join(f'    {{ "{k}", "{s["what"]}", {s["version"]}, {s.get("own_check", 0)} }},\n' for k, s in steps.items()) + '};\n')

    flags = [NO_PATHS, '-O2', '-G0', '-Wall', '-Wno-unused-function', '-D_PSP_FW_VERSION=600', f'-I{slashes(SDK / "include")}', f'-I{slashes(OUT)}',
             f'-I{slashes(ROOT / "third_party" / "persona4-psp")}'] + (['-DHYB_HEAPGUARD'] if HEAPGUARD else []) \
            + (['-DHYB_BTLTEST'] if BTLTEST else []) \
            + (['-DHYB_TICKPROF'] if os.environ.get('HYB_TICKPROF') == '1' else []) \
            + (['-DHYB_PROFGEN'] if prof_flags.GEN else []) \
            + (['-DHYB_PCS', f'-I{slashes(ROOT / "port_debug")}'] if PCS else []) \
            + (['-DHYB_TASKS'] if os.environ.get('HYB_TASKS') == '1' else [])  # PC test builds: full task census
    port_objects = []
    debug = ([ROOT / 'port_debug' / 'hyb_heapguard.c'] if HEAPGUARD else []) \
        + ([ROOT / 'port_debug' / 'hyb_btltest.c'] if BTLTEST else []) \
        + ([ROOT / 'port_debug' / 'hyb_pcs.c'] if PCS else []) + ([ROOT / 'port_debug' / 'hyb_gcov.c'] if prof_flags.GEN else [])
    for src in sorted((ROOT / 'port').glob('*.c'), key=lambda p: p.name) + debug + [ROOT / 'third_party' / 'persona4-psp' / 'vu0rt.c']:
        o = OUT / (src.stem + '.port.o')
        run(BIN / 'psp-gcc', *flags, '-c', src, '-o', o)
        port_objects.append(o)
    # persona4-psp's PSP RenderWare driver retargeted to P3 (tools/rwsky_port.py --write)
    p3 = drv = ROOT / 'third_party' / 'persona4-psp' / 'port_p3'
    if os.environ.get('HYB_NOFOLD') != '1':
        drv = OUT / 'p4fold'
        shutil.rmtree(drv, ignore_errors=True)
        fold_switches.fold(ROOT, drv)
    # paths from ROOT: GCC finds a function's profile (prof/) by the paths of its source and of the output
    here = lambda p: './' + os.path.relpath(p, ROOT).replace(os.sep, '/')
    sdk = OUT / 'sdk_include'
    link_folder(sdk, SDK / 'include')
    for name in ('rwsky', 'rwmath', 'rwdata', 'audio'):
        o = OUT / (name + '.p4.o')
        run(BIN / 'psp-gcc', NO_PATHS, '-O2', '-g', '-G0', '-w', '-D_PSP_FW_VERSION=600', '-include', here(OUT / 'hyb_layout.h'), '-DP4_SKIN_CODE=0u',
            # PC test builds: HYB_GESLOW=1 finishes each GE list 25 ms late, HYB_OLDWAIT=1 keeps P4's texture wait
            f"-DHYB_ALLTICKS={int(os.environ.get('HYB_ALLTICKS') == '1')}",
            *[f'-D{n}' for n in ('HYB_GESLOW', 'HYB_OLDWAIT', 'HYB_PCS', 'HYB_BTLTEST', 'HYB_TICKPROF') if os.environ.get(n) == '1' and not (n == 'HYB_BTLTEST' and prof_flags.GEN)],
            *prof_flags.flags(name + '.p4'), f'-I{here(sdk)}', f'-I{here(drv)}', f'-I{here(p3)}', '-c', here(drv / (name + '.c')), '-o', o.relative_to(ROOT), cwd=ROOT)
        port_objects.append(o)

    # persona4-psp's crash catcher: its kernel half as a PRX embedded in the EBOOT (port/hyb_crash.c writes and loads
    # it through the CFW's KUBridge), after persona4-psp tools/psp_link.py crash_prx_object (MIT)
    kflags = [NO_PATHS, '-O2', '-G0', '-Wall', '-fno-builtin', '-D_PSP_FW_VERSION=600', f'-I{slashes(SDK / "include")}'] \
        + (['-DHYB_PCS', f'-I{slashes(ROOT / "port_debug")}'] if PCS else [])
    run(BIN / 'psp-gcc', *kflags, '-c', p3 / 'p4crash_prx.c', '-o', OUT / 'p4crash_prx.o')
    run(BIN / 'psp-gcc', *kflags, '-c', p3 / 'p4crash_import.S', '-o', OUT / 'p4crash_import.o')
    (OUT / 'p4crash.exp').write_text('PSP_BEGIN_EXPORTS\nPSP_EXPORT_START(syslib, 0, 0x8000)\nPSP_EXPORT_FUNC_HASH(module_start)\n'
                                     'PSP_EXPORT_FUNC_HASH(module_stop)\nPSP_EXPORT_VAR_HASH(module_info)\nPSP_EXPORT_END\n'
                                     'PSP_END_EXPORTS\n')
    (OUT / 'p4crash_exports.c').write_text(run(BIN / 'psp-build-exports', '-b', OUT / 'p4crash.exp'))
    run(BIN / 'psp-gcc', *kflags, '-c', OUT / 'p4crash_exports.c', '-o', OUT / 'p4crash_exports.o')
    run(BIN / 'psp-gcc', '-G0', '-nostartfiles', f'-L{slashes(SDK / "lib")}', f'-specs={slashes(SDK / "lib" / "prxspecs")}',
        f'-Wl,-q,-T{slashes(SDK / "lib" / "linkfile.prx")}', OUT / 'p4crash_prx.o', OUT / 'p4crash_import.o',
        OUT / 'p4crash_exports.o', '-lpspkernel', '-o', OUT / 'p4crash.elf')
    run(BIN / 'psp-fixup-imports', OUT / 'p4crash.elf')
    run(BIN / 'psp-prxgen', OUT / 'p4crash.elf', OUT / 'p4crash.prx')
    data = (OUT / 'p4crash.prx').read_bytes()
    rows = ''.join('.byte ' + ','.join(str(b) for b in data[i:i + 32]) + '\n' for i in range(0, len(data), 32))
    (OUT / 'p4crash_blob.S').write_text('.section .rodata\n.balign 64\n.globl p4crash_prx\np4crash_prx:\n' + rows +
                                        f'.balign 4\n.globl p4crash_prx_size\np4crash_prx_size:\n.word {len(data)}\n')
    run(BIN / 'psp-gcc', '-c', OUT / 'p4crash_blob.S', '-o', OUT / 'p4crash_blob.o')
    run(BIN / 'psp-gcc', '-G0', f'-I{slashes(SDK / "include")}', '-c', ROOT / 'port_debug' / 'hyb_kcall.S' if PCS else p3 / 'kubridge.S', '-o', OUT / 'kubridge.o')
    port_objects += [OUT / 'p4crash_blob.o', OUT / 'kubridge.o']
    # its one sceMpeg import starts that library's table: right in front of the libraries, where the others follow (persona4-psp)
    nal = OUT / 'hyb_movie_nal.o'
    run(BIN / 'psp-gcc', '-G0', f'-I{slashes(SDK / "include")}', '-c', ROOT / 'port' / 'hyb_movie_nal.S', '-o', nal)
    # room for the table write_fixups() fills after the link; here, so that no stub is made for the name
    fixup_room = 3200
    (OUT / 'fixups.S').write_text(f'.section .data\n.balign 16\n.globl hyb_fixups\n.type hyb_fixups, @object\nhyb_fixups:\n.word 0\n.space {8 * fixup_room}\n')
    run(BIN / 'psp-gcc', '-G0', '-c', OUT / 'fixups.S', '-o', OUT / 'fixups.o')
    port_objects.append(OUT / 'fixups.o')

    ours = {n for p in port_objects + [nal] for k, n in symbols(p)[0] if k in 'TDBRW'}
    weak_units(ours)
    objects = []
    for p in sorted((ROOT / 'obj').glob('*.o'), key=lambda p: p.name):
        if p.name.startswith(VENDOR):
            continue
        q = lobj / p.name
        shutil.copy2(p, q)
        objects.append(q)
    mainobj = lobj / 'src__Main__main.c.o'
    run(BIN / 'psp-objcopy', '--redefine-sym', 'main=main__game', mainobj)

    results = [symbols(p) for p in objects]
    defined = {n for d, _ in results for k, n in d if k in 'TDBRCVWS'}
    for path, (defs, _) in zip(objects, results):  # a port function replaces the game's
        replaced = [n for k, n in defs if k in 'TW' and n in ours]
        if replaced:
            run(BIN / 'psp-objcopy', *[f'--weaken-symbol={n}' for n in replaced], path)
    defined |= ours
    wanted = {n for _, u in results for n in u} | {n for p in port_objects for n in symbols(p)[1]}
    wanted -= defined
    libs = library_names() | linker_names()
    libs.add('__lock___malloc_recursive_mutex')  # libcglue, not scanned: as a stub newlib's 32-byte heap lock lay on 12 bytes of code
    names = symbol_addresses()
    names.update(DRIVER_NAMES)
    # names the decomp gives only through a // FUN_ marker on a definition (RenderWare's RwV3dTransformPoints & co.)
    for a, n in markers().items():
        names.setdefault(n, a)
    bind = {l.split()[0]: int(l.split()[1], 16) for l in (ROOT / 'bind_syms.txt').read_text().split('\n') if l.strip()}

    def retail_address(n):
        m = re.fullmatch(r'[iuf]Gp([0-9a-f]{8})', n)  # a $gp-relative retail name: gp + signed offset
        if m:
            o = int(m.group(1), 16)
            return GP + (o - (1 << 32) if o >= 1 << 31 else o)
        if n in bind:
            return bind[n]
        if n in names:
            return names[n]
        m = re.search(r'([0-9A-Fa-f]{8})$', n)
        return int(m.group(1), 16) if m else None

    data, code, stubs = {}, {}, []
    for n in sorted(wanted):
        if n in libs:
            continue
        a = retail_address(n)
        if a is not None and START <= a < END:
            data[n] = a
        elif a is not None and R.inside(R.CODE, a):
            code[n] = a
        else:
            stubs.append(n)

    # reassembly: retail functions the objects call and function pointers of the data image that have no C
    mk = markers()
    native = {}
    for a, n in mk.items():
        if n in defined and a < START:
            native[a] = n
    # Compiled C the line scan above misses (a mirror.py prototype stands between the marker and the body) and that has no reassembled body
    # either: these went to the "missing" stub, so 8 of 10 flash effects were never drawn (found 2026-12-24). The ~800 other such markers
    # keep their working retail bodies.
    far = markers(past_fwd=True)
    for a in (0x3348b0, 0x33a220, 0x33af10, 0x33bbe0, 0x33c960, 0x33d6d0, 0x33e540, 0x33f2e0, 0x340100):
        assert far.get(a) in defined, hex(a)
        native[a] = far[a]
    for n in defined:
        a = names.get(n)
        m = re.fullmatch(r'(?:func|FUN)_([0-9a-fA-F]{8})', n)
        if a is None and m:  # a port definition by retail address (hyb_kernel.c AT(), hyb_files.c ...)
            a = int(m.group(1), 16)
        if a is not None and R.inside(R.CODE, a):
            native.setdefault(a, n)
    # retail C runtime functions with the standard meaning: retail callers use the PSP libc's (the allocator stays retail:
    # it owns the retail heap inside the image)
    for n in LIBC_SAME:
        a = names.get(n)
        if a is not None and n in libs and R.inside(R.CODE, a):
            native.setdefault(a, n)
    # the retail allocator's entry points (MW newlib in the MW runtime band; _malloc_r / _free_r / _realloc_r are only
    # called from these): the game's heap is newlib's, one heap with the driver's rasters (persona4-psp's way)
    for a, n in ALLOCATOR.items():
        if n in libs or n == 'hyb_game_malloc':  # port/hyb_heap.c: malloc with a last resort
            native[a] = n
    image, _, _ = R.load()
    _, stub_addr, c_funcs = sources()
    fn_list = {int(s[3:11], 16) for s in (l.split()[-1] for l in fn_list_lines(exe) if l.strip()) if re.fullmatch(r'fn_[0-9a-f]{8}', s)}
    starts = {a for a in fn_list if R.inside(R.CODE, a)} | {a for a in names.values() if R.inside(R.CODE, a)} | set(stub_addr) | set(c_funcs)
    sdk = sdk_functions()
    for p in sorted((ROOT.parent.parent / 'refs' / 'p3fes-decomp' / 'src' / 'cri').rglob('*.c'), key=lambda p: p.as_posix()):
        for a in re.findall(r'//\s*FUN_([0-9A-Fa-f]{8})', p.read_text(errors='replace')):
            sdk.setdefault(int(a, 16), 'CRI')
    R.sdk_functions = lambda: sdk
    roots, aliases = {}, {}
    for n, a in code.items():
        # a port override calling p4r_ at its own address wants the retail body (persona4-psp psp_link.py): an alias
        # would recurse forever (rw_slim.h RpGeometryDestroy func_00493b60 -> p4r_00493b60)
        if a in native and not n.startswith('p4r_'):
            aliases[n] = native[a]
        else:
            roots.setdefault(a, []).append(n)
    table = [l.split('\t') for l in (ROOT / 'rebase_table.tsv').read_text().split('\n') if l.strip()]
    pointed = {int(v, 16) for _, v, kind in table if kind == 'func'} - set(native)
    for a in pointed:
        roots.setdefault(a, [])
    # persona4-psp --wrap of retail functions (__wrap_func_X in the driver): callers and pointers reach the wrapper, the
    # retail body stays reassembled as p4r_X and is the wrapper's __real_func_X
    wrapped = {int(m.group(1), 16): n for n in defined for m in [re.fullmatch(r'__wrap_func_([0-9a-f]{8})', n)] if m}
    for a in wrapped:
        roots.setdefault(a, [])
    text, provided, refused, unresolved, done, labels = R.reassemble(roots, native, image, starts)
    for a, n in wrapped.items():
        text = re.sub(rf'\b(jal|j)(\s+)p4r_{a:08x}\b', rf'\1\2{n}', text)
        for cn, ca in code.items():
            if ca == a and not cn.startswith('__real_'):
                aliases[cn] = n
        aliases[f'__real_func_{a:08x}'] = f'p4r_{a:08x}'
    (OUT / 'reasm.S').write_text(text)
    (OUT / 'reasm_refused.txt').write_text(''.join(f'{a:08x} {r}\n' for a, r in sorted(refused.items())))
    (OUT / 'reasm_cases.tsv').write_text(''.join(f'{va:08x}\t{v:08x}\n' for va, v in labels))
    run(BIN / 'psp-gcc', '-G0', '-c', OUT / 'reasm.S', '-o', OUT / 'reasm.o')

    stubs = sorted((set(stubs) | set(n for n in code if n not in provided and n not in aliases) | unresolved
                    | {f'p4r_{a:08x}' for a in pointed - set(done)}) - provided - set(aliases) - libs - {f'__real_{f}' for f in SDK_WRAP})
    stubs = [n for n in stubs if not n.startswith(('__start_', '__stop_'))]  # ld's own section bounds (HYB_PROFGEN)
    data_stubs(stubs)
    # a game function that is only "inline" (C99) has no body of its own: when GCC does not put it into its caller, the call would end in a stub
    inline = set(re.findall(r'^[ \t]*(?:__inline__|__inline|inline)\s[^;{(=]*?(\w+)\s*\(', '\n'.join(
        p.read_text(errors='replace') for d in ('include', 'src') for p in sorted((ROOT / 'dec' / d).rglob('*.[ch]'))), re.M))
    if inline & set(stubs):
        sys.exit(f'link.py: inline functions without a body: {" ".join(sorted(inline & set(stubs)))}')
    (OUT / 'stubs.c').write_text('int hyb_missing(const char *name);\n' + ''.join(
        f'int {n}(void) {{ return hyb_missing("{n} {refused.get(stub_address(n, names) or -1, "")}"); }}\n' for n in stubs))
    run(BIN / 'psp-gcc', '-O2', '-G0', '-w', '-fno-builtin', '-c', OUT / 'stubs.c', '-o', OUT / 'stubs.o')
    (OUT / 'missing.txt').write_text('\n'.join(stubs) + '\n')

    (OUT / 'image.ld').write_text(f'SECTIONS {{ .hybimage (NOLOAD) : {{ . = ABSOLUTE({START + K:#x}); *(.hybimage) }} }} INSERT AFTER .bss;\n')
    (OUT / 'symbols.ld').write_text(''.join(f'{n} = {a + K:#x};\n' for n, a in sorted(data.items())) +
                                    ''.join(f'{n} = {t};\n' for n, t in sorted(aliases.items())))
    rsp = OUT / 'objects.rsp'
    rsp.write_text('\n'.join(f'"{slashes(p)}"' for p in objects) + '\n')
    elf = OUT / 'hyb.elf'
    log = run(BIN / 'psp-gcc', '-G0', f'-L{slashes(SDK / "lib")}', '-Wl,-zmax-page-size=128', '-Wl,--allow-multiple-definition',
              *(f'-Wl,--wrap={f}' for f in SDK_WRAP if f'__wrap_{f}' in defined),
              *([] if HEAPGUARD else [f'-Wl,--wrap={f}' for f in HEAP_WRAP]),
              '-Wl,-Map,' + slashes(OUT / 'hyb.map'), *port_objects, *(['-lgcov'] if prof_flags.GEN else []), OUT / 'stubs.o', OUT / 'reasm.o', f'@{slashes(rsp)}',
              OUT / 'symbols.ld', '-Wl,--default-script=' + slashes(LINK_SCRIPT), '-Wl,-T,' + slashes(OUT / 'image.ld'), nal, *LIBS, '-o', elf)
    run(BIN / 'psp-fixup-imports', elf)
    check_import_ranges(elf)
    nm = {l.split()[2]: int(l.split()[0], 16) for l in run(BIN / 'psp-nm', elf).split('\n') if l.count(' ') == 2}
    assert nm.get('hyb_image') == START + K, f'program too long: image at {nm.get("hyb_image", 0):#x}, wanted {START + K:#x}'

    generic = (OUT / 'hybdata.bin').read_bytes()  # made before the link: the same for every build
    # function pointers of the image -> native addresses (C names by marker, reassembled bodies by p4r_ label)
    fmap = {}
    for a, n in native.items():
        if n in nm:
            fmap[a] = nm[n]
    for a in done:
        if f'p4r_{a:08x}' in nm:
            fmap[a] = nm[f'p4r_{a:08x}']
    for a, n in wrapped.items():
        if n in nm:
            fmap[a] = nm[n]
    for a in pointed:  # refused targets of image function pointers: their logging stub, never a wild jump to retail
        if f'p4r_{a:08x}' in nm:
            fmap.setdefault(a, nm[f'p4r_{a:08x}'])
    (OUT / 'native_map.txt').write_text(''.join(f'{a:08x} {b:08x}\n' for a, b in sorted(fmap.items())))
    # jump tables of reassembled functions: their data words point at the reassembled labels
    cases, fix = 0, {}
    for va, v, kind in table:
        va, v = int(va, 16), int(v, 16)
        if kind == 'func' and v in fmap and struct.unpack_from('<I', generic, va - START)[0] == v:  # not in blanked VU code
            fix[va - START] = fmap[v]
    for va, v in labels:
        lab = f'p4l_{v:08x}'
        if lab in nm:
            fix[va - START] = nm[lab]; cases += 1
    # they go into the EBOOT (hyb_main.c apply_fixups), hybdata.bin stays free of this build's addresses
    write_fixups(elf, nm['hyb_fixups'], fixup_room, fix)
    # proof: the old way (make_data.py with the map, then the jump tables) gives the same image
    old = OUT / 'data_check'
    run(*PYTHON, HERE / 'make_data.py', ROOT.parent.parent / 'disc' / 'SLUS_216.21', OUT / 'native_map.txt', env={**os.environ, 'P3_BUILD': str(old)})
    want, have = bytearray((old / 'hybdata.bin').read_bytes()), bytearray(generic)
    for va, v in labels:
        if f'p4l_{v:08x}' in nm:
            struct.pack_into('<I', want, va - START, nm[f'p4l_{v:08x}'])
    for at, to in fix.items():
        struct.pack_into('<I', have, at, to)
    assert want == have, 'hybdata.bin + fixups is not the image of the old way'
    shutil.rmtree(old)

    run(BIN / 'mksfoex', '-d', 'MEMSIZE=1', 'Persona 3 FES', OUT / 'PARAM.SFO')
    run(BIN / 'psp-strip', elf, '-o', OUT / 'strip.elf')
    # XMB menu look (work/hybrid/xmb, made from the user's own disc: personal use); a missing file leaves its slot empty
    xmb = [ROOT / 'xmb' / n if (ROOT / 'xmb' / n).exists() else 'NULL' for n in ('ICON0.PNG', 'ICON1.PMF', 'PIC0.PNG', 'PIC1.PNG', 'SND0.AT3')]
    run(BIN / 'pack-pbp', OUT / 'EBOOT.PBP', OUT / 'PARAM.SFO', *xmb, OUT / 'strip.elf', 'NULL')
    size = run(BIN / 'psp-size', elf).strip()
    why = Counter(re.sub(r' \S+$', '', r) for r in refused.values())
    report = [size, f'objects {len(objects)} game + {len(port_objects)} port; data symbols {len(data)}, aliases {len(aliases)}',
              f'reassembled {len(done)} functions ({sum(len(l) for l in done.values()) * 4 // 1024} KB), refused {len(refused)}: {why.most_common(12)}',
              f'stubs {len(stubs)} (build/missing.txt); jump table words {cases}/{len(labels)}; function pointers mapped {len(fmap)}',
              f'program end {nm.get("_end", 0):#x}, image {START + K:#x}..{END + K:#x}']
    (OUT / 'link_report.txt').write_text('\n'.join(report) + '\n')
    print('\n'.join(report))


if __name__ == '__main__':
    main()
