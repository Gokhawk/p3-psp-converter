#!/usr/bin/env python3
"""mirror.py DECOMP OUT: copy p3fes-decomp's src/ include/ tools/srcunits.py config/cflags.txt into OUT with the changes the
PSP compiler (psp-gcc) needs. refs/ stays untouched; run again after a decomp update. Every change is a rule below, counted.

Rules (MWCC -> GCC):
  push_pop  MWCC "#pragma push" / "#pragma pop" save all pragma state; GCC ignores them but obeys the "#pragma pack(4)" in
            between for the rest of the unit -> "#pragma pack(push)" / "#pragma pack(pop)".
  mwcc_prag MWCC-only pragmas (opt_*, schedule, optimization_level, ...) -> removed (GCC warns about each one).
  ti        128-bit integer typedefs "__attribute__((mode(TI)))" -> a 16-byte aligned struct (layout and copies kept; any
            arithmetic on them shows up as a compile error and is handled by hand).
"""
import collections, difflib, hashlib, json, os, re, shutil, sys
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parent))
import hostos  # noqa: F401  (\n in text files on Windows)
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parent.parent / 'third_party/persona4-psp'))
from psp_vu0 import translate as translate_vu0  # persona4-psp, MIT
from pathlib import Path

DEC, OUT = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
n = collections.Counter()
GCC_PRAGMAS = {'pack', 'once', 'GCC', 'message', 'weak', 'redefine_extname'}

def ti(m):
    n['ti'] += 1
    return f'#ifndef HYB_U128_DEFINED\n#define HYB_U128_DEFINED\nstruct hyb_u128 {{ unsigned int w[4]; }} __attribute__((aligned(16)));\n#endif\ntypedef struct hyb_u128 {m.group(1)};'

# fwd: a unit that calls its own functions before their definition (MWCC: a warning, implicit int) gets prototypes of every
# function it defines, right after its last top-level #include (GCC 15 reports "conflicting types" otherwise).
DEF = re.compile(r'^((?:static\s+|inline\s+|extern\s+)*(?:const\s+|unsigned\s+|signed\s+|struct\s+|union\s+|enum\s+)*'
                 r'[A-Za-z_]\w*(?:\s*\*+\s*|\s+))([A-Za-z_]\w*)\s*\(([^;{}()]*(?:\([^;{}()]*\)[^;{}()]*)*)\)\s*\n\{', re.M)
SKIP = {'if', 'while', 'for', 'switch', 'return', 'sizeof', 'else'}

_lt = {}
def later_types(text):
    key = id(text)
    if key in _lt: return _lt[key]
    out = {}
    for m in re.finditer(r'\btypedef\s+(?:struct|union)\s+(\w+)?\s*\{', text):
        i, depth = m.end(), 1
        while depth and i < len(text):
            depth += {'{': 1, '}': -1}.get(text[i], 0); i += 1
        nm = re.match(r'\s*(\w+)\s*;', text[i:i + 200])
        if nm: out[nm.group(1)] = (m.start(), m.group(1))
    for m in re.finditer(r'\btypedef\s+(?:struct|union)\s+(\w+)\s+(\w+)\s*;', text):
        out.setdefault(m.group(2), (m.start(), m.group(1)))
    _lt.clear(); _lt[key] = out
    return out

def fwd(text):
    """Only for a function called above its definition: its prototype goes right in front of the top-level function that
    calls it first (types the file defines on the way are known there)."""
    defs = [m for m in DEF.finditer(text) if m.group(2) not in SKIP and m.group(1).strip() not in SKIP and 'typedef' not in m.group(1)]
    starts = [m.start() for m in defs]
    ins = collections.defaultdict(list)
    for m in defs:
        name, args = m.group(2), m.group(3)
        if not args.strip():
            continue
        call = re.search(r'\b' + name + r'\s*\(', text[:m.start()])
        if not call:
            continue
        before = [s for s in starts if s < call.start()]
        if not before:
            continue
        proto = ' '.join((m.group(1) + name + '(' + args + ');').split())
        for tname, (tpos, tag) in later_types(text).items():  # a typedef the file makes only further down: its tag
            if tpos > before[-1] and re.search(r'\b' + tname + r'\b', proto):
                proto = re.sub(r'\b' + tname + r'\b', ('struct ' + tag) if tag else 'void', proto)
        ins[before[-1]].append(proto)
        n['fwd'] += 1
    for at in sorted(ins, reverse=True):
        text = text[:at] + '/* mirror.py fwd */\n' + '\n'.join(ins[at]) + '\n' + text[at:]
    return text

