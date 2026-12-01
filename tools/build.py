"""Build the port: import ROMs (checked by CRC), then build one game and cabinet to its own exe.

usage:
  python tools/build.py import <motoraid|manxtt> <zip or folder> [<zip or folder> ...]
      copies the files the port uses from MAME ROM sets (zips or folders, found by CRC, any name) into
      roms/ (Motor Raid, Twin and DX) or roms/manxtt/ (Manx TT); prints what is still missing
  python tools/build.py check <variant>      exit 0 when the variant's ROMs are all in place
  python tools/build.py build <variant>      recompile and link <variant>.exe in the project folder

variants: motoraid_twin, motoraid_dx, manx_twin, manx_dx

Extras that need both games are built in only when the other game's ROMs are in place:
  Motor Raid Twin: Manx TT soundtrack (second sound board running Manx TT's sound program)
  Motor Raid DX:   the Model 1 sound board (Manx TT's Deluxe board program) playing Motor Raid's engine;
                   without Manx TT the engine plays on the main board, as on the Twin
  Manx TT:         Motor Raid's slide fade and chase camera (--manx-feel)
Compiler: clang from tools/llvm*/bin, or CLANG_DIR, or clang on PATH. SDL3: tools/sdl3/SDL3-*.
"""
import concurrent.futures
import glob
import io
import os
import shutil
import struct
import subprocess
import sys
import zipfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(ROOT)
sys.path.insert(0, os.path.join(ROOT, 'tools'))

# ROM files the port loads, name: CRC32 (from MAME's model2.cpp ROM sets)
MODEL2 = {'opr-14742a.45': 0x90c6b117, 'opr-14743a.46': 0xae7f446b}
MR_SHARED = {
    'mpr-20019.10': 0x49053727, 'mpr-20020.11': 0xcc5ddb15, 'mpr-20017.8': 0x4e206acd, 'mpr-20018.9': 0xe7ed0e85,
    'mpr-20015.6': 0x23427339, 'mpr-20016.7': 0xc99a83f4, 'mpr-20023.16': 0x016be8d6, 'mpr-20026.20': 0x20044a30,
    'mpr-20024.17': 0x62fd2d5b, 'mpr-20027.21': 0xb2504ea6, 'mpr-20025.18': 0xd4ecd0be, 'mpr-20028.22': 0x3147e0e1,
    'epr-20011.28': 0x794c026c, 'epr-20012.29': 0xf53db4e3, 'mpr-20022.25': 0x9e47b3c2, 'mpr-20021.24': 0x3cbf36cb,
    'mpr-20030.31': 0xb70ab686, 'mpr-20031.32': 0x84da70e4, 'mpr-20032.36': 0x15516d35, 'mpr-20033.37': 0x8c8ed187,
}
MR_TWIN = {'epr-20007.12': 0xf040c108, 'epr-20008.13': 0x78976e1a, 'epr-20013.4': 0xa4478f52,
           'epr-20014.5': 0x1aa541be, 'epr-20029.30': 0x927d31b9}
MR_DX = {'epr-20213.12': 0x1ad291e5, 'epr-20214.13': 0x12d8b1c2, 'epr-20215.4': 0x19249d40,
         'epr-20216.5': 0xec963b8d, 'epr-20222.30': 0x079d28e6}
MANX = {
    'epr-18822d.12': 0x4f435990, 'epr-18823d.13': 0xb8eddb5c, 'epr-18824d.14': 0xaca9f61f, 'epr-18825d.15': 0x5a1d7799,
    'mpr-18751.10': 0x773ad43d, 'mpr-18752.11': 0x4da3719e, 'mpr-18749.8': 0xc3fe0eea, 'mpr-18750.9': 0x40b55494,
    'mpr-18747.6': 0xa65ec1e8, 'mpr-18748.7': 0x375e3748, 'epr-18862.4': 0x9adc3a30, 'epr-18863.5': 0x603742e9,
    'mpr-18753.16': 0x33ddaa0d, 'mpr-18756.20': 0x28713617, 'mpr-18754.17': 0x09aabde5, 'mpr-18757.21': 0x25fc92e9,
    'mpr-18755.18': 0xbf094d9e, 'mpr-18758.22': 0x1b5473d0, 'mpr-18761.28': 0x4e39ec05, 'mpr-18762.29': 0x4ab165d8,
    'mpr-18760.25': 0x4e3a4a89, 'mpr-18759.24': 0x278d8742, 'epr-18924a.30': 0xad6f40ec, 'mpr-18763.31': 0x1bcb2283,
    'mpr-18764.32': 0x0dc6a860, 'mpr-18765.36': 0xca4a803c, 'mpr-18766.37': 0xe41892ea,
}
MANX_DX = {'epr-18742.7': 0x1b78da74, 'mpr-18743.32': 0x17e84e15, 'manxtt_dx_nvran': 0xb22787a3}

