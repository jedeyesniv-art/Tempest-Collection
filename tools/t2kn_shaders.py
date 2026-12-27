"""t2kn_shaders.py - native Tempest 2000's Direct3D 11 programs, compiled in advance.

  python -I tools/t2kn_shaders.py          compile them all -> res/t2kn_shaders.bin (embedded in the exe)
  python -I tools/t2kn_shaders.py --check  1 if that file does not match the sources (nothing written)

Run it after changing a shader in src/t2k_runtime/app (triangle_gpu.h, feedback_gpu.h, collection/
collection_crt.cpp, collection/shaders/*.hlsl). The programs are read out of those sources: each D3DCompile call and the
raw string it names. app/shader_compiler.h finds them by the same key. Microsoft's compiler (Windows SDK Redist) makes
them: Wine's own gets some wrong.
"""
import ctypes, glob, os, re, struct, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..'))
APP = os.path.join(ROOT, 'src', 't2k_runtime', 'app')
OUT = os.path.join(ROOT, 'res', 't2kn_shaders.bin')
LEVEL3 = 1 << 15
KIND = {'vs': 0, 'ps': 1, 'cs': 2}


def read(*p):
    return open(os.path.join(APP, *p), encoding='utf-8', newline='').read().replace('\r', '')


def programs():
    """(source, entry, profile, define, flags) of every compile in the app."""
    out = []
    literal = re.compile(r'constexpr char (\w+)\[\]=(?:R"\((.*?)\)"|"([^"]*)");', re.S)
    call = re.compile(r'D3DCompile\((\w+),[^"]*?"(\w+)","(\w+)",(\w+),0,')
    for name in ('triangle_gpu.h', 'feedback_gpu.h'):
        text = read(name)
        strings = [(m.start(), m.group(1), m.group(2) if m.group(2) is not None else m.group(3)) for m in literal.finditer(text)]
        calls = list(call.finditer(text))
        if len(calls) != len(re.findall(r'D3DCompile\(', text)):
            sys.exit(f'{name}: a D3DCompile call this tool does not understand')
        for m in calls:
            var, entry, profile, flags = m.groups()
            flags = {'0': 0, 'D3DCOMPILE_OPTIMIZATION_LEVEL3': LEVEL3}[flags]
            choice = re.findall(r'const char\* %s=\w+>1\?(\w+):(\w+);' % var, text[:m.start()])
            for v in (choice[-1] if choice else (var,)):
                found = [s for at, n, s in strings if n == v and at < m.start()]
                if not found:
                    sys.exit(f'{name}: no source string {v} before its D3DCompile')
                out.append((found[-1], entry, profile, '', flags))
    crt = read('collection', 'collection_crt.cpp')
    made = {n: read('collection', 'shaders', n + '.hlsl') for n in ('crt', 'glow', 'psy_trail', 'psy_mix')}
    out += [(s, 'main', 'ps_5_0', '', 0) for s in made.values()]
    for entry, define in re.findall(r'variant\("(\w+)","(\w+)"', crt):
        out.append((made['crt'], entry, 'ps_5_0', define, 0))
    out += [(s, 'main', 'vs_5_0', '', 0) for s in re.findall(r'compile\(R"\((.*?)\)","vs_5_0"\)', crt, re.S)]
    out += [(s, 'main', 'ps_5_0', '', 0) for s in re.findall(r'pixel\(R"\((.*?)\)",', crt, re.S)]
    return list(dict.fromkeys(out))


def key(source, entry, profile, define, flags):
    h = 14695981039346656037
    for part in (source, entry, profile, define, str(flags)):
        for b in part.encode('utf-8'):
            h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def compiler():
    found = glob.glob(r'C:\Program Files (x86)\Windows Kits\10\Redist\D3D\x64\d3dcompiler_47.dll') + \
        glob.glob(os.path.join(ROOT, 'build', 't2k_d3dcompiler.dll'))
    if not found:
        sys.exit('no Microsoft d3dcompiler_47.dll (Windows SDK Redist, or build/t2k_d3dcompiler.dll)')
    f = ctypes.WinDLL(found[0]).D3DCompile
    f.restype = ctypes.c_long
    f.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_char_p,
                  ctypes.c_char_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_void_p, ctypes.c_void_p]

    def blob(p):
        table = ctypes.cast(ctypes.cast(p, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
        ptr = ctypes.WINFUNCTYPE(ctypes.c_void_p, ctypes.c_void_p)(table[3])(p)
        size = ctypes.WINFUNCTYPE(ctypes.c_size_t, ctypes.c_void_p)(table[4])(p)
        data = ctypes.string_at(ptr, size)
        ctypes.WINFUNCTYPE(ctypes.c_ulong, ctypes.c_void_p)(table[2])(p)
        return data

    def run(source, entry, profile, define, flags):
        code, err = ctypes.c_void_p(), ctypes.c_void_p()
        text = source.encode('utf-8')
        macros = (ctypes.c_char_p * 4)(define.encode(), b'1', None, None) if define else None
        hr = f(text, len(text), None, macros, None, entry.encode(), profile.encode(), flags, 0, ctypes.byref(code), ctypes.byref(err))
        if hr < 0:
            sys.exit(f'{profile} {entry} does not compile: ' + (blob(err).decode('latin-1') if err else hex(hr & 0xffffffff)))
        return blob(code)
    return run


def main():
    todo = programs()
    keys = [key(*p) for p in todo]
    for made in (OUT,) if '--check' in sys.argv else ():
        have = set()
        if os.path.exists(made):
            data = open(made, 'rb').read()
            at, n = 8, struct.unpack_from('<I', data, 4)[0]
            for _ in range(n):
                k, _, size = struct.unpack_from('<QII', data, at)
                have.add(k)
                at += 16 + size
        if have != set(keys):
            sys.exit(f'{len(set(keys) - have)} shaders missing, {len(have - set(keys))} no longer used: run tools/t2kn_shaders.py')
        print(f'{len(keys)} shaders, all built in: {os.path.basename(made)}')
    if '--check' in sys.argv:
        return
    run = compiler()
    data = b'T2KS' + struct.pack('<I', len(todo))
    for p, k in zip(todo, keys):
        code = run(*p)
        data += struct.pack('<QII', k, KIND[p[2][:2]], len(code)) + code
    open(OUT, 'wb').write(data)
    print(f'{len(todo)} shaders -> {os.path.relpath(OUT, ROOT)} ({len(data) // 1024} KB)')


main()
