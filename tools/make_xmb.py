#!/usr/bin/env python3
"""make_xmb.py DISC_FOLDER OUT [--background NAME|PICTURE] [--music ID]: what the PSP's menu (XMB) shows and plays for the game, all
made from the user's own disc:

  ICON0.PNG 144x80   the game's logo             ICON1.PMF  the same, moving
  PIC0.PNG  310x180  the logo over the background SND0.AT3   17 seconds of music (menu_music.json)
  PIC1.PNG  480x272  the background: one of menu_backgrounds.json or a picture of your own

OUT/backgrounds holds every background, OUT/backgrounds.png shows them together. What is there is kept. DISC_FOLDER holds DATA.CVM and
BGM.CVM. Films need ffmpeg, the music needs ffmpeg and g++ (it downloads and builds the ATRAC3 encoder atracdenc, LGPL 2.1): without them
only these parts are missing. No picture or sound is part of this package: the result shows the game's art, it is for the owner of the disc."""
import argparse, concurrent.futures, hashlib, io, json, os, shutil, struct, subprocess, sys, tempfile, zipfile
from pathlib import Path
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageEnhance, ImageFilter, ImageFont, ImageOps
sys.path.insert(0, str(Path(__file__).resolve().parent))
import cvm_index as cvm  # noqa: E402
import psmf  # noqa: E402
from hostos import EXE, WINDOWS  # noqa: E402

FILE = 'OPED/OP_TITLE.BIN'
LETTERS, MOON, CLOUDS, RED = 3, 22, 15, 11  # textures of the file, in their order
SIZES = {LETTERS: (256, 512), MOON: (256, 256), CLOUDS: (512, 512), RED: (128, 128)}
OWN = 'own_picture'
SLOTS = ('PARAM.SFO', 'ICON0.PNG', 'ICON1.PMF', 'PIC0.PNG', 'PIC1.PNG', 'SND0.AT3', 'DATA.PSP', 'DATA.PSAR')
LANCZOS = Image.LANCZOS
HERE = Path(__file__).resolve().parent
BACKGROUNDS = json.loads((HERE / 'menu_backgrounds.json').read_text(encoding='utf-8'))
DEFAULT = next(iter(BACKGROUNDS))
MUSIC = json.loads((HERE / 'menu_music.json').read_text(encoding='utf-8'))
NO_MUSIC = 'none'
VERSION = '2'  # raise it when a recipe changes: everything is made again
SIZE = (480, 272)
SOUND_AND_ICON = 500000  # bytes; the menu plays neither when ICON1 and SND0 are larger together
MUSIC_BYTES = 290064
ENCODER = {  # ATRAC3 encoder: name -> (address, sum of the files used here)
    'atracdenc': ('https://github.com/dcherednik/atracdenc/archive/cb170709f836cb43dc0312455188c791159d81dc.zip', '0d4aad33aaab96aef84682b90ad6301af0df0883e13095c518ff1eca65b6a819'),
    'libgha': ('https://github.com/dcherednik/libgha/archive/00a95243254cfb1e43b05888ebc68e9aa401507a.zip', '17ad0d0ad62fcad1468ac08ad846fa4514f0dd8d7f1a9c63f49fea176ae57597')}


