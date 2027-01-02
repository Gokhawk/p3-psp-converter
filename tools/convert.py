#!/usr/bin/env python3
"""convert.py: make the game folder of the PSP port from your own Persona 3 FES disc image.

  python3 tools/convert.py --iso GAME.iso --out P3FESPSP            everything that is not there yet (for a memory card)
  python3 tools/convert.py --iso GAME.iso --out P3FESPSP --pc       for PPSSPP on a PC: the image itself instead of disc/
  python3 tools/convert.py --out P3FESPSP --status                  what is there and what is old
  python3 tools/convert.py --iso GAME.iso --out P3FESPSP --only sound,staff [--force]
  python3 tools/convert.py --iso GAME.iso --backgrounds          the pictures to choose from for the PSP's menu
  python3 tools/convert.py ... --background NAME                 one of them, or a picture file of your own
  python3 tools/convert.py ... --music NAME [--music-start 42]   the menu's music: a name of --musics, a sound file of your own, or none
  python3 tools/convert.py ... --save-screen psp|game            the PSP's own save screen (as made), or the one of the game
  python3 tools/convert.py ... --screen wide|4x3|stretch         how the game fills the PSP's screen (as made: wide)

Every step stands alone and has a version number (tools/data_versions.json). A second run makes only what is missing or old.
Saves (mc0/) are never touched. Everything is made from your own disc and stays on this machine: do not share the result.
Supported disc: USA, SLUS-21621. Needs python3 with numpy and Pillow, gcc and ffmpeg; the step "models" also needs
PPSSPPHeadless. On Windows these are downloaded, with the normal PPSSPP for "models"."""
import argparse, errno, hashlib, json, os, shutil, struct, subprocess, sys, time, urllib.request, zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(HERE))
from hostos import PYTHON, WINDOWS  # noqa: E402
VERSIONS = HERE / 'data_versions.json'
LOCK = HERE / 'data_versions.lock'
SECTOR = 2048
DISC = {  # size and md5 of the files the port reads (USA, SLUS-21621)
    'SLUS_216.21': (9096860, '9074ba25f5a100940ed233c9f8f675ab'),
    'DATA.CVM': (3367428096, 'e960c0d129462f00ae3caafa9092b127'),
    'BTL.CVM': (936579072, 'fc09cac21dd8cd0d8c47aa5069d5fe7a'),
    'BGM.CVM': (258899968, '4b3b755ca9c976cb44aabe2dc57ae7ec'),
}
CVMS = ('DATA.CVM', 'BTL.CVM', 'BGM.CVM')
# An undub image: the same game with other voices and movies. Its program only differs in the places and sizes of the disc's files.
PLAIN_PROGRAM = '4072578f0c923f111f6cc77959dbe7de'  # plain_program() of the original
VOICES = ('.AFS', '.ADX', '.PAC', '.PAK', '.SFD')  # may differ; PAC and PAK also hold battle voices
OTHER_FILES = 'be6d332e6b57f5c2c44e4776f8f9e04b'  # other_files() of the original
ORIGINAL = '6007c98676102a7f7ef28664389aa475'  # disc_mark() of the original


class Stop(Exception):
    """A problem the user can solve; printed without a traceback."""


def say(*a):
    print(*a, flush=True)


def disk_problem(e):
    """an OSError in words"""
    at = f' ({e.filename})' if e.filename else ''
    return {errno.ENOSPC: f'The disk or memory card is full{at}. The next run goes on from here.',
            errno.EFBIG: f'A file is too large for this disk{at}: a memory card (FAT32) takes no file over 4 GB, so --pc is not possible there.',
            errno.EROFS: f'This disk is write protected{at}.',
            errno.EACCES: f'No permission to write or read here{at}.'}.get(e.errno, f'{e.strerror or e}{at}')


def only_one(folder):
    """two runs at once would write into the same files; the lock goes with the process, however it ends"""
    folder.mkdir(parents=True, exist_ok=True)
    f = (folder / 'lock').open('a')
    try:
        if WINDOWS:
            import msvcrt
            msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError as e:
        if WINDOWS or e.errno in (errno.EAGAIN, errno.EACCES):  # the number differs there (0 in Wine)
            raise Stop(f'Another run is working in {folder}. Wait for its end, or close it.')
        # a disk without locks: go on without
    only_one.held = [*getattr(only_one, 'held', []), f]


# Windows: downloaded when a step needs them, each checked; only used by these scripts
WINDOWS_TOOLS = {
    'ffmpeg': ('https://github.com/GyanD/codexffmpeg/releases/download/9.1/ffmpeg-9.1-essentials_build.zip',
               'b9bbbb3acece000cbeec994f856649354e52c773807841e78908374b24d658fd'),
    'gcc': ('https://github.com/skeeto/w64devkit/releases/download/v1.23.0/w64devkit-1.23.0.zip',
            '5c7dce6762be3e0dba648a9317790444c0e2f1ef3e677315c115727d7a549539'),
    'PPSSPPWindows64': ('https://github.com/hrydgard/ppsspp/releases/download/v2.0.2/PPSSPP-v2.0.2-Windows-x64.zip',  # holds no PPSSPPHeadless
                        '2daea2ef643667d199978168d4a45d15dea50a37d0136a6f5283a68855250b0c')}


def download(url, to, digest=None):
    """to a file; a stopped download starts again, a wrong one is never kept"""
    if to.exists() and (not digest or hashlib.sha256(to.read_bytes()).hexdigest() == digest):
        return
    to.parent.mkdir(parents=True, exist_ok=True)
    part, h, got = to.with_name(to.name + '.part'), hashlib.sha256(), 0
    say(f'  downloading {url}')
    for again in range(3):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers={'User-Agent': 'python-urllib'}), timeout=60) as r, part.open('wb') as f:
                h, got = hashlib.sha256(), 0
                while b := r.read(1 << 20):
                    f.write(b); h.update(b); got += len(b)
            break
        except OSError as e:
            if again == 2:
                raise Stop(f'the download failed: {e}')
            time.sleep(3)
    if digest and h.hexdigest() != digest:
        part.unlink()
        raise Stop(f'{url}: the file is not the expected one (SHA-256 {h.hexdigest()})')
    os.replace(part, to)
    say(f'  {got >> 20} MB, checked' if digest else f'  {got >> 20} MB')


