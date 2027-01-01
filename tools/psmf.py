"""psmf.py: the PSP's film format (PSMF) with one H.264 stream and no sound, as the PSP's menu plays it for a moving icon (ICON1.PMF).

write() takes the bare H.264 stream: 29.97 pictures a second, no B pictures, an access unit delimiter before every picture, SPS and PPS
before every picture that can be started from. A file is packs of 2048 bytes: MPEG-2 program stream with 25000 * 50 bytes a second."""
import re, struct

PACK, FRAME, FIRST, AHEAD = 2048, 3003, 90000, 36000  # times in 1/90000 s
PACK_TIME = 44237  # of one pack, in 1/27000000 s (44236.8)


def _stamp(kind, t):
    return bytes((kind << 4 | (t >> 30 & 7) << 1 | 1, t >> 22 & 255, (t >> 15 & 127) << 1 | 1, t >> 7 & 255, (t & 127) << 1 | 1))


def _pack_head(t27):
    t, x = divmod(t27, 300)
    v = 1 << 46 | (t >> 30 & 7) << 43 | 1 << 42 | (t >> 15 & 0x7fff) << 27 | 1 << 26 | (t & 0x7fff) << 11 | 1 << 10 | x << 1 | 1
    return b'\0\0\1\xba' + v.to_bytes(6, 'big') + bytes.fromhex('0186a3f8')


def write(es, width, height):
    start = [m.start() for m in re.finditer(rb'\x00\x00\x00\x01\x09', es)]
    if not start or start[0]:
        raise ValueError('the H.264 stream has no access unit delimiters')
    n, end = len(start), start[1:] + [len(es)]
    key = [i for i in range(n) if re.search(rb'\x00\x00\x01[\x65\x25\x45]', es[start[i]:min(end[i], start[i] + 400)])]
    if not key or key[0]:
        raise ValueError('the H.264 stream does not begin with a key picture')
    dts = [FIRST + (i - 1) * FRAME for i in range(n)]
    packs, entries, clock = [], [], -PACK_TIME
    for group, last in zip(key, key[1:] + [n]):  # a key picture begins a pack
        first, stop, at = len(packs), end[last - 1], start[group]
        ends, au = [], group  # pack in which the first pictures of the group end
        entries.append((dts[group] + FRAME, first))
        while at < stop:
            while end[au] <= at:
                au += 1
            head = b''
            if at == start[group]:
                count = last - group
                table = struct.pack('>HH', 2 + 4 * count, count) + b''.join(struct.pack('>I', 0x800000 | end[i] - start[i]) for i in range(group, last))
                nav = [b'\x01\xe0', None, bytes(4) + table]
                head = bytes.fromhex('000001bb000c80c35180f07fb9e07cbde308') + b'\0\0\1\xbf' + struct.pack('>H', 14 + len(table)) + bytes(14 + len(table))
                nav_at = len(packs)
            extra = bytes.fromhex('1e607c') if head else b''
            room = PACK - 14 - len(head) - 9
            new = next((i for i in range(au, last) if start[i] >= at), last)  # the first picture that begins in this pack
            stamped = new < last and start[new] < at + room - 10 - len(extra)
            if stamped:
                opt = _stamp(3, dts[new] + FRAME) + _stamp(1, dts[new]) + extra
                flags = 0xc1 if extra else 0xc0
                size = min(room - len(opt), stop - at)
            else:
                opt, flags = b'', 0
                size = min(room, stop - at, *([start[new] - at] if new < last else []))
            left = room - len(opt) - size
            pad = b''
            if left >= 6:
                pad = b'\0\0\1\xbe' + struct.pack('>H', left - 6) + b'\xff' * (left - 6)
            else:
                opt += b'\xff' * left
            clock = max(clock + PACK_TIME, (dts[au] - AHEAD) * 300)
            pes = b'\0\0\1\xe0' + struct.pack('>H', 3 + len(opt) + size) + bytes((0x81, flags, len(opt))) + opt + es[at:at + size]
            packs.append(bytearray(_pack_head(clock) + head + pes + pad))
            at += size
            for i in range(group + len(ends), min(group + 4, last)):
                if end[i] > at:
                    break
                ends.append(len(packs) - 1 - first)
        ends += [ends[-1]] * (4 - len(ends))
        nav[1] = struct.pack('>4H', *ends)
        nav = b''.join(nav)
        packs[nav_at][38:38 + len(nav)] = nav
    body, stop = b''.join(packs), FIRST + n * FRAME
    h = bytearray(PACK)
    h[:16] = b'PSMF0012' + struct.pack('>II', PACK, len(body))
    h[0x50:0x90] = (struct.pack('>IHIHIII', 0x3e, 0, FIRST, 0, stop, 25000, FIRST) + b'\1\1' + struct.pack('>IHIHI', 0x24, 0, FIRST, 0, stop)
                    + bytes.fromhex('0001000000120001e000207c') + struct.pack('>II', 0x92, len(entries)) + bytes((width // 16, height // 16)))
    if 0x92 + 10 * len(entries) > PACK or any(len(p) != PACK for p in packs):
        raise ValueError('the stream does not fit the format')
    for i, (t, p) in enumerate(entries):
        struct.pack_into('>HII', h, 0x92 + 10 * i, 0, t, p)
    return bytes(h) + body
