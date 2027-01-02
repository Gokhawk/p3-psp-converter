#!/usr/bin/env python3
"""build_eboot.py: make the port's EBOOT.PBP on your own computer, from your own Persona 3 FES disc.

  python3 tools/build_eboot.py --iso GAME.iso --out BUILD_FOLDER
  python3 tools/build_eboot.py --iso GAME.iso --out BUILD_FOLDER --pspdev ~/pspdev     use a compiler that is there already

The first run downloads two things, each checked against a checksum in this file: the PSP compiler (pspdev, 177 MB) and the source of
the p3fes-decomp project at one commit (CC0). Nothing is sent anywhere. Then: the decomp is adapted to the PSP compiler (mirror.py),
compiled (census.py) and linked with the port's own code (link.py). Takes a few minutes. Linux x86_64 or Windows x64.
The result holds the game's code: it is for you alone, do not share it."""
import argparse, hashlib, os, platform, shutil, subprocess, sys, tarfile, time, zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(HERE))
from convert import DISC, DISC_STAMP, iso_program, STAMP, Stop, check_iso, disk_problem, download, only_one, say, sources_sum  # noqa: E402
from hostos import EXE, PYTHON, WINDOWS  # noqa: E402

COMPILER = ('https://github.com/pspdev/pspdev/releases/download/v20261203/pspdev-ubuntu-latest-x86_64.tar.gz',
            '31a0ce300f9d8551fb0687a6272459216015dbdfabc2ecbfddb1ac4ce1e7d6b0')
# Windows: the same compiler built for it (by the persona4-psp project). Its libraries are another version, so those of the archive above
# take their place: the program comes out byte for byte as on Linux
COMPILER_WINDOWS = ('https://github.com/dreikk91/persona4-psp/releases/download/toolchain-gcc15.2/pspdev-windows-x64-gcc15.2.zip',
                    'ba3adc5a33a9119b59b029f7d10df17f2658dc89f9c3fcec660b235a91ff5020')
GCC = '15.2.0'  # the profiles in prof/ only fit this version
COMMIT = '8f0f075d616733b597ab5577c535fd5c5cb136f7'
DECOMP = f'https://github.com/Megami-Decomps/p3fes-decomp/archive/{COMMIT}.zip'
DECOMP_SUM = 'c23e25a0d3d35992aa23926692c59b330e6fe5a5e3766c372bd913c0be641fda'  # of the files (decomp_sum), GitHub may pack the ZIP anew
DECOMP_PARTS = ('src', 'include', 'tools', 'config', 'LICENSE')
PARTS = ('tools', 'port', 'port_debug', 'prof', 'shim', 'third_party', 'xmb', 'drop_extern.txt', 'auto_protos.txt', 'protos_bad.txt', 'patches.txt',
         'rebase_table.tsv', 'bind_syms.txt', 'p3_fn_starts.txt')


def libraries(tgz, dev):
    """the PSP's libraries and headers of the Linux archive in place of those in dev"""
    gcc = f'lib/gcc/psp/{GCC}/'
    for n in ('lib', 'include', 'sdk'):
        shutil.rmtree(dev / 'psp' / n)
    links = {}
    with tarfile.open(tgz) as z:
        for m in z:
            n = m.name.removeprefix('./').removeprefix('pspdev/')
            if '..' in n.split('/') or not (n.startswith(('psp/lib/', 'psp/include/', 'psp/sdk/')) or n.startswith(gcc) and n.endswith(('.a', '.o'))):
                continue
            if m.issym():
                links[n] = os.path.normpath(os.path.join(os.path.dirname(n), m.linkname)).replace(os.sep, '/')
            elif m.islnk():
                links[n] = m.linkname.removeprefix('./').removeprefix('pspdev/')
            elif m.isfile():
                (dev / n).parent.mkdir(parents=True, exist_ok=True)
                (dev / n).write_bytes(z.extractfile(m).read())
    for n, to in links.items():  # Windows needs extra rights for links
        while to in links:
            to = links[to]
        if (dev / to).is_file():
            (dev / n).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(dev / to, dev / n)
        elif (dev / to).is_dir():
            shutil.copytree(dev / to, dev / n, dirs_exist_ok=True)


