"""t2k_callgraph.py - Tempest 2000's 68K call graph from mwenge's listing (native T2K study: how big is a port?).

usage: python -I tools/t2k_callgraph.py                     summary + the biggest trees + per-root sizes
       python -I tools/t2k_callgraph.py --tree run_flipper  one routine's tree (indented, sizes, hardware marks)
       python -I tools/t2k_callgraph.py --who label         which routines call / reference a label

ROUTINES: a routine starts at every text label that something calls (bsr / jsr), that a table lists (dc.l) or whose
address the code takes (lea / move.l #label: routine pointers such as mainloop_routine), plus the roots (the program
start, Frame = the VBL interrupt). It runs to the next start. A text label whose first line is dc.* is a table.
EDGES: call = bsr / jsr; jump = bra / jmp / bcc into another routine (shared tails); ref = its address taken (an
indirect call later: jsr (a0) through run_vex & co. - counted as an edge, since that's where the code goes);
mode = its address stored into a global variable (routine, demo_routine, fx, mainloop_routine ...): the game
switching what runs next. Mode switches are listed but NOT followed - a tree is what one piece of the game needs.
SOUND: a routine that calls the Imagitec driver's jump table ($4040-$409A: PLAYFX2, START_MOD ...).
HARDWARE: a routine that names a Jaguar register (an equate at $F00000 or above, or a literal $F0xxxx / $F1xxxx)
- those need more than a straight port (blitter / GPU / object processor / DSP / video).
Sizes are 68K code bytes; data tables are counted apart.
"""
import bisect
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import t2k_symbols as ts  # noqa: E402

LINE = re.compile(r'^\s*(\d+)\s+([0-9A-F]{8})\s+([0-9A-Fx]+)\s+(.*)$')   # number, offset, bytes, source
LABEL_ONLY = re.compile(r'^\s*(\d+)\s+(\S+?):\s*(?:;.*)?$')
LEAD_LABEL = re.compile(r'^([A-Za-z_.][\w.]*):\s*(.*)$')
WORD = re.compile(r'[A-Za-z_.][\w.]*')
BRANCH = re.compile(r'^(bsr|jsr|bra|jmp|b(?:hi|ls|cc|cs|ne|eq|vc|vs|pl|mi|ge|lt|gt|le|hs|lo)|db\w+)(?:\.[swlb])?$')
HW_LIT = re.compile(r'\$F[0-1][0-9A-Fa-f]{4}\b')
STRING = re.compile(r'"[^"]*"|\'[^\']*\'')
END = {'rts', 'rte', 'bra', 'bra.s', 'bra.w', 'bra.l', 'jmp'}


