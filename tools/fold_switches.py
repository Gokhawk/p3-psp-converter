"""fold_switches.py: copies of the renderer's sources in which every p4_ switch that nothing writes is a const, so GCC drops the loads
and the branches never taken (each switch was its own cache miss: list_room_id, 25 instructions, took 0.37 ms of a heavy battle frame,
PSP test 65). The sources stay as they are; a switch that any source writes or takes the address of stays a variable.
HYB_NOFOLD=1: the sources as they are."""
import collections, re
def code(t):
    t = re.sub(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', lambda m: re.sub(r'[^\n]', ' ', m[0]), t, flags=re.S)
    return t  # same length: positions fit the source
DECL = re.compile(r'\b((?:(?:static|extern)\s+)?)(int|unsigned|float)\s+(p4_\w+[^;(){}]*);')
NAME = re.compile(r'(&\s*)?\b(p4_\w+)\b\s*(\[|\+\+|--|(?:<<|>>|[-+*/|&^%])?=(?!=))?')
def split(body):
    return [d.strip() for d in body.split(',')]
def fold(root, out):
    p3 = root / 'third_party' / 'persona4-psp' / 'port_p3'
    files = sorted(p3.glob('*.[ch]'), key=lambda p: p.as_posix())
    others = [f for d in ('port', 'port_debug') for f in sorted((root / d).glob('*.[ch]'), key=lambda p: p.as_posix())] + sorted((root / 'dec' / 'src').rglob('*.c'), key=lambda p: p.as_posix())
    text = {f: f.read_text(errors='surrogateescape') for f in files + others}
    text = {f: t for f, t in text.items() if 'p4_' in t}
    clean = {f: code(t) for f, t in text.items()}
    value, bad = {}, set()
    for f, t in clean.items():
        decl = set()
        for m in DECL.finditer(t):
            at = m.start(3)
            for d in m[3].split(','):
                q = re.fullmatch(r'\s*(p4_\w+)\s*(=\s*[^=]+)?', d)
                n = re.match(r'\s*(p4_\w+)', d)
                if n:
                    decl.add(at + n.start(1))
                    if not q:
                        bad.add(n[1])
                    elif q[2]:
                        if f.parent != p3 or n[1] in value: bad.add(n[1])
                        value[n[1]] = q[2]
                at += len(d) + 1
        for m in NAME.finditer(t):
            before = t[max(0, m.start() - 2):m.start()]
            if m.start(2) in decl:
                continue
            taken = m[1] and not re.search(r'[\w)\]&]\s*$', t[max(0, m.start() - 8):m.start()])  # &x, not a & x
            if taken or m[3] or before in ('++', '--'):
                bad.add(m[2])
        for m in re.finditer(r'\bvolatile\b[^;]*?\b(p4_\w+)', t):
            bad.add(m[1])
    good = {n for n in value if n not in bad and re.fullmatch(r'=\s*[-\w.<>()* +|]+\s*', value[n])}
    out.mkdir(exist_ok=True)
    for f in files:
        t, c, parts, last = text.get(f) or f.read_text(errors='surrogateescape'), clean.get(f, ''), [], 0
        for m in DECL.finditer(c):
            names = [re.match(r'\s*(p4_\w+)', d) for d in m[3].split(',')]
            if not any(n and n[1] in good for n in names):
                continue
            pieces, at = [], m.start(3)
            for d, n in zip(m[3].split(','), names):
                src = ' '.join(d.split())
                pieces.append(('const ' if n and n[1] in good else '') + m[2] + ' ' + src + ';')
                at += len(d) + 1
            lines = t[m.start():m.end()].count('\n')
            parts += [t[last:m.start()], ' '.join(m[1] + p for p in pieces), '\n' * lines]
            last = m.end()
        (out / f.name).write_text(''.join(parts) + t[last:], errors='surrogateescape')
    return good, set(value) - good
if __name__ == '__main__':
    import sys
    from pathlib import Path
    g, b = fold(Path(__file__).resolve().parent.parent, Path(sys.argv[1]))
    print(len(g), 'constant,', len(b), 'left as variables:', ' '.join(sorted(b)))
