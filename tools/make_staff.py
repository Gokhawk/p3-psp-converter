#!/usr/bin/env python3
"""make_staff.py DISC_DIR OUT_DIR: the text of the staff roll as one long picture, for port/hyb_movie.c to lay over the staff
roll movies (on the PS2 the game scrolls the text while the movie runs; here a movie blocks the game). From the player's own disc
(oped/ed_sr*.bin: credits + two fonts); game data, it never leaves this machine. Layout after ed_scroll.c / _frFont.c / frFontRaster.c.
Writes STAFF_ROLL_A.stf, _B.stf (same text) and _F.stf:
 header  'STF1', rows, frames, data bytes
 palette 256 x u32 0xAABBGGRR, colour multiplied by alpha (a pixel becomes p + dst * (255 - a) / 255)
 frames  u32: strip row at the top of the screen * 256 (first row = just under the screen at frame 0, so it is stored + 272 rows) | alpha is separate:
 alphas  u8 per frame (padded to 4), 255 = as drawn
 rowptr  u32 x (rows + 1), offsets into data; a row = runs of (u16 x, u16 n, n bytes), padded to 2
"""
import struct, sys
from pathlib import Path
import numpy as np
from PIL import Image
sys.path.insert(0, str(Path(__file__).resolve().parent))
import cvm_index as cvm

BOX_X, BOX_W, H, SS = 58, 362, 272, 4  # the 4:3 picture inside the converted 480 x 272 movie; SS: samples per game pixel
FIRST = 448.0
PALETTES, HEIGHTS = 0x6A2130, 0x7CD4F8


def disc_file(disc, want):
    with (disc / 'DATA.CVM').open('rb') as f:
        for path, lba, size in cvm.walk(f, cvm.CVM_BASE, *cvm.root(f, cvm.CVM_BASE)):
            if path.upper() == want:
                f.seek(cvm.CVM_BASE + lba * cvm.SECTOR)
                return f.read(size)
    raise SystemExit(f'{want} not found')


def members(d, n):
    o = 0
    for _ in range(n):
        size = struct.unpack_from('<I', d, o + 252)[0]
        yield d[o + 256:o + 256 + size]
        o += 256 + (size + 63) // 64 * 64


class Font:
    def __init__(self, d, size, palette):
        self.size, self.cache = size, {}
        o = struct.unpack_from('<I', d, 0)[0] + d[10] * 0x40
        self.count = struct.unpack_from('<H', d, 14)[0]
        self.widths = b''
        if d[0x16]:
            n = struct.unpack_from('<I', d, o)[0]; self.widths = d[o + 4:o + 4 + n]; o += n + 4
            n = struct.unpack_from('<I', d, o)[0]; o += n + 4
        self.data = d[o + self.count * 4:]
        pal = np.frombuffer(palette, np.uint8).reshape(16, 4).astype(float)
        a = np.minimum(pal[:, 3] / 128.0, 1.0)
        self.pal = np.concatenate([pal[:, :3] / 255.0 * a[:, None], a[:, None]], 1)  # premultiplied

    def glyph(self, i):
        if i not in self.cache:
            g = self.data
            s0, s1 = struct.unpack_from('<2I', g, 0); s2 = struct.unpack_from('<I', g, 0x18)[0]
            nodes, offs, codes = s0, s0 + s1, s0 + s1 + s2
            bit, end = struct.unpack_from('<2I', g, offs + i * 4)
            out, node = bytearray(), nodes
            stride = self.stride
            while bit < end:
                b = g[codes + (bit >> 3)] >> (bit & 7) & 1
                node = nodes + stride * struct.unpack_from('<H', g, node + 2 + 2 * b)[0]
                if struct.unpack_from('<H', g, node + 2)[0] == 0:
                    out.append(g[node + 4]); node = nodes
                bit += 1
            assert len(out) == 512, (i, len(out))
            px = np.frombuffer(bytes(out), np.uint8)
            idx = np.stack([px & 15, px >> 4], 1).reshape(32, 32)
            self.cache[i] = self.pal[idx]
        return self.cache[i]
    stride = 6

    def metrics(self, i):  # x in 1/16, advance in pixels
        x, adv = 0, self.size
        if i * 2 < len(self.widths):
            l, r = struct.unpack_from('<2b', self.widths, i * 2)
            if r:
                x, w = l * 16, r - l
                if i in (0x11, 1):
                    x -= 0x20; w += 4
                w += 3 if i >= 0x1C6 else 2
                x, adv = int(-x * self.size / 32), int(w * self.size / 32)
        return x, adv


