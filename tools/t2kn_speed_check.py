"""Native Tempest 2000's "Controller sensitivity" and "Spinner / mouse sensitivity", measured in the game: lanes a second
of the claw on the first web, by the stick (its three modes), the d-pad and a spinner, at several settings.
    python -I tools/t2kn_speed_check.py <cartridge.jag>       (small windows for half a minute; "N wrong" last)
"""
import os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
EXE = os.path.join(ROOT, 'build', 't2k_native.exe')
FROM, TO = 1500, 1590


def lanes(name, sets, press=None, mouse=None):
    ud = os.path.join(ROOT, 'logs', 't2kn_speed', name)
    os.makedirs(ud, exist_ok=True)
    open(os.path.join(ud, 'settings.txt'), 'w').write(''.join('%s = %s\n' % kv for kv in {'t2k_frame_cap': 60, **sets}.items()))
    env = dict(os.environ, T2KN_WINDOW='320x240', T2KN_CLAW_LOG='1',
               T2KN_PRESS=','.join([f'{150 * i}:fire' for i in range(1, 9)] + (['%d-%d:%s' % (FROM, TO, press)] if press else [])))
    if mouse: env['T2KN_MOUSE'] = '%d-%d:%d' % (FROM, TO, mouse)
    r = subprocess.run([EXE, sys.argv[1], '--userdata=' + ud, '--quit-after=32'], capture_output=True, timeout=80, env=env)
    log = r.stderr.decode('utf-8', 'replace')
    p = os.path.join(ud, 'logs', 't2k_native.log')
    if os.path.exists(p): log += open(p, encoding='utf-8', errors='replace').read()
    at = [(int(a), int(t), float(x), int(n)) for a, t, x, n in re.findall(r'^claw (\d+) (\d+) (\S+) of (\d+)', log, re.M)]
    at = [q for q in at if FROM - 5 <= q[0] <= TO + 20]
    if len(at) < 20: return None
    if sets.get('stick_mode') == 'aim':   # how far the claw still moves in the last third (it must have settled)
        end = [q[2] for q in at if FROM + 60 <= q[0] <= TO]
        return max(end) - min(end), end[-1]
    gone = 0
    for a, b in zip(at, at[1:]):
        d = b[2] - a[2]; gone += d - b[3] * round(d / b[3])   # (round a closed web)
    return abs(gone)


CASES = {   # name: (settings, press, mouse)
    **{'%s_%s' % (m, s): ({'stick_mode': m, 't2k_pad_speed': s}, 'right', None) for m in ('lr', 'direct') for s in (0.5, 1, 2)},
    **{'dpad_%s' % s: ({'t2k_pad_speed': s}, 'dright', None) for s in (0.5, 1, 2)},
    **{'aim_%s' % s: ({'stick_mode': 'aim', 't2k_pad_speed': s}, 'right', None) for s in (1, 2)},
    **{'spin_%s' % s: ({'t2k_mouse': s}, None, 8) for s in (0.5, 1, 2)},
}
with ThreadPoolExecutor(7) as ex: got = dict(zip(CASES, ex.map(lambda n: lanes(n, *CASES[n]), CASES)))
wrong = 0
for kind in ('lr', 'direct', 'dpad', 'spin'):
    a, b, c = (got['%s_%s' % (kind, s)] for s in (0.5, 1, 2))
    ok = None not in (a, b, c) and b > 0 and abs(a / b - 0.5) < 0.1 and abs(c / b - 2) < 0.35
    wrong += not ok
    print('ok   ' if ok else 'WRONG', kind, 'lanes at 0.5x / 1x / 2x:', a, b, c)
a, b = got['aim_1'], got['aim_2']
ok = None not in (a, b) and a[0] < 0.05 and b[0] < 0.05 and abs(a[1] - b[1]) < 0.05
wrong += not ok
print('ok   ' if ok else 'WRONG', 'aim: still at the same lane at 1x / 2x:', a, b)
print(wrong, 'wrong')
sys.exit(wrong > 0)
