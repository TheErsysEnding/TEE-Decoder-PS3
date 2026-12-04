"""Ogg Opus -> a plain packet file for the PS3 sound test: "OPK1", then big-endian u32 channels, pre-skip, packet
count, then per packet a big-endian u32 length and the packet. Usage: ogg_to_opk.py in.ogg out.opk
With --head (for the building block tee_opus, which takes the stream's OpusHead as a WebM track's CodecPrivate holds
it): "OPK2", big-endian u32 the OpusHead's length, the OpusHead, u32 packet count, then the packets as above.
Usage: ogg_to_opk.py --head in.ogg out.opk2"""
import struct, sys

with_head = sys.argv[1] == '--head'
if with_head:
    del sys.argv[1]
data = open(sys.argv[1], 'rb').read()
pos, packets, cur = 0, [], b''
while pos < len(data):
    if data[pos:pos + 4] != b'OggS':
        sys.exit('not an Ogg page at %d' % pos)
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
head = packets[0]
if head[:8] != b'OpusHead':
    sys.exit('no OpusHead')
channels, preskip = head[9], struct.unpack('<H', head[10:12])[0]
audio = packets[2:]                     # after OpusHead and OpusTags
with open(sys.argv[2], 'wb') as f:
    if with_head:
        f.write(b'OPK2' + struct.pack('>I', len(head)) + head + struct.pack('>I', len(audio)))
    else:
        f.write(b'OPK1' + struct.pack('>III', channels, preskip, len(audio)))
    for pk in audio:
        f.write(struct.pack('>I', len(pk)) + pk)
print('%s: %d packets, %d channels, pre-skip %d' % (sys.argv[2], len(audio), channels, preskip))