def words(text):  # (x offset, word); the caller adds the width
    out, cur = [], ''
    for c in text + '\0':
        if c in ' \t\0':
            if cur: out.append(cur); cur = ''
            out.append(c)
        else:
            cur += c
    return out


def main():
    disc, dest = Path(sys.argv[1]), Path(sys.argv[2])
    elf = (disc / 'SLUS_216.21').read_bytes()
    rd = lambda a, n: elf[a - 0x100000 + 0x80:a - 0x100000 + 0x80 + n]
    for source, names, speed, hold in (('OPED/ED_SR.BIN', 'AB', 2.1, 30), ('OPED/ED_SR_F.BIN', 'F', 1.9864641, 60)):
        credits, f6, f7 = members(disc_file(disc, source), 3)
        fonts = [Font(f6, rd(HEIGHTS, 9)[6], rd(PALETTES, 64)), Font(f7, rd(HEIGHTS, 9)[7], rd(PALETTES + 64, 64))]
        _, co, cs, count, lo, to, _ = struct.unpack_from('<7I', credits)
        lines, t = [], to
        for n in credits[lo:lo + count]:
            lines.append(credits[t:t + n].split(b'\0')[0].decode('latin1')); t += n
        c, i, k, y, cap, placed = credits[co:co + cs], 0, 0, FIRST, 0, []
        while i < len(c) and c[i]:
            if c[i] == 1: placed.append((y, cap, lines[k])); k += 1; y += 24; cap = 0; i += 1
            elif c[i] == 2: cap = 1; i += 1
            elif c[i] == 3: y += 24 * c[i + 1]; i += 2
            else: y += 12; i += 1
        assert k == count
        # the scroll, frame by frame (edScrollUpdate): offset of the whole text, alpha
        offs, alphas, off = [0.0], [255], 0.0
        final = placed[-1][0]
        while final - off >= 448.0 + speed: off += speed; offs.append(off); alphas.append(255)
        off += speed; offs.append(off); alphas.append(255)
        start = final - off
        step = speed * speed / ((start - 208.0) * 2.0)
        seg = int(speed / step)
        for n in range(1, seg + 1): offs.append(final - (start - (speed * n - step * 0.5 * n * n))); alphas.append(255)
        for n in range(hold): offs.append(final - 208.0); alphas.append(255)
        for n in range(1, 46): offs.append(final - 208.0); alphas.append(int((45 - n) * 255 / 45))
        frames = len(offs)
        # draw: strip row 0 = game line 448
        rows = int((placed[-1][0] + 40 - FIRST) * H / 448) + 2
        strip = np.zeros((rows, BOX_W, 4))
        for y, cap, text in placed:
            font = fonts[cap]
            big = np.zeros((48 * SS, 640 * SS, 4))  # game pixels, the line's top at 8
            x = 57.0
            for w in words(text):
                if w == ' ': x += 10
                elif w == '\t': x += 40
                elif w != '\0':
                    gx = int(x * 16) / 16.0
                    for ch in w:
                        g = ord(ch) - 0x20
                        if g >= font.count: g = 0x147
                        bx, adv = font.metrics(g)
                        gy = 2 if ch in 'Qgjpqy' else 0
                        im = font.glyph(g)
                        n = font.size * SS
                        im = np.stack([np.asarray(Image.fromarray(im[:, :, q].astype(np.float32)).resize((n, n), Image.BILINEAR)) for q in range(4)], 2)
                        X0, Y0 = round((gx + bx / 16.0) * SS), (8 + gy) * SS
                        a, b = max(X0, 0), min(X0 + n, 640 * SS)
                        if a < b:
                            part = im[:, a - X0:b - X0]
                            old = big[Y0:Y0 + n, a:b]
                            old[:] = part + old * (1 - part[:, :, 3:4])
                        gx += adv; x += adv
            # area resample into the strip
            top = (y - 8 - FIRST) * H / 448
            r0, r1 = int(np.floor(top)), int(np.ceil(top + 48 * H / 448))
            cum = np.concatenate([np.zeros((1, 640 * SS, 4)), np.cumsum(big, 0)])
            at = lambda cum, p: cum[np.floor(p).astype(int)] + (p - np.floor(p))[:, None, None] * (cum[np.minimum(np.floor(p).astype(int) + 1, len(cum) - 1)] - cum[np.floor(p).astype(int)])
            e = np.clip((np.arange(r0, r1 + 1) - top) * 448 / H * SS, 0, 48 * SS)
            v = np.diff(at(cum, e), axis=0) / (448 / H * SS)
            v = v.transpose(1, 0, 2)
            cum = np.concatenate([np.zeros((1,) + v.shape[1:]), np.cumsum(v, 0)])
            e = np.arange(BOX_W + 1) * 640 / BOX_W * SS
            v = (np.diff(at(cum, np.minimum(e, 640 * SS)), axis=0) / (640 / BOX_W * SS)).transpose(1, 0, 2)
            for r in range(r0, r1):
                if 0 <= r < rows: strip[r] = v[r - r0] + strip[r] * (1 - v[r - r0][:, 3:4])
        q = np.clip(strip * 255 + 0.5, 0, 255).astype(np.uint8)
        # 255 colours, index 0 = clear
        used = q[:, :, 3] > 1
        cols = q[used]
        uniq, inv, cnt = np.unique(cols, axis=0, return_inverse=True, return_counts=True)
        inv = inv.reshape(-1)
        cent = uniq[np.linspace(0, len(uniq) - 1, 255).astype(int)].astype(float)
        for _ in range(25):
            d = ((uniq[:, None].astype(float) - cent[None]) ** 2).sum(2)
            own = d.argmin(1)
            for z in range(255):
                m = own == z
                if m.any(): cent[z] = np.average(uniq[m], axis=0, weights=cnt[m])
        err = np.sqrt(((uniq - cent[own]) ** 2).sum(1) @ cnt / cnt.sum())
        index = np.zeros(q.shape[:2], np.uint8); index[used] = own[inv] + 1
        pal = np.zeros((256, 4), np.uint8); pal[1:] = np.clip(cent + 0.5, 0, 255)
        data, ptr = bytearray(), []
        for r in range(rows):
            ptr.append(len(data))
            on = np.flatnonzero(index[r])
            if len(on):
                for run in np.split(on, np.flatnonzero(np.diff(on) > 4) + 1):
                    a, b = run[0], run[-1] + 1
                    data += struct.pack('<2H', BOX_X + a, b - a) + index[r, a:b].tobytes() + b'\0' * ((b - a) & 1)
        ptr.append(len(data))
        blob = b'STF1' + struct.pack('<3I', rows, frames, len(data)) + pal.tobytes()
        blob += struct.pack(f'<{frames}I', *(int(o * H / 448 * 256) for o in offs))
        blob += bytes(alphas) + b'\0' * (-frames & 3) + struct.pack(f'<{rows + 1}I', *ptr) + bytes(data)
        for n in names: (dest / f'STAFF_ROLL_{n}.stf').write_bytes(blob)
        print(source, 'lines', count, 'rows', rows, 'frames', frames, f'{frames / 29.97:.1f} s, bytes', len(blob), f'colour error {err:.2f}/255')


main()
