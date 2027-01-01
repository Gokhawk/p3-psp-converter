"""Profile-guided build: flags for one unit. HYB_PROFGEN=1: branch counters (PC training build). Else, with prof/<name>.gcda there,
its counts split hot from cold code (the PSP's 16 KB I-cache: about 22 % of the CPU time waited at line ends, PSP tests 12, 14).
Only the layout and the inlining follow the counts: the passes that make code longer stay off."""
import os, shutil
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
GEN = os.environ.get('HYB_PROFGEN') == '1'
UNITS = set((ROOT / 'tools' / 'prof_units.txt').read_text().split())
def flags(name):
    if name not in UNITS or os.environ.get('HYB_NOPROF') == '1':
        return []
    if GEN:
        return ['-fprofile-arcs', '-fprofile-info-section=gcov_info', '-fprofile-update=single']
    g = ROOT / 'prof' / (name + '.gcda')
    if not g.exists():
        return []
    shutil.copy2(g, ROOT / ('build' if name.endswith('.p4') else 'obj') / g.name)  # GCC looks beside the object
    return ['-fprofile-use', '-DP4_PGO_USE', '-fno-unroll-loops', '-fno-peel-loops', '-fno-tracer', '-fno-split-loops', '-fno-unswitch-loops',
            '-fno-tree-loop-vectorize', '-fno-tree-slp-vectorize', '-fno-ipa-cp-clone', '-fno-profile-values', '-fno-vpt',
            '-Wno-error=coverage-mismatch', '-Wno-missing-profile']
