#!/usr/bin/env python3
"""mediatools.py - helpers of player/tools/media/mkmedia.sh (TEE Media Player PS3, leaf 1.3 containers): files
written byte by byte where ffmpeg cannot make them. Python standard library only.

  hevc2mkv IN.hevc OUT.mkv NUM DEN FRAMES
      the first FRAMES access units of an HEVC Annex B stream in a Matroska file with presentation time stamps
      (frame n of the output order at n * DEN / NUM s; the output order comes from ffprobe -show_frames). ffmpeg
      cannot time a raw HEVC stream with B-frames itself; the file is only an intermediate for ffmpeg -c:v copy (the
      bitstream stays as it is: Annex B samples with an Annex B CodecPrivate, which ffmpeg's muxers convert).
  lacing OUT.mkv VP9.ivf SOUND.opus SOUND.s16
      Matroska with the three lacing modes (Xiph: Opus with CodecDelay, EBML: Opus, fixed: PCM), BlockGroups with
      ReferenceBlock / BlockDuration, a laced BlockGroup, header stripping (ContentCompression algorithm 3), CRC-32
      and Void elements, a SeekHead and Cues at the end.
  live OUT.webm VP9.ivf SOUND.opus SECONDS
      WebM as a live encoder writes it: Segment and Clusters of unknown size, no SeekHead, no Cues, no Duration.
  mp4big IN.mp4 OUT.mp4
      an MP4 with the moov at the end rewritten with 64-bit sizes: wide + mdat -> one mdat with a 64-bit size, the moov
      with a 64-bit size, stco -> co64, the audio track's stsz -> stz2 (16-bit fields). The media data does not move.
"""
import json
import struct
import subprocess
import sys
import zlib

# ---- EBML writing -------------------------------------------------------------------------------------------------
EBML, DOCTYPE, DOCTYPEVER, DOCTYPEREAD = 0x1A45DFA3, 0x4282, 0x4287, 0x4285
EBMLVER, EBMLREAD, MAXID, MAXSIZE = 0x4286, 0x42F7, 0x42F2, 0x42F3
SEGMENT, SEEKHEAD, SEEK, SEEKID, SEEKPOS = 0x18538067, 0x114D9B74, 0x4DBB, 0x53AB, 0x53AC
INFO, TSCALE, DURATION, TITLE, MUXAPP, WRITEAPP = 0x1549A966, 0x2AD7B1, 0x4489, 0x7BA9, 0x4D80, 0x5741
TRACKS, TRACKENTRY, TRACKNUM, TRACKUID, TRACKTYPE = 0x1654AE6B, 0xAE, 0xD7, 0x73C5, 0x83
FLAGDEFAULT, FLAGLACING, DEFDUR, NAME, LANGUAGE = 0x88, 0x9C, 0x23E383, 0x536E, 0x22B59C
CODECID, CODECPRIV, CODECDELAY, SEEKPREROLL = 0x86, 0x63A2, 0x56AA, 0x56BB
VIDEO, PIXW, PIXH, AUDIO, SFREQ, CHANNELS, BITDEPTH = 0xE0, 0xB0, 0xBA, 0xE1, 0xB5, 0x9F, 0x6264
CLUSTER, TIMESTAMP, SIMPLEBLOCK, BLOCKGROUP, BLOCK = 0x1F43B675, 0xE7, 0xA3, 0xA0, 0xA1
BLOCKDUR, REFBLOCK = 0x9B, 0xFB
CUES, CUEPOINT, CUETIME, CUETRACKPOS, CUETRACK, CUECLUSTERPOS, CUERELPOS = 0x1C53BB6B, 0xBB, 0xB3, 0xB7, 0xF7, 0xF1, 0xF0
VOID, CRC32 = 0xEC, 0xBF
ENCODINGS, ENCODING, ENCORDER, ENCSCOPE, ENCTYPE = 0x6D80, 0x6240, 0x5031, 0x5032, 0x5033
COMPRESSION, COMPALGO, COMPSETTINGS = 0x5034, 0x4254, 0x4255
UNKNOWN_SIZE = b'\x01\xff\xff\xff\xff\xff\xff\xff'


def vint(n, length=0):
    """EBML variable-size integer (a size): the shortest form that is not all ones, at least `length` bytes"""
    for ln in range(1, 9):
        if n < (1 << (7 * ln)) - 1 and ln >= length:
            return ((1 << (7 * ln)) | n).to_bytes(ln, 'big')
    raise ValueError('vint too large')


