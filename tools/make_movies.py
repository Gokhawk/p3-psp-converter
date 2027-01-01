#!/usr/bin/env python3
"""make_movies.py: the game's movies (CRI SFD: MPEG video + ADX sound, in DATA.CVM) -> what the port's player reads (port/hyb_movie.c):
<NAME>.p4v (H.264, 480x272) + <NAME>.wav (IMA ADPCM, 44.1 kHz stereo).

  python3 tools/make_movies.py DISC_FOLDER OUT_FOLDER [--jobs N] [--crf 20] [NAME ...]

The PS2 shows a movie 1:1 in its 640x448 picture on a 4:3 screen; the result keeps those proportions (black bars). A movie whose
two files exist is left alone, so a stopped run goes on where it was. Each result is compared with the source at three pictures.
Needs ffmpeg with libx264. The P4V1 file and the encoder's settings are persona4-psp's (tools/psp_video.py, MIT, see
third_party/persona4-psp/LICENSE): a head, SPS, PPS, then for every picture its size, its time (90 kHz) and its access unit."""
import argparse, concurrent.futures, math, os, re, struct, subprocess, sys, time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE)]
import cvm_index as cvm  # noqa: E402

W, H, NUM, DEN = 480, 272, 30000, 1001
HEAD = struct.Struct('<4s15I')
MAX_PACKET = 256 * 1024  # port/hyb_movie.c
# one thread: with more, x264's rate limit gives another file each time
EXACT = ['-fflags', '+bitexact', '-flags', '+bitexact', '-map_metadata', '-1']  # the same file from the same source