def windows_tool(name, work):
    """work/windows_tools/NAME, first in PATH: always this one, a gcc from elsewhere may be of the wrong kind"""
    url, digest = WINDOWS_TOOLS[name]
    to = work / 'windows_tools' / name
    if not (to / 'complete').exists():
        z, part = work / 'download' / f'{name}.zip', to.with_name(name + '.part')
        download(url, z, digest)
        for d in (part, to):
            shutil.rmtree(d, ignore_errors=True)
        with zipfile.ZipFile(z) as f:
            f.extractall(part)
        os.replace(part, to)
        (to / 'complete').touch()
        z.unlink()
    path = str(next(p for where in ('**/bin/', '') for p in to.glob(f'{where}{name}.exe')).parent)
    if path not in os.environ['PATH'].split(os.pathsep):
        os.environ['PATH'] = path + os.pathsep + os.environ['PATH']


def tool(name, why, work=None):
    if WINDOWS and work and name in WINDOWS_TOOLS:
        windows_tool(name, work)
    if not shutil.which(name):
        raise Stop(f'"{name}" is not installed (needed for: {why}).')


def run(*cmd, env, log, cwd=ROOT):
    """One of the port's own tools; its output goes to a log file, the end of it is shown when it fails."""
    with open(log, 'ab') as f:
        r = subprocess.run([str(c) for c in cmd], cwd=cwd, env={**os.environ, **env}, stdout=f, stderr=subprocess.STDOUT)
    if r.returncode:
        tail = Path(log).read_text(errors='replace')[-1500:]
        raise Stop(f'{next((Path(str(c)).name for c in cmd if str(c).endswith('.py')), cmd[0])} failed, see {log}\n{tail}')


def place(src, dst):
    """src at dst: a hard link when both are on one disk, a copy otherwise"""
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.exists():
        if dst.samefile(src):
            return
        dst.unlink()
    try:
        os.link(src, dst)
    except OSError:
        tmp = dst.with_name(dst.name + '.part')
        shutil.copyfile(src, tmp)
        os.replace(tmp, dst)


def copy(src, dst):
    """A real copy: for files the game or the user may write to."""
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_name(dst.name + '.part')
    shutil.copyfile(src, tmp)
    os.replace(tmp, dst)


# --- the disc image

