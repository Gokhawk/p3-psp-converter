#!/usr/bin/env python3
"""cvm_index.py DISC_DIR: index every file inside the player's own .CVM containers (DATA, BTL, BGM) for
port/hyb_files.c. Each CVM is a 0x1800-byte header, then an ISO9660 image (walk and hash after persona4-psp
tools/psp_disc.py, MIT). Rows (hash, where, size): hash = FNV-1a of the upper-case "DIR/NAME"; where = container
index | (sector of the file in the .CVM) << 3. Writes build/p3files.idx (sorted by hash) and build/p3files.txt.
Nothing is copied: the containers stay where they are (hardlinked into PPSSPP's folder by tools/ppsspp_hyb.sh)."""
import os, struct, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hostos  # noqa: F401  (\n in text files on Windows)
SECTOR = 0x800
CVM_BASE = 0x1800
CONTAINERS = ('DATA', 'BTL', 'BGM')  # keep the order of port/hyb_files.c


def walk(f, base, lba, size, prefix=''):
    pos = 0
    while pos < size:
        f.seek(base + lba * SECTOR + pos)
        length = f.read(1)[0]
        if length == 0:
            pos = (pos // SECTOR + 1) * SECTOR
            continue
        f.seek(base + lba * SECTOR + pos)
        rec = f.read(length)
        ext, data = struct.unpack_from('<I', rec, 2)[0], struct.unpack_from('<I', rec, 10)[0]
        flags, nlen = rec[25], rec[32]
        name = rec[33:33 + nlen]
        pos += length
        if name in (b'\0', b'\1'):
            continue
        # ISO9660 writes a name without extension as "LMAP_DAT."; the game asks for LMAP_DAT
        text = name.decode('ascii').split(';')[0].rstrip('.')
        if flags & 2:
            yield from walk(f, base, ext, data, prefix + text + '/')
        else:
            yield prefix + text, ext, data


def root(f, base):
    f.seek(base + 16 * SECTOR)
    pvd = f.read(SECTOR)
    assert pvd[1:6] == b'CD001', f'no ISO9660 at {base:#x}'
    return struct.unpack_from('<I', pvd, 156 + 2)[0], struct.unpack_from('<I', pvd, 156 + 10)[0]


def path_hash(path):
    h = 0x811C9DC5
    for c in path.upper().encode('ascii'):
        h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF
    return h


def main():
    disc = Path(sys.argv[1])
    rows, listing = {}, []
    for number, name in enumerate(CONTAINERS):
        with (disc / (name + '.CVM')).open('rb') as f:
            for path, lba, size in walk(f, CVM_BASE, *root(f, CVM_BASE)):
                h = path_hash(path)
                assert rows.get(h, (path,))[0] == path, f'hash collision {path}'
                if h not in rows:  # first container wins
                    rows[h] = (path, number | (lba + CVM_BASE // SECTOR) << 3, size)
                    listing.append(f'{name}\t{path}\t{lba + CVM_BASE // SECTOR}\t{size}')
    table = sorted((h, where, size) for h, (_, where, size) in rows.items())
    out = Path(os.environ.get('P3_BUILD', 'build'))  # convert.py: its own folder
    out.mkdir(parents=True, exist_ok=True)
    (out / 'p3files.idx').write_bytes(b''.join(struct.pack('<3I', *row) for row in table))
    (out / 'p3files.txt').write_text('\n'.join(listing) + '\n')
    print(f'{len(table)} files indexed')


if __name__ == '__main__':
    main()
