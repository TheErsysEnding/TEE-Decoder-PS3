#!/usr/bin/env python3
"""TEE Decoder stress-test log -> one Markdown summary: per stream (bitrate from its size and picture count)
and run the speed, the display's late / dropped pictures, the check, the SPEs' load, the CABAC and pixel
times per picture and the worst one-second window (the slowest 60 consecutive pictures at full speed).

analyze_stress.py results/stress/decoder-YYYYMMDD-HHMMSS.log"""
import re
import sys

PIC = re.compile(r'pic (\d+) (\w) out (-?\d+) .* \| cabac (-?\d+) ([\d.]+) wait [\d.]+ try (\d+) \| pixel (-?\d+) ([\d.]+) .* '
                 r'\| t parse [\d.-]+ cabac ([\d.-]+)-([\d.-]+) pixel ([\d.-]+)-([\d.-]+) hash [\d.-]+ \| due (-?\d+) shown (-?\d+)')
WINDOW = 60


def body_of(line):
    return line.split('  ', 2)[-1] if '  +' in line else line


def worst_window(done):
    done = sorted(done)
    best = None
    for i in range(WINDOW, len(done)):
        span = done[i] - done[i - WINDOW]
        if span > 0:
            fps = WINDOW * 1000.0 / span
            best = fps if best is None else min(best, fps)
    return best


def main():
    streams = {}
    runs = []
    cur = None
    stream_now = None
    for line in open(sys.argv[1], encoding='utf-8', errors='replace').read().splitlines():
        body = body_of(line)
        m = re.match(r'stream \S+/(\S+): (\d+) bytes(?:, \d+ access units)?; reference (\S+): (\d+) pictures', body)
        if m:
            stream_now = m.group(1)
            streams[stream_now] = {'bytes': int(m.group(2)), 'refpics': int(m.group(4))}
            continue
        m = re.match(r'decoder: (\d+)x(\d+) .*?(?:, (\d+) pictures)?, (\d+) refs, reorder (\d+)', body)   # 1.3: no picture count
        if m and stream_now:
            if m.group(3):
                streams[stream_now]['pics'] = int(m.group(3))
            streams[stream_now].update(refs=int(m.group(4)), reorder=int(m.group(5)))
            continue
        m = re.match(r'run (\S+): (\d+) CABAC \+ (\d+) pixel SPEs, (paced|full speed), check (on|off), (\d+) pictures(?:, stream ([^\s,]+))?', body)
        if m:
            cur = {'name': m.group(1), 'cabac': int(m.group(2)), 'pixel': int(m.group(3)), 'pace': m.group(4) == 'paced',
                   'check': m.group(5) == 'on', 'stream': m.group(7) or stream_now, 'pics': [], 'lines': [], 'spe': []}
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
                cur['spe'].append((m.group(2), float(m.group(4)), float(m.group(6))))

    print('# TEE Decoder stress test: %s\n' % sys.argv[1])
    print('| stream | Mbit/s | pictures | refs | reorder |')
    print('|---|---|---|---|---|')
    for name, s in streams.items():
        pics = s.get('pics', s['refpics'])
        print('| %s | %.1f | %d | %s | %s |' % (name, s['bytes'] * 8 / (pics / 60.0) / 1e6 if pics else 0, pics, s.get('refs', '?'),
                                               s.get('reorder', '?')))
    print('\nwindow = the slowest %d consecutive pictures (decode order, pixel stage done), as pictures/s\n' % WINDOW)
    print('| run | stream | SPEs | pace | pictures/s | window | late | dropped | stalls | check | CABAC busy % | pixel busy % (mean) '
          '| CABAC ms all / I max | pixel ms mean / max |')
    print('|---|---|---|---|---|---|---|---|---|---|---|---|---|---|')
    for r in runs:
        joined = ' '.join(r['lines'])
        fps = re.search(r'decoded in ([\d.]+) s = ([\d.]+) pictures/s', joined)
        disp = re.search(r'display: (\d+) shown, (\d+) late, (\d+) dropped, (\d+) vertical blanks', joined)
        chk = re.search(r'check: (\d+) pictures equal to the reference, (\d+) differ, (\d+) not checked', joined)
        failed = re.search(r'FAILED: (.*)', joined)
        cab = [s[1] for s in r['spe'] if s[0] == 'CABAC']
        pix = [s[1] for s in r['spe'] if s[0] == 'pixel']
        ctimes = [float(m.group(5)) for m in r['pics']]
        itimes = [float(m.group(5)) for m in r['pics'] if m.group(2) == 'I']
        ptimes = [float(m.group(8)) for m in r['pics']]
        win = worst_window([float(m.group(12)) for m in r['pics']]) if not r['pace'] else None
        print('| %s | %s | %d+%d | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s |' % (
            r['name'], r['stream'], r['cabac'], r['pixel'], '60 Hz' if r['pace'] else 'max', fps.group(2) if fps else '?',
            '%.1f' % win if win else '-', disp.group(2) if disp else '-', disp.group(3) if disp else '-', disp.group(4) if disp else '-',
            'FAILED: ' + failed.group(1) if failed else ('%s = / %s differ' % (chk.group(1), chk.group(2))) if chk else '-',
            ' / '.join('%.0f' % v for v in cab) or '-', '%.0f' % (sum(pix) / len(pix)) if pix else '-',
            '%.2f / %.1f' % (sum(ctimes) / len(ctimes), max(itimes) if itimes else 0) if ctimes else '-',
            '%.2f / %.1f' % (sum(ptimes) / len(ptimes), max(ptimes)) if ptimes else '-'))


if __name__ == '__main__':
    main()
