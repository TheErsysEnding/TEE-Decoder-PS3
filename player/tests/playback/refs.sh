#!/bin/bash
# refs.sh [media folder] [refs folder] - the references of the playback tests (leaf 1.6; V0.0.2 leaf 2.3: sound-only
# media and the tags), made by ffmpeg / ffprobe 9.0.2 (an implementation independent of the player) from the test media
# of player/tools/media/mkmedia.sh, mkaudio.sh and the tests' own:
#   <name>.vref   (a medium with a picture the player decodes: VP9 / HEVC with 8-bit 4:2:0 pictures) every picture of
#                 the video stream in presentation order: "pts_us md5" (pts from ffprobe's frames, exact in the
#                 stream's time base, rounded to microseconds; Annex B streams have no time stamps: "#annexb" and the
#                 pictures' places 0, 1, 2 ... instead); md5 = ffmpeg's framemd5 of the yuv420p picture (-fps_mode
#                 passthrough: every decoded picture once, in output order);
#   <name>.aref   the sound the player decodes (the first Opus / AAC / PCM / MP3 / MP2 / FLAC / Vorbis stream - the
#                 last four since leaf 2.5's decoders, by ffmpeg's own mp3float / mp2float / flac / vorbis; a Vorbis
#                 file of one or two channels with a libvorbis decode beside it (mkaudio.sh's <base>.lvref: f32, its
#                 rate and channels, the granules' trimming) from that instead - ffmpeg's vorbis decoder is 23 dB away
#                 from libvorbis on its own encoder's streams -, the default one first - as the
#                 demuxer's mp_demux_best; Opus by ffmpeg's libopus decoder, the library the player uses too: ffmpeg's
#                 own Opus decoder gives other waveforms at low bit rates - SILK, hybrid - which the sound-only tests'
#                 10 ms windows would take for faults of the player): 48 kHz stereo float, little-endian, the time stamps honoured
#                 (aresample=async=1:min_hard_comp=0.005:first_pts=0: gaps and overlaps above 5 ms filled / cut - not
#                 only those above 100 ms, the default - while the containers' rounding of the time stamps (Matroska:
#                 1 ms) is left alone; more than two channels mixed down by ffmpeg's own matrix, -ac 2); ffmpeg takes
#                 the input's start time off every time stamp, so sample 0 is the file's time <start>; <name>.ainfo:
#                 "<stream> <start in us>" (the format's start_time; -copyts instead would keep negative times
#                 ffmpeg's filters mangle);
#   <name>.sound  (V0.0.2) a medium the player plays as sound only - no video stream it decodes (none, H.264, AV1, VP9
#                 profile 2, MPEG-2, a cover picture ...) but a sound it decodes: "<codec> <rate> <channels>
#                 <duration_us> <profile> <first_us>" of that sound (ffprobe's; profile: AAC's "LC", "HE-AAC",
#                 "HE-AACv2", else "-"; first_us: its first packet's time after the format's start - negative when the
#                 container says the encoder's delay is to be dropped (MP4's edit list, Matroska), 0 for ADTS, "-" if
#                 ffprobe gives none);
#   <name>.alen   (V0.0.2, with .sound) the frames ffmpeg decodes of that sound at its own rate - its plain decode, the
#                 trims at the start and the end the container states applied by ffmpeg (Ogg Opus: pre-skip and the
#                 last granule, RFC 7845 4.4), nothing filled in or cut by time stamps: the "length" the tests compare
#                 the player's with, to the sample;
#   <name>.tags   (V0.0.2) the tags as ffmpeg reads them: "title=...", "artist=...", "album=..." (the format's tags -
#                 Matroska's segment title and Tags, MP4's ilst, WAV's LIST INFO, ID3; for Ogg the sound stream's,
#                 where ffmpeg keeps the Vorbis / Opus comments), one line each, "" when there is none. Three places
#                 where ffmpeg's view is not the tag a player shows: Matroska's tagging levels (ffmpeg names a Tag
#                 "<TargetType>/<NAME>": a song's (TRACK/, level 30) wins over the album's (ALBUM/, 50) and the
#                 untargeted ones, Info's title last; with a song's TITLE the album's TITLE is the ALBUM - the
#                 Matroska tagging rules), a WAV's "id3 " chunk, which wins over LIST INFO (as players do; ffmpeg
#                 merges both and drops the frames of an unsynchronised ID3v2.3 tag after its first), and the ID3v2
#                 tags in front of an ADTS / MP3 stream (ffmpeg 9.0.2 misreads an ID3v2.4 frame with a group byte,
#                 unsynchronisation and a data length indicator): read here, ID3v2.2 / 2.3 / 2.4 text frames TIT2 /
#                 TPE1 / TALB - every tag in a row, a kind's first frame wins; the extra bytes of a frame's flags
#                 taken off in the flags' order (2.3: decompressed size, encryption method, group; 2.4: group,
#                 encryption method, data length indicator), ID3v2.4's unsynchronisation (a frame's own or the
#                 header's, which applies to every frame) undone first, compressed frames inflated, encrypted ones
#                 left out; an ID3v2.4 frame size read as a plain 32-bit number (iTunes' error) where the sync-safe
#                 reading lands on no frame and the plain one does.
# A medium with neither gets no references (the tests expect the player to refuse it). Made again when a medium is
# newer than its references, or this script newer than them. Prints the folder of the references last.
# ADTS frames of several raw data blocks (ISO/IEC 13818-7 6.2), where ffmpeg's view is not the player's: without CRC the
# blocks cannot be told apart and the player's demuxer refuses the track (dmx_adts.c's rule: such a frame among the
# first ones) - no sound it decodes, so no references (refused); with CRC the header gives the blocks' positions and the
# player plays every block, while ffmpeg 9.0.2 cannot decode such frames at all - the sound's references are then made
# from <name>.adts, a copy of the stream with every raw data block in an ADTS frame of its own (the same raw data, the
# blocks' CRCs left out).
# Ogg, where ffmpeg's view is not the player's either (dmx_ogg.c's rules): of a chained file the player plays the
# first link only, ffmpeg every link; a page whose CRC is broken is no page to the player, and the packet that went on
# over it is lost (RFC 3533, libogg's rule: not joined), while ffmpeg 9.0.2 joins the parts before and after it. The
# sound's references are then made from <name>.oggsrc: the first link's pages whose CRC is right, without the parts of
# a lost packet (its start on the page before, its rest on the pages after - their continued flag cleared), numbered
# again, and (Opus) the page before such a gap with the granule the next packet starts at - the next granule minus the
# samples of the packets ending on its page, where the demuxer takes the time from again; ffmpeg starts the packet
# after a page's last one at that page's granule: the gap comes out silent where the player's is.
if [ -z "${MP_BASH:-}" ]; then export MP_BASH=1; exec /bin/bash "$0" "$@"; fi
unset MP_BASH
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
M=${1:-$HOME/Library/Caches/tee-player-media}
O=${2:-$HERE/build/refs}
mkdir -p "$O"
FF="ffmpeg -nostdin -hide_banner -loglevel error"
fresh() {                                  # fresh FILE: the reference is there and newer than the medium and this script
  [ -s "$1" ] && [ "$1" -nt "$f" ] && [ "$1" -nt "$0" ]
}
adts_kind() {                              # adts_kind FILE COPY: "unsplit", "blocks" (COPY written) or "plain"
  python3 -I - "$1" "$2" <<'EOF'
import sys
b, out = open(sys.argv[1], "rb").read(), sys.argv[2]
i = 0
while b[i:i + 3] == b"ID3" and len(b) >= i + 10:   # ID3v2 tags in front (a footer: 10 bytes more)
    i += 10 + ((b[i + 6] & 0x7F) << 21 | (b[i + 7] & 0x7F) << 14 | (b[i + 8] & 0x7F) << 7 | (b[i + 9] & 0x7F)) + \
         (10 if b[i + 5] & 0x10 else 0)
def header(j):                                     # (protection_absent, frame_length, blocks) of a frame at j
    if j + 7 > len(b) or b[j] != 0xFF or (b[j + 1] & 0xF6) != 0xF0:
        return None
    n = (b[j + 3] & 3) << 11 | b[j + 4] << 3 | b[j + 5] >> 5
    return (b[j + 1] & 1, n, b[j + 6] & 3) if n >= 7 else None
while i + 7 <= len(b) and not (header(i) and header(i + header(i)[1])):
    i += 1
frames, kind, j = [], "plain", i
while header(j) and j + header(j)[1] <= len(b):
    pa, n, blocks = header(j)
    if blocks and len(frames) < 64:
        kind = "unsplit" if pa else "blocks"
    frames.append((j, pa, n, blocks))
    j += n
if kind == "blocks":
    o = bytearray()
    for (j, pa, n, blocks) in frames:
        if pa or not blocks:
            o += b[j:j + n]
            continue
        h = 7 + 2 * blocks + 2                     # positions of blocks 1 .. blocks, the header's CRC
        pos = [0] + [b[j + 7 + 2 * k] << 8 | b[j + 8 + 2 * k] for k in range(blocks)] + [n - h]
        for k in range(blocks + 1):
            blk = b[j + h + pos[k]:j + h + pos[k + 1] - 2]   # (each block's own CRC after it)
            f = bytearray(b[j:j + 7])
            m = 7 + len(blk)
            f[1] |= 1                              # protection_absent
            f[3] = (f[3] & 0xFC) | (m >> 11 & 3)
            f[4] = m >> 3 & 0xFF
            f[5] = (f[5] & 0x1F) | (m & 7) << 5
            f[6] &= 0xFC                           # one raw data block
            o += f + blk
    open(out, "wb").write(o)
print(kind)
EOF
}
ogg_kind() {                               # ogg_kind FILE COPY: "fixed" (COPY written: the stream as the player reads it) or "plain"
  python3 -I - "$1" "$2" <<'EOF'
import struct, sys, zlib
b, out = open(sys.argv[1], "rb").read(), sys.argv[2]
REV = bytes(int("{:08b}".format(x)[::-1], 2) for x in range(256))
def crc(pg):                                       # RFC 3533's CRC-32: 0x04C11DB7 not reflected, no inversions, its field 0
    d = (bytes(pg[:22]) + bytes(4) + bytes(pg[26:])).translate(REV)
    return int("{:032b}".format(zlib.crc32(d) ^ zlib.crc32(bytes(len(d))))[::-1], 2)
def parts(pg):                                     # (lacing values, body)
    return list(pg[27:27 + pg[26]]), bytes(pg[27 + pg[26]:])
def page(pg, lace, body):
    return bytearray(pg[:26]) + bytes([len(lace)]) + bytes(lace) + body
def opus_n(p):                                     # an Opus packet's samples at 48 kHz (RFC 6716 3.1)
    if not p:
        return 0
    c, cfg = p[0] & 3, p[0] >> 3
    fs = (480, 960, 1920, 2880)[cfg & 3] if cfg < 12 else (480, 960)[cfg & 1] if cfg < 16 else (120, 240, 480, 960)[cfg & 3]
    return fs * (1 if c == 0 else 2 if c < 3 else (p[1] & 0x3F if len(p) > 1 else 0))
pages, i = [], 0
while True:                                        # the pages whose CRC is right (another: no page - the next "OggS")
    i = b.find(b"OggS", i)
    if i < 0 or i + 27 > len(b):
        break
    n = 27 + b[i + 26] + sum(b[i + 27:i + 27 + b[i + 26]])
    if i + n <= len(b) and b[i + 4] == 0 and crc(b[i:i + n]) == struct.unpack("<I", b[i + 22:i + 26])[0]:
        pages.append(bytearray(b[i:i + n]))
        i += n
    else:
        i += 1
link, data = [], False
for pg in pages:                                   # a chained file: its first link
    if pg[5] & 2 and data:
        break
    data = data or not pg[5] & 2
    link.append(pg)
changed, last, skip, gaps, opus = len(link) < len(pages), {}, set(), [], set()
for k, pg in enumerate(link):
    ser, seq = struct.unpack("<II", pg[14:22])
    lace, body = parts(pg)
    if pg[5] & 2 and body[:8] == b"OpusHead":
        opus.add(ser)
    if ser in last and seq != last[ser][1] + 1:    # a page lost: the packet it went on is lost
        changed = True
        q = link[last[ser][0]]
        ql, qb = parts(q)
        j = len(ql)
        while j > 0 and ql[j - 1] == 255:
            j -= 1                                 # (its start on the page before)
        link[last[ser][0]] = page(q, ql[:j], qb[:sum(ql[:j])])
        skip.add(ser)
        gaps.append((ser, last[ser][0]))
    if ser in skip:                                # (and the rest of it on the pages after)
        if pg[5] & 1:
            j = 0
            while j < len(lace) and lace[j] == 255:
                j += 1
            if j < len(lace):
                skip.discard(ser)
            cut = min(j + 1, len(lace))
            pg = page(pg, lace[cut:], body[sum(lace[:cut]):])
            pg[5] &= 0xFE
            link[k] = pg
        else:
            skip.discard(ser)
    last[ser] = (k, seq)
if not changed:
    print("plain")
    sys.exit(0)
# the time after a gap (Opus): the player's demuxer takes it from the next granule again - the packet after the gap
# starts at that page's granule minus the samples of the packets ending on it. ffmpeg starts the packet after a page's
# last one at that page's granule, the others on a page back from its granule: so the packet before the gap goes to
# the front of the page after it, its own page's granule moved back by its samples - ffmpeg then times the packet
# after the gap back from that page's granule, as the player does
for ser, p in gaps:
    if ser not in opus:
        continue
    q = link[p]
    ql, qb = parts(q)
    t = next((t for t in range(p + 1, len(link)) if struct.unpack("<I", link[t][14:18])[0] == ser and link[t][26]), None)
    if not ql or ql[-1] == 255 or t is None or all(v == 255 for v in parts(link[t])[0]):
        sys.exit("a lost page where refs.sh cannot give ffmpeg the player's time line (page %d)" % p)
    j = len(ql) - 2
    while j >= 0 and ql[j] == 255:
        j -= 1                                     # (the last packet: ql[j + 1:])
    if j < 0 and q[5] & 1:
        sys.exit("a lost page where refs.sh cannot give ffmpeg the player's time line (page %d)" % p)
    keep = sum(ql[:j + 1])
    pkt_lace, pkt = ql[j + 1:], qb[keep:]
    q = page(q, ql[:j + 1], qb[:keep])
    q[6:14] = struct.pack("<q", struct.unpack("<q", q[6:14])[0] - opus_n(pkt) if j >= 0 else -1)
    link[p] = q
    lace, body = parts(link[t])
    if len(pkt_lace) + len(lace) > 255:
        sys.exit("a lost page where refs.sh cannot give ffmpeg the player's time line (page %d)" % t)
    link[t] = page(link[t], pkt_lace + lace, pkt + body)
link = [pg for pg in link if pg[26] or pg[5] & 6]  # (pages left without a segment)
seqs = {}
for pg in link:                                    # the pages numbered again, their CRCs
    ser = struct.unpack("<I", pg[14:18])[0]
    seqs[ser] = seqs.get(ser, -1) + 1 if ser in seqs else struct.unpack("<I", pg[18:22])[0]
    pg[18:22] = struct.pack("<I", seqs[ser])
    pg[22:26] = struct.pack("<I", crc(pg))
open(out, "wb").write(b"".join(link))
print("fixed")
EOF
}
for f in "$M"/*; do
  [ -f "$f" ] || continue
  name=$(basename "$f")
  case "$name" in
    *.webm|*.mkv|*.mka|*.mp4|*.m4a|*.mov|*.ivf|*.hevc|*.h265|*.opus|*.ogg|*.oga|*.wav|*.aac|*.flac|*.mp3|*.mp2) ;;
    *) continue ;;
  esac
  v=$(ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,pix_fmt:stream_disposition=attached_pic \
      -of csv=p=0 "$f" 2> /dev/null | head -1 | sed 's/,*$//')
  video=0
  case "$v" in vp9,yuv420p,0|hevc,yuv420p,0) video=1 ;; esac
  # the sound the player plays: the first Opus / AAC / PCM / MP3 / FLAC / Vorbis stream, the default one first
  a=$(ffprobe -v error -select_streams a -show_entries stream=index,codec_name:stream_disposition=default -of csv=p=0 "$f" 2> /dev/null |
      awk -F, '($2 == "opus" || $2 == "aac" || $2 == "mp3" || $2 == "mp2" || $2 == "flac" || $2 == "vorbis" ||
                $2 ~ /^pcm_(u8|s16le|s24le|s32le|f32le|f64le|s16be|s24be|s32be|f32be|f64be)$/) {
                 if ($3 == 1 && d == "") d = $1; if (f == "") f = $1 } END { print (d != "" ? d : f) }')
  src=$f                                     # (the file the sound's references are made from)
  rm -f "$O/$name.adts" "$O/$name.oggsrc"
  if [ -n "$a" ]; then
    case "$(ffprobe -v error -show_entries format=format_name -of csv=p=0 "$f" 2> /dev/null | head -1)" in
      aac)
        case "$(adts_kind "$f" "$O/$name.adts")" in
          unsplit) a= ;;                     # (several blocks a frame, no CRC: the player refuses the track)
          blocks) src="$O/$name.adts" ;;     # (ffmpeg decodes the same blocks in frames of their own)
        esac ;;
      ogg)
        k=$(ogg_kind "$f" "$O/$name.oggsrc") || { echo "refs: the Ogg pages of $name" >&2; exit 1; }
        [ "$k" = fixed ] && src="$O/$name.oggsrc" ;;   # (a chained file's first link; pages lost)
    esac
  fi
  if [ $video -eq 0 ] && [ -z "$a" ]; then
    rm -f "$O/$name".{vref,aref,ainfo,sound,tags,alen,adts,oggsrc}
    continue                                 # (neither a picture nor a sound the player decodes: refused)
  fi
  partial=0
  if [ $video -eq 1 ]; then
    rm -f "$O/$name.sound" "$O/$name.alen"
    if [ -s "$O/$name.vref" ] && [ "$O/$name.vref" -nt "$f" ]; then
      head -1 "$O/$name.vref" | grep -q '^#partial' && partial=1
    else
    echo "refs: $name" >&2
    annexb=0
    case "$name" in *.hevc|*.h265) annexb=1 ;; esac
    tb=$(ffprobe -v error -select_streams v:0 -show_entries stream=time_base -of csv=p=0 "$f")
    # (a medium ffmpeg cannot decode whole - its errors on stderr - gets what ffmpeg decodes and the mark "#partial":
    # fmp4_hevc_sidx.mp4 was one until mkmedia.sh made it right: its tfhd base_data_offset values pointed 272 bytes
    # before its samples)
    ffprobe -v error -select_streams v:0 -show_entries frame=pts,best_effort_timestamp -of csv=p=0 "$f" \
      > "$O/$name.frames" 2> "$O/$name.err" || partial=1
    $FF -i "$f" -map 0:v:0 -fps_mode passthrough -f framemd5 - 2>> "$O/$name.err" | grep -v '^#' > "$O/$name.md5"
    [ -s "$O/$name.err" ] && partial=1
    [ -s "$O/$name.md5" ] || { echo "refs: ffmpeg decoded nothing of $name" >&2; exit 1; }
    python3 -I - "$O/$name.frames" "$O/$name.md5" "$tb" "$annexb" "$partial" > "$O/$name.vref.tmp" <<'EOF' || { echo "refs: $name: frames and pictures differ" >&2; exit 1; }
import sys
frames = [l.strip().split(",") for l in open(sys.argv[1]) if l.strip()]
md5s = [l.strip().split(",")[-1].strip() for l in open(sys.argv[2]) if l.strip()]
num, den = (int(x) for x in sys.argv[3].strip().rstrip(",").split("/"))
annexb = sys.argv[4] == "1"
if len(frames) != len(md5s):
    sys.stderr.write("%d frames, %d pictures\n" % (len(frames), len(md5s)))
    sys.exit(1)
if sys.argv[5] == "1":
    print("#partial")
if annexb:
    print("#annexb")
for i, (fr, m) in enumerate(zip(frames, md5s)):
    if annexb:
        print(i, m)
        continue
    t = fr[0] if fr[0] not in ("", "N/A") else fr[1]
    pts = int(t)
    us = pts * num * 1000000
    q = (abs(us) * 2 + den) // (2 * den)            # to the nearest, halves away from zero
    print(q if us >= 0 else -q, m)
EOF
    mv "$O/$name.vref.tmp" "$O/$name.vref"
    rm -f "$O/$name.frames" "$O/$name.md5" "$O/$name.err"
    fi
  else
    rm -f "$O/$name.vref"                      # (sound only)
  fi
  # the tags as ffmpeg reads them (Ogg: the sound stream's comments)
  if ! fresh "$O/$name.tags"; then
    fmt=$(ffprobe -v error -show_entries format=format_name -of default=nw=1:nk=1 "$f" | head -1)
    if [ "${fmt%%,*}" = ogg ] && [ -n "$a" ]; then sel=(-select_streams "$a" -show_entries stream_tags); else sel=(-show_entries format_tags); fi
    ffprobe -v error "${sel[@]}" -of json "$f" > "$O/$name.tags.json" 2> /dev/null || { echo "refs: the tags of $name" >&2; exit 1; }
    python3 -I - "$O/$name.tags.json" "${fmt%%,*}" "$f" > "$O/$name.tags.tmp" <<'EOF' || { echo "refs: the tags of $name" >&2; exit 1; }
import json, struct, sys, zlib
d = json.load(open(sys.argv[1]))
fmt, path = sys.argv[2], sys.argv[3]
tags = {}
for src in [d.get("format", {})] + d.get("streams", []):
    for k, v in (src.get("tags") or {}).items():
        tags.setdefault(k.lower(), v)
out = {k: tags.get(k, "") for k in ("title", "artist", "album")}
if fmt in ("matroska", "webm"):                     # the tagging levels (ffmpeg: "<TargetType>/<NAME>")
    t30, t50 = tags.get("track/title", ""), tags.get("album/title", "")
    out["title"] = t30 or t50 or tags.get("title", "")
    out["artist"] = tags.get("track/artist", "") or tags.get("album/artist", "") or tags.get("artist", "")
    out["album"] = (tags.get("track/album", "") or tags.get("album/album", "") or tags.get("album", "") or
                    (t50 if t30 else ""))
def id3_text(fr):                                   # a text frame's first string
    if not fr:
        return ""
    enc, b = fr[0], fr[1:]
    if enc == 0:
        t = b.decode("latin-1")
    elif enc == 1:
        t = b.decode("utf-16", "replace")
    elif enc == 2:
        t = b.decode("utf-16-be", "replace")
    else:
        t = b.decode("utf-8", "replace")
    return t.split("\x00")[0]
def id3v2(tag):                                     # {"title", "artist", "album"} of an ID3v2 tag
    if len(tag) < 10 or tag[:3] != b"ID3":
        return {}
    major, flags = tag[3], tag[5]
    size = (tag[6] << 21) | (tag[7] << 14) | (tag[8] << 7) | tag[9]
    body = tag[10:10 + size]
    if flags & 0x80 and major <= 3:                 # unsynchronisation of the whole tag
        body = body.replace(b"\xff\x00", b"\xff")
    if flags & 0x40 and major >= 3:                 # an extended header
        n = struct.unpack(">I", body[:4])[0]
        if major == 3:
            body = body[4 + n:]
        else:
            body = body[((body[0] << 21) | (body[1] << 14) | (body[2] << 7) | body[3]):]
    def frame_at(j):                                # (2.4) a frame's ID at j - or the tag's end, its padding
        nxt = body[j:j + 4] if j <= len(body) else b"?"
        return not any(nxt) or (len(nxt) == 4 and all(48 <= x <= 57 or 65 <= x <= 90 for x in nxt))
    keys = {b"TIT2": "title", b"TPE1": "artist", b"TALB": "album", b"TT2": "title", b"TP1": "artist", b"TAL": "album"}
    got, i = {}, 0
    while True:
        if major == 2:
            if i + 6 > len(body) or body[i] == 0:
                break
            fid, n, i = body[i:i + 3], (body[i + 3] << 16) | (body[i + 4] << 8) | body[i + 5], i + 6
            fl = 0
        else:
            if i + 10 > len(body) or body[i] == 0:
                break
            fid = body[i:i + 4]
            n = struct.unpack(">I", body[i + 4:i + 8])[0]
            if major == 4:                          # sync-safe - unless only the plain reading lands on a frame
                ss = (body[i + 4] << 21) | (body[i + 5] << 14) | (body[i + 6] << 7) | body[i + 7]
                if not (any(x & 0x80 for x in body[i + 4:i + 8]) or (not frame_at(i + 10 + ss) and frame_at(i + 10 + n))):
                    n = ss
            fl, i = body[i + 9], i + 10
        fr = body[i:i + n]
        i += n
        if major == 4:
            if fl & 0x02 or flags & 0x80:           # unsynchronisation: the frame's own, or the header's (every frame)
                fr = fr.replace(b"\xff\x00", b"\xff")
            extra, crypt, packed = (fl >> 6 & 1) + (fl >> 2 & 1) + 4 * (fl & 1), fl & 0x04, fl & 0x08
        elif major == 3:
            extra, crypt, packed = 4 * (fl >> 7 & 1) + (fl >> 6 & 1) + (fl >> 5 & 1), fl & 0x40, fl & 0x80
        else:
            extra, crypt, packed = 0, 0, 0
        fr = fr[extra:]
        if crypt:
            continue                                # (encrypted: no text to read)
        if packed:
            try:
                fr = zlib.decompress(fr)
            except zlib.error:
                continue
        if fid in keys and keys[fid] not in got:
            got[keys[fid]] = id3_text(fr)
    return got
if fmt == "wav":                                    # an "id3 " chunk wins over LIST INFO
    b = open(path, "rb").read()
    i = 12
    while i + 8 <= len(b):
        cid, n = b[i:i + 4], struct.unpack("<I", b[i + 4:i + 8])[0]
        if cid in (b"id3 ", b"ID3 "):
            for k, v in id3v2(b[i + 8:i + 8 + n]).items():
                if v:
                    out[k] = v
        i += 8 + n + (n & 1)
if fmt in ("aac", "mp3"):                           # the ID3v2 tags in front of the stream (a kind's first frame wins)
    b, i, lead = open(path, "rb").read(), 0, {}
    while b[i:i + 3] == b"ID3" and i + 10 <= len(b):
        n = 10 + ((b[i + 6] & 0x7F) << 21 | (b[i + 7] & 0x7F) << 14 | (b[i + 8] & 0x7F) << 7 | (b[i + 9] & 0x7F))
        for k, v in id3v2(b[i:i + n]).items():
            if v and k not in lead:
                lead[k] = v
        i += n + (10 if b[i + 3] >= 4 and b[i + 5] & 0x10 else 0)
    out.update(lead)
for k in ("title", "artist", "album"):
    print("%s=%s" % (k, out[k].replace("\n", " ").replace("\r", " ")))
EOF
    mv "$O/$name.tags.tmp" "$O/$name.tags"
    rm -f "$O/$name.tags.json"
  fi
  if [ $video -eq 0 ] && ! fresh "$O/$name.sound"; then
    ffprobe -v error -select_streams "$a" -show_entries stream=codec_name,sample_rate,channels -of csv=p=0 "$src" |
      head -1 | tr ',' ' ' > "$O/$name.sound.tmp"
    d=$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$src" | tr -d ',')
    pr=$(ffprobe -v error -select_streams "$a" -show_entries stream=profile -of csv=p=0 "$src" | head -1 | tr -d ', ')
    fp=$(ffprobe -v error -select_streams "$a" -show_entries packet=pts_time -read_intervals "%+#1" -of csv=p=0 "$src" |
         head -1 | tr -d ',')
    st=$(ffprobe -v error -show_entries format=start_time -of csv=p=0 "$src" | tr -d ',')
    python3 -I -c 'import sys
d, pr, fp, st = sys.argv[1:5]
num = lambda v: float(v) if v not in ("", "N/A") else None
print(int(round(num(d) * 1e6)) if num(d) is not None else 0, pr if pr in ("LC", "HE-AAC", "HE-AACv2") else "-",
      int(round((num(fp) - (num(st) or 0.0)) * 1e6)) if num(fp) is not None else "-")' "$d" "$pr" "$fp" "$st" > "$O/$name.sound.dur"
    echo "$(cat "$O/$name.sound.tmp") $(cat "$O/$name.sound.dur")" > "$O/$name.sound"
    rm -f "$O/$name.sound.tmp" "$O/$name.sound.dur"
  fi
  if [ $video -eq 0 ] && ! fresh "$O/$name.alen"; then
    ldec=()
    [ "$(ffprobe -v error -select_streams "$a" -show_entries stream=codec_name -of csv=p=0 "$f" | head -1 | tr -d ',')" = opus ] &&
      ldec=(-c:"$a" libopus)
    bytes=$($FF ${ldec[@]+"${ldec[@]}"} -i "$src" -map 0:"$a" -ac 2 -f f32le - | wc -c) || { echo "refs: the length of $name" >&2; exit 1; }
    echo $(( bytes / 8 )) > "$O/$name.alen"
  fi
  if [ -f "$O/$name.ainfo" ] && [ "$O/$name.ainfo" -nt "$f" ] && [ "$O/$name.ainfo" -nt "$0" ]; then
    continue
  fi
  if [ -n "$a" ] && [ $partial -eq 1 ]; then
    rm -f "$O/$name.aref"
    echo "-2" > "$O/$name.ainfo"               # (a broken medium: no reference for its sound)
  elif [ -n "$a" ]; then
    echo "refs: the sound of $name" >&2
    dec=()
    [ "$(ffprobe -v error -select_streams "$a" -show_entries stream=codec_name -of csv=p=0 "$f" | head -1 | tr -d ',')" = opus ] &&
      dec=(-c:"$a" libopus)
    lv=${f%.*}.lvref                       # (libvorbis's decode beside a Vorbis file: mkaudio.sh)
    vi=$(ffprobe -v error -select_streams "$a" -show_entries stream=codec_name,sample_rate,channels -of csv=p=0 "$f" | head -1)
    if [ -s "$lv" ] && [ "${vi%%,*}" = vorbis ] && [ "${vi##*,}" -le 2 ]; then
      vr=$(echo "$vi" | cut -d, -f2)
      $FF -f f32le -ar "$vr" -ac "${vi##*,}" -i "$lv" -af aresample=async=1:min_hard_comp=0.005:first_pts=0 -ac 2 -ar 48000 -f f32le "$O/$name.aref.tmp" ||
        { echo "refs: the sound of $name (its .lvref)" >&2; exit 1; }
    else
      $FF ${dec[@]+"${dec[@]}"} -i "$src" -map 0:"$a" -af aresample=async=1:min_hard_comp=0.005:first_pts=0 -ac 2 -ar 48000 -f f32le "$O/$name.aref.tmp" ||
        { echo "refs: the sound of $name" >&2; exit 1; }
    fi
    mv "$O/$name.aref.tmp" "$O/$name.aref"
    # ffmpeg takes the input's start time off every time stamp: the reference's sample 0 is that time of the file
    st=$(ffprobe -v error -show_entries format=start_time -of csv=p=0 "$src" | tr -d ',')
    # (raw MPEG audio: ffmpeg's start_time is LAME's delay, which its decode drops as the first packet's skip samples -
    #  the first sample left is the file's time 0, where the demuxer puts it too: start_time less the skip, 0; leaf 2.5)
    case "$(ffprobe -v error -show_entries format=format_name -of csv=p=0 "$src" | head -1 | tr -d ',')" in mp3) st=0 ;; esac
    echo "$a $(python3 -I -c 'import sys; v = float(sys.argv[1]) if sys.argv[1] not in ("", "N/A") else 0.0; print(int(round(v * 1e6)))' "$st")" > "$O/$name.ainfo"
  else
    rm -f "$O/$name.aref"
    echo "-1" > "$O/$name.ainfo"
  fi
done
echo "$O"
