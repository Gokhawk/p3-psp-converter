#!/usr/bin/env python3
"""make_launcher.py: builds P3-Converter.exe (launcher/launcher.c), the starter of the converter for Windows.

  python3 tools/make_launcher.py W64DEVKIT OUT.exe

W64DEVKIT: the unpacked folder of w64devkit (the one convert.py downloads on Windows: work/windows_tools/gcc/...). On Linux its gcc runs
in Wine. The icon is drawn here. Needs Pillow."""
import os, shutil, subprocess, sys, tempfile
from pathlib import Path
from PIL import Image, ImageDraw, ImageFilter

HERE = Path(__file__).resolve().parent / 'launcher'


def moon(n=1024):
    """a full moon on a round night sky, colours of convert_gui.py"""
    im = Image.new('RGBA', (n, n))
    d = ImageDraw.Draw(im)
    box = lambda x, y, r: [(x - r) * n, (y - r) * n, (x + r) * n, (y + r) * n]
    d.ellipse(box(.5, .5, .49), fill='#0b1d47', outline='#2a55a8', width=n // 40)
    glow = Image.new('RGBA', (n, n))
    ImageDraw.Draw(glow).ellipse(box(.5, .5, .34), fill='#6fe3ff')
    im.alpha_composite(glow.filter(ImageFilter.GaussianBlur(n / 18)))
    d.ellipse(box(.5, .5, .31), fill='#f2f8ff')
    for x, y, r in ((.41, .42, .075), (.58, .37, .04), (.60, .57, .09), (.44, .64, .045)):
        d.ellipse(box(x, y, r), fill='#c5d9f2')
    return im


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    kit, out = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    wine = [] if os.name == 'nt' else ['wine']
    env = {**os.environ}
    if wine:
        env['WINEPATH'] = 'Z:' + str(kit / 'bin').replace('/', '\\')
    else:
        env['PATH'] = f"{kit / 'bin'};{env['PATH']}"
    with tempfile.TemporaryDirectory() as t:
        for f in ('launcher.c', 'launcher.rc', 'launcher.manifest'):
            shutil.copy(HERE / f, t)
        moon().save(Path(t) / 'moon.ico', sizes=[(s, s) for s in (16, 24, 32, 48, 64, 128, 256)])
        for c in (['windres', '-O', 'coff', 'launcher.rc', 'res.o'],
                  ['gcc', '-O2', '-Wall', '-Wextra', '-municode', '-mwindows', '-static', '-s', '-Wl,--no-insert-timestamp', '-o', 'out.exe', 'launcher.c', 'res.o',
                   '-lwinhttp', '-lbcrypt', '-lcomctl32', '-lshell32']):
            subprocess.run([*wine, str(kit / 'bin' / (c[0] + '.exe')), *c[1:]], cwd=t, env=env, check=True)
        shutil.copyfile(Path(t) / 'out.exe', out)
    print(f'{out}: {out.stat().st_size >> 10} KB')


if __name__ == '__main__':
    main()
