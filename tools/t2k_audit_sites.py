# Every `jsr gpurun` in the T2K source: its enclosing label, the gpu_mode / module set before it, and whether the audit
# runs reached it (seen caller labels from logs/audit/report.txt).
import glob, re
seen = set()
for line in open('c:/Tempest2k/logs/audit/report.txt'):
    m = re.match(r'G \w{6} (\S+?)\+', line)
    if m: seen.add(m.group(1))
mods = {'fastvector': 'llama', 'parrot': 'camel', 'xparrot': 'xcamel', 'demons': 'donky', 'horse': 'horse',
        'ox': 'ox', 'stoat': 'stoat', 'goat': 'goat', 'antelope': 'antelope'}
for f in sorted(glob.glob('c:/Tempest2k/reference/tempest2k/src/*.s')):
    lines = open(f, encoding='latin-1').read().splitlines()
    label, mode, mod = '?', '?', '?'
    for n, l in enumerate(lines, 1):
        m = re.match(r'^([A-Za-z_][\w]*):?', l)
        if m and not l[:1].isspace() and not l.startswith(';'):
            label = m.group(1)
        m = re.search(r'move\.l\s+#(\$?\w+),gpu_mode', l)
        if m: mode = m.group(1)
        m = re.search(r'lea\s+(\w+),a0', l)
        if m and not re.search(r'in_buf', l): mod = m.group(1)
        if re.search(r'jsr\s+gpurun', l):
            print(f"{'seen ' if label in seen else 'NEVER'} {f.split(chr(92))[-1].split('/')[-1]}:{n:<6} {label:20s} mode={mode:5s} a0={mod}")
