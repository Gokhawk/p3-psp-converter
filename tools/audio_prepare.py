#!/usr/bin/env python3
"""Prepare SAS audio from the user's P3FES disc files (disc/*.CVM). Output stays on this machine (build/sound).

After persona4-psp tools/psp_audio.py (MIT, third_party/persona4-psp/LICENSE): same P4A stream format, same packed
index (P4I3) that port_p3/audio.c reads, same FNV-1a path keys. P3 changes: the file list comes from build/p3files.txt
(container, path, sector incl. the CVM header, size), ADX goes through ffmpeg by pipe, the encoder is the same C file
built as a host .so (build/libvagenc.so).

python3 -I tools/audio_prepare.py --list
python3 -I tools/audio_prepare.py --match 'BGM/0*.ADX' --pack build/sound
python3 -I tools/audio_prepare.py --all --pack build/sound
"""
import argparse
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
import ctypes as C
import fnmatch
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
# convert.py gives its own folders
DISC = Path(os.environ.get('P3_DISC', ROOT.parent.parent / 'disc'))
BUILD = Path(os.environ.get('P3_BUILD', ROOT / 'build'))
LOOSE = BUILD / 'audio_loose'
HEADER = struct.Struct('<4s7I')
SECTOR = 2048
ENCODER = BUILD / ('libvagenc' + ('.dll' if os.name == 'nt' else '.so'))
ENCODER_SRC = ROOT / 'third_party' / 'persona4-psp' / 'tools' / 'audio_vag_encoder.c'
ENCODER_ID = 'p3-vagenc-1'
# AFS member keys are 'PATH#NNNN' (4 digits): P4's 'PATH#N' has four FNV-1a collisions in P3 (V426001#4/5/8/9 against
# V451001#419/418/415/414); hyb_snd.c builds the same form.


def path_hash(path):
    h = 0x811C9DC5
    for c in path.upper().replace('\\', '/').lstrip('/').encode('ascii'):
        h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF
    return h


def fingerprint(data):
    h = 0x811c9dc5
    for value in data[:1024]:
        h = ((h ^ value) * 0x01000193) & 0xffffffff
    return h


def read_at(container, offset, size):
    with open(DISC / f'{container}.CVM', 'rb') as f:
        f.seek(offset)
        return f.read(size)


def audit_signatures(rows):
    """Memory streams are found by (first-1024-byte hash, size); equal keys with different bytes get discriminator
    offsets (persona4-psp psp_audio.py audit_signatures)."""
    groups = defaultdict(list)
    for row in rows:
        if 'signature' in row:
            groups[row['signature']].append(row)
            row['signature2'] = 0
            row['signature_offsets'] = []
    for primary, group in groups.items():
        if len(group) < 2:
            continue
        contents = {}
        for row in group:
            data = read_at(row['container'], row['offset'], row['size'])
            digest = hashlib.sha256(data).hexdigest()
            row['_digest'] = digest
            contents[digest] = data
        if len(contents) > 1:
            offsets = []
            while True:
                buckets = defaultdict(list)
                for digest, data in contents.items():
                    key = (len(data), bytes(data[o] if o < len(data) else 0 for o in offsets))
                    buckets[key].append(digest)
                collision = next((v for v in buckets.values() if len(v) > 1), None)
                if collision is None:
                    break
                a, b = (contents[d] for d in collision[:2])
                offsets.append(next(i for i, (x, y) in enumerate(zip(a, b)) if x != y))
                if len(offsets) > 64:
                    raise ValueError(f'too many memory-audio discriminators: {primary:08x}')
            for row in group:
                data = contents[row['_digest']]
                h = 0x811c9dc5
                for o in offsets:
                    h = ((h ^ (data[o] if o < len(data) else 0)) * 0x01000193) & 0xffffffff
                row['signature2'], row['signature_offsets'] = h, offsets
        for row in group:
            del row['_digest']
    return rows


