#!/usr/bin/env python3
"""audiotools.py - helpers of player/tools/media/mkaudio.sh (TEE Media Player PS3, leaf 2.2 sound files): files
written byte by byte where ffmpeg cannot make them. Python standard library only.

  repage IN.opus OUT.opus SEGMENTS
      the Ogg Opus file with pages of at most SEGMENTS lacing values: packets go on over pages (the continued flag),
      pages on which no packet ends carry the granule position -1; the granule positions of the other pages are the
      sample count at the end of their last packet (from the packets' TOC bytes, the last page's as it was).
  vmodes IN.ogg OUT.ogg OUT.json
      an Ogg Vorbis file (ffmpeg's encoder: two modes, both block sizes 2048) with the block sizes set to 256 / 2048
      and the packets' mode bits set to a fixed pseudo-random pattern of short and long blocks (long ones with their
      previous / next window flags right): the stream no longer decodes, but its packets' sample counts now vary as
      libvorbis counts them - blocksize(previous) / 4 + blocksize(this) / 4, the first packet 0. The granule
      positions are made from these counts; OUT.json has every packet's start (pts) and sample count by this rule,
      the reference for the demuxer's Vorbis durations (ffmpeg's parser counts a short block after a long one as
      two short ones, so ffprobe is no reference there).
  id3v1 FILE TITLE ARTIST ALBUM YEAR TRACK
      appends an ID3v1.1 tag (ISO 8859-1) to FILE.
  adtscrc IN.aac OUT.aac
      every ADTS frame with protection_absent 0 and the CRC field after the header (the CRC of ISO/IEC 13818-7
      6.2.2: over the header and the frame's first raw data bits as the standard names them is not checked by
      the readers; written as computed over the 7 header bytes).
  wavid3 IN.wav OUT.wav TITLE ARTIST ALBUM YEAR TRACK
      the WAV with an "id3 " chunk at its end: an ID3v2.3 tag, unsynchronised, text frames in UTF-16 with byte order
      marks (TIT2 TPE1 TALB TYER TRCK), the RIFF size fixed.
  mkalevels IN.opus OUT.mka
      a Matroska file with the Opus packets of IN.opus (SimpleBlocks, 1 s Clusters, CodecDelay, Cues) and Tags at
      the tagging guidelines' levels: an album-level Tag (TargetTypeValue 50: TITLE = the album, ARTIST,
      DATE_RELEASED), a song-level Tag (30: TITLE, ARTIST, PART_NUMBER), a Tag of the track (TagTrackUID: TITLE,
      which must lose) and one of a chapter (TagChapterUID: ARTIST, which must be ignored); Info has a Title too.
  adtsblocks IN.aac OUT.aac N CRC
      the ADTS frames of IN (one raw data block each) put together N at a time into frames of several raw data blocks
      (number_of_raw_data_blocks_in_frame N - 1, the last frame what is left): CRC 1 - protection_absent 0, the
      header with raw_data_block_position[1 .. N-1] (from the first block's start) and its CRC, every block followed
      by its CRC (ISO/IEC 13818-7 6.2: adts_header_error_check, adts_raw_data_block_error_check; the CRCs as
      computed over the bytes, not the standard's bit ranges - no reader checks them); CRC 0 - the blocks back to
      back (a reader cannot tell where one ends). IN's ID3v2 tag stays in front.
  id3v24 IN.aac OUT.aac TRACK
      IN (an ADTS stream without tags) behind two ID3v2.4 tags: the first with the header's unsynchronisation flag
      (it applies to every frame, ID3v2.4 3.1): TIT2 without a frame flag, ISO 8859-1 text with 0xFF 0xE0 in it;
      TPE1 with the frame flags grouping (group 0xFF), unsynchronisation and data length indicator (the 0x00 after
      the group byte is unsynchronisation's: it must go before the group byte and the indicator are taken off);
      the second as iTunes wrote ID3v2.4 - plain 32-bit frame sizes instead of sync-safe ones: TALB of 314 bytes
      (sync-safe it would read 186), TDRC, TRCK.
  ogglost IN.opus OUT.opus OUT.intact OUT.json
      IN's Opus packets on pages of up to 4 packets, one packet in the middle (of more than 510 bytes) over three
      pages - its first 255 bytes ending page A, 255 on page B (granule -1, continued), the rest beginning page C
      (continued) - with page B's CRC broken (a byte of its body changed); OUT.intact the same pages unbroken;
      OUT.json {"drop": the packet's index among the audio packets}.
  oggshare IN.opus OUT.opus
      IN's Opus packets with the first two audio packets on the OpusTags page (RFC 7845 wants OpusTags to end its
      page; ffmpeg keeps such packets), up to 8 packets a page after it.
  oggbig IN.(opus|ogg) OUT PICTURE
      IN with a METADATA_BLOCK_PICTURE comment (a FLAC picture block of the image file PICTURE, base64) first in its
      comment header, the other comments behind it, and the header packets after the first on pages of at most 16
      lacing values (about 4 KB: libogg's header pages) - a picture of 3 MB makes more than 700 header pages; the
      data pages as they were, renumbered.
  mkanodef IN.mka OUT.mka
      IN with its audio track's SamplingFrequency and Channels elements turned into Void elements of the same size
      (RFC 9559's defaults 8000 Hz and one channel apply; nothing else moves).
  vbri IN.mp3 OUT.mp3 FRAMES_PER_ENTRY
      (leaf 2.5) IN, an MP3 whose first frame carries a Xing / Info tag (behind ID3v2 tags or not), with that frame's
      tag replaced by Fraunhofer's VBRI header (32 bytes behind the frame header: version 1, delay, quality, the
      stream's bytes and frames - behind the tag frame, as Xing counts them -, a TOC of 2-byte entries, scale 1: the
      bytes of each group of FRAMES_PER_ENTRY frames, the first group from the tag frame's start, so that the sum of
      the first k entries is the offset of frame k x FRAMES_PER_ENTRY from the tag frame). The rest of the file as
      it was.
  junk IN.mp3 OUT.mp3 BYTES
      (leaf 2.5) IN with BYTES of junk between its ID3v2 tags and its first frame (a fixed pseudo-random pattern with
      false frame syncs in it - 0xFF 0xFB followed by bytes that make no second header at the frame's distance).
  id3wrap IN OUT TITLE ARTIST ALBUM YEAR TRACK
      (leaf 2.5) IN behind an ID3v2.3 tag (UTF-16 text frames, unsynchronised) and with an ID3v1.1 tag appended - what
      taggers do to FLAC files.
"""
import json
import random
import struct
import sys