MR_DIR, MANX_DIR = 'roms', 'roms/manxtt'
NEEDS = {   # variant: [(folder, {name: crc})]
    'motoraid_twin': [(MR_DIR, {**MODEL2, **MR_SHARED, **MR_TWIN})],
    'motoraid_dx': [(MR_DIR, {**MODEL2, **MR_SHARED, **MR_DX})],
    'manx_twin': [(MANX_DIR, {**MODEL2, **MANX})],
    'manx_dx': [(MANX_DIR, {**MODEL2, **MANX, **MANX_DX})],
}
GAME_FILES = {'motoraid': (MR_DIR, {**MODEL2, **MR_SHARED, **MR_TWIN, **MR_DX}),
              'manxtt': (MANX_DIR, {**MODEL2, **MANX, **MANX_DX})}

# code entry points the static discovery can't see (found by running each program; addresses, no ROM data)
KNOWN = {
    'motoraid_twin': {'i960': 'add0 ae90 afa0 b090 b160 b400 b740 b820 b840 ca30',
                      'm68k': '6016e8 6018f8 601d64 601d8e 601db4 601dbc 601dc0 601dea 601e2a 601e36 601e38 '
                              '601fd0 602078 6023a6 6024d8 60256a 6025da 602b14'},
    'motoraid_dx': {'i960': '39310 39560', 'm68k': '6018f8'},
    'manx': {'i960': '530 26744', 'm68k': '6048a8 6048c0'},
    'm1': '112e',
}


# ---------------- ROMs ----------------
def crc_of(path):
    return zlib.crc32(open(path, 'rb').read()) & 0xffffffff


def have(folder, files):
    """names in files that are present in folder with the right CRC"""
    ok = set()
    for n, c in files.items():
        p = os.path.join(folder, n)
        if os.path.isfile(p) and crc_of(p) == c:
            ok.add(n)
    return ok


def missing(variant):
    out = []
    for folder, files in NEEDS[variant]:
        got = have(folder, files)
        out += [os.path.join(folder, n) for n in files if n not in got]
    return out


def sources(paths):
    """yield (name, crc, read()) for every file in the given zips / folders (zips inside folders too)"""
    for p in paths:
        p = p.strip().strip('"')
        if not p:
            continue
        if os.path.isdir(p):
            for dp, _, fs in os.walk(p):
                for f in fs:
                    fp = os.path.join(dp, f)
                    if f.lower().endswith('.zip'):
                        yield from sources([fp])
                    else:
                        yield f, None, (lambda fp=fp: open(fp, 'rb').read())
        elif zipfile.is_zipfile(p):
            z = zipfile.ZipFile(p)
            for i in z.infolist():
                if not i.is_dir():
                    yield os.path.basename(i.filename), i.CRC, (lambda z=z, i=i: z.read(i))
        else:
            print('not a zip or folder: %s' % p)


def cmd_import(game, paths):
    folder, files = GAME_FILES[game]
    by_crc = {c: n for n, c in files.items()}
    os.makedirs(folder, exist_ok=True)
    got = have(folder, files)
    for name, crc, read in sources(paths):
        if crc is not None and (crc not in by_crc or by_crc[crc] in got):
            continue
        data = read()
        c = zlib.crc32(data) & 0xffffffff
        n = by_crc.get(c)
        if n and n not in got:
            open(os.path.join(folder, n), 'wb').write(data)
            got.add(n)
    print('%s: %d of %d files in %s' % (game, len(got), len(files), folder))
    for v in NEEDS:
        if NEEDS[v][0][0] == folder:
            m = missing(v)
            print('  %-14s %s' % (v, 'ready' if not m else 'missing ' + ', '.join(os.path.basename(x) for x in m)))


