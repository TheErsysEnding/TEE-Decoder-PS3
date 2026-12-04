#!/usr/bin/env python3
"""TEE VP9 SPU Test: what a VP9 stream uses, from its uncompressed frame headers (ffmpeg's trace_headers after
vp9_superframe_split, so every frame - hidden alt-refs included - is its own packet with its own size).

vp9_headers.py [--fps N] stream.ivf|.webm [...]   ->  one Markdown block per stream

Reported: frames (shown, hidden, show_existing), keyframes and intra-only frames, the size per shown picture and
the bitrate, frame sizes (key / inter / hidden), tile columns and rows, frame_parallel_decoding_mode (off = the
decoder must adapt the probabilities after each frame before parsing the next), refresh_frame_context,
error_resilient_mode, interpolation filters, segmentation, loop filter levels, base_q_idx, high-precision MVs."""
import collections
import re
import subprocess
import sys

FIELD = re.compile(r'\]\s+\d+\s+(\S+)\s+[01]+\s*=\s*(-?\d+)\s*$')
PACKET = re.compile(r'\] Packet: (\d+) bytes(, key frame)?')
FILTERS = {0: 'eighttap (regular)', 1: 'eighttap smooth', 2: 'eighttap sharp', 3: 'bilinear', 4: 'switchable'}


def frames_of(path):
    """[(size, {field: value})] for every frame, in stream order"""
    out = subprocess.run(['ffmpeg', '-hide_banner', '-nostats', '-i', path, '-c', 'copy', '-bsf:v',
                          'vp9_superframe_split,trace_headers', '-f', 'null', '-'],
                         capture_output=True, text=True, errors='replace').stderr
    frames, size, cur = [], 0, None
    for line in out.splitlines():
        m = PACKET.search(line)
        if m:
            size = int(m.group(1))
            continue
        if line.endswith('] Frame'):
            cur = {}
            frames.append((size, cur))
            continue
        m = FIELD.search(line)
        if m and cur is not None and m.group(1) not in cur:
            cur[m.group(1)] = int(m.group(2))
    return frames


def fps_of(path):
    out = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries', 'stream=r_frame_rate',
                          '-of', 'csv=p=0', path], capture_output=True, text=True).stdout.strip()
    try:
        a, b = out.split('/')
        return float(a) / float(b)
    except ValueError:
        return 60.0


def summary(path, fps):
    frames = frames_of(path)
    shown = [f for f in frames if f[1].get('show_frame', 0) or f[1].get('show_existing_frame', 0)]
    hidden = [f for f in frames if not f[1].get('show_frame', 0) and not f[1].get('show_existing_frame', 0)]
    existing = [f for f in frames if f[1].get('show_existing_frame', 0)]
    key = [f for f in frames if f[1].get('frame_type', 1) == 0 and not f[1].get('show_existing_frame', 0)]
    intra_only = [f for f in frames if f[1].get('intra_only', 0)]
    inter = [f for f in frames if f[1].get('frame_type', 1) == 1 and f[1].get('show_frame', 0)
             and not f[1].get('show_existing_frame', 0)]
    total = sum(f[0] for f in frames)
    seconds = len(shown) / fps if fps else 0
    width = next((f[1]['frame_width_minus_1'] + 1 for f in frames if 'frame_width_minus_1' in f[1]), 0)
    height = next((f[1]['frame_height_minus_1'] + 1 for f in frames if 'frame_height_minus_1' in f[1]), 0)

    def dist(name):
        c = collections.Counter(f[1][name] for f in frames if name in f[1])
        return ', '.join('%s: %d' % (k, v) for k, v in sorted(c.items())) or '-'

    def avg(fs):
        return sum(f[0] for f in fs) / len(fs) / 1024 if fs else 0

    def rng(name):
        v = [f[1][name] for f in frames if name in f[1]]
        return '%d-%d (mean %.0f)' % (min(v), max(v), sum(v) / len(v)) if v else '-'

    filt = collections.Counter(FILTERS.get(4 if f[1].get('is_filter_switchable') else f[1].get('raw_interpolation_filter_type', -1), '?')
                               for f in frames if 'is_filter_switchable' in f[1])
    print('## %s\n' % path.split('/')[-1])
    print('| | |\n|---|---|')
    print('| size | %dx%d, %.2f fps |' % (width, height, fps))
    print('| frames | %d: %d shown (%d of them show_existing), %d hidden |' % (len(frames), len(shown), len(existing), len(hidden)))
    print('| keyframes / intra-only | %d / %d |' % (len(key), len(intra_only)))
    print('| bitrate | %.2f Mbit/s (%.1f s), %.1f KB per shown picture |' % (total * 8 / seconds / 1e6 if seconds else 0, seconds,
                                                                            total / max(1, len(shown)) / 1024))
    print('| frame sizes (KB) | key %.0f, inter shown %.1f, hidden %.1f; largest %.0f |' % (avg(key), avg(inter), avg(hidden),
                                                                                       max(f[0] for f in frames) / 1024 if frames else 0))
    print('| tile_cols_log2 / tile_rows_log2 | %s / %s |' % (dist('tile_cols_log2'), dist('tile_rows_log2')))
    print('| frame_parallel_decoding_mode | %s |' % dist('frame_parallel_decoding_mode'))
    print('| refresh_frame_context | %s |' % dist('refresh_frame_context'))
    print('| error_resilient_mode | %s |' % dist('error_resilient_mode'))
    print('| interpolation filter | %s |' % (', '.join('%s: %d' % kv for kv in filt.items()) or '-'))
    print('| allow_high_precision_mv | %s |' % dist('allow_high_precision_mv'))
    print('| segmentation_enabled | %s |' % dist('segmentation_enabled'))
    print('| loop_filter_level / sharpness | %s / %s |' % (rng('loop_filter_level'), dist('loop_filter_sharpness')))
    print('| base_q_idx | %s |' % rng('base_q_idx'))
    print('| refresh_frame_flags | %s |' % dist('refresh_frame_flags'))
    print()


def main():
    args = sys.argv[1:]
    fps = None
    if args[:1] == ['--fps']:
        fps = float(args[1])
        args = args[2:]
    if not args:
        sys.exit(__doc__)
    for p in args:
        summary(p, fps or fps_of(p))


if __name__ == '__main__':
    main()