# ---- Ogg ----------------------------------------------------------------------------------------------------------
def _crc_table():
    t = []
    for i in range(256):
        r = i << 24
        for _ in range(8):
            r = ((r << 1) ^ 0x04C11DB7) & 0xFFFFFFFF if r & 0x80000000 else (r << 1) & 0xFFFFFFFF
        t.append(r)
    return t


CRC = _crc_table()


def ogg_crc(b):
    c = 0
    for x in b:
        c = ((c << 8) & 0xFFFFFFFF) ^ CRC[((c >> 24) ^ x) & 0xFF]
    return c


def ogg_pages(d):
    pos = 0
    while pos + 27 <= len(d):
        assert d[pos:pos + 4] == b'OggS', 'not an Ogg page at %d' % pos
        ht = d[pos + 5]
        gr = struct.unpack('<q', d[pos + 6:pos + 14])[0]
        serial, seq = struct.unpack('<II', d[pos + 14:pos + 22])
        ns = d[pos + 26]
        segs = list(d[pos + 27:pos + 27 + ns])
        body = d[pos + 27 + ns:pos + 27 + ns + sum(segs)]
        yield dict(pos=pos, ht=ht, gr=gr, serial=serial, seq=seq, segs=segs, body=body)
        pos += 27 + ns + sum(segs)


def ogg_packets(d):
    """[packet bytes, granule of the page it ends on when it is that page's last, page flags]"""
    cur, out = b'', []
    for p in ogg_pages(d):
        off, ends = 0, []
        for s in p['segs']:
            cur += p['body'][off:off + s]
            off += s
            if s < 255:
                out.append([cur, None, p['ht']])
                cur = b''
                ends.append(len(out) - 1)
        if ends:
            out[ends[-1]][1] = p['gr']
    return out


def ogg_page(serial, seq, gr, ht, segs, body):
    h = b'OggS' + bytes([0, ht]) + struct.pack('<qII', gr, serial, seq) + b'\0\0\0\0' + bytes([len(segs)]) + bytes(segs)
    b = bytearray(h + body)
    b[22:26] = struct.pack('<I', ogg_crc(b))
    return bytes(b)


