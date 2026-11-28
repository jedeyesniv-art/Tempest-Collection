"""t2k_ramdiff.py - compare two raw main-RAM dumps (t2k.exe --ramdump=F:file) and name the bytes that differ.

usage: python -I tools/t2k_ramdiff.py a.bin b.bin [--max N]
Each run of differing bytes is printed with the nearest yak.s symbol at or below it (from the generated
src/t2k_native/t2k_symbols.h, data / bss / text only), so a timing drift and a logic bug can be told apart.
"""
import bisect
import os
import re
import sys


def load_symbols():
    here = os.path.dirname(os.path.abspath(__file__))
    path = os.path.join(here, '..', 'src', 't2k_native', 't2k_symbols.h')
    syms = []
    for line in open(path, encoding='utf-8'):
        m = re.match(r'constexpr uint32_t (\w+) = 0x([0-9A-Fa-f]+);\s*//\s*(\w+)', line)
        if m and m.group(3) != 'abs':
            syms.append((int(m.group(2), 16), m.group(1)))
    syms.sort()
    return syms


def name_of(syms, addrs, a):
    i = bisect.bisect_right(addrs, a) - 1
    if i < 0:
        return '?'
    base, name = syms[i]
    return name if a == base else f'{name}+{a - base}'


def main():
    args = [x for x in sys.argv[1:] if not x.startswith('--')]
    limit = 60
    if '--max' in sys.argv:
        limit = int(sys.argv[sys.argv.index('--max') + 1])
        args = [x for x in args if x != str(limit)]
    a, b = (open(p, 'rb').read() for p in args[:2])
    syms = load_symbols()
    addrs = [s[0] for s in syms]
    runs, i, n = [], 0, min(len(a), len(b))
    while i < n:
        if a[i] != b[i]:
            j = i
            while j < n and a[j] != b[j]:
                j += 1
            runs.append((i, j))
            i = j
        else:
            i += 1
    total = sum(j - i for i, j in runs)
    print(f'{total} bytes differ in {len(runs)} runs')
    for i, j in runs[:limit]:
        print(f'  ${i:06X}-{j - 1:06X} ({j - i:4d}) {name_of(syms, addrs, i):28s} '
              f'{a[i:min(j, i + 8)].hex()} / {b[i:min(j, i + 8)].hex()}')


main()