# ---------------- toolchain ----------------
def find_clang():
    cands = []
    if os.environ.get('CLANG_DIR'):
        cands.append(os.environ['CLANG_DIR'])
    cands += sorted(glob.glob(os.path.join(ROOT, 'tools', 'llvm*', 'bin')))
    for d in cands:
        if os.path.isfile(os.path.join(d, 'clang.exe')):
            return os.path.join(d, 'clang.exe'), os.path.join(d, 'clang++.exe')
    c = shutil.which('clang')
    if c:
        return c, shutil.which('clang++') or c
    raise SystemExit('no clang found: run install.bat (it downloads LLVM into tools/), or set CLANG_DIR')


def find_sdl():
    for d in sorted(glob.glob(os.path.join(ROOT, 'tools', 'sdl3', 'SDL3-*')), reverse=True):
        if os.path.isfile(os.path.join(d, 'include', 'SDL3', 'SDL.h')):
            return d
    raise SystemExit('SDL3 not found in tools/sdl3: run install.bat')


# ---------------- images ----------------
def load32_word(folder, even, odd):
    import m2rom
    return bytes(m2rom.load32_word(folder, even, odd))


def swapped(path, size):
    s = bytearray(open(path, 'rb').read())
    s[0::2], s[1::2] = s[1::2], s[0::2]
    return bytes(s) + bytes(size - len(s))


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, 'wb').write(data)


def run(args, quiet=False):
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stdout.write(r.stdout[-3000:] + r.stderr[-3000:])
        raise SystemExit('failed: %s' % ' '.join(str(a) for a in args[:3]))
    if not quiet and r.stdout.strip():
        print('  ' + r.stdout.strip().splitlines()[-1])
    return r


def recompile_i960(code, out, known, opts):
    write(out + '_known.txt', '\n'.join(known.split()).encode() + b'\n')
    if os.path.isdir(out):
        shutil.rmtree(out)
    run([sys.executable, 'tools/i960recomp.py', code, out, out + '_known.txt'] + opts)


def recompile_m68k(img, out, known, opts=()):
    write(out + '_known.txt', '\n'.join(known.split()).encode() + b'\n')
    if os.path.isdir(out):
        shutil.rmtree(out)
    run([sys.executable, 'tools/m68krecomp.py', img, out, out + '_known.txt'] + list(opts))


