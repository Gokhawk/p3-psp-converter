#!/usr/bin/env python3
"""census.py: compile every p3fes-decomp unit with psp-gcc into work/hybrid/obj, keep the errors by class.
Probe for the hybrid route (work/plan_hybrid_feasibility.md); changes nothing in refs/ or in the port."""
import os, re, subprocess, sys, collections, concurrent.futures as cf
from pathlib import Path
DEC = Path(sys.argv[1]).resolve()
OUT = Path(sys.argv[2]).resolve()
SHIM = Path(sys.argv[3]).resolve()
sys.path.insert(0, str(DEC / 'tools'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import prof_flags
from hostos import EXE, slashes
import srcunits
CC = os.path.join(os.environ.get('P3_PSPDEV') or os.path.expanduser('~/pspdev'), 'bin', 'psp-gcc' + EXE)
PROBE = os.environ.get('HYB_PROBE') == '1'
OBJDIR = 'obj_probe' if PROBE else 'obj'
DWARF = os.environ.get('HYB_DWARF') == '1'  # tools/type_census.py: debug types of every declaration, no code wanted
if DWARF:
    OBJDIR = 'obj_dwarf'
extra = {}
for line in (DEC / 'config/cflags.txt').read_text().splitlines():
    line = line.split('#', 1)[0].strip()
    if not line: continue
    unit, *fl = line.split()
    extra[unit] = [f for f in fl if f.startswith(('-I', '-D'))]
def flags(rel):
    out = []
    for k, v in extra.items():
        if rel == k or (k.endswith('/') and rel.startswith(k)): out += v
    return out
def here(p):
    """./ from OUT: GCC finds a function's profile (prof/) by the paths of its source and of the output, so they must be the same in every folder"""
    return './' + os.path.relpath(p, OUT).replace(os.sep, '/')
def one(p):
    rel = p.relative_to(DEC).as_posix()
    o = OUT / OBJDIR / (rel.replace('/', '__') + '.o')
    # -fno-aggressive-loop-optimizations: retail loops read past arrays (mdlFile.c ids[10] looped 20 times: GCC made it
    # endless, reading to 0x0c000000); MWCC compiled them as written
    # -mno-check-zero-division: retail has no check at any of its divisions (x / 0 = +-1, x % 0 = x, on both CPUs); GCC's `break 7` would end the game
    cmd = [CC, '-c', f'-ffile-prefix-map={slashes(OUT)}=.', '-O2', '-G0', '-std=gnu99', '-fno-strict-aliasing', '-fno-aggressive-loop-optimizations', '-mno-check-zero-division', '-Wno-error=implicit-function-declaration', '-Wno-error=int-conversion', '-Wno-error=incompatible-pointer-types', '-Wno-error=return-mismatch', '-Wimplicit-function-declaration', '-I' + here(SHIM), '-I' + here(DEC / 'include'),
           '-I' + here(DEC / 'src'), '-I' + here(p.parent)] + [f if not f.startswith('-I') else '-I' + here(DEC / f[2:]) for f in flags(rel)] + [here(p), '-o', f'{OBJDIR}/{o.name}']
    cmd[2:2] = prof_flags.flags(o.name[:-2])
    weak = OUT / 'weak' / (o.name[:-2] + '.h')  # link.py weak_units: names the port replaces
    if weak.exists():
        cmd[1:1] = ['-include', here(weak)]
    if PROBE:  # tools/data_probe.py: the bound data's definitions too (mirror.py HYB_DATA_PROBE)
        cmd[1:1] = ['-DHYB_DATA_PROBE']
    if DWARF:
        cmd[1:1] = ['-g', '-fno-eliminate-unused-debug-symbols', '-fno-eliminate-unused-debug-types']
    r = subprocess.run(cmd, capture_output=True, text=True, cwd=OUT)
    errs = [l for l in r.stderr.splitlines() if ' error: ' in l]
    imp = [re.search(r"function '(\w+)'", l).group(1) for l in r.stderr.splitlines() if 'implicit declaration of function' in l]
    return rel, r.returncode, errs, imp
units = srcunits.unit_sources()
(OUT / OBJDIR).mkdir(parents=True, exist_ok=True)
if (PROBE or DWARF) and not os.environ.get('HYB_ONLY'):  # tools/data_probe.py: the units holding probes only, no reports
    res = list(cf.ThreadPoolExecutor(10).map(one, units))  # a probe may sit in an included part: every unit
    print(f'probe units {len(res)}, failed {sum(1 for r in res if r[1])}')
    for rel, rc, errs, imp in res:
        if rc:
            print(rel, *errs[:3], sep='\n', file=sys.stderr)
    sys.exit(0)
if os.environ.get('HYB_ONLY'):  # link.py weak_units: recompile these objects only, no census reports
    only = set(os.environ['HYB_ONLY'].split(','))
    sel = [u for u in units if (u.relative_to(DEC).as_posix().replace('/', '__') + '.o')[:-2] in only]
    res = list(cf.ThreadPoolExecutor(10).map(one, sel))
    failed = [r for r in res if r[1]]
    for rel, rc, errs, imp in failed:
        print(rel, *errs[:5], sep='\n', file=sys.stderr)
    print(f'units {len(res)}, failed {len(failed)}')
    sys.exit(1 if failed else 0)
res = list(cf.ThreadPoolExecutor(10).map(one, units))
area = collections.Counter(); bad = collections.Counter(); cls = collections.Counter(); first = collections.Counter()
with open(OUT / 'census_errors.txt', 'w') as f:
    for rel, rc, errs, imp in res:
        a = rel.split('/')[1] if rel.count('/') > 1 else 'root'
        area[a] += 1
        if rc:
            bad[a] += 1
            f.write(f'== {rel} ({len(errs)})\n' + '\n'.join(errs[:30]) + '\n')
            if errs: first[re.sub(r"'[^']*'", "'X'", errs[0].split(' error: ', 1)[1])] += 1
            for e in errs: cls[re.sub(r"'[^']*'", "'X'", e.split(' error: ', 1)[1])] += 1
ok = sum(1 for r in res if not r[1])
with open(OUT / 'implicit.txt', 'w') as f:
    for rel, rc, errs, imp in res:
        for nm in sorted(set(imp)): f.write(f'{rel} {nm}\n')
print(f'units {len(res)}, compiled {ok}, failed {len(res) - ok}; implicit declarations (warnings) {sum(len(r[3]) for r in res)}')
game = [r for r in res if not r[0].startswith(('src/rw/', 'src/lib/', 'src/sce/', 'src/cri/'))]
print(f'game units {len(game)}, compiled {sum(1 for r in game if not r[1])}')
print('by area (failed / all):', ', '.join(f'{a} {bad[a]}/{n}' for a, n in area.most_common()))
print('first error of each failed unit:'); [print(f'  {n:4} {k}') for k, n in first.most_common(12)]
print('all errors:'); [print(f'  {n:5} {k}') for k, n in cls.most_common(12)]
