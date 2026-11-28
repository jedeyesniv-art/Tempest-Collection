"""t2k_build_rom.py - rebuild the Tempest 2000 cartridge from mwenge's source (native T2K study).

usage: python -I tools/t2k_build_rom.py [--src reference/tempest2k] [--out reference/tempest2k/t2k.rom]

Runs the steps of mwenge's Makefile (rmac + rln, built from his rmac fork and the rln repo in reference/tempest2k;
see NOTES.md "Native T2K study"), then makes the cartridge: the ROM header + the text section of t2000.abs. His
Makefile does that last part with utils/filefix.exe (a 16-bit DOS tool: no longer runs on 64-bit Windows) and
CreateCart.py; this reads the COFF file directly. An unchanged source gives md5 602bc995... = the owner's cartridge.
"""
import hashlib
import os
import struct
import subprocess
import sys

GPU = ['donky', 'camel', 'antelope', 'goat', 'llama', 'horse', 'ox', 'stoat', 'xcamel']
ABS_MD5 = '44e71799ee06615a59ff57b2c8a1ef52'
ROM_MD5 = '602bc9953d3737b1ba52b2a0d9932f7c'


def run(cwd, *args):
    r = subprocess.run(args, cwd=cwd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f'FAILED: {" ".join(args)}\n{r.stdout}{r.stderr}')


def text_section(coff):
    nsect = struct.unpack_from('>H', coff, 2)[0]
    opthdr = struct.unpack_from('>H', coff, 16)[0]
    off = 20 + opthdr
    for _ in range(nsect):
        name = coff[off:off + 8].rstrip(b'\0')
        size, ptr = struct.unpack_from('>II', coff, off + 16)
        if name == b'.text':
            return coff[ptr:ptr + size]
        off += 40
    sys.exit('no .text section in t2000.abs')


def main():
    here = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
    src = os.path.join(here, 'reference', 'tempest2k')
    out = None
    a = sys.argv[1:]
    if '--src' in a:
        src = a[a.index('--src') + 1]
    if '--out' in a:
        out = a[a.index('--out') + 1]
    out = out or os.path.join(src, 't2k.rom')
    rmac, rln = (os.path.abspath(os.path.join(src, t, t + '.exe')) for t in ('rmac', 'rln'))
    os.makedirs(os.path.join(src, 'src', 'bin'), exist_ok=True)
    for g in GPU:
        run(src, rmac, '-fr', '-mtom', '-l', '-isrc', f'src/gpu/{g}.gas', '-o', f'src/bin/{g}.o')
    run(src, rmac, '-fb', '-isrc', '-l', 'src/yak.s', '-o', 'src/bin/yak.cof')
    run(src, rmac, '-fb', '-isrc', 'src/yakgpu.s', '-o', 'src/bin/yakgpu.cof')
    run(src, rmac, '-fb', '-isrc', 'src/vidinit.s', '-o', 'src/bin/vidinit.cof')
    run(src, rmac, '-fb', '-Isrc', 'src/images_sounds.s', '-o', 'src/bin/images_sounds.o')
    run(src, rln, '-z', '-e', '-a', '802000', '4000', 'efa8', 'src/bin/yak.cof', 'src/bin/vidinit.cof',
        'src/bin/yakgpu.cof', 'src/bin/images_sounds.o', '-o', 't2000.abs')
    coff = open(os.path.join(src, 't2000.abs'), 'rb').read()
    header = open(os.path.join(src, 'src', 'incbin', 'romheader.bin'), 'rb').read()
    rom = header + text_section(coff)
    open(out, 'wb').write(rom)
    abs_md5, rom_md5 = hashlib.md5(coff).hexdigest(), hashlib.md5(rom).hexdigest()
    print(f't2000.abs {abs_md5} ({"= mwenge" if abs_md5 == ABS_MD5 else "CHANGED"})')
    print(f'{out}: {len(rom)} bytes, {rom_md5} ({"= the original cartridge" if rom_md5 == ROM_MD5 else "CHANGED"})')


main()
