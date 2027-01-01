#!/usr/bin/env python3
"""make_sprites.py DISC_FOLDER OUT.bin: every 8-bit TMX image of the disc with both sides >= 256, made smaller for the PSP's
screen in advance (p3sprite.bin, read by port_p3/clut32.h sprite_pack_read; without it the PSP does the same work, 0.15-1.0 s
of CPU for each image each time it appears). The filter is the PSP's own code, cut out of clut32.h and built with the PC's gcc."""
import mmap, struct, os, re, subprocess, sys, tempfile
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path
HERE = Path(__file__).resolve().parent.parent
SRC = (HERE / 'third_party/persona4-psp/port_p3/clut32.h').read_text()

def cut(a, b):
    i = SRC.index(a); return SRC[i:SRC.index(b, i)]

C = r'''
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <malloc.h>
#define aligned_alloc(a, n) _aligned_malloc(n, a)
#define calloc(n, s) memset(_aligned_malloc((size_t)(n) * (s), 64), 0, (size_t)(n) * (s))
#define free _aligned_free
#define binary() (_setmode(0, _O_BINARY), _setmode(1, _O_BINARY))
#else
#define binary() 0
#endif
#define p4a_calloc calloc
#define p4a_free free
#define p4a_memalign(a, n) aligned_alloc(64, ((n) + 63) & ~63)
#define sceKernelGetSystemTimeLow() 0u
typedef struct { int width, height, stride; unsigned char *originalPixels; void *palette; } Raster;
''' + cut('static int swz_nearest(', 'static float swz_lanczos2') + cut('static float swz_lanczos2', '/* b493 rows') + \
    cut('typedef struct SwzJob {', '/* indices (r\'s size') + r'''
/* in: the image file's list "w h" + palette + indices on stdin; out: for each image hash, check, pw x ph texels */
int main(void)
{
    int wh[2]; static unsigned pal[256];
    binary();
    while (fread(wh, 4, 2, stdin) == 2) {
        int w = wh[0], h = wh[1], pw = (w * 3 + 3) / 4, ph = (h * 17 + 27) / 28;
        unsigned char *in = aligned_alloc(64, w * h), *out = aligned_alloc(64, w * h);
        if (fread(pal, 4, 256, stdin) != 256 || fread(in, 1, w * h, stdin) != (size_t)(w * h)) return 1;
        Raster r = { w, h, w, in, pal };
        SwzJob *j = swz_job_new(&r, out, pw, ph);
        if (!j || !swz_step(&r, j, 1)) return 1;
        unsigned hash = 2166136261u, check = 5381;
        for (int i = 0; i < w * h / 4; i++) hash = (hash ^ ((unsigned *)in)[i]) * 16777619u, check = (check * 33) ^ ((unsigned *)in)[i];
        unsigned head[4] = { hash, check, pw, ph };
        fwrite(head, 4, 4, stdout);
        for (int y = 0; y < ph; y++) fwrite(out + y * w, 1, pw, stdout);
        j->out = 0; swz_job_free(j); free(in); free(out);
    }
    return 0;
}
'''

def images(path):
    out = []
    with open(path, 'rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
        i = m.find(b'TMX0')
        while i >= 0:
            a = i - 8
            if a >= 0 and a + 0x40 <= len(m):
                npal, pfmt, w, h, fmt, mips = struct.unpack_from('<BBHHBB', m, a + 16)
                if fmt == 0x13 and npal >= 1 and pfmt == 0 and 256 <= w <= 512 and 256 <= h <= 512 and a + 0x440 + w * h <= len(m):
                    pal = struct.unpack_from('<256I', m, a + 0x40)
                    q = []
                    for k in range(256): # CSM1 order; alpha 0x80 -> 0xff
                        c = pal[k & 0xe7 | (k & 8) << 1 | (k & 16) >> 1]; al = c >> 24
                        q.append(c & 0xffffff | (255 if al >= 128 else al * 2) << 24)
                    out.append((w, h, struct.pack('<256I', *q), m[a + 0x440:a + 0x440 + w * h]))
            i = m.find(b'TMX0', i + 4)
    return out

def make(job):
    exe, part = job
    r = subprocess.run([exe], input=b''.join(struct.pack('<2i', w, h) + p + d for w, h, p, d in part), capture_output=True, check=True).stdout
    res, at = [], 0
    for w, h, p, d in part:
        hash_, check, pw, ph = struct.unpack_from('<4I', r, at); at += 16
        res.append((hash_, check, w, h, pw, ph, r[at:at + pw * ph], p)); at += pw * ph
    return res

if __name__ == '__main__':
    files = [os.path.join(d, f) for d, _, g in os.walk(sys.argv[1]) for f in g if f.upper().endswith('.CVM')]
    with tempfile.TemporaryDirectory() as t, ProcessPoolExecutor(min(8, os.cpu_count())) as ex:
        Path(t, 'a.c').write_text(C)
        subprocess.run(['gcc', '-O2', '-ffp-contract=off', '-w', '-o', t + '/a.exe', t + '/a.c', '-lm'], check=True)
        L = list(dict.fromkeys(x for r in ex.map(images, files) for x in r))
        res = [x for r in ex.map(make, [(t + '/a.exe', L[i::32]) for i in range(32)]) for x in r]
    by = {}
    for x in res: by.setdefault(x[:4], []).append(x)
    twice = [v for v in by.values() if len({x[6] for x in v}) > 1]
    print(len(L), 'images', len(by), 'different index images; same indices, other palette, other result:', len(twice), [(v[0][2], v[0][3], len(v)) for v in twice[:10]])
    rows = sorted(v[0] for v in by.values() if len({x[6] for x in v}) == 1) # those with two results stay the PSP's work
    off = 16 + 20 * len(rows); idx = b''; body = bytearray()
    for h_, c, w, h, pw, ph, d, p in rows:
        body += bytes(-(off + len(body)) % 512) # a read starts on a sector
        idx += struct.pack('<5I', h_, c, w, h, off + len(body)); body += struct.pack('<2H', pw, ph) + d
    with open(sys.argv[2], 'wb') as f: f.write(struct.pack('<4I', 0x50533450, 1, len(rows), off) + idx + body)
    print(sys.argv[2], len(rows), 'entries', off + len(body), 'bytes')