def parse():
    smap = ts.symbol_map()
    text_addr = {n: a for n, (a, sec) in smap.items() if sec == 'text'}
    hw_names = {n for n, (a, sec) in smap.items() if sec == 'abs' and 0xF00000 <= a < 0xF20000}
    lines = []          # (addr, size, mnemonic, operands, labels-before)
    pending = []
    for raw in open(ts.LST, encoding='latin-1'):
        raw = raw.rstrip('\n')
        m = LINE.match(raw)
        if not m:
            lm = LABEL_ONLY.match(raw)
            if lm:
                pending.append(lm.group(2))
            continue
        src = STRING.sub('""', m.group(4)).split(';')[0].strip()   # no words from strings ("practice over")
        lab = LEAD_LABEL.match(src)
        if lab:
            pending.append(lab.group(1))
            src = lab.group(2).strip()
        if not src:
            continue
        parts = src.split(None, 1)
        mnem, ops = parts[0].lower(), (parts[1] if len(parts) > 1 else '')
        lines.append([None, len(m.group(3)) // 2, mnem, ops, pending])
        pending = []
    # give each line its real address from the labels it carries (listing offsets are section-relative)
    addr = None
    out = []
    for ln in lines:
        for l in ln[4]:
            if l in text_addr:
                addr = text_addr[l]
                break
            if l in smap:          # a data / bss label: not code
                addr = None
                break
        if addr is not None:
            ln[0] = addr
            out.append(ln)
            addr += ln[1]
    return smap, text_addr, hw_names, out


def build():
    smap, text_addr, hw_names, lines = parse()
    called, taken, tables = set(), set(), {}
    first_mnem = {}
    for addr, size, mnem, ops, labels in lines:
        for l in labels:
            first_mnem.setdefault(l, mnem)
    cur_table = None
    for addr, size, mnem, ops, labels in lines:
        if labels:
            cur_table = labels[-1] if mnem.startswith('dc') else None
        words = [w for w in WORD.findall(ops) if w in text_addr]
        b = BRANCH.match(mnem)
        if b and b.group(1) in ('bsr', 'jsr') and words:
            called.add(words[0])
        elif mnem.startswith('dc') and words:
            taken.update(words)
            if cur_table:
                tables.setdefault(cur_table, []).extend(words)
        elif not b and words and ('#' in ops or mnem in ('lea', 'pea')):
            taken.update(words)
    is_table = {l for l, m in first_mnem.items() if m.startswith('dc') and l in text_addr}
    roots = {'Frame', 'mainloop', 'main'}
    starts = sorted({text_addr[l] for l in (called | taken | roots | {min(text_addr, key=text_addr.get)})
                     if l in text_addr and l not in is_table})
    table_addrs = sorted(text_addr[l] for l in is_table)
    # code after an unconditional end (rts / bra / jmp) reached only by branches from OTHER routines is its own
    # block (e.g. rrts: rts, shared by every routine that bails out) - else it would join the routine above it
    after_end = set()
    prev = None
    for addr, size, mnem, ops, labels in lines:
        if labels and prev in END:
            after_end.update(l for l in labels if l in text_addr and l not in is_table)
        prev = mnem
    branch_src = {}
    for addr, size, mnem, ops, labels in lines:
        b = BRANCH.match(mnem)
        if b and b.group(1) not in ('bsr', 'jsr'):
            for w in WORD.findall(ops):
                if w in after_end:
                    branch_src.setdefault(w, []).append(addr)
    while True:
        sset = set(starts)
        new = set()
        for l, srcs in branch_src.items():
            a = text_addr[l]
            if a in sset:
                continue
            i = bisect.bisect_right(starts, a) - 1
            lo, hi = starts[i] if i >= 0 else -1, starts[i + 1] if i + 1 < len(starts) else 1 << 32
            if any(not (lo <= x < hi) for x in srcs):
                new.add(a)
        if not new:
            break
        starts = sorted(sset | new)
    name_at = {}
    for l, a in text_addr.items():
        if a in starts and (a not in name_at or l in called or l in roots):
            name_at[a] = l

    def owner(a):
        i = bisect.bisect_right(starts, a) - 1
        if i < 0:
            return None
        # a table between the start and a ends the routine
        t = bisect.bisect_right(table_addrs, a) - 1
        if t >= 0 and table_addrs[t] > starts[i]:
            return None
        return name_at[starts[i]]

    R = {name_at[s]: dict(size=0, calls=set(), jumps=set(), refs=set(), modes=set(), hw=False, sound=False, indirect=0) for s in starts}
    table_bytes = 0
    global_vars = {n for n, (a, sec) in smap.items() if sec in ('data', 'bss')}
    # the Imagitec sound driver (moomoo.dat, uploaded to $4000): its jump table INIT_SOUND $4040 .. CHANGEFX $409A
    sound_api = {n for n, (a, sec) in smap.items() if sec == 'abs' and 0x4040 <= a < 0x4100}
    for addr, size, mnem, ops, labels in lines:
        o = owner(addr)
        if o is None or mnem.startswith('dc') or mnem.startswith('ds'):
            table_bytes += size
            continue
        r = R[o]
        r['size'] += size
        names = WORD.findall(ops)
        if HW_LIT.search(ops) or any(n in hw_names for n in names):
            r['hw'] = True
        if mnem in ('jsr', 'jmp') and ops.startswith('('):
            r['indirect'] += 1
        b = BRANCH.match(mnem)
        if b and b.group(1) in ('bsr', 'jsr', 'jmp') and any(w in sound_api for w in names):
            r['sound'] = True
        for w in names:
            if w in is_table:
                r['refs'].update(owner(text_addr[t]) for t in tables.get(w, []))
                continue
            if w not in text_addr:
                continue
            tgt = owner(text_addr[w])
            if tgt is None or tgt == o:
                continue
            if b and b.group(1) in ('bsr', 'jsr'):
                r['calls'].add(tgt)
            elif b:
                r['jumps'].add(tgt)
            elif mnem.startswith('move') and ops.split(',')[-1].strip() in global_vars:
                r['modes'].add(tgt)   # a routine stored into a global (routine, demo_routine, fx ...): a mode switch
            else:
                r['refs'].add(tgt)
    for r in R.values():
        r['refs'].discard(None)
        r['modes'].discard(None)
    return R, table_bytes


def closure(R, root):
    seen, stack = set(), [root]
    while stack:
        n = stack.pop()
        if n in seen or n not in R:
            continue
        seen.add(n)
        r = R[n]
        stack.extend(r['calls'] | r['jumps'] | r['refs'])
    return seen


def tree(R, root, depth=0, seen=None, limit=40):
    seen = set() if seen is None else seen
    r = R.get(root)
    if r is None:
        print('  ' * depth + f'{root}: not a routine start')
        return
    mark = (' HW' if r['hw'] else '') + (' SOUND' if r['sound'] else '')
    ind = f' +{r["indirect"]} indirect' if r['indirect'] else ''
    if root in seen:
        print('  ' * depth + f'{root} (above)')
        return
    seen.add(root)
    sub = closure(R, root)
    print('  ' * depth + f'{root}  {r["size"]} B, tree {sum(R[n]["size"] for n in sub)} B / {len(sub)} routines'
          f'{mark}{ind}')
    if depth >= limit:
        return
    for kind in ('calls', 'jumps', 'refs'):
        for c in sorted(r[kind]):
            if kind != 'calls':
                print('  ' * (depth + 1) + f'[{kind[:-1]}]', end='')
            tree(R, c, depth + 1, seen, limit)
    if r['modes']:
        print('  ' * (depth + 1) + '[switches mode to] ' + ', '.join(sorted(r['modes'])))


def main():
    R, table_bytes = build()
    a = sys.argv[1:]
    if '--tree' in a:
        tree(R, a[a.index('--tree') + 1])
        return
    if '--who' in a:
        w = a[a.index('--who') + 1]
        for n, r in sorted(R.items()):
            k = [kind for kind in ('calls', 'jumps', 'refs', 'modes') if w in r[kind]]
            if k:
                print(f'{n:28s} {",".join(k)}')
        return
    code = sum(r['size'] for r in R.values())
    hw = [n for n, r in R.items() if r['hw']]
    print(f'{len(R)} routines, {code} bytes of 68K code ({sum(R[n]["size"] for n in hw)} bytes in {len(hw)} '
          f'routines that touch hardware), {table_bytes} bytes of tables / data in the text section')
    leaves = [n for n, r in R.items() if not (r['calls'] | r['jumps'] | r['refs'])]
    print(f'{len(leaves)} leaf routines (call nothing)')
    # entry points: nothing calls or jumps to them; they run through a stored pointer (routine, demo_routine,
    # mainloop_routine, an object's motion / draw slot ...) or are the roots. A static graph can't follow the
    # pointer, so the game's structure is these trees.
    reached = set()
    for r in R.values():
        reached |= r['calls'] | r['jumps']
    entries = [n for n in R if n not in reached]
    print(f'{len(entries)} entry points (run through stored pointers, or roots); the 25 biggest trees '
          f'(bytes / routines / hardware routines):')
    for n in sorted(entries, key=lambda n: -sum(R[x]['size'] for x in closure(R, n)))[:25]:
        c = closure(R, n)
        print(f'  {n:24s} {sum(R[x]["size"] for x in c):6d} B {len(c):5d} {sum(R[x]["hw"] for x in c):4d}')
    snd = [n for n, r in R.items() if r['sound']]
    print(f'{len(snd)} routines call the sound driver: {", ".join(sorted(snd))}')
    print('\nroots and some subsystems: tree size (bytes / routines / hardware routines in it)')
    for n in ('Frame', 'mainloop', 'main', 'run_objects', 'run_flipper', 'collie', 'draw_objects', 'readpad',
              'bonus', 'h2hclan'):
        if n in R:
            c = closure(R, n)
            print(f'  {n:24s} {sum(R[x]["size"] for x in c):6d} B {len(c):5d} {sum(R[x]["hw"] for x in c):4d}')
    print('\nlargest single routines:')
    for n, r in sorted(R.items(), key=lambda kv: -kv[1]['size'])[:15]:
        print(f'  {n:24s} {r["size"]:6d} B{" HW" if r["hw"] else ""}{" SOUND" if r["sound"] else ""}')


main()