def embedded():
    """Sounds inside model and boss packs (MODEL/PACK/*.PAC, SND_BENC/*.PAK: weapon hits, battle voices): ACX tables
    (be32 0, be32 count, count x (be32 offset, be32 size)) that the game plays from memory. Rows are unique by content."""
    rows, seen, tables = [], set(), 0
    for line in open(BUILD / 'p3files.txt'):
        container, path, sector, size = line.rstrip('\n').split('\t')
        if not path.upper().endswith(('.PAC', '.PAK')):
            continue
        data = read_at(container, int(sector) * SECTOR, int(size))
        at = data.find(b'(c)CRI')
        done = 0  # end of the last table's members
        while at >= 0:
            head = next((q for q in range(at - 0x10, max(at - 0x200, -1), -1) if data[q:q + 2] == b'\x80\0'
                         and q + struct.unpack_from('>H', data, q + 2)[0] - 2 == at), -1)
            if head >= done:
                # the table in front of its first member
                table = next((t for t in range((head & ~3) - 16, max(head - 0x1000, -1), -4)
                              if data[t:t + 4] == b'\0\0\0\0' and 0 < struct.unpack_from('>I', data, t + 4)[0] <= 500
                              and t + struct.unpack_from('>I', data, t + 8)[0] == head
                              and head - t >= 8 + 8 * struct.unpack_from('>I', data, t + 4)[0]), None)
                if table is None:
                    print(f'no ACX table: {path}+{head:x}', file=sys.stderr)
                else:
                    tables += 1
                    count = struct.unpack_from('>I', data, table + 4)[0]
                    for i in range(count):
                        start, length = struct.unpack_from('>II', data, table + 8 + i * 8)
                        if not length:
                            continue
                        member = data[table + start:table + start + length]
                        if len(member) != length:
                            raise ValueError(f'invalid member {path}+{table:x}#{i}')
                        done = max(done, table + start + length)
                        digest = hashlib.sha256(member).digest()
                        if digest not in seen and member[:2] == b'\x80\0':
                            seen.add(digest)
                            rows.append(dict(path=f'{path}+{table:x}#{i:04d}', container=container, embedded=1,
                                             offset=int(sector) * SECTOR + table + start, size=length))
            at = data.find(b'(c)CRI', max(at + 6, done))
    print(f'embedded: {tables} tables, {len(rows)} unique sounds', flush=True)
    return rows


def catalogue():
    rows = []
    for line in open(BUILD / 'p3files.txt'):
        container, path, sector, size = line.rstrip('\n').split('\t')
        offset, size = int(sector) * SECTOR, int(size)
        upper = path.upper()
        if upper.endswith('.ADX'):
            key = container + '/' + path if container == 'BGM' else path
            rows.append(dict(path=key, container=container, offset=offset, size=size))
        elif upper.endswith(('.AFS', '.ACX')):
            head = read_at(container, offset, 8)
            endian = '<' if upper.endswith('.AFS') else '>'
            if endian == '<' and head[:4] != b'AFS\0':
                raise ValueError('invalid AFS: ' + path)
            count = struct.unpack_from(endian + 'I', head, 4)[0]
            if count > 100000 or 8 + count * 8 > size:
                raise ValueError('invalid archive count: ' + path)
            table = read_at(container, offset + 8, count * 8)
            for index in range(count):
                start, length = struct.unpack_from(endian + 'II', table, index * 8)
                if not length:
                    continue
                if start < 8 + count * 8 or start + length > size:
                    raise ValueError(f'invalid member {path}#{index}')
                rows.append(dict(path=f'{path}#{index:04d}', container=container, offset=offset + start, size=length))
    rows += embedded()
    seen = {}
    unique = []
    for row in rows:  # DATA and BTL may hold the same path: the first (cvm_index.py order) wins, as in hyb_files.c
        if row['path'].upper() in seen:
            continue
        seen[row['path'].upper()] = row
        unique.append(row)
    rows = unique
    with ThreadPoolExecutor(max_workers=8) as pool:
        heads = list(pool.map(lambda r: read_at(r['container'], r['offset'], min(1024, r['size'])), rows))
    for row, data in zip(rows, heads):
        if data[:2] != b'\x80\0':
            row['unsupported'] = data[:8].hex()
            continue
        row['encoding'] = data[4]
        row['channels'] = data[7]
        row['rate'], row['samples'] = struct.unpack_from('>II', data, 8)
        row['signature'] = fingerprint(data)
        row['hash'] = path_hash(row['path'])
        row['loop_start'] = row['loop_end'] = 0
        if data[4] == 3:
            version = struct.unpack_from('>H', data, 18)[0]
            loop = 0x14 if version == 0x300 else 0x18 + max(8, 4 * data[7])
            header_end = struct.unpack_from('>H', data, 2)[0] + 4
            if version in (0x300, 0x400) and loop + 24 <= min(header_end - 6, len(data)):
                flag, begin, _, end = struct.unpack_from('>4I', data, loop + 4)
                if flag and 0 <= begin < end <= row['samples']:
                    row['loop_start'], row['loop_end'] = begin, end
    keys = {}
    for row in rows:
        if 'hash' in row:
            if row['hash'] in keys and keys[row['hash']] != row['path']:
                raise ValueError('path hash collision: ' + row['path'])
            keys[row['hash']] = row['path']
    return audit_signatures(rows)


