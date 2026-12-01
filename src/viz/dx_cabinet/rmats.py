import struct, sys
f = lambda x: struct.unpack('<f', struct.pack('<I', int(x, 16)))[0]
def parts(trace):
    mat, out = None, []
    for l in open(trace):
        if not l.startswith('T '): continue
        a, b = l.split(' : '); w = b.split(); by = a.split(' by ')[1].split()[0]
        if ' op 0b ' in a: mat = [f(x) for x in w]
        if ' op 01 ' in a and by in ('0004b28c', '0004b668'): out.append((mat, w[2]))
    return out
def inv(m):
    A = [[m[0], m[3], m[6]], [m[1], m[4], m[7]], [m[2], m[5], m[8]]]
    det = (A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) + A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]))
    I = [[(A[(j + 1) % 3][(i + 1) % 3] * A[(j + 2) % 3][(i + 2) % 3] - A[(j + 1) % 3][(i + 2) % 3] * A[(j + 2) % 3][(i + 1) % 3]) / det for j in range(3)] for i in range(3)]
    t = [-(I[r][0] * m[9] + I[r][1] * m[10] + I[r][2] * m[11]) for r in range(3)]
    return [I[0][0], I[1][0], I[2][0], I[0][1], I[1][1], I[2][1], I[0][2], I[1][2], I[2][2], t[0], t[1], t[2]]
def mul(a, b):
    r = [0.0] * 12
    for c in range(3):
        for i in range(3): r[c * 3 + i] = sum(a[k * 3 + i] * b[c * 3 + k] for k in range(3))
    for i in range(3): r[9 + i] = sum(a[k * 3 + i] * b[9 + k] for k in range(3)) + a[9 + i]
    return r
if __name__ == '__main__':
    P = parts(sys.argv[1])
    i0 = inv(P[0][0])
    for k, (m, mid) in enumerate(P):
        L = mul(i0, m)
        print(k, mid, ' '.join('%7.4f' % x for x in L))