def idb(eid):
    return eid.to_bytes((eid.bit_length() + 7) // 8, 'big')


def el(eid, payload, size_len=0):
    return idb(eid) + vint(len(payload), size_len) + payload


def el_u(eid, v):
    return el(eid, v.to_bytes(max(1, (v.bit_length() + 7) // 8), 'big'))


def el_s(eid, text):
    return el(eid, text.encode('utf-8'))


def el_f(eid, x):
    return el(eid, struct.pack('>d', x))


def el_crc(payload):
    """a master's payload with a CRC-32 element in front (EBML: CRC-32 of the rest, little endian)"""
    return el(CRC32, struct.pack('<I', zlib.crc32(payload) & 0xffffffff)) + payload


def ebml_header(doctype):
    return el(EBML, el_u(EBMLVER, 1) + el_u(EBMLREAD, 1) + el_u(MAXID, 4) + el_u(MAXSIZE, 8) +
              el_s(DOCTYPE, doctype) + el_u(DOCTYPEVER, 4) + el_u(DOCTYPEREAD, 2))


def block_payload(track, rel, flags, frames, lacing=None):
    """the body of a SimpleBlock / Block: track, relative time stamp, flags, lacing header, frames"""
    head = vint(track) + struct.pack('>hB', rel, flags | {None: 0, 'xiph': 0x02, 'fixed': 0x04, 'ebml': 0x06}[lacing])
    if lacing is None:
        assert len(frames) == 1
        return head + frames[0]
    lace = bytes([len(frames) - 1])
    if lacing == 'xiph':
        for f in frames[:-1]:
            n = len(f)
            lace += b'\xff' * (n // 255) + bytes([n % 255])
    elif lacing == 'ebml':
        lace += vint(len(frames[0]))
        for a, b in zip(frames[:-2], frames[1:-1]):
            d = len(b) - len(a)
            for ln in range(1, 9):           # signed: value + bias, bias = 2^(7 ln - 1) - 1
                bias = (1 << (7 * ln - 1)) - 1
                if -bias <= d <= bias:
                    lace += vint(d + bias, ln)
                    break
    elif lacing == 'fixed':
        assert all(len(f) == len(frames[0]) for f in frames)
    return head + lace + b''.join(frames)


# ---- sources ------------------------------------------------------------------------------------------------------
def read_ivf(path, max_ms):
    """VP9 frames of an IVF file up to max_ms: (pts in ms, key, data), width, height"""
    data = open(path, 'rb').read()
    assert data[:4] == b'DKIF'
    hlen, = struct.unpack_from('<H', data, 6)
    w, h, den, num = struct.unpack_from('<HHII', data, 12)
    pos, out = hlen, []
    while pos + 12 <= len(data):
        size, ts = struct.unpack_from('<IQ', data, pos)
        frame = data[pos + 12:pos + 12 + size]
        ms = ts * num * 1000 // den
        if ms > max_ms:
            break
        b0 = frame[0]
        key = (b0 >> 6) == 2 and not (b0 & 0x08) and not (b0 & 0x04)    # profile 0: show_existing 0, frame_type 0
        out.append((ms, key, frame))
        pos += 12 + size
    return out, w, h


def read_ogg_opus(path):
    """(OpusHead, [packets]) of an Ogg Opus file"""
    data = open(path, 'rb').read()
    pos, packets, cur = 0, [], b''
    while pos + 27 <= len(data):
        assert data[pos:pos + 4] == b'OggS'
        nseg = data[pos + 26]
        segs = data[pos + 27:pos + 27 + nseg]
        p = pos + 27 + nseg
        for s in segs:
            cur += data[p:p + s]
            p += s
            if s < 255:
                packets.append(cur)
                cur = b''
        pos = p
    assert packets[0][:8] == b'OpusHead' and packets[1][:8] == b'OpusTags'
    return packets[0], packets[2:]


# ---- hevc2mkv -----------------------------------------------------------------------------------------------------
def ffprobe_json(args):
    out = subprocess.run(['ffprobe', '-v', 'error', '-of', 'json'] + args, check=True, capture_output=True).stdout
    return json.loads(out)


def hevc2mkv(src, dst, num, den, frames):
    num, den, frames = int(num), int(den), int(frames)
    pk = ffprobe_json(['-show_entries', 'packet=pos,size,flags', '-read_intervals', '%%+#%d' % frames, src])['packets']
    pk = pk[:frames]
    end = int(pk[-1]['pos']) + int(pk[-1]['size'])
    data = open(src, 'rb').read()[:end]
    cut = dst + '.cut.hevc'
    open(cut, 'wb').write(data)
    info = ffprobe_json(['-show_entries', 'stream=width,height:packet=pos,size,flags', cut])
    pk = info['packets']
    fr = ffprobe_json(['-show_entries', 'frame=pkt_pos', cut])['frames']
    if len(pk) != frames or len(fr) != frames:
        sys.exit('hevc2mkv: %s: %d packets, %d pictures out, want %d' % (src, len(pk), len(fr), frames))
    rank = {int(f['pkt_pos']): i for i, f in enumerate(fr)}
    w, h = info['streams'][0]['width'], info['streams'][0]['height']
    # the parameter sets of the first access unit (Annex B, 4-byte start codes) as CodecPrivate
    first = data[int(pk[0]['pos']):int(pk[0]['pos']) + int(pk[0]['size'])]
    ps, i = b'', 0
    while True:
        j = first.find(b'\x00\x00\x01', i)
        if j < 0:
            break
        k = first.find(b'\x00\x00\x01', j + 3)
        nal = first[j + 3:k if k >= 0 else len(first)]
        if k >= 0:
            nal = nal.rstrip(b'\x00')
        if 32 <= (nal[0] >> 1) & 63 <= 34:
            ps += b'\x00\x00\x00\x01' + nal
        i = j + 3
    clusters = b''
    for p in pk:
        pos, size = int(p['pos']), int(p['size'])
        pts = (rank[pos] * 1000000 * den + num // 2) // num            # microseconds (TimestampScale 1000 ns)
        blk = block_payload(1, 0, 0x80 if 'K' in p['flags'] else 0, [data[pos:pos + size]])
        clusters += el(CLUSTER, el_u(TIMESTAMP, pts) + el(SIMPLEBLOCK, blk))
    track = (el_u(TRACKNUM, 1) + el_u(TRACKUID, 1) + el_u(TRACKTYPE, 1) + el_s(CODECID, 'V_MPEGH/ISO/HEVC') +
             el(CODECPRIV, ps) + el_u(DEFDUR, (1000000000 * den + num // 2) // num) +
             el(VIDEO, el_u(PIXW, w) + el_u(PIXH, h)))
    seg = (el(INFO, el_u(TSCALE, 1000) + el_s(MUXAPP, 'mediatools') + el_s(WRITEAPP, 'mediatools')) +
           el(TRACKS, el(TRACKENTRY, track)) + clusters)
    open(dst, 'wb').write(ebml_header('matroska') + el(SEGMENT, seg))
    import os
    os.remove(cut)


# ---- lacing -------------------------------------------------------------------------------------------------------
def lacing(dst, ivf, opus, pcm):
    video, w, h = read_ivf(ivf, 2000)
    head, opk = read_ogg_opus(opus)
    raw = open(pcm, 'rb').read()
    pcmf = [raw[i:i + 3840] for i in range(0, len(raw) - 3839, 3840)]          # 960 stereo s16 frames: 20 ms
    n20 = min(len(opk), len(pcmf), 100)                                           # 2 s of 20 ms frames
    blocks = []                                   # (time ms, order, element bytes builder(cluster_time))
    # video: key frames as SimpleBlocks or plain BlockGroups, the others as BlockGroups with ReferenceBlock (some
    # with BlockDuration) or SimpleBlocks without the key flag
    prev = None
    for k, (ms, key, frame) in enumerate(video):
        def mk(ct, ms=ms, key=key, frame=frame, k=k, prev=prev):
            rel = ms - ct
            if key and k % 2 == 0:
                return el(SIMPLEBLOCK, block_payload(1, rel, 0x80, [frame]))
            if key:
                return el(BLOCKGROUP, el(BLOCK, block_payload(1, rel, 0, [frame])) + el_u(BLOCKDUR, 17))
            if k % 3 == 1:
                return el(SIMPLEBLOCK, block_payload(1, rel, 0, [frame]))
            g = el(BLOCK, block_payload(1, rel, 0, [frame]))
            ref = (prev - ms) if prev is not None else -17
            g += el(REFBLOCK, struct.pack('>b', ref) if -128 <= ref < 128 else struct.pack('>h', ref))
            if k % 3 == 2:
                g += el_u(BLOCKDUR, 17)
            return el(BLOCKGROUP, g)
        blocks.append((ms, 0, mk))
        prev = ms
    # track 2: Opus, Xiph lacing, 4 frames a block; one block as a BlockGroup with BlockDuration 80 ms
    for b in range(0, n20 - 3, 4):
        fr = opk[b:b + 4]
        def mk(ct, b=b, fr=fr):
            body = block_payload(2, b * 20 - ct, 0x80 if b != 8 else 0, fr, 'xiph')
            if b == 8:
                return el(BLOCKGROUP, el(BLOCK, body) + el_u(BLOCKDUR, 80))
            return el(SIMPLEBLOCK, body)
        blocks.append((b * 20, 1, mk))
    # track 3: Opus, EBML lacing, 3 or 5 frames a block
    b = 0
    while b + 5 <= n20:
        cnt = 3 if (b // 4) % 2 == 0 else 5
        fr = opk[b:b + cnt]
        blocks.append((b * 20, 2, lambda ct, b=b, fr=fr: el(SIMPLEBLOCK, block_payload(3, b * 20 - ct, 0x80, fr, 'ebml'))))
        b += cnt
    # track 4: PCM, fixed lacing, 4 frames a block
    for b in range(0, n20 - 3, 4):
        fr = pcmf[b:b + 4]
        blocks.append((b * 20, 3, lambda ct, b=b, fr=fr: el(SIMPLEBLOCK, block_payload(4, b * 20 - ct, 0x80, fr, 'fixed'))))
    # track 5: frames "TEE!" + PCM, stored without the 4 bytes (header stripping, ContentCompAlgo 3), no lacing
    for b in range(0, n20):
        blocks.append((b * 20, 4, lambda ct, b=b: el(SIMPLEBLOCK, block_payload(5, b * 20 - ct, 0x80, [pcmf[b][:1000]]))))
    blocks.sort(key=lambda x: (x[0], x[1]))
    end_ms = max(x[0] for x in blocks) + 20

    tracks = el_crc(
        el(TRACKENTRY, el_u(TRACKNUM, 1) + el_u(TRACKUID, 11) + el_u(TRACKTYPE, 1) + el_s(CODECID, 'V_VP9') +
           el_u(FLAGLACING, 0) + el_s(LANGUAGE, 'und') + el_s(NAME, 'Bild') + el(VIDEO, el_u(PIXW, w) + el_u(PIXH, h))) +
        el(TRACKENTRY, el_u(TRACKNUM, 2) + el_u(TRACKUID, 12) + el_u(TRACKTYPE, 2) + el_s(CODECID, 'A_OPUS') +
           el(CODECPRIV, head) + el_u(CODECDELAY, 6500000) + el_u(SEEKPREROLL, 80000000) + el_u(DEFDUR, 20000000) +
           el_s(NAME, 'Opus Xiph-Schnürung') + el_s(LANGUAGE, 'deu') + el_u(FLAGDEFAULT, 1) +
           el(AUDIO, el_f(SFREQ, 48000.0) + el_u(CHANNELS, head[9]))) +
        el(TRACKENTRY, el_u(TRACKNUM, 3) + el_u(TRACKUID, 13) + el_u(TRACKTYPE, 2) + el_s(CODECID, 'A_OPUS') +
           el(CODECPRIV, head) + el_u(DEFDUR, 20000000) + el_s(NAME, 'Opus EBML lacing') + el_s(LANGUAGE, 'eng') +
           el_u(FLAGDEFAULT, 0) + el(AUDIO, el_f(SFREQ, 48000.0) + el_u(CHANNELS, head[9]))) +
        el(TRACKENTRY, el_u(TRACKNUM, 4) + el_u(TRACKUID, 14) + el_u(TRACKTYPE, 2) + el_s(CODECID, 'A_PCM/INT/LIT') +
           el_u(DEFDUR, 20000000) + el_s(NAME, 'PCM fixed lacing') + el_u(FLAGDEFAULT, 0) +
           el(AUDIO, el_f(SFREQ, 48000.0) + el_u(CHANNELS, 2) + el_u(BITDEPTH, 16))) +
        el(TRACKENTRY, el_u(TRACKNUM, 5) + el_u(TRACKUID, 15) + el_u(TRACKTYPE, 2) + el_s(CODECID, 'A_PCM/INT/LIT') +
           el_s(NAME, 'PCM header stripping') + el_u(FLAGDEFAULT, 0) +
           el(ENCODINGS, el(ENCODING, el_u(ENCORDER, 0) + el_u(ENCSCOPE, 1) + el_u(ENCTYPE, 0) +
                                   el(COMPRESSION, el_u(COMPALGO, 3) + el(COMPSETTINGS, b'TEE!')))) +
           el(AUDIO, el_f(SFREQ, 48000.0) + el_u(CHANNELS, 2) + el_u(BITDEPTH, 16))))
    info = el_crc(el_u(TSCALE, 1000000) + el_f(DURATION, float(end_ms)) + el_s(TITLE, 'Schnürung: Xiph, EBML, fest') +
                  el_s(MUXAPP, 'mediatools') + el_s(WRITEAPP, 'mediatools'))
    # clusters of one second; the cluster positions for the Cues are relative to the segment's data
    cl_list, t = [], 0
    while t < end_ms:
        body = el_u(TIMESTAMP, t)
        cues = []
        for ms, order, mk in blocks:
            if t <= ms < t + 1000:
                if order == 0 and video[[v[0] for v in video].index(ms)][1]:
                    cues.append((ms, len(body)))
                body += mk(t)
        cl_list.append((t, body, cues))
        t += 1000
    # layout: SeekHead (fixed size: 4 entries of 8-byte positions), Void, Info, Tracks, Clusters, Cues
    def seek_entry(eid, pos):
        return el(SEEK, el(SEEKID, idb(eid)) + el(SEEKPOS, pos.to_bytes(8, 'big')))
    sh_len = len(el(SEEKHEAD, b''.join(seek_entry(x, 0) for x in (INFO, TRACKS, CUES))))
    void = el(VOID, b'\x00' * 20)
    info_el, tracks_el = el(INFO, info), el(TRACKS, tracks)
    pos = sh_len + len(void) + len(info_el) + len(tracks_el)
    cl_bytes, cue_pts = b'', []
    for t, body, cues in cl_list:
        cel = el(CLUSTER, body)
        hdr = len(cel) - len(body)
        for ms, rel in cues:
            cue_pts.append(el(CUEPOINT, el_u(CUETIME, ms) + el(CUETRACKPOS, el_u(CUETRACK, 1) +
                                                              el_u(CUECLUSTERPOS, pos) + el_u(CUERELPOS, rel))))
        cl_bytes += cel
        pos += len(cel)
        del hdr
    cues_pos = pos
    seekhead = el(SEEKHEAD, seek_entry(INFO, sh_len + len(void)) +
                  seek_entry(TRACKS, sh_len + len(void) + len(info_el)) + seek_entry(CUES, cues_pos))
    assert len(seekhead) == sh_len
    seg = seekhead + void + info_el + tracks_el + cl_bytes + el(CUES, b''.join(cue_pts))
    open(dst, 'wb').write(ebml_header('matroska') + el(SEGMENT, seg))


# ---- live ---------------------------------------------------------------------------------------------------------
def live(dst, ivf, opus, seconds):
    ms_max = int(float(seconds) * 1000)
    video, w, h = read_ivf(ivf, ms_max)
    head, opk = read_ogg_opus(opus)
    pre = struct.unpack_from('<H', head, 10)[0]                       # pre-skip (48 kHz samples)
    items = [(ms, 0, frame, key) for ms, key, frame in video]
    items += [(k * 20, 1, p, True) for k, p in enumerate(opk) if k * 20 <= ms_max]
    items.sort(key=lambda x: (x[0], x[1]))
    tracks = (el(TRACKENTRY, el_u(TRACKNUM, 1) + el_u(TRACKUID, 1) + el_u(TRACKTYPE, 1) + el_s(CODECID, 'V_VP9') +
                 el(VIDEO, el_u(PIXW, w) + el_u(PIXH, h))) +
              el(TRACKENTRY, el_u(TRACKNUM, 2) + el_u(TRACKUID, 2) + el_u(TRACKTYPE, 2) + el_s(CODECID, 'A_OPUS') +
                 el(CODECPRIV, head) + el_u(CODECDELAY, pre * 1000000000 // 48000) + el_u(SEEKPREROLL, 80000000) +
                 el(AUDIO, el_f(SFREQ, 48000.0) + el_u(CHANNELS, head[9]))))
    out = ebml_header('webm') + idb(SEGMENT) + UNKNOWN_SIZE
    out += el(INFO, el_u(TSCALE, 1000000) + el_s(MUXAPP, 'mediatools live') + el_s(WRITEAPP, 'mediatools live'))
    out += el(TRACKS, tracks)
    # a new cluster every 1.5 s (not at key frames: the seek has to look back across clusters)
    t0 = None
    for ms, tr, data, key in items:
        if t0 is None or ms - t0 >= 1500:
            t0 = ms
            out += idb(CLUSTER) + UNKNOWN_SIZE + el_u(TIMESTAMP, t0)
        out += el(SIMPLEBLOCK, block_payload(tr + 1, ms - t0, 0x80 if key else 0, [data]))
    open(dst, 'wb').write(out)


# ---- mp4big -------------------------------------------------------------------------------------------------------
def boxes(data, start, end):
    pos = start
    while pos + 8 <= end:
        size, typ = struct.unpack_from('>I4s', data, pos)
        hdr = 8
        if size == 1:
            size, = struct.unpack_from('>Q', data, pos + 8)
            hdr = 16
        elif size == 0:
            size = end - pos
        yield pos, size, hdr, typ.decode('latin-1')
        pos += size


def mp4big(src, dst):
    data = open(src, 'rb').read()
    top = list(boxes(data, 0, len(data)))
    names = [b[3] for b in top]
    assert names.index('moov') > names.index('mdat'), 'the moov must come after the mdat'
    out = b''
    k = 0
    while k < len(top):
        pos, size, hdr, typ = top[k]
        if typ in ('wide', 'free') and k + 1 < len(top) and top[k + 1][3] == 'mdat' and size == 8 and top[k + 1][2] == 8:
            mpos, msize, mhdr, _ = top[k + 1]
            out += struct.pack('>I4sQ', 1, b'mdat', msize - mhdr + 16) + data[mpos + 8:mpos + msize]
            k += 2
            continue
        if typ == 'moov':
            body = rewrite(data, pos + hdr, pos + size, '')
            out += struct.pack('>I4sQ', 1, b'moov', len(body) + 16) + body
        else:
            out += data[pos:pos + size]
        k += 1
    assert len(out) >= len(data)
    open(dst, 'wb').write(out)


def handler(data, start, end):
    """the handler type ('vide', 'soun' ...) of the trak whose children lie in data[start:end]"""
    for p, s, h, t in boxes(data, start, end):
        if t == 'mdia':
            for p2, s2, h2, t2 in boxes(data, p + h, p + s):
                if t2 == 'hdlr':
                    return data[p2 + h2 + 8:p2 + h2 + 12].decode('latin-1')
    return ''


def rewrite(data, start, end, hdlr):
    """the children of a container box, with stco -> co64 and a sound track's stsz -> stz2"""
    out = b''
    for pos, size, hdr, typ in boxes(data, start, end):
        body = data[pos + hdr:pos + size]
        if typ in ('trak', 'mdia', 'minf', 'stbl'):
            sub = rewrite(data, pos + hdr, pos + size, handler(data, pos + hdr, pos + size) if typ == 'trak' else hdlr)
            out += struct.pack('>I4s', len(sub) + 8, typ.encode()) + sub
            continue
        if typ == 'stco':
            n, = struct.unpack_from('>I', body, 4)
            offs = struct.unpack_from('>%dI' % n, body, 8)
            nb = body[:4] + struct.pack('>I', n) + b''.join(struct.pack('>Q', o) for o in offs)
            out += struct.pack('>I4s', len(nb) + 8, b'co64') + nb
            continue
        if typ == 'stsz' and hdlr == 'soun':
            fixed, n = struct.unpack_from('>II', body, 4)
            if fixed == 0:
                sizes = struct.unpack_from('>%dI' % n, body, 12)
                if max(sizes) < 65536:
                    nb = body[:4] + bytes([0, 0, 0, 16]) + struct.pack('>I', n) + \
                        b''.join(struct.pack('>H', s) for s in sizes)
                    out += struct.pack('>I4s', len(nb) + 8, b'stz2') + nb
                    continue
        out += data[pos:pos + size]
    return out


if __name__ == '__main__':
    cmd, args = sys.argv[1], sys.argv[2:]
    if cmd == 'hevc2mkv':
        hevc2mkv(*args)
    elif cmd == 'lacing':
        lacing(*args)
    elif cmd == 'live':
        live(*args)
    elif cmd == 'mp4big':
        mp4big(*args)
    else:
        sys.exit(__doc__)