def build_encoder():
    if not ENCODER.exists() or ENCODER.stat().st_mtime < ENCODER_SRC.stat().st_mtime:
        subprocess.run(['gcc', '-O2', '-shared', *(['-static-libgcc'] if os.name == 'nt' else ['-fPIC', '-D__declspec(x)=']), str(ENCODER_SRC), '-o', str(ENCODER), '-lm'],
                       check=True)
    lib = C.CDLL(str(ENCODER))
    lib.p4_vag_encode.argtypes = [C.c_char_p, C.c_size_t, C.c_int, C.c_longlong, C.c_char_p]
    lib.p4_vag_encode.restype = C.c_int

    def encode(pcm, channels, loop_block):
        frames = len(pcm) // (channels * 2)
        out = C.create_string_buffer((frames + 27) // 28 * channels * 16)
        if lib.p4_vag_encode(pcm, frames, channels, loop_block, out):
            raise ValueError('unsupported channel count')
        return out.raw
    return encode


def convert(row, out, encode):
    if 'unsupported' in row:
        raise ValueError(f'unsupported audio {row["path"]}: {row["unsupported"]}')
    name = f'{row["hash"]:08x}.p4a'
    target, stamp = out / name, out / (name + '.json')
    options = dict(version=1, signature=row['signature'], size=row['size'], encoder=ENCODER_ID)
    if target.exists() and stamp.exists():
        saved = json.loads(stamp.read_text())
        if saved.get('options') == options:
            return row
    source = read_at(row['container'], row['offset'], row['size'])
    command = ['ffmpeg', '-v', 'error', '-f', 'adx', '-i', 'pipe:0', '-map', '0:a:0', '-ar', str(row['rate']),
               '-ac', str(row['channels']), '-f', 's16le', 'pipe:1']
    result = subprocess.run(command, input=source, capture_output=True)
    if result.returncode:
        raise RuntimeError(row['path'] + '\n' + result.stderr.decode(errors='replace'))
    pcm = result.stdout
    if len(pcm) // (2 * row['channels']) < row['samples']:
        raise ValueError('short decoded audio: ' + row['path'])
    samples = row['loop_end'] or row['samples']  # decoder padding and the tail past the authored loop end go
    pcm = pcm[:samples * row['channels'] * 2]
    loop_block = row['loop_start'] // 28 if row['loop_end'] else -1
    payload = encode(pcm, row['channels'], loop_block)
    count = (samples + 27) // 28
    if len(payload) != count * row['channels'] * 16:
        raise ValueError('invalid encoded block count')
    header = HEADER.pack(b'P4A1', row['rate'], row['channels'], samples,
                         loop_block if loop_block >= 0 else 0xffffffff, count, 1, 0)
    tmp = target.with_suffix('.tmp')
    tmp.write_bytes(header + payload)
    os.replace(tmp, target)
    stamp.write_text(json.dumps(dict(source=row, options=options,
                                     sha256=hashlib.sha256(header + payload).hexdigest())) + '\n')
    return row


BANKS = {'SOUND/SPU/COMSE': 'COMSE', 'SOUND/SPU/BSE': 'BSE'}  # sSndBankFilePaths 1 and 2 = audio.c default banks


def copy_banks(out):
    for line in open(BUILD / 'p3files.txt'):
        container, path, sector, size = line.rstrip('\n').split('\t')
        stem, _, ext = path.upper().rpartition('.')
        if stem in BANKS and ext in ('HD', 'BD', 'SQ'):
            (out / f'{BANKS[stem]}.{ext}').write_bytes(read_at(container, int(sector) * SECTOR, int(size)))


def pack_audio(rows, loose, destination):
    """A few large files instead of thousands (FAT lookups on the PSP), persona4-psp pack_audio."""
    destination.mkdir(parents=True, exist_ok=True)
    ready = {int(p.stem, 16) for p in loose.glob('*.p4a')}
    selected = [r for r in rows if r.get('hash') in ready]
    records, seen, parts, selectors = [], {}, [], {}
    blob = bytearray()
    part, position, output = -1, 0, None
    try:
        for row in sorted(selected, key=lambda r: r['hash']):
            name = f'{row["hash"]:08x}.p4a'
            digest = json.loads((loose / (name + '.json')).read_text())['sha256']
            if digest not in seen:
                data = (loose / name).read_bytes()
                if hashlib.sha256(data).hexdigest() != digest:
                    raise ValueError('corrupted prepared audio: ' + name)
                aligned = (position + 63) & ~63
                if output is None or aligned + len(data) > 1 << 30:
                    if output:
                        output.close()
                    part += 1
                    position = aligned = 0
                    target = destination / f'AUDIO.{part}.tmp'
                    parts.append(target)
                    output = target.open('wb')
                output.write(b'\0' * (aligned - position))
                output.write(data)
                position = aligned + len(data)
                seen[digest] = (part, aligned)
            number, offset = seen[digest]
            offsets = tuple(row.get('signature_offsets', []))
            if offsets and offsets not in selectors:
                selectors[offsets] = len(blob)
                blob.extend(struct.pack('<I', len(offsets)))
                blob.extend(struct.pack(f'<{len(offsets)}I', *offsets))
            selector = selectors[offsets] if offsets else 0xffffffff
            records.append((row['hash'], row['signature'], row['size'], row['hash'], number, offset,
                            row.get('signature2', 0), selector))
    finally:
        if output:
            output.close()
    for p in destination.glob('AUDIO.[0-9]*'):
        if p.suffix != '.tmp' and p.with_suffix('.tmp') not in parts:
            p.unlink()
    for tmp in parts:
        os.replace(tmp, tmp.with_suffix(''))
    index = b'P4I3' + struct.pack('<3I', len(records), 32, len(blob))
    index += b''.join(struct.pack('<8I', *r) for r in records) + blob
    (destination / 'audio.idx').write_bytes(index)
    for p in loose.iterdir():
        if p.suffix in ('.HD', '.BD', '.SQ'):
            (destination / p.name).write_bytes(p.read_bytes())
    print(f'packed {len(records)}/{len(rows)} resources, {part + 1} parts, {len(seen)} unique streams', flush=True)


def add_pack(rows, loose, destination):
    """The sounds missing from an existing pack go to its next AUDIO.N; the old parts stay, audio.idx is made again."""
    old = (destination / 'audio.idx').read_bytes()
    count, stride, _ = struct.unpack_from('<3I', old, 4)
    if old[:4] != b'P4I3' or stride != 32:
        raise ValueError('not a P4I3 index')
    place = {r[0]: r for r in struct.iter_unpack('<8I', old[16:16 + count * 32])}
    part = 1 + max(r[4] for r in place.values())
    records, selectors, blob, data = [], {}, bytearray(), bytearray()
    added = 0
    for row in sorted((r for r in rows if 'hash' in r), key=lambda r: r['hash']):
        if row['hash'] in place:
            number, offset = place[row['hash']][4:6]
        else:
            name = loose / f'{row["hash"]:08x}.p4a'
            if not name.exists():
                continue
            data += b'\0' * (-len(data) % 64)
            number, offset = part, len(data)
            data += name.read_bytes()
            added += 1
        offsets = tuple(row.get('signature_offsets', []))
        if offsets and offsets not in selectors:
            selectors[offsets] = len(blob)
            blob += struct.pack(f'<{len(offsets) + 1}I', len(offsets), *offsets)
        records.append((row['hash'], row['signature'], row['size'], row['hash'], number, offset, row.get('signature2', 0),
                        selectors[offsets] if offsets else 0xffffffff))
    if set(place) - {r[0] for r in records}:
        raise ValueError('the old index has sounds the catalogue does not')
    (destination / f'AUDIO.{part}').write_bytes(data)
    (destination / 'audio.idx').write_bytes(b'P4I3' + struct.pack('<3I', len(records), 32, len(blob)) +
                                            b''.join(struct.pack('<8I', *r) for r in records) + blob)
    print(f'added {added} sounds as AUDIO.{part} ({len(data) >> 10} KB), index {count} -> {len(records)}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--list', action='store_true')
    parser.add_argument('--match', action='append', default=[])
    parser.add_argument('--all', action='store_true')
    parser.add_argument('--workers', type=int, default=12)
    parser.add_argument('--pack', type=Path, help='pack prepared audio into this SOUND directory')
    parser.add_argument('--add', type=Path, help='add sounds missing from this SOUND directory as its next AUDIO.N')
    parser.add_argument('--embedded', action='store_true', help='select the sounds inside PAC / PAK files')
    args = parser.parse_args()
    cat = LOOSE / 'catalogue.json'
    LOOSE.mkdir(parents=True, exist_ok=True)
    if cat.exists() and cat.stat().st_mtime > max((BUILD / 'p3files.txt').stat().st_mtime, Path(__file__).stat().st_mtime):
        rows = json.loads(cat.read_text())
    else:
        rows = catalogue()
        cat.write_text(json.dumps(rows) + '\n')
    if args.list:
        for r in rows:
            print(r['path'], r['size'], r.get('encoding', 'unsupported'))
        return
    selected = [r for r in rows if args.all or (args.embedded and r.get('embedded')) or any(fnmatch.fnmatchcase(r['path'].upper(), p.upper()) for p in args.match)]
    print(f'{len(selected)}/{len(rows)} audio resources selected', flush=True)
    copy_banks(LOOSE)
    if selected:
        encode = build_encoder()
        failed = 0
        with ThreadPoolExecutor(max_workers=args.workers) as pool:
            futures = [pool.submit(convert, r, LOOSE, encode) for r in selected]
            for i, f in enumerate(futures, 1):
                try:
                    f.result()
                except Exception as e:
                    failed += 1
                    print('FAILED', e, flush=True)
                if i % 500 == 0 or i == len(selected):
                    print(f'{i}/{len(selected)}', flush=True)
        print(f'{failed} failed')
    if args.pack:
        pack_audio(rows, LOOSE, args.pack)
    if args.add:
        add_pack(rows, LOOSE, args.add)


if __name__ == '__main__':
    main()