def build(variant):
    if variant not in NEEDS:
        raise SystemExit('unknown variant %s (motoraid_twin, motoraid_dx, manx_twin, manx_dx)' % variant)
    m = missing(variant)
    if m:
        raise SystemExit('%s: missing ROMs: %s' % (variant, ', '.join(m)))
    cc, cxx = find_clang()
    sdl = find_sdl()
    is_manx, is_dx = variant.startswith('manx'), variant.endswith('_dx')
    have_manx = not missing('manx_dx')                 # Manx TT with its Deluxe sound board
    have_mr = not missing('motoraid_twin') or not missing('motoraid_dx')
    W = os.path.join('work', 'build', variant)
    os.makedirs(os.path.join(W, 'obj'), exist_ok=True)
    G = os.path.join(W, 'gen')
    print('== %s (Motor Raid ROMs: %s, Manx TT ROMs: %s)' % (variant, 'yes' if have_mr else 'no', 'yes' if have_manx else 'no'))

    # program images and recompiled code
    jobs = []   # (source, object, flags, c++)
    defs = []
    if variant == 'motoraid_twin':
        prog = load32_word(MR_DIR, 'epr-20007.12', 'epr-20008.13')
        img = bytearray(0x400000); img[:len(prog)] = prog
        img[0x200000:0x250000] = prog[0xb0000:0x100000]          # the program's copy of itself to RAM
        tgp, seed = prog[0x1beb8:0x1efe4], '55-94'
        write(W + '/code.bin', bytes(img))
        write(W + '/snd.bin', swapped(MR_DIR + '/epr-20029.30', 0x80000))
        print('recompiling i960 (Motor Raid Twin)')
        recompile_i960(W + '/code.bin', G + '/i960', KNOWN['motoraid_twin']['i960'], [])
        recompile_m68k(W + '/snd.bin', G + '/m68k', KNOWN['motoraid_twin']['m68k'])
        if have_manx:   # Manx TT soundtrack: a second board running Manx TT's sound program
            write(W + '/snd_manx.bin', swapped(MANX_DIR + '/epr-18924a.30', 0x80000))
            recompile_m68k(W + '/snd_manx.bin', G + '/m68k_manx', KNOWN['manx']['m68k'], ['--prefix', 'manx_'])
        else:
            defs.append('-DNO_MANX')
    elif variant == 'motoraid_dx':
        prog = load32_word(MR_DIR, 'epr-20213.12', 'epr-20214.13')
        img = bytearray(0x400000); img[:len(prog)] = prog
        img[0x200000:0x250000] = prog[0xb0000:0x100000]
        tgp, seed = prog[0x1e378:0x1e378 + 12588], '55-94'   # the Twin's microcode, at its DX address
        write(W + '/code.bin', bytes(img))
        write(W + '/snd.bin', swapped(MR_DIR + '/epr-20222.30', 0x80000))
        print('recompiling i960 (Motor Raid DX)')
        recompile_i960(W + '/code.bin', G + '/i960', KNOWN['motoraid_dx']['i960'],
                       ['--plain', '--dx-port'] + ([] if have_manx else ['--dx-twin-engine']))
        recompile_m68k(W + '/snd.bin', G + '/m68k', KNOWN['motoraid_dx']['m68k'])
        defs += ['-DM2_DX']
        if have_manx:   # Manx TT soundtrack, as on the Twin
            write(W + '/snd_manx.bin', swapped(MANX_DIR + '/epr-18924a.30', 0x80000))
            recompile_m68k(W + '/snd_manx.bin', G + '/m68k_manx', KNOWN['manx']['m68k'], ['--prefix', 'manx_'])
        else:
            defs.append('-DNO_MANX')
    else:
        prog = bytearray(0x80000)
        prog[:0x40000] = load32_word(MANX_DIR, 'epr-18822d.12', 'epr-18823d.13')
        prog[0x40000:] = load32_word(MANX_DIR, 'epr-18824d.14', 'epr-18825d.15')
        img = bytes(prog) + bytes(0x220000 - len(prog))
        n = struct.unpack_from('<I', prog, 0x7a400)[0]
        tgp, seed = bytes(prog[0x78828:0x78828 + 4 * n]), 'af-ee'
        write(W + '/code.bin', img)
        write(W + '/snd.bin', swapped(MANX_DIR + '/epr-18924a.30', 0x80000))
        print('recompiling i960 (Manx TT)')
        recompile_i960(W + '/code.bin', G + '/i960', KNOWN['manx']['i960'],
                       ['--plain', '--manx'] + ([] if is_dx else ['--manx-twin']) + (['--manx-feel'] if have_mr else []))
        recompile_m68k(W + '/snd.bin', G + '/m68k', KNOWN['manx']['m68k'])
        defs += ['-DM2_MANX', '-DNO_MANX'] + (['-DM2_DX'] if is_dx else [])
    write(W + '/tgp_microcode.bin', bytes(tgp))
    run([sys.executable, 'tools/tgprecomp.py', W + '/tgp_microcode.bin', G + '/tgp.c', '--seed', seed])

    with_m1 = is_dx and have_manx
    if with_m1:   # Model 1 sound board (Deluxe): Manx TT's epr-18742.7 at base 0
        write(W + '/m1.bin', swapped(MANX_DIR + '/epr-18742.7', 0x40000))
        recompile_m68k(W + '/m1.bin', G + '/m68k_m1', KNOWN['m1'], ['--prefix', 'm1_', '--base', '0'])

    inc = ['-Isrc', '-Isrc/cpu', '-Isrc/tgp', '-Isrc/snd', '-I' + sdl + '/include']
    FL = ['-O1', '-g', '-std=c11', '-D_CRT_SECURE_NO_WARNINGS', '-Wno-unused-function'] + inc + defs
    GF = ['-O1', '-std=c11', '-D_CRT_SECURE_NO_WARNINGS', '-Wno-unused-label', '-Wno-unused-variable',
          '-Wno-unused-function'] + inc
    M1F = GF + ['-include', 'src/snd/m1_names.h']
    MXF = FL + ['-include', 'src/snd/snd_manx_names.h']
    src = ['src/cpu/i960_rt.c', 'src/board/model2.c', 'src/board/m2io.c', 'src/board/manx.c', 'src/snd/sndboard.c',
           'src/snd/scsp.c', 'src/snd/m68k_rt.c', 'src/snd/music.c', 'src/video/glload.c', 'src/video/m2geo.c',
           'src/video/m2video.c', 'src/ui/menu.c', 'src/platform/input_win.c', 'src/main_win.c']
    if variant == 'motoraid_dx':
        src.append('src/board/drive.c')
    if variant == 'manx_dx':
        src.append('src/board/cabinet.c')
    for s in src:
        jobs.append((s, os.path.splitext(os.path.basename(s))[0], FL, False))
    for s in glob.glob(G + '/i960/*.c'):
        jobs.append((s, os.path.splitext(os.path.basename(s))[0], GF, False))
    for s in glob.glob(G + '/m68k/*.c'):
        jobs.append((s, 'snd_' + os.path.splitext(os.path.basename(s))[0], GF, False))
    jobs.append((G + '/tgp.c', 'tgp', GF, False))
    if os.path.isdir(G + '/m68k_manx') and variant in ('motoraid_twin', 'motoraid_dx') and have_manx:
        for s in ('src/snd/sndboard.c', 'src/snd/scsp.c', 'src/snd/m68k_rt.c'):
            jobs.append((s, 'sndmanx_' + os.path.splitext(os.path.basename(s))[0], MXF, False))
        for s in glob.glob(G + '/m68k_manx/*.c'):
            jobs.append((s, 'sndmanx_' + os.path.splitext(os.path.basename(s))[0], GF + ['-include', 'src/snd/snd_manx_names.h'], False))
    if with_m1:
        jobs.append(('src/snd/m1board.c', 'm1board', M1F, False))
        jobs.append(('src/snd/m68k_rt.c', 'm1_rt', M1F, False))
        for s in glob.glob(G + '/m68k_m1/*.c'):
            jobs.append((s, 'm1gen_' + os.path.splitext(os.path.basename(s))[0], M1F, False))
        jobs.append(('src/snd/multipcm.c', 'multipcm', ['-O2', '-std=c11', '-D_CRT_SECURE_NO_WARNINGS'], False))
        for s in ('src/snd/ym_wrap.cpp', 'src/snd/ymfm/ymfm_opn.cpp', 'src/snd/ymfm/ymfm_adpcm.cpp', 'src/snd/ymfm/ymfm_ssg.cpp'):
            jobs.append((s, os.path.splitext(os.path.basename(s))[0], ['-O2', '-std=c++17', '-Isrc/snd/ymfm'], True))
    elif is_dx:
        jobs.append(('src/snd/m1_none.c', 'm1_none', FL, False))

    objdir = os.path.join(W, 'obj')
    for o in glob.glob(objdir + '/*.o'):
        os.remove(o)
    env = dict(os.environ, INCLUDE=os.environ.get('INCLUDE', '') if 'llvm-mingw' in cc else '')

    def compile_one(j):
        s, name, flags, cpp = j
        o = os.path.join(objdir, name + '.o')
        r = subprocess.run([cxx if cpp else cc] + flags + ['-c', s, '-o', o], capture_output=True, text=True, env=env)
        return s, r.returncode, r.stderr
    print('compiling %d files' % len(jobs))
    errors = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        for s, rc, err in ex.map(compile_one, jobs):
            if rc:
                errors += 1
                print('error in %s:\n%s' % (s, err[-2000:]))
    if errors:
        raise SystemExit('%d files failed to compile' % errors)

    exe = variant + '.exe'
    print('linking %s' % exe)
    libs = ['-lopengl32', '-lgdi32', '-luser32', '-lwinmm', glob.glob(sdl + '/lib/x64/SDL3.lib')[0]]
    r = subprocess.run([cxx if with_m1 else cc, '-g'] + sorted(glob.glob(objdir + '/*.o')) + ['-o', exe] + libs,
                       capture_output=True, text=True, env=env)
    if r.returncode:
        print(r.stdout[-3000:] + r.stderr[-3000:])
        raise SystemExit('link failed')
    dll = os.path.join(sdl, 'lib', 'x64', 'SDL3.dll')
    if os.path.isfile(dll) and not os.path.isfile('SDL3.dll'):
        shutil.copy(dll, 'SDL3.dll')
    print('built %s' % exe)


if __name__ == '__main__':
    a = sys.argv[1:]
    if len(a) >= 3 and a[0] == 'import':
        cmd_import(a[1], a[2:])
    elif len(a) == 2 and a[0] == 'check':
        m = missing(a[1])
        print('ready' if not m else 'missing: ' + ', '.join(m))
        sys.exit(1 if m else 0)
    elif len(a) == 2 and a[0] == 'build':
        build(a[1])
    else:
        print(__doc__)
        sys.exit(2)
