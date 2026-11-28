"""Print ASCII strings found in ROM files, raw and 16-bit-interleaved with a partner.

usage: python tools/romscan.py <file> [<partner_odd_file>] [-n MIN] [-k COUNT]
"""
import re, sys

def load(p):
    with open(p, 'rb') as f:
        return f.read()

def interleave16(even, odd):
    out = bytearray(len(even) * 2)
    for i in range(0, len(even), 2):
        out[i*2:i*2+2] = even[i:i+2]
        out[i*2+2:i*2+4] = odd[i:i+2]
    return bytes(out)

def main():
    args = [a for a in sys.argv[1:]]
    n, k = 6, 15
    if '-n' in args:
        i = args.index('-n'); n = int(args[i+1]); del args[i:i+2]
    if '-k' in args:
        i = args.index('-k'); k = int(args[i+1]); del args[i:i+2]
    data = load(args[0])
    if len(args) > 1:
        data = interleave16(data, load(args[1]))
    hits = [(m.start(), m.group().decode()) for m in re.finditer(rb'[\x20-\x7e]{%d,}' % n, data)]
    for off, s in hits[:k]:
        print(f'{off:08x} {s[:100]}')
    print(f'-- {len(hits)} strings')

if __name__ == '__main__':
    main()
