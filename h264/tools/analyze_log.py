#!/usr/bin/env python3
"""TEE Decoder console log -> result tables (Markdown): per run the decoder's speed, the display's late /
dropped pictures, the check, every SPE's load and the stages' times; from the per-picture lines the
distribution of the CABAC and pixel times by picture type and the CABAC stage's lead over the pixel stage.

analyze_log.py results/decoder-YYYYMMDD-HHMMSS.log"""
import re
import sys
from collections import defaultdict

PIC = re.compile(r'pic (\d+) (\w) out (-?\d+) poc (-?\d+) slice (\d+) rec (\d+) \| cabac (-?\d+) ([\d.]+) wait ([\d.]+) try (\d+) \| '
                 r'pixel (-?\d+) ([\d.]+) rows ([\d.]+) polls (\d+): ((?:[\d.]+ ){11}[\d.]+) \| t parse ([\d.-]+) cabac ([\d.-]+)-([\d.-]+) '
                 r'pixel ([\d.-]+)-([\d.-]+) hash ([\d.-]+) \| due (-?\d+) shown (-?\d+) \| check (\S+)')
PARTS = ['A', 'mc', 'dma', 'intra', 'resid', 'store', 'bs', 'dbk', 'border', 'rec', 'refwait', 'rowdma']


def pct(v, q):
    v = sorted(v)
    return v[min(len(v) - 1, int(q * len(v)))] if v else 0


def main():
    text = open(sys.argv[1], encoding='utf-8', errors='replace').read().splitlines()
    runs = []
    cur = None
    for line in text:
        body = line.split('  ', 2)[-1] if '  +' in line else line
        m = re.match(r'run (\S+): (\d+) CABAC \+ (\d+) pixel SPEs, (paced|full speed), check (on|off), (\d+) pictures', body)
        if m:
            cur = {'name': m.group(1), 'cabac': int(m.group(2)), 'pixel': int(m.group(3)), 'pace': m.group(4) == 'paced',
                   'check': m.group(5), 'pics': [], 'lines': [], 'spe': []}
            runs.append(cur)
            continue
        if cur is None:
            continue
        m = PIC.search(body)
        if m:
            cur['pics'].append(m)
            continue
        if body.startswith('run %s:' % cur['name']):
            cur['lines'].append(body)
            m = re.search(r'SPE (\d+) \((\w+)\): (\d+) jobs, busy ([\d.]+)% of ([\d.]+) s, of that waiting ([\d.]+)%', body)
            if m:
                cur['spe'].append(m.groups())
    print('# TEE Decoder: %s\n' % sys.argv[1])
    print('| run | SPEs | pace | pictures/s | shown | late | dropped | vblanks without picture | check |')
    print('|---|---|---|---|---|---|---|---|---|')
    for r in runs:
        joined = ' '.join(r['lines'])
        fps = re.search(r'decoded in ([\d.]+) s = ([\d.]+) pictures/s', joined)
        disp = re.search(r'display: (\d+) shown, (\d+) late, (\d+) dropped, (\d+) vertical blanks', joined)
        chk = re.search(r'check: (\d+) pictures equal to the reference, (\d+) differ, (\d+) not checked', joined)
        print('| %s | %d+%d | %s | %s | %s | %s | %s | %s | %s |' % (
            r['name'], r['cabac'], r['pixel'], '60 Hz' if r['pace'] else 'max', fps.group(2) if fps else '?',
            disp.group(1) if disp else '-', disp.group(2) if disp else '-', disp.group(3) if disp else '-', disp.group(4) if disp else '-',
            ('%s equal, %s differ' % (chk.group(1), chk.group(2))) if chk else '-'))
    for r in runs:
        print('\n## %s (%d CABAC + %d pixel SPEs, %s)\n' % (r['name'], r['cabac'], r['pixel'], 'paced' if r['pace'] else 'full speed'))
        print('| SPE | kind | jobs | busy % of the run | of that waiting % |')
        print('|---|---|---|---|---|')
        for s in r['spe']:
            print('| %s | %s | %s | %s | %s |' % (s[0], s[1], s[2], s[3], s[5]))
        if not r['pics']:
            continue
        by = defaultdict(lambda: {'cab': [], 'pix': [], 'parts': [0.0] * 12, 'n': 0})
        lead = []
        for m in r['pics']:
            t = m.group(2)
            for key in (t, 'all'):
                b = by[key]
                b['cab'].append(float(m.group(8)))
                b['pix'].append(float(m.group(12)))
                b['n'] += 1
                for k, v in enumerate(m.group(15).split()):
                    b['parts'][k] += float(v)
            lead.append(float(m.group(19)) - float(m.group(18)))
        print('\n| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |')
        print('|---|---|---|---|---|---|---|---|')
        for key in ('P', 'B', 'I', 'all'):
            b = by.get(key)
            if not b:
                continue
            print('| %s | %d | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f |' % (
                key, b['n'], sum(b['cab']) / b['n'], pct(b['cab'], 0.99), max(b['cab']), sum(b['pix']) / b['n'],
                pct(b['pix'], 0.99), max(b['pix'])))
        b = by['all']
        print('\npixel parts, ms per picture: ' + ', '.join('%s %.2f' % (PARTS[k], b['parts'][k] / b['n']) for k in range(12)))
        print('\nCABAC done ahead of the pixel job start (ms): min %.1f, median %.1f' % (min(lead), pct(lead, 0.5)))
        late = [int(m.group(23)) - int(m.group(22)) for m in r['pics'] if int(m.group(23)) >= 0 and int(m.group(22)) >= 0]
        if late:
            print('display: shown at the due vertical blank: %d, later: %d' % (sum(1 for v in late if v <= 0), sum(1 for v in late if v > 0)))


if __name__ == '__main__':
    main()
