"""Recursive-descent crawl of the i960 program image: finds functions reachable from entry points.

usage: python tools/crawl.py <image> [extra_entry_hex ...]
Writes a function list (start, size, callees, flags) to stdout.
"""
import struct, sys
sys.path.insert(0, __file__.rsplit('\\', 1)[0].rsplit('/', 1)[0])
from i960dis import decode, rd


def crawl(img, entries):
    size = len(img)
    funcs = {}
    todo = list(entries)
    bad = {}
    while todo:
        f = todo.pop()
        if f in funcs or f >= size or f & 3:
            continue
        blocks, seen, work = set(), set(), [f]
        callees, flags = set(), set()
        while work:
            a = work.pop()
            while 0 <= a < size and a not in seen:
                seen.add(a)
                ln, txt, info = decode(img, a)
                k = info['kind']
                if k == 'bad':
                    flags.add('bad@%x' % a); bad[a] = f; break
                if k == 'call':
                    callees.add(info['target'])
                elif k == 'icall':
                    flags.add('icall')
                elif k == 'syscall':
                    flags.add('calls')
                if k == 'jmp':
                    work.append(info['target']); break
                if k == 'cjmp':
                    work.append(info['target'])
                if k in ('ret', 'ijmp'):
                    if k == 'ijmp': flags.add('ijmp')
                    break
                a += ln
        funcs[f] = (min(seen), max(seen) + 4 - min(seen), sorted(callees), sorted(flags))
        todo.extend(c for c in callees if c not in funcs)
    return funcs, bad


def main():
    img = open(sys.argv[1], 'rb').read()
    entries = [0x5e0] + [int(x, 16) for x in sys.argv[2:]]
    funcs, bad = crawl(img, entries)
    covered = sum(v[1] for v in funcs.values())
    for f in sorted(funcs):
        lo, sz, cal, fl = funcs[f]
        print('%08x size=%5x calls=%d %s' % (f, sz, len(cal), ' '.join(fl)))
    print('-- %d functions, ~%d KB code, %d bad decodes' % (len(funcs), covered // 1024, len(bad)), file=sys.stderr)


if __name__ == '__main__':
    main()
