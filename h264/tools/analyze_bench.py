#!/usr/bin/env python3
"""TEE Decoder CABAC benchmark log (bench runs, bench.h) -> Markdown: per stream the SPU time per picture of
the frozen parser (v0, 1.0.2) and the tuned one, the speed-up, the worst I picture, the checks, and where the
tuned parser's time goes (the profile variant).

analyze_bench.py results/.../decoder-YYYYMMDD-HHMMSS.log"""
import re
import sys

FLOAT = r'([\d.]+)'


def main():
    rows = {}
    order = []
    for line in open(sys.argv[1], encoding='utf-8', errors='replace'):
        body = line.split('  ', 2)[-1].strip() if '  +' in line else line.strip()
        m = re.match(r'bench (\S+): stream (\S+),', body)
        if m:
            rows[m.group(1)] = {'stream': m.group(2)}
            order.append(m.group(1))
            continue
        m = re.match(r'bench (\S+): (v0 \(1\.0\.2\)|tuned|tuned\+profile): ' + FLOAT + r' ms per picture \(P ' + FLOAT + ', B ' + FLOAT +
                     ', I ' + FLOAT + '; worst P ' + FLOAT + ', B ' + FLOAT + ', I ' + FLOAT + r'\)', body)
        if m:
            key = {'v0 (1.0.2)': 'v0', 'tuned': 'new', 'tuned+profile': 'prof'}[m.group(2)]
            rows[m.group(1)][key] = [float(x) for x in m.groups()[2:]]
            continue
        m = re.match(r'bench (\S+): (\d+) pictures \((\d+) P, (\d+) B, (\d+) I\).*outputs: (\d+) of (\d+) differ from v0, v0 checked against '
                     r'the Mac reference: (\d+), differing (\d+); failed (\d+)', body)
        if m:
            r = rows[m.group(1)]
            r['n'] = [int(m.group(i)) for i in (2, 3, 4, 5)]
            r['checks'] = [int(m.group(i)) for i in (6, 8, 9, 10)]
            continue
        m = re.match(r'bench (\S+): profile of the tuned parser, ms per picture: whole job ' + FLOAT + ', macroblock loop ' + FLOAT +
                     ', of that parse_mb ' + FLOAT + r' \(residual ' + FLOAT + ', inter prediction syntax ' + FLOAT +
                     ', other macroblock syntax ' + FLOAT + r'\), loop rest ' + FLOAT + r'(?:; slice before the loop ' + FLOAT +
                     ', after it ' + FLOAT + ')?', body)
        if m:
            rows[m.group(1)]['profile'] = [float(x) if x is not None else 0.0 for x in m.groups()[1:]]
    print('# CABAC benchmark: %s\n' % sys.argv[1])
    print('ms per picture on one SPE (the SPU decrementer); "x" = v0 / tuned\n')
    print('| stream | pictures | v0 ms | tuned ms | x | v0 P / B / I | tuned P / B / I | worst I v0 / tuned | checks |')
    print('|---|---|---|---|---|---|---|---|---|')
    for k in order:
        r = rows[k]
        if 'v0' not in r or 'new' not in r:
            print('| %s | (incomplete) |' % r['stream'])
            continue
        v0, new = r['v0'], r['new']
        n = r.get('n', [0, 0, 0, 0])
        ch = r.get('checks', [0, 0, 0, 0])
        print('| %s | %d | %.2f | %.2f | %.2f | %.1f / %.1f / %.1f | %.1f / %.1f / %.1f | %.1f / %.1f | %s |' % (
            r['stream'], n[0], v0[0], new[0], v0[0] / new[0] if new[0] else 0, v0[1], v0[2], v0[3], new[1], new[2], new[3],
            v0[6], new[6], 'all equal' if ch[0] == 0 and ch[2] == 0 and ch[3] == 0 and ch[1] == n[0] else
            '%d differ, %d of %d ref differ, %d failed' % (ch[0], ch[2], ch[1], ch[3])))
    print('\nwhere the tuned parser\'s time goes (profile variant, ms per picture; its timers add a little)\n')
    print('| stream | whole job | residual | inter prediction syntax | other macroblock syntax | loop rest | outside the loop |')
    print('|---|---|---|---|---|---|---|')
    for k in order:
        r = rows[k]
        if 'profile' not in r or 'prof' not in r:
            continue
        whole, loop, mb, res, pred, other, rest, pre, post = (r['profile'] + [0.0, 0.0])[:9]
        print('| %s | %.2f | %.2f (%.0f %%) | %.2f (%.0f %%) | %.2f (%.0f %%) | %.2f | %.2f |' % (
            r['stream'], whole, res, 100 * res / whole, pred, 100 * pred / whole, other, 100 * other / whole, rest, whole - loop))


if __name__ == '__main__':
    main()