def compiler(a, work):
    if a.pspdev:
        dev = a.pspdev.expanduser().resolve()
    else:
        if platform.system() not in ('Linux', 'Windows') or platform.machine() not in ('x86_64', 'AMD64'):
            raise Stop('the compiler this script downloads is for Linux x86_64 and Windows x64; give your own with --pspdev FOLDER')
        dev = work / 'pspdev'
        if not (dev / 'complete').exists():
            tgz = work / 'download' / 'pspdev.tar.gz'
            download(*COMPILER[:1], tgz, COMPILER[1])
            shutil.rmtree(dev, ignore_errors=True)
            t = work / 'unpack'
            shutil.rmtree(t, ignore_errors=True)
            if WINDOWS:
                z = work / 'download' / 'pspdev-windows.zip'
                download(COMPILER_WINDOWS[0], z, COMPILER_WINDOWS[1])
                with zipfile.ZipFile(z) as f:
                    f.extractall(t)
                libraries(tgz, t / 'pspdev')
            else:
                with tarfile.open(tgz) as z:
                    z.extractall(t, filter='data')  # no owners: chown fails for a user and then the modes are lost
            found = next(t.glob('**/bin/psp-gcc' + EXE), None)
            if not found:
                raise Stop('no psp-gcc in the compiler archive')
            os.replace(found.parent.parent, dev)
            shutil.rmtree(t, ignore_errors=True)
            (dev / 'complete').touch()
    try:
        v = subprocess.run([dev / 'bin' / ('psp-gcc' + EXE), '-dumpfullversion'], capture_output=True, text=True).stdout.strip()
    except OSError as e:
        raise Stop(f'the compiler does not start: {e}')
    if v != GCC:
        raise Stop(f'{dev}: psp-gcc {v or "does not run"}, but {GCC} is needed')
    return dev


def decomp_sum(d):
    h = hashlib.sha256()
    for p in sorted((q for n in DECOMP_PARTS for q in ([d / n] if (d / n).is_file() else (d / n).rglob('*')) if q.is_file() and '__pycache__' not in q.parts),
                    key=lambda q: q.relative_to(d).as_posix()):
        h.update(p.relative_to(d).as_posix().encode() + b'\0' + hashlib.sha256(p.read_bytes()).digest())
    return h.hexdigest()


def decomp(a, work):
    d = work / 'refs' / 'p3fes-decomp'
    if d.exists() and decomp_sum(d) == DECOMP_SUM:
        return
    shutil.rmtree(d, ignore_errors=True)
    if a.decomp:
        src = a.decomp.expanduser().resolve()
        for n in DECOMP_PARTS:
            (shutil.copytree if (src / n).is_dir() else shutil.copy2)(src / n, (d.mkdir(parents=True, exist_ok=True) or d) / n)
    else:
        z = work / 'download' / 'p3fes-decomp.zip'
        download(DECOMP, z)
        top = f'p3fes-decomp-{COMMIT}/'
        with zipfile.ZipFile(z) as f:
            for i in f.infolist():
                n = i.filename[len(top):]
                if i.is_dir() or not i.filename.startswith(top) or n.split('/')[0] not in DECOMP_PARTS or '..' in n.split('/'):
                    continue
                (d / n).parent.mkdir(parents=True, exist_ok=True)
                (d / n).write_bytes(f.read(i))
    s = decomp_sum(d)
    if s != DECOMP_SUM:
        shutil.rmtree(d)
        (work / 'download' / 'p3fes-decomp.zip').unlink(missing_ok=True)
        raise Stop(f'the decomp source is not the expected one ({s})')