def iso_files(f):
    """root folder of an ISO9660 image: name -> (offset, size)"""
    f.seek(16 * SECTOR)
    pvd = f.read(SECTOR)
    if len(pvd) < SECTOR or pvd[:6] != b'\1CD001':
        raise Stop('This is not a disc image (ISO9660). Compressed images (CSO, CHD, 7z) must be unpacked to .iso first.')
    at, size = struct.unpack_from('<I', pvd, 158)[0], struct.unpack_from('<I', pvd, 166)[0]
    f.seek(at * SECTOR)
    d, i, out = f.read(size), 0, {}
    while i < len(d):
        if not d[i]:
            i = (i // SECTOR + 1) * SECTOR
            continue
        name = d[i + 33:i + 33 + d[i + 32]].split(b';')[0].decode('latin1').rstrip('.')
        if not d[i + 25] & 2:
            out[name.upper()] = (struct.unpack_from('<I', d, i + 2)[0] * SECTOR, struct.unpack_from('<I', d, i + 10)[0])
        i += d[i]
    return out


def plain_program(b):
    """md5 of the program without the sectors and sizes in its file tables (48 bytes a file: sector, 2 bytes, name, size at 0x28)"""
    b = bytearray(b)
    for o in range(0x4f0670, 0x578540, 16):
        name = b[o + 6:o + 0x28].rstrip(b'\0')
        if name and all(32 < c < 127 for c in name):
            b[o:o + 4] = b[o + 0x28:o + 0x2c] = bytes(4)
    return hashlib.md5(b).hexdigest()


def disc_mark(f, files):
    """tells two images apart without reading them whole"""
    h = hashlib.md5()
    for n in CVMS:
        at, size = files[n]
        h.update(b'%d ' % size)
        for k in range(64):
            f.seek(at + size // 64 * k)
            h.update(f.read(4096))
    return h.hexdigest()


def image_of(iso):
    """disc_mark of an image, None when it is not usable"""
    try:
        files = check_iso(iso)
        with iso.open('rb') as f:
            return disc_mark(f, files)
    except (Stop, OSError):
        return None


def other_files(disc):
    """md5 over all names in the containers and the contents of everything but voices, music and movies"""
    import cvm_index as cvm
    found = {}
    for n in cvm.CONTAINERS:
        with (disc / (n + '.CVM')).open('rb') as f:
            for path, lba, size in list(cvm.walk(f, cvm.CVM_BASE, *cvm.root(f, cvm.CVM_BASE))):
                if path not in found:
                    f.seek(cvm.CVM_BASE + lba * SECTOR)
                    found[path] = '' if path.upper().endswith(VOICES) else hashlib.md5(f.read(size)).hexdigest()
    return hashlib.md5(''.join(f'{p} {m}\n' for p, m in sorted(found.items())).encode()).hexdigest()


def check_iso(iso):
    """The right game and version? Reads 9 MB, not the whole image."""
    if not iso.is_file():
        raise Stop(f'No such file: {iso}')
    with iso.open('rb') as f:
        files = iso_files(f)
        if 'SLUS_216.21' not in files:
            found = next((n for n in files if n[:4] in ('SLUS', 'SLES', 'SLPM', 'SLPS', 'SCUS', 'SCES', 'SLKA')), 'no PS2 program')
            raise Stop(f'Wrong disc: found {found}. The port needs Persona 3 FES, USA (SLUS-21621).')
        o, s = files['SLUS_216.21']
        f.seek(o)
        program = f.read(s)
        undub = hashlib.md5(program).hexdigest() != DISC['SLUS_216.21'][1] and plain_program(program) == PLAIN_PROGRAM
        for name, (size, md5) in DISC.items():
            if name not in files or files[name][1] != size and not undub:
                raise Stop(f'{name} has {files.get(name, (0, 0))[1]} bytes on this disc, {size} expected: another version or a changed image.')
        if iso.stat().st_size < max(o + s for o, s in (files[n] for n in DISC)):
            raise Stop('The image is cut off: some files lie behind its end.')
        if not undub and hashlib.md5(program).hexdigest() != DISC['SLUS_216.21'][1]:
            raise Stop('The program on this disc was changed (a patch or mod?). The port needs the original disc. '
                       'To control the party members no patch is needed: choose the tactic "Direct Commands" in a battle.')
    return files


def unpack(iso, work, anyway):
    """work/disc: the program and the three containers, checked while they are written"""
    disc = work / 'disc'
    done = disc / 'checked.json'
    old = json.loads(done.read_text()) if done.exists() else {}
    there = bool(old) and all((disc / n).exists() and (disc / n).stat().st_size == old.get('sizes', {}).get(n, s) for n, (s, _) in DISC.items())
    if there and not iso:
        return disc
    if not iso:
        raise Stop('This step reads the disc: give --iso GAME.iso')
    files, mark = check_iso(iso), image_of(iso)
    if there and old.get('image', ORIGINAL) == mark:
        return disc
    done.unlink(missing_ok=True)
    if not old or old.get('image', ORIGINAL) != mark:  # what was made from the other image must not be taken for this one
        for n in ('build', 'sound', 'movies', 'models'):
            shutil.rmtree(work / n, ignore_errors=True)
        (work / 'build').mkdir(exist_ok=True)
    disc.mkdir(parents=True, exist_ok=True)
    need = sum(files[n][1] for n in DISC)
    if shutil.disk_usage(disc).free < need + (1 << 30):
        raise Stop(f'Not enough room in {disc}: about {(need >> 30) + 2} GB needed.')
    say(f'disc: unpacking {need >> 20} MB ...')
    changed = []
    with iso.open('rb') as f:
        for name, (_, md5) in DISC.items():
            h, left = hashlib.md5(), files[name][1]
            f.seek(files[name][0])
            with (disc / (name + '.part')).open('wb') as o:
                while left:
                    b = f.read(min(left, 1 << 22))
                    if not b:
                        raise Stop(f'The image ends inside {name}.')
                    h.update(b); o.write(b); left -= len(b)
            if h.hexdigest() != md5:
                changed.append(name)
            os.replace(disc / (name + '.part'), disc / name)
    if changed:
        try:
            undub = other_files(disc) == OTHER_FILES
        except (AssertionError, IndexError, struct.error, UnicodeDecodeError):  # no readable file list
            undub = False
        if undub:
            say('  an undub image: other voices or movies, everything else is the original')
        elif not anyway:
            raise Stop(f'{", ".join(changed)}: not the original, and more than voices and movies differ. A damaged or modded image. --anyway goes on at your own risk.')
        else:
            say(f'  warning: not the original: {", ".join(changed)}')
    done.write_text(json.dumps({'image': mark, 'sizes': {n: files[n][1] for n in DISC}}))
    return disc


# --- the steps. Each gets the job (paths) and returns the names of the files it put into the output folder.

class Job:
    def __init__(self, a):
        self.a, self.out, self.work = a, a.out.resolve(), a.work.resolve()
        self.build = self.work / 'build'
        self.logs = self.work / 'logs'
        for d in (self.out, self.build, self.logs):
            d.mkdir(parents=True, exist_ok=True)
        only_one(self.work)
        self._disc = None

    @property
    def disc(self):
        if not self._disc:
            self._disc = unpack(self.a.iso, self.work, self.a.anyway)
        return self._disc

    def tool(self, step, script, *args):
        run(*PYTHON, HERE / script, *args, log=self.logs / f'{step}.log',
            env={'P3_DISC': str(self.disc), 'P3_BUILD': str(self.build)})

    def listing(self):
        """p3files.txt, the file list the other tools read"""
        self.disc  # another image than last time empties build/
        if not (self.build / 'p3files.txt').exists():
            self.tool('index', 'cvm_index.py', self.disc)
        return self.build / 'p3files.txt'


SOURCES = ('port', 'port_debug', 'prof', 'shim', 'third_party', 'tools/p4shim', 'tools/mirror.py', 'tools/census.py', 'tools/prof_flags.py', 'tools/prof_units.txt',
           'tools/link.py', 'tools/fold_switches.py', 'tools/make_data.py', 'tools/layout.py', 'rebase_table.tsv', 'drop_extern.txt', 'auto_protos.txt',
           'protos_bad.txt', 'patches.txt', 'bind_syms.txt', 'p3_fn_starts.txt')  # what the program is made from
DISC_STAMP = 'disc.txt'  # beside the EBOOT.PBP of build_eboot.py: see program_disc()
STAMP = 'sources.txt'  # beside the EBOOT.PBP of build_eboot.py: the sum of the sources it was made from


def sources_sum():
    h = hashlib.md5()
    for n in SOURCES:
        p = ROOT / n
        for f in sorted((x for x in p.rglob('*') if x.is_file() and '__pycache__' not in x.parts), key=lambda x: x.relative_to(ROOT).as_posix()) if p.is_dir() else [p]:
            h.update(f.relative_to(ROOT).as_posix().encode() + b'\0' + hashlib.md5(f.read_bytes()).digest())
    return h.hexdigest()


def program_sources(folder):
    """the sources_sum() the program there was built from; '' from before there was a stamp"""
    try:
        return (Path(folder) / STAMP).read_text(encoding='utf-8').strip()
    except OSError:
        return ''


def old_program(folder):
    """was the program there built from other sources than the ones of this converter?"""
    return bool(folder) and (Path(folder) / 'EBOOT.PBP').exists() and program_sources(folder) != sources_sum()


OLD_SAVE = 'oldsave.txt'  # port/hyb_save.c: with this file in the game folder the game's own save window is used


# port/hyb_main.c: with one of these files in the game folder the picture is not the wide one
SCREENS = {'4x3': ('screen_4x3.txt', 'With this file the whole game is shown in 4:3, as on the PS2, with black bars at the sides.\n'),
           'stretch': ('screen_stretch.txt', "With this file the game's 4:3 picture is stretched over the whole screen of the PSP.\n")}


def program_disc(folder):
    """md5 of the disc's program that an EBOOT.PBP was made from: it only takes the hybdata.bin of the same one"""
    try:
        return (folder / DISC_STAMP).read_text(encoding='utf-8').strip()
    except OSError:
        return DISC['SLUS_216.21'][1]  # older converters only took the original


def iso_program(iso):
    at, size = check_iso(iso)['SLUS_216.21']
    with iso.open('rb') as f:
        f.seek(at)
        return hashlib.md5(f.read(size)).hexdigest()


def save_screen(out):
    return 'game' if (Path(out) / OLD_SAVE).exists() else 'psp'


def screen_mode(out):
    return next((k for k, (name, _) in SCREENS.items() if (Path(out) / name).exists()), 'wide')


def set_screen_mode(out, which):
    if which == screen_mode(out):
        return
    for name, _ in SCREENS.values():
        (Path(out) / name).unlink(missing_ok=True)
    if which in SCREENS:
        Path(out).mkdir(parents=True, exist_ok=True)
        (Path(out) / SCREENS[which][0]).write_text(SCREENS[which][1], encoding='utf-8')
    say(f'The picture is now: {which}. On the memory card: delete screen_4x3.txt and screen_stretch.txt in the game folder'
        + (f', then copy {SCREENS[which][0]} into it.' if which in SCREENS else '.'))


def set_save_screen(out, which):
    if which == save_screen(out):
        return
    if which == 'game':
        Path(out).mkdir(parents=True, exist_ok=True)
        (Path(out) / OLD_SAVE).write_text("With this file the game uses its own save window (saves in mc0). Without it: the PSP's save screen.\n", encoding='utf-8')
    else:
        (Path(out) / OLD_SAVE).unlink()
    say(f"The save screen is now the one of the {'game' if which == 'game' else 'PSP'}. On the memory card: "
        + (f'copy {OLD_SAVE} into the game folder too.' if which == 'game' else f'delete {OLD_SAVE} in the game folder too.'))


def background_id(name):
    """a name of menu_backgrounds.json as it is; for a picture file the sum of its bytes"""
    if name in json.loads((HERE / 'menu_backgrounds.json').read_text(encoding='utf-8')):
        return name
    p = Path(name).expanduser()
    if not p.is_file():
        raise Stop(f'No background "{name}": neither a picture file nor a name of tools/menu_backgrounds.json (--backgrounds makes and lists them).')
    return hashlib.md5(p.read_bytes()).hexdigest()


def songs():
    return json.loads((HERE / 'menu_music.json').read_text(encoding='utf-8'))


def music_id(name, start=0):
    """what tells one piece of menu music from another: a name of menu_music.json or the sum of a file, @ and the second it starts at"""
    if name == 'none':
        return name
    if name not in songs():
        p = Path(name).expanduser()
        if not p.is_file():
            raise Stop(f'No music "{name}": neither a sound file nor a name of tools/menu_music.json (--musics lists them).')
        name = hashlib.md5(p.read_bytes()).hexdigest()
    return f'{name}@{start or 0:g}'


def first_song():
    return f'{next(iter(songs()))}@0'


def music_choice(j, to):
    """the options of make_xmb.py: the music asked for now, else the last choice, else the first of the list"""
    if j.a.music:
        i = music_id(j.a.music, j.a.music_start)
        return i, ['--music', i] + ([] if i == 'none' or j.a.music in songs() else ['--music-file', Path(j.a.music).expanduser().resolve()])
    i = getattr(j, 'state', {}).get('program', {}).get('music_id') or first_song()
    if i != 'none' and i.split('@')[0] not in songs() and not (to / 'music' / f'{i}.at3').exists():
        say('  the music chosen last is gone from the folder for temporary files: the one of the title screen instead')
        i = first_song()
    return i, ['--music', i]


def a_background_here(j, name, to):
    """is NAME something to use now? The last choice may be gone from the list or its picture from the work folder"""
    import make_xmb
    return bool(j.a.background or name in make_xmb.BACKGROUNDS or name == make_xmb.OWN and (to / 'own_picture.png').exists())


def menu_parts(j, disc, to, background=None):
    """the pictures, the moving icon and the music of the PSP's menu; what cannot be made is named and left out"""
    for name in ('ffmpeg', 'gcc'):
        try:
            tool(name, 'the menu', j.work)
        except Stop:
            pass  # make_xmb.py says what is missing without it
    if not (to / 'version').exists():
        say('  making the pictures and the music of the PSP menu ...')
    j.music, music = music_choice(j, to)
    j.tool('menu', 'make_xmb.py', disc, to, *(['--background', background] if background else []), *music)
    if not (to / 'SND0.AT3').exists() and j.music != 'none':
        j.music = ''  # not made: asked for again next time
    for line in (to / 'missing.txt').read_text(encoding='utf-8').splitlines():
        say(f'  menu without {line}')


def step_program(j):
    """the program itself: made by tools/link.py, not from the disc by this script"""
    src = j.a.program
    if not src or not (src / 'EBOOT.PBP').exists():
        raise Stop('--program FOLDER with EBOOT.PBP is needed for this step.')
    disc = j.disc  # a wrong or missing disc stops here, not in the try below
    if program_disc(src) != hashlib.md5((disc / 'SLUS_216.21').read_bytes()).hexdigest():
        raise Stop('The program was built from another disc image and does not fit this one. Build it again: tools/build_eboot.py, or "Build the program" in the window.')
    if old_program(src):
        say('  note: this program was built by another version of the converter; tools/build_eboot.py makes the current one')
    new, j.menu, j.music = j.work / 'menu', None, ''
    new.mkdir(exist_ok=True)
    try:  # the PSP's menu shows pictures: made from the disc, put where the program has none
        import make_xmb
        want = j.a.background or j.state.get('program', {}).get('menu')
        if not a_background_here(j, want, new):
            want = make_xmb.DEFAULT
        menu_parts(j, disc, new, want)
        (new / 'EBOOT.PBP').write_bytes(make_xmb.put_into((src / 'EBOOT.PBP').read_bytes(), new))
        j.menu = want if want in make_xmb.BACKGROUNDS else make_xmb.OWN
        if make_xmb.parts((src / 'EBOOT.PBP').read_bytes())['PIC1.PNG']:
            say('  the program has a background of its own (--xmb), which stays')
        if make_xmb.parts((src / 'EBOOT.PBP').read_bytes())['SND0.AT3']:
            say('  the program has music of its own (--xmb), which stays')
    except (Stop, ImportError, ValueError) as e:  # the game matters more
        say(f'  without menu pictures: {e}')
        shutil.copyfile(src / 'EBOOT.PBP', new / 'EBOOT.PBP')
    copy(new / 'EBOOT.PBP', j.out / 'EBOOT.PBP')
    return ['EBOOT.PBP']


def step_data(j):
    j.tool('data', 'make_data.py', j.disc / 'SLUS_216.21')
    for n in ('hybdata.bin', 'hybstr.bin'):
        copy(j.build / n, j.out / n)
    return ['hybdata.bin', 'hybstr.bin']


def step_index(j):
    j.tool('index', 'cvm_index.py', j.disc)
    copy(j.build / 'p3files.idx', j.out / 'p3files.idx')
    return ['p3files.idx']


def step_disc(j):
    if j.a.pc:
        if not j.a.iso:
            raise Stop('--pc puts the image next to the program: give --iso GAME.iso')
        check_iso(j.a.iso)
        more = [p.name for p in j.out.glob('*.[iI][sS][oO]') if p.name != j.a.iso.name]
        if more:
            raise Stop(f'{j.out} holds another disc image, and the game would not know which one to read. Move it away first: {", ".join(more)}')
        place(j.a.iso.resolve(), j.out / j.a.iso.name)
        return [j.a.iso.name]
    for n in CVMS:
        place(j.disc / n, j.out / 'disc' / n)
    for p in j.out.glob('*.[iI][sS][oO]'):
        say(f'  {p.name} is not needed next to disc/ and does not fit on a memory card: leave it out when you copy the folder')
    return ['disc/' + n for n in CVMS]


def step_sound(j):
    tool('ffmpeg', 'sound', j.work); tool('gcc', 'sound', j.work)
    j.listing()
    new = j.work / 'sound'
    shutil.rmtree(new, ignore_errors=True)
    j.tool('sound', 'audio_prepare.py', '--all', '--workers', j.a.jobs, '--pack', new)
    text = (j.logs / 'sound.log').read_text(errors='replace')
    if '\n0 failed' not in text[text.rfind('audio resources selected'):]:
        raise Stop(f'some sounds could not be converted, see {j.logs / "sound.log"}')
    for p in (j.out / 'SOUND').glob('*'):  # an old set may have more parts; files of somebody else stay
        if p.name.lower() == 'audio.idx' or p.stem.upper() == 'AUDIO' and p.suffix[1:].isdigit():
            p.unlink()
    names = sorted(p.name for p in new.iterdir())
    for n in names:
        place(new / n, j.out / 'SOUND' / n)
    return ['SOUND/' + n for n in names]


def step_sprites(j):
    tool('gcc', 'sprites', j.work)
    j.tool('sprites', 'make_sprites.py', j.disc, j.build / 'p3sprite.bin')
    place(j.build / 'p3sprite.bin', j.out / 'p3sprite.bin')
    return ['p3sprite.bin']


def step_staff(j):
    j.disc  # another image than last time empties build/
    t = j.build / 'staff'
    t.mkdir(exist_ok=True)
    j.tool('staff', 'make_staff.py', j.disc, t)
    names = [f'STAFF_ROLL_{n}.stf' for n in 'ABF']
    for n in names:
        copy(t / n, j.out / 'movies' / n)
    return ['movies/' + n for n in names]


def prebuild(j, t, n):
    """runs the parts side by side until each says that it is done"""
    def done(k):
        try:
            return b'prebuild: done' in (t / str(k) / 'game' / 'p3fespsp_session.log').read_bytes()
        except OSError:
            return False
    running, since = {}, {}
    try:
        for k in range(n):
            ms, eboot = str(t / str(k) / 'ms'), str(t / str(k) / 'game' / 'EBOOT.PBP')
            if WINDOWS:  # the normal PPSSPP; it may stay open when the program ends, so it is closed below
                quiet = t / 'quiet.ini'
                quiet.write_text('[Sound]\nEnable = False\n')
                c = ['PPSSPPWindows64', '--windowed', '--skip-logo', '--no-save-config', '--no-recent', '--pause-menu-exit', '--graphics=software',
                     f'--appendconfig={quiet}', f'--memstick={ms}', eboot]
            else:
                c = ['PPSSPPHeadless', '--memstick', ms, '--timeout-emulated=800', eboot]
            with open(j.logs / f'models_{k}.log', 'wb') as log:
                running[k] = subprocess.Popen(c, stdout=log, stderr=subprocess.STDOUT)
        end = time.time() + 900
        while time.time() < end and any(p.poll() is None for p in running.values()):
            time.sleep(0.5)
            for k, p in running.items():
                if WINDOWS and p.poll() is None and done(k) and time.time() - since.setdefault(k, time.time()) > 10:
                    p.kill()  # not at once: the last models are still written in the second after "done"
    finally:  # also when the run is stopped
        for p in running.values():
            if p.poll() is None:
                p.kill()
            p.wait()


def step_models(j):
    """The game's own code makes these: a test build of the program runs in PPSSPP, a few at a time, each with a part of the list."""
    if WINDOWS:
        tool('PPSSPPWindows64', 'models', j.work)
    else:
        tool('PPSSPPHeadless', 'models')
    test = j.a.test_program
    if not test or not (test / 'EBOOT.PBP').exists():
        raise Stop('--test-program FOLDER with the EBOOT.PBP of a HYB_BTLTEST=1 build is needed for this step.')
    j.listing()
    n, t = max(1, min(j.a.jobs, 8)), j.work / 'models'
    shutil.rmtree(t, ignore_errors=True)
    t.mkdir()
    j.tool('models', 'session/skinlist.py', t, n)
    j.tool('models', 'make_data.py', j.disc / 'SLUS_216.21')
    for k in range(n):
        g = t / str(k) / 'game'
        g.mkdir()
        copy(test / 'EBOOT.PBP', g / 'EBOOT.PBP')
        for name in ('hybdata.bin', 'hybstr.bin', 'p3files.idx'):
            copy(j.build / name, g / name)
        for name in CVMS:
            place(j.disc / name, g / 'disc' / name)
        os.replace(t / str(k) / 'skinall.bin', g / 'skinall.bin')
        (g / 'hybpress.txt').write_text('')
        (g / 'hybbattle.txt').write_text('6 60000\n')
        (t / str(k) / 'ms').mkdir()
    if WINDOWS:
        say(f'  {n} windows of PPSSPP open for about a minute and close by themselves: leave them open')
    prebuild(j, t, n)
    for k in range(n):
        g = t / str(k) / 'game'
        want = (g / 'skinall.bin').stat().st_size // 16
        if not (g / 'p3fespsp_session.log').exists():
            raise Stop(f'part {k}: PPSSPP did not start the program, see {j.logs / f"models_{k}.log"}')
        text = (g / 'p3fespsp_session.log').read_text(errors='replace')
        got = sum(l.startswith('PREB') for l in text.split('\n'))
        if got != want or 'prebuild: done' not in text:
            raise Stop(f'part {k}: {got} of {want} models done, see {g / "p3fespsp_session.log"}')
        if (g / 'skin').exists():
            os.replace(g / 'skin', t / str(k) / 'skin')
        shutil.rmtree(g)
    j.tool('models', 'session/skinall.py', t, t / 'pack')
    copy(t / 'pack' / 'skinpack.bin', j.out / 'skinpack.bin')  # copies: the game adds to these files
    copy(t / 'pack' / 'skinpack.idx', j.out / 'skinpack.idx')
    return ['skinpack.bin', 'skinpack.idx']


def step_movies(j):
    """PS2 SFD -> P4V + WAV (make_movies.py), or files that were converted before (--movies)"""
    if j.a.movies:
        src = j.a.movies
        if not src.is_dir():
            raise Stop(f'--movies: no such folder: {src}')
    else:
        tool('ffmpeg', 'movies', j.work); tool('ffprobe', 'movies')
        if b'libx264' not in subprocess.run(['ffmpeg', '-hide_banner', '-encoders'], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL).stdout:
            raise Stop('This ffmpeg cannot write H.264 (libx264 is missing).')
        src, mark, now = j.work / 'movies', j.work / 'movies' / 'version', str(wanted()['movies'])
        if src.exists() and (j.a.force or (mark.read_text().strip() if mark.exists() else now) != now):
            shutil.rmtree(src)  # finished films are left alone by make_movies.py: those of an older version, or all when asked for again, must go
        src.mkdir(exist_ok=True)
        mark.write_text(now + '\n')
        say('  about an hour of film; a stopped run goes on where it was')
        j.tool('movies', 'make_movies.py', j.disc, src, '--jobs', max(1, j.a.jobs // 2))
    files = sorted(p for p in src.iterdir() if p.suffix.lower() in ('.p4v', '.wav'))
    if not files:
        raise Stop(f'no .p4v/.wav files in {src}')
    alone = {p.stem for p in files if p.suffix.lower() == '.p4v'} ^ {p.stem for p in files if p.suffix.lower() == '.wav'}
    if alone:
        raise Stop('a movie needs both its .p4v and its .wav: ' + ', '.join(sorted(alone)))
    for p in files:
        place(p, j.out / 'movies' / p.name)
    if any((j.out / 'movies').glob('*.pmf')):
        say('  the .pmf files in movies/ belong to older versions of the program; this one does not read them')
    return ['movies/' + p.name for p in files]


STEPS = {'program': step_program, 'data': step_data, 'index': step_index, 'disc': step_disc, 'sound': step_sound,
         'sprites': step_sprites, 'staff': step_staff, 'models': step_models, 'movies': step_movies}
OPTIONAL = {'models', 'movies'}  # the game runs without them; a full run goes on when one cannot be made


# --- what is there

def wanted():
    return {k: s['version'] for k, s in json.loads(VERSIONS.read_text())['steps'].items()}


def load_state(out):
    """{} as well when the file is damaged (a full card, a pulled plug): then the steps are made again"""
    try:
        s = json.loads((out / 'convert.json').read_text())
        return {k: v for k, v in s.items() if isinstance(v, dict) and 'version' in v and isinstance(v.get('files'), dict)}
    except (OSError, ValueError, AttributeError):
        return {}


def save_state(out, state):
    """convert.json for this script, p3data.ver for the game"""
    tmp = out / 'convert.json.part'
    tmp.write_text(json.dumps(state, indent=1, sort_keys=True) + '\n')
    os.replace(tmp, out / 'convert.json')
    tmp = out / 'p3data.ver.part'
    tmp.write_text(''.join(f'{k} {state[k]["version"]}\n' for k in wanted() if k in state))
    os.replace(tmp, out / 'p3data.ver')


OTHER_DISC = 'built from another disc image'


def fresh(step, state, out, a):
    """'' when the step's files are there and current, else the reason to make them"""
    s = state.get(step)
    if not s:
        return 'missing'
    if s['version'] != wanted().get(step, s['version']):
        return f'old (version {s["version"]}, now {wanted()[step]})'
    for name, size in s['files'].items():
        p = out / name
        if not p.exists():
            return f'{name} is gone'
        if p.stat().st_size != size and not name.startswith('skinpack.'):  # the game adds to that one
            return f'{name} has another size'
    if step != 'program' and getattr(a, 'image', None) and s.get('image', ORIGINAL) != a.image:
        return 'made from another disc image'
    if step == 'disc' and not getattr(a, 'pc', True) and not any(n.startswith('disc/') for n in s['files']):
        return 'made for PPSSPP, a memory card needs disc/'
    if step == 'data' and s.get('source') != source_of('data'):
        return 'the tools changed'
    if step == 'program' and a.program and (a.program / 'EBOOT.PBP').exists():
        if getattr(a, 'elf', None) and program_disc(a.program) != a.elf:
            return OTHER_DISC
        if hashlib.md5((a.program / 'EBOOT.PBP').read_bytes()).hexdigest() != s.get('source'):
            return 'another build'
    elif step == 'program' and a.program and s.get('sources') != sources_sum():  # a converter unpacked to a new place has no program to compare with
        return 'old: built by another version of this converter'
    if step == 'program' and a.program:
        if not isinstance(s.get('menu'), str):
            return 'no menu pictures yet'
    if step == 'program' and a.background and background_id(a.background) != s.get('menu_id'):
        return 'another background chosen'
    if step == 'program' and getattr(a, 'music', None) and music_id(a.music, a.music_start) != s.get('music_id', first_song()):
        return 'other music chosen'
    if step == 'program' and getattr(a, 'save_screen', None) and a.save_screen != save_screen(out):
        return 'another save screen chosen'
    if step == 'program' and getattr(a, 'screen', None) and a.screen != screen_mode(out):
        return 'another picture size chosen'
    return ''


def source_of(step):
    """what the cheap steps were made from, so that they follow by themselves"""
    names = {'data': ('make_data.py', 'layout.py', '../rebase_table.tsv')}[step]
    return hashlib.md5(b''.join((HERE / n).read_bytes() for n in names)).hexdigest()


def dev_check(accept):
    """for work on the port: a source that decides a format changed, but its version did not"""
    steps = json.loads(VERSIONS.read_text())['steps']
    now = {k: {'version': s['version'], 'sources': {w: hashlib.md5((ROOT / w).read_bytes()).hexdigest() for w in s['watch']}} for k, s in steps.items()}
    if accept or not LOCK.exists():
        LOCK.write_text(json.dumps(now, indent=1, sort_keys=True) + '\n')
        say('data_versions.lock written')
        return 0
    old, bad = json.loads(LOCK.read_text()), 0
    for k, s in now.items():
        changed = [w for w, h in s['sources'].items() if old.get(k, {}).get('sources', {}).get(w) != h]
        if changed and old.get(k, {}).get('version') == s['version']:
            bad += 1
            say(f'data version check: {k} is still version {s["version"]}, but changed: {", ".join(changed)}')
    if bad:
        say('  If old files of these steps no longer fit, raise the version in tools/data_versions.json; then: convert.py --dev-check --accept')
    return 0


def to_card(state):
    """what the runs since the last finished one made; '' when nothing. A folder with many files is named alone."""
    new = sorted({n for s in state.values() for n in s.get('new', ())})
    if new and all(s.get('new') for s in state.values()):
        return 'the whole folder'
    many = {d for d in (n.split('/')[0] for n in new if '/' in n) if sum(n.startswith(d + '/') for n in new) > 4}
    return ', '.join([*(f'the folder {d}' for d in sorted(many)), *(n for n in new if n.split('/')[0] not in many)])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--iso', type=Path, help='your disc image')
    ap.add_argument('--out', type=Path, help='the game folder to make or update')
    ap.add_argument('--pc', action='store_true', help='for PPSSPP: the image instead of disc/ (over 4 GB, not possible on a memory card)')
    ap.add_argument('--only', help='steps, with commas: ' + ', '.join(STEPS))
    ap.add_argument('--force', action='store_true', help='make the steps again even if they are current')
    ap.add_argument('--status', action='store_true', help='only say what is there')
    ap.add_argument('--work', type=Path, default=ROOT.parent / 'convert_work', help='folder for the unpacked disc and other temporary files (about 7 GB)')
    ap.add_argument('--program', type=Path, help='folder with the EBOOT.PBP to install')
    ap.add_argument('--test-program', type=Path, help='folder with the HYB_BTLTEST=1 EBOOT.PBP (step models)')
    ap.add_argument('--movies', type=Path, help='take these converted movies instead of making them')
    ap.add_argument('--background', help='for the PSP menu: a name shown by --backgrounds or a picture file; without it the last choice stays')
    ap.add_argument('--music', help='for the PSP menu: a name shown by --musics, a sound file, or none; without it the last choice stays')
    ap.add_argument('--music-start', type=float, default=0, metavar='SECOND', help='where the music starts (about 17 seconds are used)')
    ap.add_argument('--musics', action='store_true', help='only list the music to choose from')
    ap.add_argument('--listen', action='store_true', help='only write the chosen music as menu/listen.wav into the folder for temporary files')
    ap.add_argument('--save-screen', choices=('psp', 'game'), help="the PSP's own save screen or the game's window; without it the last choice stays (at first: psp)")
    ap.add_argument('--screen', choices=('wide', '4x3', 'stretch'), help='wide: the 3D view fills the screen, text and menus keep their shape; 4x3: as on the PS2, with black bars; stretch: the 4:3 picture over the whole screen; without it the last choice stays (at first: wide)')
    ap.add_argument('--backgrounds', action='store_true', help='only make the backgrounds to choose from, and list them')
    ap.add_argument('--jobs', type=int, default=max(1, min(8, (os.cpu_count() or 2) // 2)))
    ap.add_argument('--anyway', action='store_true', help='accept a disc image with changed files')
    ap.add_argument('--dev-check', action='store_true', help=argparse.SUPPRESS)
    ap.add_argument('--accept', action='store_true', help=argparse.SUPPRESS)
    a = ap.parse_args()
    if a.dev_check:
        return dev_check(a.accept)
    if a.musics:
        for n, b in songs().items():
            say(f'  {n:26} {b["seconds"] // 60}:{b["seconds"] % 60:02}  {b["title"]}')
        return 0
    if not 0 <= a.music_start < 36000:
        raise Stop('--music-start is a number of seconds, 0 or more.')
    if a.music_start and not a.music:
        raise Stop('--music-start needs --music.')
    if a.music:
        music_id(a.music)  # says it when there is none
        long = songs().get(a.music, {}).get('seconds')
        if long and a.music_start > long - 5:
            raise Stop(f'{a.music} is only {long} seconds long: start it at least 5 seconds before its end.')
    if a.listen:
        if not a.music or a.music == 'none':
            raise Stop('--listen needs --music.')
        a.out = a.work / 'menu'
        j = Job(a)
        tool('ffmpeg', 'the music', j.work)
        _, music = music_choice(j, a.out)
        disc, to = j.disc, j.work / 'menu' / 'listen.wav'
        to.unlink(missing_ok=True)
        j.tool('menu', 'make_xmb.py', disc, j.work / 'menu', *music, '--listen', to)
        say(f'To listen to: {to}')
        return 0
    if a.background:
        background_id(a.background)  # says it when there is none
        if Path(a.background).expanduser().is_file():
            a.background = str(Path(a.background).expanduser().resolve())
            try:
                from PIL import Image
                Image.open(a.background).load()
            except ImportError:
                pass  # the step says so
            except Exception as e:  # Pillow has many, for every kind of damage
                raise Stop(f'{a.background} cannot be read as a picture: {e}')
    if a.backgrounds:
        a.out = a.out or a.work / 'menu'
        j = Job(a)
        menu_parts(j, j.disc, j.work / 'menu')
        for n, b in json.loads((HERE / 'menu_backgrounds.json').read_text(encoding='utf-8')).items():
            if (j.work / 'menu' / 'backgrounds' / f'{n}.png').exists():
                say(f'  {n:14} {b["title"]}')
        say(f'All of them on one picture: {j.work / "menu" / "backgrounds.png"}')
        return 0
    if not a.out:
        ap.error('--out is needed')
    steps = list(STEPS) if not a.only else a.only.replace(' ', '').split(',')
    for s in steps:
        if s not in STEPS:
            raise Stop(f'No step "{s}". Steps: {", ".join(STEPS)}')
    if a.status:
        state = load_state(a.out)
        for s in STEPS:
            say(f'{s:8} {fresh(s, state, a.out, a) or "ok"}')
        return 0
    if a.iso:
        check_iso(a.iso)  # before anything is written
        a.image, a.elf = image_of(a.iso), iso_program(a.iso)
    out, work = a.out.resolve(), a.work.resolve()
    if work == out or work in out.parents:
        raise Stop(f'The game folder must not be the folder for temporary files or lie in it: {work}')
    j = Job(a)
    state, left = load_state(j.out), []
    if a.save_screen:
        set_save_screen(j.out, a.save_screen)
    if a.screen:
        set_screen_mode(j.out, a.screen)
    j.state = state
    for s in steps:
        why = 'asked for' if a.force else fresh(s, state, j.out, a)
        if not why:
            say(f'{s:8} ok')
            continue
        say(f'{s:8} {why}: making it ...')
        t = time.time()
        (j.logs / f'{s}.log').unlink(missing_ok=True)  # the window reads how far a step is from it
        try:
            files = STEPS[s](j)
        except Stop as e:
            if a.only or s not in OPTIONAL:
                raise
            left.append(s)
            say(f'{s:8} left out: {e}')
            continue
        before = state.get(s, {})
        state[s] = {'version': wanted().get(s, 1), 'files': {n: (j.out / n).stat().st_size for n in files}}
        state[s]['new'] = [*before.get('new', ()), *files, *(['p3data.ver'] if before.get('version') != state[s]['version'] else [])]  # to_card
        if s != 'program':
            known = j.work / 'disc' / 'checked.json'
            state[s]['image'] = getattr(a, 'image', None) or (json.loads(known.read_text()) if known.exists() else {}).get('image', ORIGINAL)
        if s == 'data':
            state[s]['source'] = source_of('data')
        if s == 'program':
            state[s]['source'] = hashlib.md5((a.program / 'EBOOT.PBP').read_bytes()).hexdigest()
            state[s]['sources'] = program_sources(a.program)
            old = before.get('menu_id')
            state[s].update(menu=j.menu, menu_id=background_id(a.background) if a.background else old if j.menu == before.get('menu') and old else j.menu, music_id=j.music)
        save_state(j.out, state)  # after every step: a run that is stopped goes on where it was
        say(f'{s:8} done, {sum(state[s]["files"].values()) >> 20} MB in {time.time() - t:.0f} s')
    say('Ready: ' + str(j.out) + (f' (without {", ".join(left)})' if left else ''))
    if to_card(state) and not a.pc:
        say('New or changed, copy to P3FESPSP on the memory card: ' + to_card(state))
    for x in state.values():  # said: the next run begins with none; a stopped run keeps them
        x.pop('new', None)
    save_state(j.out, state)
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Stop as e:
        sys.exit(f'convert.py: {e}')
    except OSError as e:
        sys.exit(f'convert.py: {disk_problem(e)}')
    except KeyboardInterrupt:
        sys.exit('\nstopped; the next run goes on from here')