def call(cmd):
    r = subprocess.run([str(c) for c in cmd], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if r.returncode:
        raise RuntimeError(f'{cmd[0]}: ' + r.stderr.decode(errors='replace').strip()[-600:])
    return r.stdout


def access_units(es):
    """an Annex B stream -> SPS, PPS, one list of slices per picture (each picture here is one slice or more; the first has first_mb 0)"""
    sps = pps = None
    out, marks = [], [m for m in re.finditer(rb'\x00\x00\x01', es)]
    for m, after in zip(marks, marks[1:] + [None]):
        nal = es[m.end():after.start() if after else len(es)].rstrip(b'\0')
        kind = nal[0] & 31
        if kind == 7 or kind == 8:
            if (sps if kind == 7 else pps) not in (None, nal):
                raise RuntimeError('the parameter sets change inside the movie')
            sps, pps = (nal, pps) if kind == 7 else (sps, nal)
        elif kind in (1, 5):
            if nal[1] & 0x80:  # first_mb_in_slice = 0
                out.append([])
            out[-1].append(nal)
    if not sps or not pps or not out:
        raise RuntimeError('no H.264 pictures')
    return sps, pps, out


def write_p4v(es, target, samples):
    sps, pps, units = access_units(es)
    packets = [b''.join(struct.pack('>I', len(n)) + n for n in u) for u in units]
    most = max(map(len, packets))
    if most > MAX_PACKET:
        raise RuntimeError(f'a picture has {most} bytes, the player takes {MAX_PACKET}')
    with open(target, 'wb') as f:
        f.write(HEAD.pack(b'P4V1', 1, W, H, NUM, DEN, len(packets), most, len(sps), len(pps), 44100, 2, samples, 0, 0, 0) + sps + pps)
        for i, p in enumerate(packets):
            f.write(struct.pack('<II', len(p), i * 90000 * DEN // NUM) + p)
    return len(packets)


def read_p4v(path):
    """the stream back out of the file, for the check"""
    b = Path(path).read_bytes()
    h = HEAD.unpack_from(b)
    at, code = HEAD.size + h[8] + h[9], b'\0\0\0\1'
    out = [code, b[HEAD.size:HEAD.size + h[8]], code, b[HEAD.size + h[8]:at]]
    for _ in range(h[6]):
        size = struct.unpack_from('<I', b, at)[0]
        p, at = at + 8, at + 8 + size
        while p < at:
            n = struct.unpack_from('>I', b, p)[0]
            out += [code, b[p + 4:p + 4 + n]]
            p += 4 + n
    if at != len(b):
        raise RuntimeError('the .p4v file has a wrong length')
    return b''.join(out)


def pictures(path, before, at):
    """the pictures number AT of a file. By number: a seek in an SFD, which has no index, lands some pictures off."""
    sel = "select='%s',format=yuv420p" % '+'.join('eq(n\\,%d)' % k for k in at)
    raw = call(['ffmpeg', '-v', 'error', '-i', path, '-map', '0:v:0', '-vf', before + sel + ',format=gray', '-fps_mode', 'passthrough', '-f', 'rawvideo', '-'])
    return [raw[i:i + W * H] for i in range(0, len(raw), W * H)]


def psnr(x, y):
    import numpy as np
    d = np.frombuffer(x, np.uint8).astype(int) - np.frombuffer(y, np.uint8)
    return 10 * math.log10(65025 / max(float((d * d).mean()), 0.01))


def convert(cvm, at, size, name, out, crf):
    t0, work = time.time(), out / 'work'
    sfd, es, p4v, wav, back = (work / (name + x) for x in ('.sfd', '.264', '.p4v', '.wav', '.back.264'))
    with open(cvm, 'rb') as f, open(sfd, 'wb') as o:
        f.seek(at)
        while size:
            b = f.read(min(size, 1 << 22))
            if not b:
                raise RuntimeError('DATA.CVM ends too early')
            o.write(b); size -= len(b)
    lines = int(call(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries', 'stream=height', '-of', 'csv=p=0', sfd]).split()[0].strip(b','))
    shape = 4 / 3 * 448 / lines  # of the picture; the lines are shown 1:1, 448 fill the screen
    w, h = (W, round(W / shape / 2) * 2) if shape > W / H else (round(H * shape / 2) * 2, H)
    fit = f'fps={NUM}/{DEN},scale={w}:{h}:flags=lanczos+accurate_rnd,setsar=1,format=yuv420p,pad={W}:{H}:{(W - w) // 4 * 2}:{(H - h) // 4 * 2}'  # even places: colours lie on every second point
    ff = ['ffmpeg', '-v', 'error', '-y', '-i', sfd]
    call(ff + ['-map', '0:v:0', '-an', '-vf', fit, '-c:v', 'libx264', '-profile:v', 'baseline', '-level:v', '3.0', '-preset', 'medium',
               '-crf', crf, '-maxrate', '1500k', '-bufsize', '1500k', '-g', '30', '-threads', '1', '-x264-params', 'bframes=0:ref=1:weightp=0'] + EXACT + ['-f', 'h264', es])
    call(ff + ['-map', '0:a:0', '-vn', '-af', 'aresample=44100:async=1:first_pts=0', '-ac', '2', '-c:a', 'adpcm_ima_wav', '-block_size', '2048'] + EXACT + [wav])
    sound = float(call(['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'csv=p=0', wav]))
    n = write_p4v(es.read_bytes(), p4v, round(sound * 44100))
    back.write_bytes(read_p4v(p4v))
    look = sorted({n * k // 10 for k in (3, 5, 7)})
    ours, theirs = pictures(back, '', look), pictures(sfd, fit + ',', look)
    if len(ours) != len(look) or len(theirs) != len(look):
        raise RuntimeError(f'{len(ours)} / {len(theirs)} pictures to compare, not {len(look)}')
    db = min(map(psnr, ours, theirs))
    if db < 30:
        raise RuntimeError(f'the pictures differ from the source ({db:.1f} dB)')
    os.replace(wav, out / wav.name)
    os.replace(p4v, out / p4v.name)
    for p in (sfd, es, back):
        p.unlink()
    total = (out / p4v.name).stat().st_size + (out / wav.name).stat().st_size
    return f'{name:<12} {n:6} pictures {n * DEN / NUM:7.2f} s, sound {sound:7.2f} s, picture {w}x{h}, {db:.1f} dB at worst, {total / 1e6:5.1f} MB, took {time.time() - t0:.0f} s'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('disc', type=Path)
    ap.add_argument('out', type=Path)
    ap.add_argument('names', nargs='*')
    ap.add_argument('--jobs', type=int, default=4)
    ap.add_argument('--crf', type=int, default=20, help='smaller = better and larger')
    a = ap.parse_args()
    with (a.disc / 'DATA.CVM').open('rb') as f:
        found = {Path(p).stem.upper(): (cvm.CVM_BASE + lba * cvm.SECTOR, size) for p, lba, size in cvm.walk(f, cvm.CVM_BASE, *cvm.root(f, cvm.CVM_BASE))
                 if p.upper().startswith('SFD/') and p.upper().endswith('.SFD')}
    if not found:
        sys.exit('no movies in the file list')
    unknown = [n for n in a.names if n not in found]
    if unknown:
        sys.exit('no such movie: ' + ', '.join(unknown))
    (a.out / 'work').mkdir(parents=True, exist_ok=True)
    todo = [n for n in sorted(a.names or found, key=lambda n: -found[n][1]) if not all((a.out / (n + x)).exists() for x in ('.p4v', '.wav'))]
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(max(1, a.jobs)) as ex:  # the work is done by ffmpeg
        run = {ex.submit(convert, a.disc / 'DATA.CVM', found[n][0], found[n][1], n, a.out, a.crf): n for n in todo}
        for r in concurrent.futures.as_completed(run):
            try:
                print(r.result(), flush=True)
            except Exception as e:
                bad += 1
                print(f'{run[r]}: FAILED: {e}', flush=True)
    print(f'movies: {len(todo) - bad} made, {len(a.names or found) - len(todo)} were there, {bad} failed')
    sys.exit(bad != 0)


if __name__ == '__main__':
    main()
