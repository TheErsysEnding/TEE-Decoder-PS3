"""TEE VP9 SPU Test: a console log -> per stream table and the cost model (least squares of the 1-SPE ticks per frame
over bits, blocks, transform blocks, coefficients). Usage: analyze_log.py log [log ...]"""
import re, sys

pat = re.compile(r' frame (\S+) (\d+) t(\d) s(\d) size (\d+) ticks (\d+) noout (\d+) two (\d+) (\d+) xchg (\d+) (\d+) hdr (\d+) '
                 r'tiles (\d+) fin (\d+) win (\d+) wout (\d+) wmv (\d+) bytes (\d+) blocks (\d+) txb (\d+) coefs (\d+) ppu (\S+) ok (\d)(\d)(\d)')
TB = 79.8e3   # SPU decrementer ticks per ms


def solve(X, y):
    k = len(X[0])
    sc = [max(abs(x[j]) for x in X) or 1 for j in range(k)]
    Xs = [[x[j] / sc[j] for j in range(k)] for x in X]
    M = [[sum(a[i] * a[j] for a in Xs) for j in range(k)] for i in range(k)]
    v = [sum(a[i] * b for a, b in zip(Xs, y)) for i in range(k)]
    for i in range(k):
        p = max(range(i, k), key=lambda r: abs(M[r][i]))
        M[i], M[p] = M[p], M[i]
        v[i], v[p] = v[p], v[i]
        for r in range(k):
            if r != i:
                f = M[r][i] / M[i][i]
                M[r] = [a - f * b for a, b in zip(M[r], M[i])]
                v[r] -= f * v[i]
    return [v[i] / M[i][i] / sc[i] for i in range(k)]


for path in sys.argv[1:]:
    rows = []
    for line in open(path):
        m = pat.search(line)
        if m:
            g = m.groups()
            rows.append((g[0],) + tuple(float(x) for x in g[1:]))
    print('==', path)
    print('%-20s %6s %8s %8s %8s %9s %9s %9s' % ('stream', 'frames', 'kbit/fr', '1SPE ms', '2SPE ms', 'pics/s 1', 'pics/s 2', 'swap ms'))
    for n in sorted(set(r[0] for r in rows)):
        R = [r for r in rows if r[0] == n]
        fr, shown = len(R), sum(r[3] for r in R)
        t1 = sum(r[5] for r in R) / TB
        t2 = sum(max(r[7], r[8]) for r in R) / TB
        sw = sum(r[9] + r[10] for r in R) / 2 / TB / fr
        print('%-20s %6d %8.0f %8.2f %8.2f %9.1f %9.1f %9.2f' % (n, fr, sum(r[4] for r in R) * 8 / 1000 / fr, t1 / fr, t2 / fr,
                                                             shown / (t1 / 1000), shown / (t2 / 1000), sw))
    X = [[1.0, r[4] * 8, r[18], r[19], r[20]] for r in rows]
    y = [r[5] for r in rows]
    c = solve(X, y)
    pred = [sum(a * b for a, b in zip(c, x)) for x in X]
    my = sum(y) / len(y)
    r2 = 1 - sum((a - b) ** 2 for a, b in zip(y, pred)) / sum((a - my) ** 2 for a in y)
    tot = [sum(x[j] for x in X) * c[j] for j in range(5)]
    print('cost model (R^2 %.4f): fixed %.2f ms/frame, %.0f cycles/bit, %.0f/block, %.0f/transform block, %.0f/coefficient'
          % (r2, c[0] / TB, c[1] * 40.1, c[2] * 40.1, c[3] * 40.1, c[4] * 40.1))
    print('share: fixed %.0f%%, bits %.0f%%, blocks %.0f%%, transform blocks %.0f%%, coefficients %.0f%%' % tuple(100 * t / sum(tot) for t in tot))