def lacing(n):
    return [255] * (n // 255) + [n % 255]


def opus_samples(p):
    toc = p[0]
    cfg, c = toc >> 3, toc & 3
    fs = (480 if not (cfg & 3) else 960 * (cfg & 3)) if cfg < 12 else (480 << (cfg & 1)) if cfg < 16 else 120 << (cfg & 3)
    n = 1 if c == 0 else 2 if c in (1, 2) else p[1] & 63
    return fs * n


def repage(src, dst, maxseg):
    d = open(src, 'rb').read()
    pk = ogg_packets(d)
    first = next(ogg_pages(d))
    serial = first['serial']
    out, seq = b'', 0
    for i in range(2):                     # OpusHead and OpusTags: a page each, as they were
        out += ogg_page(serial, seq, 0, 2 if i == 0 else 0, lacing(len(pk[i][0])), pk[i][0])
        seq += 1
    ends, g = {}, 0
    for k in range(2, len(pk)):
        g += opus_samples(pk[k][0])
        ends[k] = g
    ends[len(pk) - 1] = pk[-1][1]          # (the end trim of the last page)
    lace = []                              # (value, packet, last of the packet)
    for k in range(2, len(pk)):
        ls = lacing(len(pk[k][0]))
        for j, v in enumerate(ls):
            lace.append((v, k, j == len(ls) - 1))
    used = {k: 0 for k in range(2, len(pk))}
    i, cont = 0, False
    while i < len(lace):
        chunk = lace[i:i + maxseg]
        i += len(chunk)
        body, last_end = b'', None
        for v, k, last in chunk:
            body += pk[k][0][used[k]:used[k] + v]
            used[k] += v
            if last:
                last_end = k
        gr = ends[last_end] if last_end is not None else -1
        out += ogg_page(serial, seq, gr, (1 if cont else 0) | (4 if i >= len(lace) else 0), [v for v, _, _ in chunk],
                        body)
        seq += 1
        cont = not chunk[-1][2]
    open(dst, 'wb').write(out)


def vmodes(src, dst, jpath):
    d = open(src, 'rb').read()
    pages = list(ogg_pages(d))
    rnd = random.Random(20261203)
    bs = [256, 2048]
    pattern = [rnd.random() < 0.6 for _ in range(4096)]   # True: a long block
    out, npk, ai, prev, gran, first = b'', 0, -1, None, 0, True
    expect = []
    for p in pages:
        body = bytearray(p['body'])
        off, start = 0, 0
        for s in p['segs']:
            if off == start and npk >= 3 and s > 0:
                ai += 1
                lg = pattern[ai]
                b = body[off] & ~0x0E
                if lg:
                    b |= 0x02                                  # mode 1 (long)
                    if prev == bs[1]:
                        b |= 0x04                              # previous window long
                    if pattern[ai + 1]:
                        b |= 0x08                              # next window long
                elif ai % 2:
                    b |= 0x04                                  # (a short block: this bit is data - set now and then)
                body[off] = b
                cur = bs[1] if lg else bs[0]
                n = 0 if first else (prev + cur) // 4         # libvorbis: blocksize(lW) / 4 + blocksize(W) / 4
                e = {'start': gran, 'samples': n}
                if first:
                    # (no samples from the first packet; its nominal count - the block before taken as short, as
                    #  ffmpeg's parser takes it - is how far before 0 a demuxer puts it)
                    e['nominal'] = (bs[1 if (b & 0x04) else 0] + cur) // 4 if lg else (bs[0] + cur) // 4
                expect.append(e)
                first = False
                prev = cur
                gran += n
            off += s
            if s < 255:
                npk += 1
                start = off
        if p['seq'] == 0:
            body[28] = 0xB8                                    # block sizes 2^8 / 2^11
        g = p['gr'] if npk <= 3 else gran
        out += ogg_page(p['serial'], p['seq'], g, p['ht'], p['segs'], bytes(body))
    open(dst, 'wb').write(out)
    json.dump({'rate': 44100, 'packets': expect}, open(jpath, 'w'))


# ---- ID3 ----------------------------------------------------------------------------------------------------------
def id3v1(path, title, artist, album, year, track):
    def f(s, n):
        return s.encode('latin-1')[:n].ljust(n, b'\0')
    tag = b'TAG' + f(title, 30) + f(artist, 30) + f(album, 30) + f(year, 4) + f('', 28) + b'\0' + bytes([int(track)]) + \
        b'\xff'
    assert len(tag) == 128
    open(path, 'ab').write(tag)


def syncsafe(n):
    return bytes([(n >> 21) & 127, (n >> 14) & 127, (n >> 7) & 127, n & 127])


def id3v23_utf16(fields):
    frames = b''
    for fid, text in fields:
        data = b'\x01' + b'\xff\xfe' + text.encode('utf-16-le') + b'\0\0'
        frames += fid.encode() + struct.pack('>I', len(data)) + b'\0\0' + data
    # unsynchronisation: every 0xFF followed by 0x00 or >= 0xE0 gets a 0x00 after it
    us = bytearray()
    for i, x in enumerate(frames):
        us.append(x)
        if x == 0xFF and (i + 1 == len(frames) or frames[i + 1] == 0 or frames[i + 1] >= 0xE0):
            us.append(0)
    us += b'\0' * 32                       # padding
    return b'ID3\x03\x00\x80' + syncsafe(len(us)) + bytes(us)


def wavid3(src, dst, title, artist, album, year, track):
    d = bytearray(open(src, 'rb').read())
    assert d[:4] == b'RIFF' and d[8:12] == b'WAVE'
    tag = id3v23_utf16([('TIT2', title), ('TPE1', artist), ('TALB', album), ('TYER', year), ('TRCK', track)])
    if len(d) & 1:
        d += b'\0'
    d += b'id3 ' + struct.pack('<I', len(tag)) + tag
    if len(tag) & 1:
        d += b'\0'
    d[4:8] = struct.pack('<I', len(d) - 8)
    open(dst, 'wb').write(bytes(d))


# ---- MP3 / FLAC (leaf 2.5) ----------------------------------------------------------------------------------------
# kbit/s by (MPEG-1: 3 / MPEG-2 and 2.5: 2, layer) and bitrate index (ISO/IEC 11172-3, 13818-3 2.4.2.3)
MPA_KBPS = {(3, 1): [0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448],
            (3, 2): [0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384],
            (3, 3): [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320],
            (2, 1): [0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256],
            (2, 2): [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160],
            (2, 3): [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160]}


def mpa_frame(d, at):
    """(length, samples a frame) of the MPEG audio frame at d[at], None when no header is there"""
    if at + 4 > len(d) or d[at] != 0xFF or (d[at + 1] & 0xE0) != 0xE0:
        return None
    ver, lay, bri, sri = (d[at + 1] >> 3) & 3, (d[at + 1] >> 1) & 3, d[at + 2] >> 4, (d[at + 2] >> 2) & 3
    if ver == 1 or lay == 0 or bri in (0, 15) or sri == 3:
        return None
    rate = [44100, 48000, 32000][sri] >> (0 if ver == 3 else 1 if ver == 2 else 2)
    layer = 4 - lay
    kbps = MPA_KBPS[(3 if ver == 3 else 2, layer)][bri]
    pad = (d[at + 2] >> 1) & 1
    if layer == 1:
        return (12000 * kbps // rate + pad) * 4, 384
    spf = 576 if layer == 3 and ver != 3 else 1152
    return spf // 8 * 1000 * kbps // rate + pad, spf


def id3v2_end(d):
    at = 0
    while d[at:at + 3] == b'ID3' and at + 10 <= len(d):
        n = (d[at + 6] << 21) | (d[at + 7] << 14) | (d[at + 8] << 7) | d[at + 9]
        at += 10 + n + (10 if d[at + 5] & 0x10 else 0)
    return at


def vbri(src, dst, fpe):
    d = bytearray(open(src, 'rb').read())
    first = id3v2_end(d)
    tag_len, spf = mpa_frame(d, first)
    side = 32 if (d[first + 1] >> 3) & 3 == 3 and (d[first + 3] >> 6) != 3 else \
        17 if (d[first + 1] >> 3) & 3 == 3 or (d[first + 3] >> 6) != 3 else 9
    assert d[first + 4 + side:first + 8 + side] in (b'Xing', b'Info'), 'no Xing / Info frame first'
    end = len(d) - (128 if d[-128:-125] == b'TAG' else 0)
    starts, at = [], first + tag_len
    while at < end:
        f = mpa_frame(d, at)
        assert f, 'not a frame at %d' % at
        starts.append(at)
        at += f[0]
    assert at == end, 'the frames do not end at the end'
    groups = (len(starts) + fpe - 1) // fpe
    toc, prev = [], first
    for g in range(1, groups):
        toc.append(starts[g * fpe] - prev)
        prev = starts[g * fpe]
    toc.append(end - prev)
    assert max(toc) < 65536
    body = b'VBRI' + struct.pack('>HHHIIHHHH', 1, 1105, 75, end - first, len(starts), len(toc), 1, 2, fpe) + \
        b''.join(struct.pack('>H', x) for x in toc)
    assert 36 + len(body) <= tag_len, 'the TOC does not fit the tag frame'
    d[first + 4:first + tag_len] = bytes(tag_len - 4)
    d[first + 36:first + 36 + len(body)] = body
    open(dst, 'wb').write(bytes(d))


def junk(src, dst, n):
    d = open(src, 'rb').read()
    first = id3v2_end(d)
    r = random.Random(20261203)
    j = bytearray(r.getrandbits(8) for _ in range(n))
    for k in range(64, n - 8, 211):        # false syncs: a header, but no second one at its distance
        j[k:k + 4] = b'\xff\xfb\x90\x64'
    open(dst, 'wb').write(d[:first] + bytes(j) + d[first:])


def id3wrap(src, dst, title, artist, album, year, track):
    d = open(src, 'rb').read()
    tag = id3v23_utf16([('TIT2', title), ('TPE1', artist), ('TALB', album), ('TYER', year), ('TRCK', track)])
    open(dst, 'wb').write(tag + d)
    id3v1(dst, title, artist, 'Testalbum Aeoeue', year, track.split('/')[0])


# ---- ADTS ---------------------------------------------------------------------------------------------------------
def crc16(b):
    c = 0xFFFF
    for x in b:
        c ^= x << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x8005) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c


def adtscrc(src, dst):
    d = open(src, 'rb').read()
    pos, out = 0, b''
    if d[:3] == b'ID3':
        n = 10 + ((d[6] & 127) << 21 | (d[7] & 127) << 14 | (d[8] & 127) << 7 | (d[9] & 127))
        out, pos = d[:n], n
    while pos + 7 <= len(d) and d[pos] == 0xFF and (d[pos + 1] & 0xF6) == 0xF0:
        h = bytearray(d[pos:pos + 7])
        flen = (h[3] & 3) << 11 | h[4] << 3 | h[5] >> 5
        assert h[1] & 1 and (h[6] & 3) == 0, 'a frame already protected or with several blocks'
        h[1] &= 0xFE
        n = flen + 2
        h[3] = (h[3] & 0xFC) | (n >> 11)
        h[4] = (n >> 3) & 0xFF
        h[5] = (h[5] & 0x1F) | ((n & 7) << 5)
        out += bytes(h) + struct.pack('>H', crc16(h)) + d[pos + 7:pos + flen]
        pos += flen
    out += d[pos:]
    open(dst, 'wb').write(out)


def adts_split(d):
    """(the ID3v2 tag in front, [(7-byte header, payload behind it)], what follows the frames)"""
    pos, front = 0, b''
    if d[:3] == b'ID3':
        pos = 10 + ((d[6] & 127) << 21 | (d[7] & 127) << 14 | (d[8] & 127) << 7 | (d[9] & 127))
        front = d[:pos]
    frames = []
    while pos + 7 <= len(d) and d[pos] == 0xFF and (d[pos + 1] & 0xF6) == 0xF0:
        h = d[pos:pos + 7]
        flen = (h[3] & 3) << 11 | h[4] << 3 | h[5] >> 5
        assert h[1] & 1 and (h[6] & 3) == 0, 'a frame already protected or with several blocks'
        frames.append((h, d[pos + 7:pos + flen]))
        pos += flen
    return front, frames, d[pos:]


def adts_len(h, n):
    h[3] = (h[3] & 0xFC) | (n >> 11)
    h[4] = (n >> 3) & 0xFF
    h[5] = (h[5] & 0x1F) | ((n & 7) << 5)


def adtsblocks(src, dst, n, crc):
    front, frames, tail = adts_split(open(src, 'rb').read())
    out = front
    for g in range(0, len(frames), n):
        grp = frames[g:g + n]
        k = len(grp)
        h = bytearray(grp[0][0])
        h[6] = (h[6] & 0xFC) | (k - 1)
        body, offs = b'', []
        for _, raw in grp:
            offs.append(len(body))
            body += raw + (struct.pack('>H', crc16(raw)) if crc and k > 1 else b'')
        if crc:
            h[1] &= 0xFE
            hl = 7 + (2 * (k - 1) + 2 if k > 1 else 2)
            adts_len(h, hl + len(body))
            hdr = bytes(h) + b''.join(struct.pack('>H', o) for o in offs[1:])
            hdr += struct.pack('>H', crc16(hdr))
        else:
            adts_len(h, 7 + len(body))
            hdr = bytes(h)
        assert len(hdr) + len(body) < 8192
        out += hdr + body
    open(dst, 'wb').write(out + tail)


def unsynchronise(b):
    us = bytearray()
    for i, x in enumerate(b):
        us.append(x)
        if x == 0xFF and (i + 1 == len(b) or b[i + 1] == 0 or b[i + 1] >= 0xE0):
            us.append(0)
    return bytes(us)


def id3v24(src, dst, track):
    d = open(src, 'rb').read()
    assert d[:2] == b'\xff\xf1' or d[:2] == b'\xff\xf9', 'IN must start with an ADTS frame'
    # tag 1: the header's unsynchronisation flag; TIT2 without frame flags, TPE1 grouping + unsync + DLI
    tit2 = unsynchronise(b'\x00' + 'Unsynchronisiert ÿà ÿ Titel'.encode('latin-1'))
    a = b'\x00' + 'Gruppe ÿ Künstlerin'.encode('latin-1')
    tpe1 = unsynchronise(b'\xff' + syncsafe(len(a)) + a)
    frames = b'TIT2' + syncsafe(len(tit2)) + b'\x00\x00' + tit2 + b'TPE1' + syncsafe(len(tpe1)) + b'\x00\x43' + tpe1
    frames += b'\0' * 16
    tag1 = b'ID3\x04\x00\x80' + syncsafe(len(frames)) + frames
    # tag 2: iTunes' plain sizes
    def raw(fid, text):
        data = b'\x03' + text.encode('utf-8')
        return fid.encode() + struct.pack('>I', len(data)) + b'\x00\x00' + data
    album = 'iTunes-Album ' + 'abcdefghij' * 30
    frames2 = raw('TALB', album) + raw('TDRC', '2026') + raw('TRCK', track)
    tag2 = b'ID3\x04\x00\x00' + syncsafe(len(frames2)) + frames2
    open(dst, 'wb').write(tag1 + tag2 + d)


# ---- Ogg pages by hand --------------------------------------------------------------------------------------------
def opus_split(d):
    """(serial, OpusHead, OpusTags, the audio packets, the last page's granule)"""
    pk = ogg_packets(d)
    first = next(ogg_pages(d))
    return first['serial'], pk[0][0], pk[1][0], [p[0] for p in pk[2:]], pk[-1][1]


def paginate(serial, seq, packets, ends, per_page, last_gr):
    """pages of up to per_page whole packets from sequence number seq: (bytes, next seq)"""
    out = b''
    for i in range(0, len(packets), per_page):
        grp = packets[i:i + per_page]
        segs = [v for p in grp for v in lacing(len(p))]
        last = i + per_page >= len(packets)
        out += ogg_page(serial, seq, last_gr if last else ends[i + len(grp) - 1], 4 if last else 0, segs, b''.join(grp))
        seq += 1
    return out, seq


def opus_ends(packets, last_gr):
    ends, g = [], 0
    for p in packets:
        g += opus_samples(p)
        ends.append(g)
    ends[-1] = last_gr
    return ends


def ogglost(src, dst, intact, jpath):
    serial, head, tags, pk, last_gr = opus_split(open(src, 'rb').read())
    ends = opus_ends(pk, last_gr)
    k = next(i for i in range(len(pk) // 2, len(pk)) if len(pk[i]) > 600)
    out = ogg_page(serial, 0, 0, 2, lacing(len(head)), head) + ogg_page(serial, 1, 0, 0, lacing(len(tags)), tags)
    seq = 2
    a, seq = paginate(serial, seq, pk[:k - (k % 4)], ends[:k - (k % 4)], 4, ends[k - (k % 4) - 1])
    out += a
    # (paginate marked its last page as the stream's last: rebuild that one page without the flag)
    pages = list(ogg_pages(out))
    lp = pages[-1]
    out = out[:lp['pos']] + ogg_page(serial, lp['seq'], lp['gr'], 0, lp['segs'], lp['body'])
    # page A: the packets before k on it, then k's first 255 bytes; B: 255 more; C: the rest of k and the next three
    pre = pk[k - (k % 4):k]
    segs = [v for p in pre for v in lacing(len(p))] + [255]
    gr_a = ends[k - 1] if pre else -1
    out += ogg_page(serial, seq, gr_a, 0, segs, b''.join(pre) + pk[k][:255])
    seq += 1
    b_at = len(out)
    out += ogg_page(serial, seq, -1, 1, [255], pk[k][255:510])
    seq += 1
    rest = pk[k][510:]
    nxt = pk[k + 1:k + 4]
    segs = lacing(len(rest)) + [v for p in nxt for v in lacing(len(p))]
    out += ogg_page(serial, seq, ends[k + len(nxt)], 1, segs, rest + b''.join(nxt))
    seq += 1
    tail, seq = paginate(serial, seq, pk[k + 4:], ends[k + 4:], 4, last_gr)
    out += tail
    open(intact, 'wb').write(out)
    broken = bytearray(out)
    broken[b_at + 28 + 100] ^= 0x5A                   # (a byte of page B's body: its CRC no longer matches)
    open(dst, 'wb').write(bytes(broken))
    json.dump({'drop': k}, open(jpath, 'w'))


def oggshare(src, dst):
    serial, head, tags, pk, last_gr = opus_split(open(src, 'rb').read())
    ends = opus_ends(pk, last_gr)
    out = ogg_page(serial, 0, 0, 2, lacing(len(head)), head)
    segs = lacing(len(tags)) + lacing(len(pk[0])) + lacing(len(pk[1]))
    out += ogg_page(serial, 1, ends[1], 0, segs, tags + pk[0] + pk[1])
    rest, _ = paginate(serial, 2, pk[2:], ends[2:], 8, last_gr)
    open(dst, 'wb').write(out + rest)


def flac_picture(png):
    import zlib
    w, h = struct.unpack('>II', png[16:24])
    mime = b'image/png'
    return struct.pack('>II', 3, len(mime)) + mime + struct.pack('>IIIIII', 0, w, h, 24, 0, len(png)) + png


def oggbig(src, dst, picture):
    import base64
    d = open(src, 'rb').read()
    pages = list(ogg_pages(d))
    serial = pages[0]['serial']
    pk = ogg_packets(d)
    opus = pk[0][0][:8] == b'OpusHead'
    nhead = 2 if opus else 3
    c = pk[1][0]
    pre = 8 if opus else 7
    vl = struct.unpack('<I', c[pre:pre + 4])[0]
    at = pre + 4 + vl
    count = struct.unpack('<I', c[at:at + 4])[0]
    pic = b'METADATA_BLOCK_PICTURE=' + base64.b64encode(flac_picture(open(picture, 'rb').read()))
    rest = c[at + 4:]
    comment = c[:at] + struct.pack('<I', count + 1) + struct.pack('<I', len(pic)) + pic + rest
    heads = [comment] + [p[0] for p in pk[2:nhead]]
    out = ogg_page(serial, 0, 0, 2, lacing(len(pk[0][0])), pk[0][0])
    lace = [v for p in heads for v in lacing(len(p))]
    body = b''.join(heads)
    seq, off = 1, 0
    for i in range(0, len(lace), 16):
        chunk = lace[i:i + 16]
        n = sum(chunk)
        cont = i > 0 and lace[i - 1] == 255
        out += ogg_page(serial, seq, 0 if chunk[-1] < 255 or i + 16 >= len(lace) else -1, 1 if cont else 0, chunk,
                        body[off:off + n])
        seq, off = seq + 1, off + n
    # the data pages: those after the source's last header page, renumbered
    npk = 0
    for p in pages:
        if npk >= nhead:
            out += ogg_page(serial, seq, p['gr'], p['ht'], p['segs'], p['body'])
            seq += 1
        npk += sum(1 for v in p['segs'] if v < 255)
    open(dst, 'wb').write(out)


# ---- Matroska -----------------------------------------------------------------------------------------------------
def vint(n, length=0):
    for ln in range(1, 9):
        if n < (1 << (7 * ln)) - 1 and ln >= length:
            return ((1 << (7 * ln)) | n).to_bytes(ln, 'big')
    raise ValueError('vint too large')


def el(eid, payload):
    return eid.to_bytes((eid.bit_length() + 7) // 8, 'big') + vint(len(payload)) + payload


def el_u(eid, v):
    return el(eid, v.to_bytes(max(1, (v.bit_length() + 7) // 8), 'big'))


def el_s(eid, s):
    return el(eid, s.encode('utf-8'))


def el_f(eid, x):
    return el(eid, struct.pack('>d', x))


def simple(name, value):
    return el(0x67C8, el_s(0x45A3, name) + el_s(0x4487, value))


def ebml_id(d, pos):
    b = d[pos]
    n = 1
    while n <= 4 and not (b & (0x80 >> (n - 1))):
        n += 1
    return int.from_bytes(d[pos:pos + n], 'big'), pos + n


def ebml_size(d, pos):
    b = d[pos]
    n = 1
    while n <= 8 and not (b & (0x80 >> (n - 1))):
        n += 1
    v = b & ((0x80 >> (n - 1)) - 1)
    for x in d[pos + 1:pos + n]:
        v = v << 8 | x
    return v, pos + n


def mkanodef(src, dst):
    d = bytearray(open(src, 'rb').read())
    done = 0

    def walk(start, end):
        nonlocal done
        pos = start
        while pos < end:
            eid, p2 = ebml_id(d, pos)
            size, body = ebml_size(d, p2)
            if eid in (0x18538067, 0x1654AE6B, 0xAE, 0xE1):        # Segment, Tracks, TrackEntry, Audio
                walk(body, min(end, body + size))
            elif eid in (0xB5, 0x9F) and start != 0:               # SamplingFrequency, Channels
                total = body + size - pos
                assert total >= 2
                d[pos] = 0xEC
                d[pos + 1:body + size] = (0x80 | (total - 2)).to_bytes(1, 'big') + b'\0' * (total - 2)
                done += 1
            pos = body + size
    walk(0, len(d))
    assert done == 2, 'SamplingFrequency and Channels not both found'
    open(dst, 'wb').write(bytes(d))


def mkalevels(src, dst):
    d = open(src, 'rb').read()
    pk = ogg_packets(d)
    head, pre = pk[0][0], struct.unpack('<H', pk[0][0][10:12])[0]
    tuid = 0x5EED2202
    ebml = el(0x1A45DFA3, el_u(0x4286, 1) + el_u(0x42F7, 1) + el_u(0x42F2, 4) + el_u(0x42F3, 8) +
              el_s(0x4282, 'matroska') + el_u(0x4287, 4) + el_u(0x4285, 2))
    tracks = el(0x1654AE6B, el(0xAE, el_u(0xD7, 1) + el_u(0x73C5, tuid) + el_u(0x83, 2) + el_s(0x86, 'A_OPUS') +
                               el(0x63A2, head) + el_u(0x56AA, pre * 1000000000 // 48000) + el_u(0x56BB, 80000000) +
                               el(0xE1, el_f(0xB5, 48000.0) + el_u(0x9F, head[9]))))
    tags = el(0x1254C367,
              el(0x7373, el(0x63C0, el_u(0x68CA, 50) + el_s(0x63CA, 'ALBUM')) +
                 simple('TITLE', 'Album der Ebenen') + simple('ARTIST', 'Album-Künstlerin') +
                 simple('DATE_RELEASED', '2021')) +
              el(0x7373, el(0x63C0, el_u(0x68CA, 30) + el_s(0x63CA, 'TRACK')) +
                 simple('TITLE', 'Lied der Ebene 30') + simple('ARTIST', 'Lied-Künstler') + simple('PART_NUMBER', '7')) +
              el(0x7373, el(0x63C0, el_u(0x68CA, 30) + el_u(0x63C5, tuid)) + simple('TITLE', 'Spur-Titel (verliert)')) +
              el(0x7373, el(0x63C0, el_u(0x68CA, 30) + el_u(0x63C4, 77)) + simple('ARTIST', 'Kapitel (zählt nicht)')))
    # clusters of 1 s: SimpleBlocks, the time without CodecDelay (Matroska's block times include the delay)
    clusters, cues, t = [], [], 0
    blocks = []
    for k in range(2, len(pk)):
        p = pk[k][0]
        blocks.append((t, p))
        t += opus_samples(p)
    i = 0
    while i < len(blocks):
        ct = blocks[i][0] * 1000 // 48000
        body = el_u(0xE7, ct)
        j = i
        while j < len(blocks) and blocks[j][0] * 1000 // 48000 - ct < 1000:
            rel = blocks[j][0] * 1000 // 48000 - ct
            body += el(0xA3, b'\x81' + struct.pack('>h', rel) + b'\x80' + blocks[j][1])
            j += 1
        clusters.append((ct, el(0x1F43B675, body)))
        i = j
    dur = el_f(0x4489, t * 1000.0 / 48000)
    info = el(0x1549A966, el_u(0x2AD7B1, 1000000) + dur + el_s(0x7BA9, 'Info-Titel der Ebenen') +
              el_s(0x4D80, 'audiotools') + el_s(0x5741, 'audiotools'))
    head_len = len(info) + len(tracks) + len(tags)
    pos, cl = head_len, b''
    for ct, c in clusters:
        cues.append((ct, pos))
        cl += c
        pos += len(c)
    cue = el(0x1C53BB6B, b''.join(el(0xBB, el_u(0xB3, ct) + el(0xB7, el_u(0xF7, 1) + el_u(0xF1, p))) for ct, p in cues))
    seg = info + tracks + tags + cl + cue
    open(dst, 'wb').write(ebml + el(0x18538067, seg))


if __name__ == '__main__':
    cmd, a = sys.argv[1], sys.argv[2:]
    if cmd == 'repage':
        repage(a[0], a[1], int(a[2]))
    elif cmd == 'vmodes':
        vmodes(a[0], a[1], a[2])
    elif cmd == 'id3v1':
        id3v1(*a)
    elif cmd == 'adtscrc':
        adtscrc(a[0], a[1])
    elif cmd == 'wavid3':
        wavid3(*a)
    elif cmd == 'mkalevels':
        mkalevels(a[0], a[1])
    elif cmd == 'adtsblocks':
        adtsblocks(a[0], a[1], int(a[2]), int(a[3]))
    elif cmd == 'id3v24':
        id3v24(a[0], a[1], a[2])
    elif cmd == 'ogglost':
        ogglost(a[0], a[1], a[2], a[3])
    elif cmd == 'oggshare':
        oggshare(a[0], a[1])
    elif cmd == 'oggbig':
        oggbig(a[0], a[1], a[2])
    elif cmd == 'mkanodef':
        mkanodef(a[0], a[1])
    elif cmd == 'vbri':
        vbri(a[0], a[1], int(a[2]))
    elif cmd == 'junk':
        junk(a[0], a[1], int(a[2]))
    elif cmd == 'id3wrap':
        id3wrap(*a)
    else:
        sys.exit('audiotools.py: unknown command ' + cmd)