def tmx(d, o):
    """an Atlus TMX texture as RGBA: 8 or 4 bits with a 32-bit palette, the only kinds needed here"""
    npal, pal_format, w, h, fmt = struct.unpack_from('<BBHHB', d, o + 16)
    n = {0x13: 256, 0x14: 16}.get(fmt)
    if not n or not npal or pal_format:
        return None
    p = o + 0x40
    pal = np.frombuffer(d, np.uint8, n * 4, p).reshape(-1, 4).copy()
    pal[:, 3] = np.minimum(pal[:, 3].astype(int) * 2, 255)
    p += n * 4 * npal
    if n == 256:  # the PS2's order of a 256 colour palette
        i = np.arange(256)
        pal = pal[(i & 0xe7) | (i & 8) << 1 | (i & 16) >> 1]
        b = np.frombuffer(d, np.uint8, w * h, p)
    else:
        b = np.frombuffer(d, np.uint8, w * h // 2, p)
        b = np.stack([b & 15, b >> 4], 1).reshape(-1)
    return Image.fromarray(pal[b].reshape(h, w, 4), 'RGBA')


def disc_file(disc, name, container='DATA'):
    with (disc / f'{container}.CVM').open('rb') as f:
        for path, lba, size in cvm.walk(f, cvm.CVM_BASE, *cvm.root(f, cvm.CVM_BASE)):
            if path.upper() == name:
                f.seek(cvm.CVM_BASE + lba * cvm.SECTOR)
                return f.read(size)
    raise ValueError(f'{name} is not on this disc')


def textures(disc):
    d = disc_file(disc, FILE)
    found, o, n = {}, d.find(b'TMX0'), 0
    while o >= 0:
        if n in SIZES:
            found[n] = tmx(d, o - 8)
            if found[n] is None or found[n].size != SIZES[n]:
                raise ValueError(f'{FILE}: texture {n} is not the expected one')
        n, o = n + 1, d.find(b'TMX0', o + 4)
    if len(found) != len(SIZES):
        raise ValueError(f'{FILE}: only {n} textures')
    return found


def piece(im, box, rgb=None):
    """a part of a texture without its empty border, in one colour if asked"""
    p = im.crop(box)
    p = p.crop(p.getchannel('A').point(lambda v: 255 * (v > 40)).getbbox())
    if rgb:
        a = p.getchannel('A')
        p = Image.new('RGBA', p.size, rgb + (0,))
        p.putalpha(a)
    return p


def logo(t, w):
    """the game's logo, w pixels wide, transparent; put together at 4 times the size"""
    s, white = w * 4 / 170, (255, 255, 255)
    im = Image.new('RGBA', (round(170 * s), round(70 * s)), (0, 0, 0, 0))

    def put(p, x, y, pw, ph):
        im.alpha_composite(p.resize((round(pw * s), round(ph * s)), LANCZOS), (round(x * s), round(y * s)))
    put(piece(t[LETTERS], (0, 362, 180, 446), white), 4, 3, 105, 49)
    put(piece(t[LETTERS], (0, 332, 194, 359), white), 0, 55, 113, 13)
    im.alpha_composite(Image.new('RGBA', (round(52 * s), round(67 * s)), (255, 255, 255, 255)), (round(117 * s), round(s)))
    put(piece(t[RED], (0, 0, 128, 128)), 116.5, 0, 53, 69)
    return im.resize((w, round(w * 70 / 170)), LANCZOS)


def glow(im, top, xy, r, k=1.6):
    """top on im, with a dark halo that keeps it readable on any background"""
    a = Image.new('L', im.size, 0)
    a.paste(top.getchannel('A'), xy)
    a = a.filter(ImageFilter.GaussianBlur(r)).point(lambda v: min(255, int(v * k)))
    g = Image.new('RGBA', im.size, (0, 10, 25, 0))
    g.putalpha(a)
    im.alpha_composite(g)
    im.alpha_composite(top, xy)


def grade(im, sat, mul, off):
    a = np.asarray(ImageEnhance.Color(im.convert('RGB')).enhance(sat)).astype(float) * np.array(mul) + np.array(off)
    return Image.fromarray(a.clip(0, 255).astype('uint8'))


def blue_moon(t):
    W, H = 1920, 1088  # 4 times the screen
    night = t[CLOUDS].convert('RGB')
    c = grade(night.resize((W, W), LANCZOS).crop((0, 200, W, 200 + H)), .8, (.42, .72, 1.25), (0, 6, 22)).convert('RGBA')
    # the moon with a soft edge, and its light on the clouds
    m = t[MOON].crop((12, 21, 244, 229)).resize((760, 760), LANCZOS)
    moon = ImageOps.colorize(ImageOps.autocontrast(m.convert('L')), (18, 60, 96), (225, 250, 255), (110, 190, 215)).convert('RGBA')
    disc = Image.new('L', (760, 760), 0)
    ImageDraw.Draw(disc).ellipse((14, 14, 746, 746), fill=255)
    moon.putalpha(ImageChops.multiply(m.getchannel('A'), disc.filter(ImageFilter.GaussianBlur(3))))
    x, y = 1160, 40
    halo = Image.new('L', (W, H), 0)
    ImageDraw.Draw(halo).ellipse((x - 40, y - 40, x + 800, y + 800), fill=190)
    light = Image.new('RGBA', (W, H), (90, 190, 230, 0))
    light.putalpha(halo.filter(ImageFilter.GaussianBlur(110)))
    c.alpha_composite(light)
    c.alpha_composite(moon, (x, y))
    # clouds before its lower half
    near = night.resize((W, 1300), LANCZOS).crop((0, 212, W, 1300))
    down = np.mgrid[0:H, 0:W][0] / H
    fog = grade(near, .6, (.35, .65, 1.1), (0, 10, 30)).convert('RGBA')
    fog.putalpha(Image.fromarray((np.asarray(near.convert('L')) / 255. * np.clip((down - .45) / .4, 0, 1) * 230).clip(0, 255).astype('uint8')))
    c.alpha_composite(fog)
    # the silhouette, looking away from the menu's text
    who = ImageOps.mirror(t[LETTERS].crop((0, 0, 256, 330))).resize((round(256 * 2.3), round(330 * 2.5)), LANCZOS)
    dark = Image.new('RGBA', who.size, (7, 14, 34, 0))
    dark.putalpha(who.getchannel('A'))
    c.alpha_composite(dark, (1290, H - dark.height + 8))
    b = c.convert('RGB').resize((480, 272), LANCZOS)
    across = np.mgrid[0:272, 0:480][1] / 480
    return Image.fromarray((np.asarray(b) * (1 - .35 * np.clip((.62 - across) / .3, 0, 1))[..., None]).clip(0, 255).astype('uint8'))


def over(t):
    """PIC0"""
    p = Image.new('RGBA', (310, 180), (0, 0, 0, 0))
    glow(p, logo(t, 122), (10, 114), 6)
    try:
        font = ImageFont.load_default(10)
    except TypeError:  # Pillow before 10.1 has no font with sizes: the logo alone
        return p
    text, x = Image.new('RGBA', p.size, (0, 0, 0, 0)), 46
    draw = ImageDraw.Draw(text)
    for c in 'PSP PORT':
        draw.text((x, 166), c, font=font, fill=(190, 235, 250, 255))
        x += draw.textlength(c, font=font) + 3
    glow(p, text, (0, 0), 3)
    return p


def icon(t, bg):
    im, top = bg.convert('RGBA'), logo(t, 112)
    glow(im, top, ((144 - top.width) // 2, (80 - top.height) // 2), 5, 1.9)
    return im.convert('RGB')


def blue_icon(t):
    c = t[CLOUDS].convert('RGB').resize((288, 288), LANCZOS).crop((100, 60, 244, 140))
    return icon(t, grade(c, .8, (.45, .78, 1.4), (0, 8, 28)))


# --- pictures of the films: P3CT006 = the pan up Tartarus, P3CTOP and P3CTOP2 = the two openings
TOWER, PAN, FADE = 1195, range(1082, 1206), 14  # the still, the moving icon; its last pictures fade into the first
TINT = (.75, .88, 1.12)


def film(disc, name, numbers):
    """pictures by number (29.97 a second) -> {number: picture} in the shape the PS2 shows them (640x448 points fill a 4:3 screen)"""
    numbers = sorted(set(numbers))
    with tempfile.TemporaryDirectory() as t:
        src = Path(t) / 'film.sfd'
        src.write_bytes(disc_file(disc, f'SFD/{name}.SFD'))
        probe = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries', 'stream=height', '-of', 'csv=p=0', str(src)],
                               capture_output=True, text=True, check=True).stdout
        h = int(probe.split()[0].strip(','))
        w = round(4 / 3 * 448)
        runs = []  # ffmpeg takes about a hundred terms, a pan has more pictures
        for n in numbers:
            if runs and runs[-1][1] == n - 1:
                runs[-1][1] = n
            else:
                runs.append([n, n])
        pick = '+'.join(f'between(n\\,{a}\\,{b})' for a, b in runs)
        raw = subprocess.run(['ffmpeg', '-v', 'error', '-i', str(src), '-map', '0:v:0', '-vf',
                              f"fps=30000/1001,select='{pick}',scale={w}:{h}:flags=lanczos+accurate_rnd,format=rgb24", '-fps_mode', 'passthrough',
                              '-frames:v', str(len(numbers)), '-f', 'rawvideo', '-'], capture_output=True, check=True).stdout
    if len(raw) != len(numbers) * w * h * 3:
        raise ValueError(f'{name}: some pictures are missing')
    return {n: Image.frombytes('RGB', (w, h), raw[i * w * h * 3:(i + 1) * w * h * 3]) for i, n in enumerate(numbers)}


def fit(im, focus=(.5, .5)):
    """fills the screen, the rest is cut off"""
    k = max(SIZE[0] / im.width, SIZE[1] / im.height)
    im = im.resize((max(SIZE[0], round(im.width * k)), max(SIZE[1], round(im.height * k))), LANCZOS)
    x, y = (round((a - s) * f) for a, s, f in zip(im.size, SIZE, focus))
    return im.crop((x, y, x + SIZE[0], y + SIZE[1]))


def shade(im):
    """a darker band where the menu writes the title in white; nothing on a dark picture"""
    a = np.asarray(im.convert('RGB')).astype(float)
    down = np.mgrid[0:272, 0:480][0]
    s = np.clip((a[110:165, 170:].mean() - 60) / 160, 0, .72)
    return Image.fromarray((a * (1 - s * np.exp(-((down - 137) / 48.) ** 2))[..., None]).astype('uint8'))


def from_film(im):
    a = np.asarray(im).max(2) > 24  # the black border, not a dark corner of the picture
    rows, cols = np.nonzero(a.mean(1) > .02)[0], np.nonzero(a.mean(0) > .02)[0]
    if len(rows) > 100 and len(cols) > 100:
        im = im.crop((cols[0] + 2, rows[0] + 2, cols[-1] - 1, rows[-1] - 1))
    return shade(fit(im))


def from_disc(disc, name, tint=None):
    """a picture file; with a tint: a figure with transparency at the right on a soft gradient, calm where the title stands"""
    im = tmx(disc_file(disc, name), 0)
    if im is None:
        raise ValueError(f'{name}: unknown picture format')
    if not tint:  # a whole screen of the PS2
        return shade(fit(im.convert('RGB').resize((640, 448))))
    down, across = np.mgrid[0:272, 0:480]
    k = np.clip(1.15 - np.hypot((across - 350) / 420, (down - 120) / 300), .12, 1)[..., None]
    bg = Image.fromarray((np.array(tint) * k).astype('uint8')).convert('RGBA')
    im = im.crop(im.getchannel('A').point(lambda v: 255 * (v > 20)).getbbox())
    r = min(290 / im.width, 268 / im.height)
    im = im.resize((round(im.width * r), round(im.height * r)), LANCZOS)
    bg.alpha_composite(im, (478 - im.width, 272 - im.height))
    return shade(bg)


def tower(im):
    """a picture of the pan, 480x272, without the film's edges"""
    im = im.resize((442, 272), LANCZOS)
    return im.crop((3, 2, 441, 250)).resize(SIZE, LANCZOS)


def tartarus(im):
    a = np.asarray(grade(tower(im), .95, TINT, (0, 2, 8)))
    down, across = np.mgrid[0:272, 0:480] / np.array([272, 480])[:, None, None]
    m = 1 - .5 * np.clip((.66 - across) / .12, 0, 1) * np.exp(-((down - .6) / .3) ** 2)
    return Image.fromarray((a * m[..., None]).clip(0, 255).astype('uint8'))


def moving(t, pan, blue):
    """ICON1.PMF: the pan up the tower with the logo, a loop of 3.7 seconds"""
    def look(im):
        im = grade(tower(im).crop((30, 0, 480, 250)).resize((288, 160), LANCZOS), 1, (.78, .9, 1.12), (0, 0, 0))
        if not blue:
            return im
        r, g, b = np.moveaxis(np.asarray(im).astype(float), 2, 0)
        return Image.fromarray(np.stack([.35 * r + .15 * g, .55 * g + .2 * b, .75 * g + .55 * b + 10], -1).clip(0, 255).astype('uint8'))
    top, base, raw = logo(t, 150), [pan[n] for n in PAN], b''
    n = len(base) - FADE
    small = [look(im) for im in base]
    for k in range(n):
        im = (small[k] if k >= FADE else Image.blend(small[n + k], small[k], k / FADE)).convert('RGBA')
        glow(im, top, (130, 90), 7, 1.9)
        raw += im.convert('RGB').resize((144, 80), LANCZOS).tobytes()
    for crf in range(10, 40, 2):  # as good as the room allows
        es = subprocess.run(['ffmpeg', '-v', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', '144x80', '-r', '30000/1001', '-i', '-', '-c:v', 'libx264',
                             '-pix_fmt', 'yuv420p', '-profile:v', 'main', '-level:v', '2.1', '-preset', 'slow', '-crf', str(crf), '-threads', '1',
                             '-maxrate', '961984', '-bufsize', '962000', '-x264-params',
                             'keyint=30:min-keyint=30:scenecut=0:bframes=0:ref=1:weightp=0:aud=1:nal-hrd=vbr:pic-struct=1:force-cfr=1:sar=1/1:sliced-threads=0:slices=1',
                             '-bsf:v', 'filter_units=remove_types=12', '-f', 'h264', '-'], input=raw, capture_output=True, check=True).stdout
        out = psmf.write(without_text(es), 144, 80)
        if len(out) + MUSIC_BYTES <= SOUND_AND_ICON:
            return out
    raise ValueError('the moving icon does not fit')


def without_text(es):
    """the stream without the encoder's note about itself (SEI type 5), delimiters with a 4-byte start code;
    before a key picture the note that one can start there (SEI type 6), as in files that are known to play"""
    units = es.replace(b'\0\0\0\1', b'\0\0\1').split(b'\0\0\1')[1:]
    return b''.join((b'\0\0\0\1' if u[0] & 31 in (7, 8, 9) else b'\0\0\1\6\6\1\xc4\x80\0\0\1' if u[0] & 31 == 5 else b'\0\0\1') + u for u in units if u[:2] != b'\6\5')


# --- the music
RATE, LEAD, LENGTH, OUT_FADE = 44100, .10, 17.48, 1.6  # seconds: quiet before the first note, a phrase of the song, fade at its end
LATE, SKIP = 1162, 1093  # points the encoder is late; what the file's head says about it


def encoder(out):
    """atracdenc, built from its source"""
    exe = out / 'encoder' / ('atracdenc' + EXE)
    if exe.exists():
        return exe
    from convert import Stop, download
    if not shutil.which('g++'):
        raise ValueError('"g++" is not installed')
    d = out / 'encoder'
    shutil.rmtree(d, ignore_errors=True)
    for name, (url, digest) in ENCODER.items():
        z, to = d / f'{name}.zip', d / 'src' if name == 'atracdenc' else d / 'src' / 'src' / 'lib' / 'libgha'
        try:
            download(url, z)
        except Stop as e:
            raise ValueError(str(e))
        h = hashlib.sha256()
        with zipfile.ZipFile(z) as f:
            for i in sorted(f.infolist(), key=lambda i: i.filename):
                n = i.filename.split('/', 1)[1]
                if i.is_dir() or '..' in n.split('/') or not n.startswith(('src/', 'include/', 'LICENSE')):
                    continue
                b = f.read(i)
                h.update(n.encode() + b'\0' + hashlib.sha256(b).digest())
                (to / n).parent.mkdir(parents=True, exist_ok=True)
                (to / n).write_bytes(b)
        if h.hexdigest() != digest:
            raise ValueError(f'the source of {name} is not the expected one ({h.hexdigest()})')
    src = d / 'src' / 'src'
    gha = src / 'lib' / 'libgha'
    c = [src / 'lib/fft/kissfft_impl/kiss_fft.c', src / 'lib/fft/kissfft_impl/tools/kiss_fftr.c', gha / 'src/gha.c', gha / 'src/sle.c',
         src / 'lib/liboma/src/liboma.c', src / 'atrac/atrac3plus_pqf/atrac3plus_pqf.c', src / 'atrac/at3p/ff/atrac3plusdsp.c']
    cc = [src / n for n in ('main', 'help', 'wav', 'aea', 'env', 'transient_detector', 'transient_spectral_upsampler', 'atrac1denc', 'atrac/at1/atrac1',
                            'atrac/at1/atrac1_bitalloc', 'atrac/at1/atrac1_dequantiser', 'atrac/atrac_scale', 'atrac/atrac_enc_cache', 'atrac/atrac_psy_common',
                            'oma', 'rm', 'at3', 'raw', 'atrac3denc', 'atrac/at3/atrac3', 'atrac/at3/atrac3_bitstream', 'atrac/at3p/at3p',
                            'atrac/at3p/at3p_bitstream', 'atrac/at3p/at3p_gha', 'atrac/at3p/at3p_mdct', 'atrac/at3p/at3p_tables', 'lib/mdct/mdct',
                            'lib/bs_encode/encode', 'lib/bitstream/bitstream', 'qmf/qmf')]
    cc = [p.with_name(p.name + '.cpp') for p in cc] + [HERE / 'atracdenc_wav.cpp']
    flags = ['-O2', '-ffp-contract=off', '-w', '-Dkiss_fft_scalar=float'] + [f'-I{p.as_posix()}' for p in (
        src, src / 'lib', src / 'lib/liboma/include', src / 'lib/fft/kissfft_impl', gha)]
    flags += ['-DPLATFORM_WINDOWS', '-DLIBGHA_PLATFORM_WINDOWS', f'-I{(src / "platform/win/getopt").as_posix()}'] if WINDOWS else ['-DLIBGHA_HAVE_ALLOCA_H']
    objects, running = [], []

    def finish(p):
        text = p.communicate()[0]
        if p.returncode:
            raise ValueError('the ATRAC3 encoder does not compile: ' + text.decode(errors='replace')[-800:])
    for i, p in enumerate(c + cc):
        objects.append(d / f'{i}.o')
        running.append(subprocess.Popen(['g++' if p.suffix == '.cpp' else 'gcc', '-std=c++17' if p.suffix == '.cpp' else '-std=gnu11', *flags, '-c', p.as_posix(),
                                         '-o', objects[-1].as_posix()], stdout=subprocess.PIPE, stderr=subprocess.STDOUT))
        if len(running) >= min(8, os.cpu_count() or 1):
            finish(running.pop(0))
    for p in running:
        finish(p)
    part = d / ('part' + EXE)
    finish(subprocess.Popen(['g++', *[o.as_posix() for o in objects], '-o', part.as_posix(), *(['-static', '-lshell32'] if WINDOWS else ['-lm'])],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT))
    for o in objects:
        o.unlink()
    os.replace(part, exe)
    return exe


def phrase(disc, song, file=None):
    """the part of a song that the menu plays, 16 bit stereo. SONG: a name of menu_music.json (or anything, with FILE), @ and the second
    where it starts; 0 is the first note"""
    name, start = song.rsplit('@', 1)
    source = ['-i', str(file)] if file else ['-f', 'adx', '-i', '-']
    r = subprocess.run(['ffmpeg', '-v', 'error', *source, '-map', '0:a:0', '-ss', start, '-t', '30', '-ac', '2', '-ar', str(RATE), '-f', 's16le', '-'],
                       capture_output=True, **({'stdin': subprocess.DEVNULL} if file else {'input': disc_file(disc, MUSIC[name]['disc'], 'BGM')}))
    if r.returncode:
        raise ValueError(f'{Path(file).name if file else name} cannot be read as music: {r.stderr.decode(errors="replace").strip().splitlines()[-1][:200] if r.stderr.strip() else "no sound in it"}')
    pcm = np.frombuffer(r.stdout[:len(r.stdout) & -4], '<i2').reshape(-1, 2).astype(float)
    loud = np.abs(pcm).max(1) > 60 if len(pcm) else np.zeros(0, bool)
    first = max(0, int(np.argmax(loud)) - int(LEAD * RATE)) if not float(start) and len(loud) else 0
    body = pcm[first:first + int(LENGTH * RATE)].copy()
    if len(body) < 5 * RATE or not loud[first:first + len(body)].any():
        raise ValueError(f'less than 5 seconds of music from second {start} on')
    x = int(OUT_FADE * RATE)
    body[-x:] *= (np.cos(np.linspace(0, np.pi / 2, x)) ** 1.5)[:, None]
    body[:441] *= np.linspace(0, 1, 441)[:, None]
    return (body * (.85 * 32767 / np.abs(body).max())).round().astype('<i2')


def wav(pcm):
    return (b'RIFF' + struct.pack('<I', 36 + len(pcm)) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 2, RATE, RATE * 4, 4, 16)
            + b'data' + struct.pack('<I', len(pcm)) + pcm)


def music(disc, out, song, file=None):
    """SND0.AT3: a phrase of the song; its end fades out, then the menu starts it again"""
    enc, body = encoder(out), phrase(disc, song, file)
    n = len(body)
    with tempfile.TemporaryDirectory(dir=out) as t:
        (Path(t) / 'i.wav').write_bytes(wav(body.tobytes() + bytes(4 * 4096)))
        subprocess.run([str(enc.resolve()), '-e', 'atrac3', '-i', 'i.wav', '-o', 'o.at3', '--container', 'riff'], cwd=t, check=True, capture_output=True)
        r = (Path(t) / 'o.at3').read_bytes()
    at, found = 12, {}
    while at + 8 <= len(r):
        size = struct.unpack_from('<I', r, at + 4)[0]
        found[r[at:at + 4]] = r[at + 8:at + 8 + size]
        at += 8 + size + (size & 1)
    block = 384  # 132 kbit/s
    frames = -(-(n + LATE) // 1024) + 1
    if found[b'fmt '][:14] != struct.pack('<HHIIH', 0x270, 2, RATE, 16537, block) or len(found[b'data']) < frames * block:
        raise ValueError('the ATRAC3 encoder gave another format')

    def chunk(name, b):
        return name + struct.pack('<I', len(b)) + b
    rest = (chunk(b'fmt ', struct.pack('<HHIIHHHHIHHI', 0x270, 2, RATE, 16537, block, 0, 14, 1, 4096, 0, 0, 1)) + chunk(b'fact', struct.pack('<II', n, SKIP))
            + chunk(b'smpl', struct.pack('<9I6I', 0, 0, 22676, 60, 0, 0, 0, 1, 0, 0, 0, SKIP, SKIP + n - 1, 0, 0)) + chunk(b'data', found[b'data'][:frames * block]))
    data = b'RIFF' + struct.pack('<I', 4 + len(rest)) + b'WAVE' + rest
    # listen to it once: another name for "fact" makes ffmpeg keep the lead-in
    dec = np.frombuffer(subprocess.run(['ffmpeg', '-v', 'error', '-i', '-', '-f', 's16le', '-'], input=data.replace(b'fact', b'junk', 1), capture_output=True,
                                       check=True).stdout, '<i2').reshape(-1, 2)[LATE:LATE + n].astype(float)
    a = body.astype(float)  # the encoder turns the phase
    snr = 10 * np.log10((a ** 2).mean() / ((a + dec) ** 2).mean()) if len(dec) == n else -99
    print(f'music: {len(data)} bytes, {snr:.1f} dB above its error')
    if snr < 5:  # songs of the disc: 14 to 31; a wrong file: 0 or less
        raise ValueError(f'the encoded music does not sound like the original ({snr:.1f} dB)')
    return data


# --- everything
def save(im, to):
    b = io.BytesIO()
    im.save(b, 'PNG')
    keep(b.getvalue(), to)


def keep(data, to):
    to.parent.mkdir(parents=True, exist_ok=True)
    part = to.with_name(to.name + '.part')
    part.write_bytes(data)
    os.replace(part, to)


def make(disc, out, song=None, file=None):
    """all parts that are not there yet; returns the reasons for those that cannot be made"""
    done, no = out / 'version', []
    if not done.exists() or done.read_text() != VERSION:
        for n in ('backgrounds', 'icons', 'small'):
            shutil.rmtree(out / n, ignore_errors=True)
        for n in ('SND0.AT3', 'PIC0.PNG', 'backgrounds.png'):
            (out / n).unlink(missing_ok=True)
        for p in (out / 'music').glob('*@*.at3'):
            if p.name.split('@')[0] in MUSIC:  # one from a file of the user cannot be made again
                p.unlink()
        out.mkdir(parents=True, exist_ok=True)
        done.write_text(VERSION)
    pic, icons, t = out / 'backgrounds', out / 'icons', textures(disc)

    def part(what, targets, f):
        if all(p.exists() for p in targets):
            return
        try:
            f()
        except subprocess.CalledProcessError as e:
            no.append(f'{what}: {Path(e.cmd[0]).name} failed: {(e.stderr or b"") if isinstance(e.stderr, bytes) else (e.stderr or "")!r:.300}')
        except FileNotFoundError as e:
            no.append(f'{what}: "{e.filename}" is not installed')
        except (ValueError, OSError) as e:
            no.append(f'{what}: {e}')
    part('logo', [out / 'PIC0.PNG'], lambda: save(over(t), out / 'PIC0.PNG'))
    part('icon', [icons / 'blue.png'], lambda: save(blue_icon(t), icons / 'blue.png'))
    for n, b in BACKGROUNDS.items():
        if b.get('made') == 'moon':
            part(n, [pic / f'{n}.png'], lambda: save(blue_moon(t), pic / f'{n}.png'))
        elif 'disc' in b:
            part(n, [pic / f'{n}.png'], lambda: save(from_disc(disc, b['disc'], b.get('tint')), pic / f'{n}.png'))

    def pan():
        p = film(disc, 'P3CT006', [TOWER, *PAN])
        save(tartarus(p[TOWER]), pic / 'tartarus.png')
        save(icon(t, grade(tower(p[TOWER]).crop((192, 30, 480, 190)).resize((144, 80), LANCZOS), 1, TINT, (0, 0, 0))), icons / 'tartarus.png')
        for name in ('blue', 'tartarus'):
            keep(moving(t, p, name == 'blue'), icons / f'{name}.pmf')
    long = [('moving icon and Tartarus', [pic / 'tartarus.png', icons / 'tartarus.png', icons / 'blue.pmf', icons / 'tartarus.pmf'], pan)]
    for name in sorted({b['film'] for b in BACKGROUNDS.values() if 'film' in b}):
        want = {n: b['picture'] for n, b in BACKGROUNDS.items() if b.get('film') == name}

        def opening(name=name, want=want):
            p = film(disc, name, want.values())
            for n, k in want.items():
                save(from_film(p[k]), pic / f'{n}.png')
        long.append((f'pictures of the film {name}', [pic / f'{n}.png' for n in want], opening))
    song = song or f'{next(iter(MUSIC))}@0'
    at3 = out / 'music' / f'{song}.at3'
    if song != NO_MUSIC:
        long.append(('music', [at3], lambda: keep(music(disc, out, song, file), at3)))
    with concurrent.futures.ThreadPoolExecutor(4) as ex:  # the work is done by ffmpeg and g++
        for f in [ex.submit(part, *x) for x in long]:
            f.result()
    if song != NO_MUSIC and at3.exists():
        keep(at3.read_bytes(), out / 'SND0.AT3')
    else:
        (out / 'SND0.AT3').unlink(missing_ok=True)
    there = [n for n in BACKGROUNDS if (pic / f'{n}.png').exists()]
    small = out / 'small'
    if not all((small / f'{n}.png').exists() for n in there) or not (out / 'backgrounds.png').exists():
        sheet = Image.new('RGB', (4 * 246 + 6, -(-len(there) // 4) * 160 + 6), (30, 30, 30))
        draw = ImageDraw.Draw(sheet)
        for i, n in enumerate(there):
            im = Image.open(pic / f'{n}.png').convert('RGB')
            save(im.resize((160, 91), LANCZOS), small / f'{n}.png')
            x, y = 6 + i % 4 * 246, 6 + i // 4 * 160
            sheet.paste(im.resize((240, 136), LANCZOS), (x, y))
            draw.text((x + 2, y + 140), n, (255, 230, 90))
        save(sheet, out / 'backgrounds.png')
    return no


def own_picture(path):
    try:
        im = Image.open(path).convert('RGBA')
    except (OSError, ValueError, Image.DecompressionBombError) as e:
        raise ValueError(f'{path} cannot be read as a picture: {e}')
    return shade(fit(Image.alpha_composite(Image.new('RGBA', im.size, (0, 0, 0, 255)), im).convert('RGB')))


def choose(out, name):
    """background NAME, or the picture kept as OWN, as PIC1 with the icons that go with it"""
    src = out / 'own_picture.png' if name == OWN else out / 'backgrounds' / f'{name}.png'
    if not src.exists():
        raise ValueError(f'the background "{name}" is not there')
    keep(src.read_bytes(), out / 'PIC1.PNG')
    want = BACKGROUNDS.get(name, {}).get('icon', 'blue')
    for slot, end in (('ICON0.PNG', 'png'), ('ICON1.PMF', 'pmf')):
        p = out / 'icons' / f'{want}.{end}'
        if p.exists():
            keep(p.read_bytes(), out / slot)
        else:
            (out / slot).unlink(missing_ok=True)


def parts(pbp):
    if pbp[:4] != b'\0PBP':
        raise ValueError('not an EBOOT.PBP')
    at = (*struct.unpack_from('<8I', pbp, 8), len(pbp))
    return {n: pbp[at[i]:at[i + 1]] for i, n in enumerate(SLOTS)}


def put_into(pbp, folder):
    """the program with the files of folder in its menu slots; a slot that is filled already keeps what it has"""
    have, head, body = parts(pbp), [], b''
    own_icon = bool(have['ICON0.PNG'])  # a moving icon would hide it
    for n in SLOTS:
        if not have[n] and n not in ('PARAM.SFO', 'DATA.PSP', 'DATA.PSAR') and (folder / n).exists() and not (n == 'ICON1.PMF' and own_icon):
            have[n] = (folder / n).read_bytes()
    if len(have['ICON1.PMF']) + len(have['SND0.AT3']) > SOUND_AND_ICON:
        raise ValueError('moving icon and music are too large together')
    for n in SLOTS:
        head.append(40 + len(body))
        body += have[n]
    return pbp[:8] + struct.pack('<8I', *head) + body


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('disc', type=Path)
    ap.add_argument('out', type=Path)
    ap.add_argument('--background', default=DEFAULT, help='a name of menu_backgrounds.json or a picture file')
    ap.add_argument('--music', default=f'{next(iter(MUSIC))}@0', help='a name of menu_music.json, @ and the second where it starts; "none": no music')
    ap.add_argument('--music-file', type=Path, help='take the music from this file; the name in --music only says where the result is kept')
    ap.add_argument('--listen', type=Path, help='only write the phrase as this WAV file')
    a = ap.parse_args()
    if a.listen:
        try:
            keep(wav(phrase(a.disc, a.music, a.music_file).tobytes()), a.listen)
        except (ValueError, OSError) as e:
            sys.exit(f'make_xmb.py: {e}')
        return
    try:
        no = make(a.disc, a.out, a.music, a.music_file)
        name = a.background
        if name not in BACKGROUNDS and name != OWN:
            save(own_picture(Path(name).expanduser()), a.out / 'own_picture.png')
            name = OWN
        choose(a.out, name)
    except (ValueError, OSError) as e:
        sys.exit(f'make_xmb.py: {e}')
    keep(('\n'.join(no) + '\n' if no else '').encode(), a.out / 'missing.txt')  # convert.py shows it
    print('\n'.join(no) or 'all parts made')


if __name__ == '__main__':
    main()