def program_of(a, work):
    """disc/SLUS_216.21, the only file of the disc a build needs"""
    to, (_, md5) = work / 'disc' / 'SLUS_216.21', DISC['SLUS_216.21']
    if to.exists() and hashlib.md5(to.read_bytes()).hexdigest() == (iso_program(a.iso) if a.iso else md5):
        return
    if not a.iso:
        raise Stop('--iso GAME.iso is needed')
    o, s = check_iso(a.iso)['SLUS_216.21']  # checks the sum too
    to.parent.mkdir(parents=True, exist_ok=True)
    with a.iso.open('rb') as f:
        f.seek(o)
        to.write_bytes(f.read(s))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--iso', type=Path, help='your disc image')
    ap.add_argument('--out', type=Path, required=True, help='folder for the result')
    ap.add_argument('--work', type=Path, default=ROOT.parent / 'build_work', help='folder for the downloads and temporary files (about 1.5 GB)')
    ap.add_argument('--pspdev', type=Path, help=f'a pspdev folder with GCC {GCC} instead of the download')
    ap.add_argument('--decomp', type=Path, help='a p3fes-decomp folder at the right commit instead of the download')
    ap.add_argument('--xmb', type=Path, help='your own menu pictures: ICON0.PNG, PIC1.PNG, SND0.AT3 ...')
    ap.add_argument('--test-program', action='store_true', help='also make the test build that convert.py needs for the step "models"')
    a = ap.parse_args()
    work, t0, stamp = a.work.resolve(), time.time(), sources_sum()
    h = work / 'work' / 'hybrid'  # the tools expect the same places as in the project: ../../refs, ../../disc
    if ROOT in (work, *work.parents):
        raise Stop('--work must lie outside of this folder')
    if WINDOWS and not str(work).isascii():
        raise Stop(f'the compiler cannot work in {work}: choose a folder with plain English letters, for example C:\\p3psp')
    only_one(work)
    say('disc'); program_of(a, work)
    say('compiler'); dev = compiler(a, work)
    say('decomp source'); decomp(a, work)
    say('port')
    shutil.rmtree(h, ignore_errors=True)
    h.mkdir(parents=True)
    for n in PARTS:
        if (ROOT / n).is_dir():
            shutil.copytree(ROOT / n, h / n, ignore=shutil.ignore_patterns('__pycache__'))
        elif (ROOT / n).exists():
            shutil.copy2(ROOT / n, h / n)
    (h / 'shim0').mkdir()
    if a.xmb:
        shutil.copytree(a.xmb, h / 'xmb', dirs_exist_ok=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('HYB_', 'P3_', 'P4_'))} | {'P3_PSPDEV': str(dev), 'LC_ALL': 'C.UTF-8', 'PYTHONDONTWRITEBYTECODE': '1'}
    log = work / 'build.log'
    log.write_text('')

    def step(what, *cmd, **more):
        t = time.time()
        say(f'{what} ...')
        with log.open('a') as f:
            r = subprocess.run([*PYTHON, *map(str, cmd)], cwd=h, env=env | more, stdout=f, stderr=subprocess.STDOUT)
        if r.returncode:
            raise Stop(f'{what} failed, see {log}\n' + log.read_text(errors='replace')[-2500:])
        say(f'  {time.time() - t:.0f} s')

    step('adapting the source', 'tools/mirror.py', '../../refs/p3fes-decomp', 'dec')
    step('compiling the game', 'tools/census.py', 'dec', '.', 'shim0')
    if ', failed 0;' not in (text := log.read_text(errors='replace')) and 'failed 0' not in text:
        say('  all as planned (the PS2 library parts are left out here, the port has its own)')
    for name, more in [('program', {})] + ([('test_program', {'HYB_BTLTEST': '1'})] if a.test_program else []):
        step('linking the ' + name.replace('_', ' '), 'tools/link.py', 'p3_fn_starts.txt', **more)
        out = a.out / 'test_program' if more else a.out
        out.mkdir(parents=True, exist_ok=True)
        (out / STAMP).unlink(missing_ok=True)
        (out / DISC_STAMP).write_text(hashlib.md5((work / 'disc' / 'SLUS_216.21').read_bytes()).hexdigest() + '\n', encoding='utf-8')
        for n in ('EBOOT.PBP', 'hybdata.bin', 'hybstr.bin', 'hyb.elf'):
            shutil.copy2(h / 'build' / n, out / (n + '.part'))
            os.replace(out / (n + '.part'), out / n)
        (out / STAMP).write_text(stamp + '\n', encoding='utf-8')
        say(f'  {out / "EBOOT.PBP"}  MD5 {hashlib.md5((out / "EBOOT.PBP").read_bytes()).hexdigest()}')
    say(f'Ready in {time.time() - t0:.0f} s. Next: tools/convert.py --program {a.out}')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Stop as e:
        sys.exit(f'build_eboot.py: {e}')
    except OSError as e:
        sys.exit(f'build_eboot.py: {disk_problem(e)}')
    except KeyboardInterrupt:
        sys.exit('\nstopped')
