# T2K renderer audit report: merges logs/audit/runs/*.txt (RM_AUDIT output of tools/t2k_audit_states.ps1 and
# t2k_audit_routes.ps1). python -I tools/t2k_audit_report.py > logs/audit/report.txt
import glob, os, re, bisect, collections
syms = []
for line in open('c:/Tempest2k/reference/t2k.sym'):
    m = re.match(r'([0-9A-Fa-f]{6})\s+(\S+)', line)
    if m: syms.append((int(m.group(1), 16), m.group(2)))
syms.sort(); addrs = [a for a, _ in syms]
def label(a):
    i = bisect.bisect_right(addrs, a) - 1
    return f'{syms[i][1]}+{a - syms[i][0]:X}' if i >= 0 else '?'
mods = {0x81A526: 'llama', 0x81F6A2: 'donky', 0x81EB52: 'horse', 0x81D0DA: 'xcamel', 0x81CA4A: 'camel', 0x81E10E: 'ox',
        0x81DE12: 'stoat', 0x81AFAE: 'goat', 0x81BBFA: 'antelope', 0: '-'}
keys = collections.defaultdict(lambda: {'runs': set(), 'n': 0})
for f in glob.glob('c:/Tempest2k/logs/audit/runs/*.txt'):
    run = os.path.basename(f)[:-4]
    for line in open(f):
        m = re.match(r'(\w) (\w+) mod=(\w+) mode=(\d+) buf=(\S+) (OURS|GPU)( HIDDEN)? first=\d+ n=(\d+)', line)
        if not m: continue
        k = (m.group(1), int(m.group(2), 16), int(m.group(3), 16), int(m.group(4)), m.group(5), m.group(6), bool(m.group(7)))
        keys[k]['runs'].add(run); keys[k]['n'] += int(m.group(8))
def show(k, v):
    kind, caller, mod, mode, buf, who, hid = k
    runs = sorted(v['runs'])
    return (f"{kind} {caller:06X} {label(caller):28s} {mods.get(mod, hex(mod)):9s} m{mode} {buf:9s} {who}{' HIDDEN' if hid else ''}"
            f"  n={v['n']}  runs={','.join(runs[:6])}{'...' if len(runs) > 6 else ''}")
print('=== LEFT TO THE GPU / 68K WHILE THE BUFFER IS HIDDEN (never seen in the window) ===')
for k, v in sorted(keys.items(), key=lambda kv: kv[0][1]):
    if k[6] and k[5] == 'GPU': print(show(k, v))
print('\n=== ALL CALL SITES (caller / module / mode), how they are handled ===')
sites = collections.defaultdict(set)
for k in keys:
    sites[(k[0], k[1], k[2], k[3])].add((k[4], k[5], k[6]))
for s in sorted(sites, key=lambda s: s[1]):
    kind, caller, mod, mode = s
    hs = sorted(sites[s])
    desc = '; '.join(f"{b}:{w}{'(hidden)' if h else ''}" for b, w, h in hs)
    print(f"{kind} {caller:06X} {label(caller):28s} {mods.get(mod, hex(mod)):9s} m{mode}  {desc}")