# view: the decomp re-declares some functions inside a function body with the type retail's code reads them as ("retail's
# view", e.g. a u16 function as s32 ...()). MWCC takes it, GCC calls it a conflict with the header's prototype. The ones
# GCC rejects are listed in drop_extern.txt (file name, function name; made by m1.sh from the compiler's errors): their
# block-scope "extern ... name(...);" lines go, the header's prototype applies.
DROP = collections.defaultdict(set)
_drop = Path(__file__).resolve().parent.parent / 'drop_extern.txt'
if _drop.exists():
    for line in _drop.read_text().split('\n'):
        if line.strip():
            f, name = line.split()
            DROP[f].add(name)

def view(text, rel):
    for name in DROP.get(rel, ()):
        text, k = re.subn(r'^[ \t]+extern[^;\n]*\b' + name + r'\s*\([^;]*\)\s*;[ \t]*$', '/* mirror.py view: header prototype */', text, flags=re.M)
        n['view'] += k
    return text

# tags: "struct X *" first seen inside a prototype's parameter list has prototype scope in C (MWCC treats it as file
# scope); GCC then sees two different types (psStatusSetPreview in fclMiscTypes.h). Every file gets "struct X;" for the
# struct tags it names, at its top. voidarr: "extern const void name[];" (an array of void) -> unsigned char.
def tags(text):
    code = re.sub(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"', ' ', text, flags=re.S)
    keywords = {'for', 'if', 'while', 'do', 'return', 'int', 'char', 'void', 'const', 'static', 'struct', 'union', 'enum',
                'unsigned', 'signed', 'long', 'short', 'float', 'double', 'sizeof', 'typedef', 'extern', 'volatile', 'else'}
    names = sorted(set(t for t in re.findall(r'\bstruct\s+([A-Za-z_]\w*)\b(?!\s*\{)', code) if t not in keywords))
    if not names:
        return text
    n['tags'] += 1
    return '/* mirror.py tags */ ' + ' '.join(f'struct {t};' for t in names) + '\n' + text

# patches.txt: our changes to the decomp's text. A line is JSON: the file, where (offset, length and SHA-1 of the text that is
# replaced), what comes there (a string is ours, [a, b] is that part of the replaced text again) and why. The game's source is not
# quoted. HYB_PACK=1 makes the file from patches_full.txt ("file | old | new | why", \\n = a line break; not in the package).
PATCH, PACK, PACKED = collections.defaultdict(list), os.environ.get('HYB_PACK') == '1', []
HOME = Path(__file__).resolve().parent.parent
if PACK:
    for line in (HOME / 'patches_full.txt').read_text().split('\n'):
        if line.strip() and not line.startswith('#'):
            f, old, new, why = [x.strip(' ') if i == 0 else x[1:-1] if x.startswith(' ') and x.endswith(' ') else x for i, x in enumerate(line.split('|'))]
            PATCH[f.strip()].append((old.replace('\\n', '\n'), new.replace('\\n', '\n'), why.strip()))
else:
    for line in (HOME / 'patches.txt').read_text().split('\n'):
        if line.strip() and not line.startswith('#'):
            p = json.loads(line)
            PATCH[p['file']].append((p['at'], p['new'], p['why']))

def text_sum(s):
    return hashlib.sha1(s.encode('utf-8', 'surrogateescape')).hexdigest()

def pieces(old, new):
    """new as our own strings and [a, b] parts of old"""
    cut = lambda s: [m.span() for m in re.finditer(r'\w+|\s+|[^\w\s]', s)]
    o, w, out = cut(old), cut(new), []
    for op, i1, i2, j1, j2 in difflib.SequenceMatcher(None, [old[a:b] for a, b in o], [new[a:b] for a, b in w], autojunk=False).get_opcodes():
        if op == 'equal':
            out.append([o[i1][0], o[i2 - 1][1]])
        elif j2 > j1:
            out.append(new[w[j1][0]:w[j2 - 1][1]])
    return out

def patch(text, rel):
    for at, new, why in PATCH.get(rel, ()):
        if PACK:
            old = at
            if text.count(old) != 1:
                sys.exit(f'patches_full.txt: {rel}: "{old}" occurs {text.count(old)} times')
            at, new = [text.index(old), len(old), text_sum(old)], pieces(old, new)
            PACKED.append(json.dumps({'file': rel, 'at': at, 'new': new, 'why': why}))
        old = text[at[0]:at[0] + at[1]]
        if text_sum(old) != at[2]:
            sys.exit(f'patches.txt: {rel}: other text at {at[0]} ({why})')
        text = text[:at[0]] + ''.join(x if isinstance(x, str) else old[x[0]:x[1]] for x in new) + text[at[0] + at[1]:]
        n['patch'] += 1
    return text

# byval: a retail view that passes a struct by value where the definition takes a pointer (MIPS EE ABI: a by-value struct
# goes by address, so retail is right). psp-gcc passes by-value structs in registers, so those calls go through a static
# wrapper NAME_byval that takes the value and passes its address. Calls whose argument starts with "&" stay.
BYVAL = {'src/Yajima/y_stparts.c': [
    ('FldEvent_HasLineOfSight', 1, 'u32', 'const RwMatrix* a0, RwV3d a1, f32 a2, f32 a3', 'a0, &a1, a2, a3'),
    ('K_FldFrame_AddMovePoint', 1, 'u32', 'KwlnTask* a0, RwV3d a1, f32 a2', 'a0, &a1, a2'),
    ('K_FldFrame_AddTurnPoint', 1, 'u32', 'KwlnTask* a0, RwV3d a1, s32 a2', 'a0, &a1, a2')]}

def byval(text, rel):
    wrap = []
    for name, idx, ret, params, pass_ in BYVAL.get(rel, ()):
        out, pos = [], 0
        for m in re.finditer(r'\b' + name + r'\s*\(', text):
            if m.start() < pos:
                continue
            i, depth, args, start = m.end(), 1, [], m.end()
            while depth:
                ch = text[i]
                if ch in '([': depth += 1
                elif ch in ')]': depth -= 1
                if (ch == ',' and depth == 1) or depth == 0:
                    args.append(text[start:i].strip()); start = i + 1
                i += 1
            if len(args) <= idx:
                continue  # a mention in a comment
            arg = args[idx]
            if arg.startswith('&') or re.match(r'^(const\s+)?\w+\s*\*', arg) or re.match(r'^(const\s+)?RwV3d\b', arg):
                continue  # a pointer already, or a declaration's parameter list
            out.append(text[pos:m.start()] + name + '_byval(')
            pos = m.end()
            n['byval'] += 1
        text = ''.join(out) + text[pos:]
        wrap.append(f'static inline {ret} {name}_byval({params}) {{ return {name}({pass_}); }}')
    if wrap:
        inc = list(re.finditer(r'^#\s*include[^\n]*\n', text, re.M))
        at = inc[-1].end()
        text = text[:at] + '/* mirror.py byval */\n' + '\n'.join(wrap) + '\n' + text[at:]
    return text

# asm: EE inline assembly (VU0 macro mode, MMI, ei/sync) -> C over the shared VU0 state (third_party/persona4-psp,
# psp_vu0.py and vu0.h, MIT), else a runtime trap P4_EE_ASM() that logs file and line once. Line count is kept.
# trap_ee_asm and enclosing_arguments follow persona4-psp tools/psp_census.py (MIT).
ASM_STMT = re.compile(r"\b(?:__asm__|asm)\s*(?:volatile|__volatile__)?\s*\(")
EE_ONLY = re.compile(r"\$?\bvf\d|\$?\bvi\d|\$ACC|\$Q\b|\b(?:q?mtc2|q?mfc2|c[tf]c2|lqc2|sqc2|lq|sq|vwaitq|vu\w+|v[a-z]+\d?\.[xyzw]+|p[a-z]{3,6}\d?w?|ei|di|dsll32|dsrl32|prot3w|mt(?:sa|hi1|lo1)|mf(?:hi1|lo1)|sync\.[lp]|sync|syscall|\.word)\b")
FUNCTION_HEAD = re.compile(r"^[A-Za-z_][^\n;(]*\(([^;{}()]*)\)\s*\{", re.M)
ASM_LOG = []

def enclosing_arguments(text, position):
    head = None
    for m in FUNCTION_HEAD.finditer(text, max(0, position - 60000), position):
        head = m
    if head is None:
        return ()
    names = []
    for parameter in head[1].split(','):
        parameter = parameter.strip()
        if not parameter or parameter == 'void':
            continue
        if re.match(r"(?:const\s+)?(?:f32|float|u_long128)\b(?!\s*\*)", parameter):
            continue  # floats go in FPU registers
        names.append(re.findall(r"\w+", parameter)[-1])
    return names

def trap_ee_asm(text, rel):
    out, pos = [], 0
    for m in ASM_STMT.finditer(text):
        if m.start() < pos:
            continue
        depth, i, quoted = 1, m.end(), False
        while depth and i < len(text):
            c = text[i]
            if c == '"' and text[i - 1] != '\\':
                quoted = not quoted
            elif not quoted:
                depth += {'(': 1, ')': -1}.get(c, 0)
            i += 1
        body = text[m.end():i]
        if not EE_ONLY.search(body):
            continue
        newlines = text.count('\n', m.start(), i)
        # MWCC takes a newline inside a string literal (one asm string over many lines): join them first
        inner = text[m.end():i - 1].replace('\\\n', '\n')
        inner = re.sub(r'"((?:\\.|[^"\\])*)"', lambda q: '"' + q.group(1).replace('\n', '\\n') + '"', inner, flags=re.S)
        following = re.match(r";\s*(?:/\*.*?\*/\s*)*([^;]*);", text[i:i + 1200], re.S)
        output = re.search(r"\*\s*\(\s*(?:volatile\s+)?(?:s32|u32)\s*\*\s*\)\s*&\s*(\w+)", following[1]) if following else None
        if output and len(re.findall(r"\$(?:sp|29)\b", inner)) == 1:
            inner = re.sub(r"(\bsw\s+\$\w+,\s*)(?:0x[0-9a-fA-F]+|\d+)\(\$(?:sp|29)\)", lambda q: q[1] + output[1], inner)
        translated = translate_vu0(inner, enclosing_arguments(text, m.start()))
        in_macro = '\\\n' in text[m.start():i]
        if translated:
            n['asm_c'] += 1
            out.append(text[pos:m.start()] + translated + ('\\\n' if in_macro else '\n') * newlines)
            pos = i
            continue
        n['asm_trap'] += 1
        ln = text.count('\n', 0, m.start()) + 1
        ASM_LOG.append(f'{rel}:{ln}')
        file_scope = m.start() == 0 or text[m.start() - 1] == '\n'
        out.append(text[pos:m.start()] + ('' if file_scope else 'P4_EE_ASM()') + ('\\\n' if in_macro else '\n') * newlines)
        pos = i
        if file_scope and text[pos:pos + 1] == ';':
            pos += 1
    text = ''.join(out) + text[pos:]
    if out and not rel.endswith('hyb_vu0.h'):
        text = '#include "hyb_vu0.h"\n' + text
    return text

# stdarg: the decomp's own EE varargs (64-bit slots, __builtin_args_info) -> the compiler's <stdarg.h>.
def stdarg(text):
    text, k1 = re.subn(r'^[ \t]*typedef\s+char\s*\*\s*va_list\s*;[ \t]*$', '#include <stdarg.h>', text, flags=re.M)
    text, k2 = re.subn(r'^[ \t]*#[ \t]*define[ \t]+va_(?:start|end|arg)\b[^\n]*$', '/* mirror.py stdarg */', text, flags=re.M)
    n['stdarg'] += k1 + k2
    return text

# proto: real prototypes for calls GCC saw without one (auto_protos.txt from tools/protos.py), after the last #include.
PROTO = collections.defaultdict(list)
_ap = Path(__file__).resolve().parent.parent / 'auto_protos.txt'
if _ap.exists():
    for line in _ap.read_text().split('\n'):
        if '|' in line:
            u, pr = line.split('|', 1)
            PROTO[u].append(pr)

def proto(text, rel):
    if rel not in PROTO:
        return text
    inc = list(re.finditer(r'^#\s*include[^\n]*\n', text, re.M))
    at = inc[-1].end() if inc else 0
    first = inc[0].end() if inc else 0  # a static one: before the included .c that calls it (basic types only)
    n['proto'] += len(PROTO[rel])
    st = [pr.replace('static_top ', '', 1) for pr in PROTO[rel] if pr.startswith('static')]
    ex = [pr for pr in PROTO[rel] if not pr.startswith('static')]
    text = text[:at] + ''.join(pr + ' /*hp*/\n' for pr in ex) + text[at:]
    return text[:first] + ''.join(pr + ' /*hp*/\n' for pr in st) + text[first:]


# bind: game data the retail image already holds is not defined again natively. A file-scope definition whose line carries
# its retail address ("// 007cc518") or whose name has one in the decomp's symbol files becomes an extern bound to that
# address (the linker gets name = address + K from bind_syms.txt); its initializer goes (the retail image has the bytes).
# A static is renamed name__ADDR by a #define to the end of the unit, so equal static names of two units stay apart.
SYMADDR = {}
for _f in ('symbol_addrs.txt', 'symbols_recovered.txt'):
    _p = DEC / 'config' / _f
    if _p.exists():
        for _l in _p.read_text(errors='replace').split('\n'):
            _m = re.match(r'\s*(\w+)\s*=\s*0x([0-9a-fA-F]+)\s*;\s*(//.*)?', _l)
            if _m and 'type:func' not in (_m.group(3) or ''):
                SYMADDR.setdefault(_m.group(1), int(_m.group(2), 16))
BIND = {}       # bound name -> retail address
BIND_LOG = []
VENDOR = ('src/rw/', 'src/cri/', 'src/sce/', 'src/lib/', 'src/crt0', 'src/libc_core')
DATA_LO, DATA_HI = 0x5A1D80, 0x2000000
HEAD = re.compile(r'^(static\s+)?((?:const\s+|volatile\s+|unsigned\s+|signed\s+|struct\s+|union\s+|enum\s+)*[A-Za-z_]\w*(?:\s+const)?[\s\*]+?)\s*([A-Za-z_]\w*)\s*((?:\[[^\]\n]*\])*)\s*(=|;)', re.M)
NOTDECL = {'return', 'typedef', 'extern', 'else', 'case', 'goto', 'if', 'while', 'for', 'do', 'switch', 'sizeof'}

def bind(text, rel):
    if not rel.startswith('src/') or rel.startswith(VENDOR):
        return text
    out, pos, undef, probes = [], 0, [], []
    depth_at = _depths(text)
    for m in HEAD.finditer(text):
        if m.start() < pos or depth_at(m.start()):
            continue
        typ, name = m.group(2), m.group(3)
        first = typ.split()[0]
        if first in NOTDECL or name in NOTDECL or '(' in m.group(0):
            continue
        end = m.end()
        if m.group(5) == '=':  # skip the initializer to its ';' at depth 0
            d, i, q = 0, m.end(), False
            while i < len(text):
                ch = text[i]
                if not q and text.startswith('//', i):
                    j = text.find('\n', i); i = len(text) if j < 0 else j; continue
                if not q and text.startswith('/*', i):
                    j = text.find('*/', i + 2); i = len(text) if j < 0 else j + 2; continue
                if q:
                    if ch == '\\': i += 1
                    elif ch == q: q = False
                elif ch in '"\'': q = ch
                elif ch in '{(': d += 1
                elif ch in '})': d -= 1
                elif ch == ';' and d == 0: break
                i += 1
            end = i + 1
        if '\n#' in text[m.start():end] or end - m.start() > 400000:
            BIND_LOG.append(f'{rel}: {name}: definition span holds a preprocessor line: left native'); continue
        line_end = text.find('\n', end)
        line_end = len(text) if line_end < 0 else line_end
        tail = text[end:line_end]
        first_line = text[m.start():text.find('\n', m.start())]
        # DAT_/D_ prefixes too: '// DAT_007ce338' has no word boundary before the digits (bai_main.c sBaiMain, the retail
        # gBaiEffectWork, read native and never set: battle crash)
        am = (re.search(r'(?://|/\*)[^\n]*?\b(?:0x|DAT_|D_)?(00[0-9a-fA-F]{6})\b', first_line)
              or re.search(r'(?://|/\*)\s*(?:0x|DAT_|D_)?(00[0-9a-fA-F]{6})\b', tail))
        addr = int(am.group(1), 16) if am else SYMADDR.get(name)
        if addr is None or not DATA_LO <= addr < DATA_HI:
            continue
        static = bool(m.group(1))
        bound = f'{name}__{addr:08x}' if static else name
        if bound in BIND and BIND[bound] != addr:
            BIND_LOG.append(f'{rel}: {name} at {addr:08x} and {BIND[bound]:08x}: left native'); continue
        BIND[bound] = addr
        if m.group(5) == '=':  # data probe (tools/data_probe.py): the definition again, under its retail address
            probes.append(f'static __attribute__((used)) {typ.strip()} hybprobe__{addr:08x}{m.group(4) or ""} ' + text[m.end() - 1:end])
        decl = f'extern {typ.strip()} {bound}{m.group(4) or ""};'
        if static:
            decl = f'#define {name} {bound}\n' + decl
            undef.append(name)
        out.append(text[pos:m.start()] + decl + ' /* mirror.py bind %08x */' % addr)
        pos = end
        n['bind'] += 1
    text = ''.join(out) + text[pos:]
    if probes:  # compiled only by tools/data_probe.py: which words of the bound data are pointers (relocations)
        text += '\n#ifdef HYB_DATA_PROBE\n' + '\n'.join(probes) + '\n#endif\n'
    # no #undef: a unit includes several .c files and uses one file's statics in another (g_data.c tables in datPersona.c)
    return text

def _depths(text):
    """position -> brace depth (outside comments and strings), for top-level tests."""
    marks, d, i, L = [], 0, 0, len(text)
    while i < L:
        ch = text[i]
        if ch == '/' and text.startswith('//', i):
            j = text.find('\n', i); i = L if j < 0 else j; continue
        if ch == '/' and text.startswith('/*', i):
            j = text.find('*/', i + 2); i = L if j < 0 else j + 2; continue
        if ch == '"' or ch == "'":
            j = i + 1
            while j < L and text[j] != ch:
                j += 2 if text[j] == '\\' else 1
            i = j + 1; continue
        if ch == '{': d += 1; marks.append((i, d))
        elif ch == '}': d -= 1; marks.append((i, d))
        i += 1
    import bisect
    pos_ = [a for a, _ in marks]
    return lambda p: (marks[bisect.bisect_right(pos_, p) - 1][1] if bisect.bisect_right(pos_, p) else 0)

def ret128(text, rel):
    """A function returning a 128-bit value (u_long128/long128, a 16-byte struct here) gets a hidden result pointer in
    a0 under psp-gcc; MWCC returned it in the 128-bit v0. Called through an effect callback table with the EE's
    arguments, the callee read its arguments one register late (mdlEffect.c EffSpriteSetFirstQuad: a2 garbage, an
    address error on the PSP that PPSSPP masks into VRAM). No caller uses the value: such functions return void."""
    out, pos = [], 0
    for m in re.finditer(r'^(?:static\s+)?(?:u_long128|long128)(\s+\w+\s*\()', text, flags=re.M):
        if m.start() < pos:
            continue
        out.append(text[pos:m.start()])
        head_end = m.end()
        depth, i = 1, head_end
        while i < len(text) and depth:                      # the parameter list
            depth += {'(': 1, ')': -1}.get(text[i], 0); i += 1
        j = i
        while j < len(text) and text[j] in ' \t\n':
            j += 1
        decl = text[m.start():i].replace('long128', 'void', 1).replace('u_void', 'void', 1)
        if j < len(text) and text[j] == '{':                  # a definition: its returns lose the value
            depth, k = 1, j + 1
            while k < len(text) and depth:
                depth += {'{': 1, '}': -1}.get(text[k], 0); k += 1
            body = re.sub(r'\breturn\s+([^;]+);', r'{ (void)(\1); return; }', text[j:k])
            out.append(decl + text[i:j] + body); pos = k
        else:
            out.append(decl); pos = i
        n['ret128'] += 1
    out.append(text[pos:])
    return ''.join(out)


def fix(text, c_file=False, rel=''):
    # MWCC placed these in retail small data; psp-gcc addresses a .sdata variable through $gp even at -G0, and $gp holds
    # the retail value + K for reassembled code: the variable becomes ordinary data (bound to retail when it has an address)
    text, k = re.subn(r'\s*__attribute__\s*\(\(\s*section\s*\(\s*"\.s(?:data|bss)[^"]*"\s*\)\s*\)\)', '', text)
    n['sdata'] += k
    text = stdarg(text)
    if c_file:
        text = proto(text, rel)
    text = patch(text, rel)
    text = ret128(text, rel)
    if c_file:
        text = bind(text, rel)
    text = view(text, rel)
    text = byval(text, rel)
    text, k = re.subn(r'\bextern\s+const\s+void\s+(\w+)\s*\[\s*\]', r'extern const unsigned char \1[]', text)
    n['voidarr'] += k
    if c_file:
        text = fwd(text)
    text = tags(text)
    text = trap_ee_asm(text, rel)
    def prag(m):
        word = m.group(2)
        if word == 'push': n['push_pop'] += 1; return m.group(1) + '#pragma pack(push)'
        if word == 'pop': n['push_pop'] += 1; return m.group(1) + '#pragma pack(pop)'
        if word in GCC_PRAGMAS: return m.group(0)
        n['mwcc_prag'] += 1
        return m.group(1) + '/* mwcc pragma ' + word + ' */'
    text = re.sub(r'^([ \t]*)#[ \t]*pragma[ \t]+(\w+)[^\n]*', prag, text, flags=re.M)
    text = re.sub(r'typedef\s+(?:unsigned\s+|signed\s+)?int\s+(\w+)\s+__attribute__\s*\(\(\s*mode\s*\(\s*TI\s*\)\s*\)\)\s*;', ti, text)
    return text

if OUT.exists(): shutil.rmtree(OUT)
for sub in ('src', 'include'):
    for p in sorted((DEC / sub).rglob('*'), key=lambda p: p.as_posix()):
        q = OUT / p.relative_to(DEC)
        if p.is_dir(): continue
        q.parent.mkdir(parents=True, exist_ok=True)
        if p.suffix in ('.c', '.h', '.inc'):
            q.write_text(fix(p.read_text(errors='surrogateescape'), p.suffix == '.c', p.relative_to(DEC).as_posix()), errors='surrogateescape')
        else:
            shutil.copy2(p, q)
(OUT / 'tools').mkdir(parents=True, exist_ok=True)
shutil.copy2(DEC / 'tools/srcunits.py', OUT / 'tools/srcunits.py')
(OUT / 'config').mkdir(parents=True, exist_ok=True)
shutil.copy2(DEC / 'config/cflags.txt', OUT / 'config/cflags.txt')
TP = Path(__file__).resolve().parent.parent / 'third_party/persona4-psp'
shutil.copy2(TP / 'vu0.h', OUT / 'include/vu0.h')
(OUT / 'include/hyb_vu0.h').write_text('#ifndef HYB_VU0_H\n#define HYB_VU0_H\n#include "vu0.h"\nvoid p4_ee_asm_trap(const char *file, int line);\n#define P4_EE_ASM() p4_ee_asm_trap(__FILE__, __LINE__)\n'
    # the EFFECT_VU_* macros translate_vu0 cannot take (an FPU register as a scratch, the operation as an argument); patches.txt puts them in
    'static inline unsigned hyb_vu_length10(void) /* bits of the length of vf10.xyz; vf2 as retail leaves it */\n{\n    unsigned bits;\n'
    '    p4_vop(2, 7, &p4vu.vf[2], &p4vu.vf[10], &p4vu.vf[10], -1);\n    p4_vop(0, 1, &p4vu.vf[2], &p4vu.vf[2], &p4vu.vf[2], 1);\n'
    '    p4_vop(0, 1, &p4vu.vf[2], &p4vu.vf[2], &p4vu.vf[2], 2);\n    p4_vsqrt(p4vu.vf[2].f[0]);\n    __builtin_memcpy(&bits, &p4vu.q, 4);\n    return bits;\n}\n'
    'static inline void hyb_vu_scale10(float f) /* vf10 *= f */\n{\n    p4_float_to_reg(&p4vu.vf[2], f);\n    p4_vop(2, 15, &p4vu.vf[10], &p4vu.vf[10], &p4vu.vf[2], 0);\n}\n'
    'static inline void hyb_vu_set10(int lane, float f) /* one lane of vf10 = f */\n{\n    p4_float_to_reg(&p4vu.vf[2], f);\n    p4_vop(0, 1 << lane, &p4vu.vf[10], &p4vu.vf[0], &p4vu.vf[2], 0);\n}\n#endif\n')
(OUT.parent / 'asm_traps.txt').write_text('\n'.join(ASM_LOG) + '\n')
(OUT.parent / 'bind_syms.txt').write_text(''.join(f'{k} {v:08x}\n' for k, v in sorted(BIND.items())))
(OUT.parent / 'bind_log.txt').write_text('\n'.join(BIND_LOG) + '\n')
if PACK:
    (HOME / 'patches.txt').write_text('# our changes to p3fes-decomp, made by HYB_PACK=1 tools/mirror.py; the format is explained there\n' + '\n'.join(PACKED) + '\n')
print('mirror:', dict(n))
