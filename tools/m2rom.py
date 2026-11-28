"""Motor Raid ROM images, laid out as the board sees them (src/board/model2.c load_roms).

usage: python m2rom.py <rom dir> <out dir>
writes prog.bin (i960 program, 0x0), data.bin (0x2000000), copro.bin (TGP data), poly.bin (polygon ROM),
tex.bin (texture ROM). The images are ROM data: keep them out of the repository.
"""
import os
import sys


def load32_word(rom_dir, even, odd):
    """ROM_LOAD32_WORD pair: 16-bit halves interleaved into 32-bit words."""
    e = open(os.path.join(rom_dir, even), 'rb').read()
    o = open(os.path.join(rom_dir, odd), 'rb').read()
    out = bytearray(len(e) * 2)
    for i in range(0, len(e), 2):
        out[i * 2:i * 2 + 2] = e[i:i + 2]
        out[i * 2 + 2:i * 2 + 4] = o[i:i + 2]
    return out


def build(rom_dir):
    prog = load32_word(rom_dir, 'epr-20007.12', 'epr-20008.13')
    data = bytearray(0x2000000)
    for off, ev, od in ((0x0000000, 'mpr-20019.10', 'mpr-20020.11'), (0x0800000, 'mpr-20017.8', 'mpr-20018.9'),
                        (0x1000000, 'mpr-20015.6', 'mpr-20016.7')):
        b = load32_word(rom_dir, ev, od)
        data[off:off + len(b)] = b
    small = load32_word(rom_dir, 'epr-20013.4', 'epr-20014.5')
    for i in range(8):
        data[0x1800000 + i * 0x100000:0x1800000 + (i + 1) * 0x100000] = small
    copro = load32_word(rom_dir, 'epr-20011.28', 'epr-20012.29')
    poly = bytearray(0x2000000)
    for off, ev, od in ((0x0000000, 'mpr-20023.16', 'mpr-20026.20'), (0x0800000, 'mpr-20024.17', 'mpr-20027.21'),
                        (0x1000000, 'mpr-20025.18', 'mpr-20028.22')):
        b = load32_word(rom_dir, ev, od)
        poly[off:off + len(b)] = b
    tex = load32_word(rom_dir, 'mpr-20022.25', 'mpr-20021.24')
    return {'prog.bin': prog, 'data.bin': data, 'copro.bin': copro, 'poly.bin': poly, 'tex.bin': tex}


if __name__ == '__main__':
    rom_dir, out_dir = sys.argv[1], sys.argv[2]
    os.makedirs(out_dir, exist_ok=True)
    for name, img in build(rom_dir).items():
        open(os.path.join(out_dir, name), 'wb').write(img)
        print(name, hex(len(img)))
