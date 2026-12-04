/* mp_demux.h - TEE Media Player PS3: containers (src/demux/). Reads through mp_plat.h's files only; no allocation
   per packet (one buffer a demuxer, grown to the largest packet). Formats, recognised by their content, not their
   name:
     Matroska / WebM (EBML: SimpleBlock and BlockGroup, lacing (Xiph, EBML, fixed), Cues for seeking or an index built
       by scanning the clusters when there are none),
     MP4 / MOV (ISO BMFF: moov with stbl - stsz, stco / co64, stsc, stts, ctts, stss; fragmented MP4 (moof / traf)
       played in order without seeking if no index),
     IVF (VP9 elementary frames with 32-byte header),
     HEVC Annex B elementary streams (.hevc / .265 / .h265: start codes; access units cut at the first VCL NAL of a new
       picture; no time stamps: frame rate from the VPS / SPS timing info or 30000/1001),
     V0.0.2 - sound files for the music player: Ogg (Opus, Vorbis; .opus / .ogg / .oga), WAV (PCM; RIFF / RF64), ADTS
       AAC (.aac); wave 2 (leaf 2.5): raw MP3 / MP2 (.mp3 / .mp2: ID3v2 / ID3v1 tags, Xing / LAME / VBRI headers -
       gapless priming and padding, the seek table) and FLAC (.flac: STREAMINFO, seek table, Vorbis comments).
       An Ogg chain plays its first link only
       (a later link - a new serial or a reused one - is not decoded); a lost Ogg page drops the packet it carried
       part of; an ADTS frame with several raw data blocks comes out as one packet a block when it has CRCs
       (their positions), and is refused without them.
   Codecs it names: VP9 (V_VP9, vp09), HEVC (V_MPEGH/ISO/HEVC, hvc1, hev1), H.264 / AV1 / others as "unsupported"
   tracks (listed with their name so the UI can say what it cannot play), Opus (A_OPUS, Opus / dOps), AAC (A_AAC*,
   mp4a 0x40). */
#ifndef MP_DEMUX_H
#define MP_DEMUX_H
#include <stdint.h>

enum { MP_TRACK_VIDEO = 0, MP_TRACK_AUDIO = 1, MP_TRACK_SUBTITLE = 2, MP_TRACK_OTHER = 3 };
enum { MP_VCODEC_NONE = 0, MP_VCODEC_VP9, MP_VCODEC_HEVC, MP_VCODEC_H264, MP_VCODEC_AV1, MP_VCODEC_OTHER };
/* audio codecs: MP_ACODEC_* of mp_audio.h */

typedef struct {
	int index;                            /* 0 .. ntracks - 1 */
	int type;                             /* MP_TRACK_* */
	int codec;                            /* MP_VCODEC_* / MP_ACODEC_* by type */
	char codec_name[32];                  /* e.g. "VP9", "HEVC", "H.264", "Opus", "AAC", or the container's id */
	int profile;                          /* VP9 profile / HEVC general_profile_idc if known, else -1 */
	/* video */
	int width, height;                    /* pixels (from the container, else 0 until the stream says) */
	int fps_num, fps_den;                 /* frame rate if known, else 0 / 0 */
	int nal_length_size;                  /* HEVC: 0 = Annex B start codes; 1, 2 or 4 = length-prefixed (hvcC) */
	/* audio */
	int sample_rate, channels;
	/* both */
	const uint8_t *extradata;             /* HEVC: the hvcC record when nal_length_size > 0 (MP4 / MKV), else (Annex B)
	                                         the stream's first VPS / SPS / PPS with start codes - pass it to tee_hevc
	                                         as hvcc only when nal_length_size > 0; Opus: OpusHead; AAC: the
	                                         AudioSpecificConfig - with channel_configuration 0 it carries the
	                                         stream's program_config_element (the first packet then lacks it);
	                                         PCM / Vorbis / FLAC: see mp_audio.h; or NULL */
	int extradata_len;
	int64_t codec_delay_us;               /* Opus pre-skip / Matroska CodecDelay / MP4's first edit, else 0. The packets'
	                                         pts already have it taken off: the first sound packets have negative pts,
	                                         and decoded samples before 0 are priming - drop them */
	char language[8];                     /* e.g. "deu", "eng", "" */
	char title[96];                       /* the track's name if the container has one */
	int is_default;
} mp_track;

typedef struct {
	int track;                            /* index of its track */
	int64_t pts_us;                       /* presentation time (INT64_MIN if unknown; HEVC Annex B: from the POC order) */
	int64_t dts_us;                       /* decoding time (INT64_MIN if unknown, e.g. HEVC Annex B) */
	int64_t duration_us;                  /* 0 if unknown */
	int key;                              /* 1: a key frame / random access point */
	const uint8_t *data;                  /* valid until the next mp_demux_read / seek / close */
	int size;
	int64_t pos;                          /* byte offset in the file (diagnostics) */
} mp_packet;

typedef struct mp_demux mp_demux;
mp_demux *mp_demux_open(const char *path, char *err, int errlen);
/* "WebM", "Matroska", "MP4", "QuickTime", "IVF", "HEVC"; V0.0.2: "Ogg", "WAV" (RIFF, RF64 and BW64 too), "AAC" (ADTS) */
const char *mp_demux_format(const mp_demux *d);
int  mp_demux_ntracks(const mp_demux *d);
const mp_track *mp_demux_track(const mp_demux *d, int i);
int  mp_demux_best(const mp_demux *d, int type);      /* the default / first playable track of a type, -1 if none */
int64_t mp_demux_duration_us(const mp_demux *d);       /* 0 if unknown (HEVC Annex B: until the end was read) */
const char *mp_demux_title(const mp_demux *d);         /* the container's title, or "" */
/* enables / disables tracks: only enabled tracks' packets are returned (default: the best video and the best audio) */
void mp_demux_enable(mp_demux *d, int track, int on);
/* the next packet in file order of the enabled tracks: 1 = a packet, 0 = the end, < 0 = an error (the text:
   mp_demux_error) */
int  mp_demux_read(mp_demux *d, mp_packet *p);
/* positions so that the next packets of the video track start at its last key frame at or before pts_us (audio from
   about the same time); 0 on success, < 0 if the file has no index and cannot seek */
int  mp_demux_seek(mp_demux *d, int64_t pts_us);
int  mp_demux_can_seek(const mp_demux *d);
const char *mp_demux_error(const mp_demux *d);
void mp_demux_close(mp_demux *d);

/* a quick look for the browser: format, codecs, size, duration without reading packets (reads the headers only;
   for MKV without Duration and Annex B: duration 0). 0 on success. */
typedef struct {
	char format[16];
	char vcodec[32], acodec[32];
	int width, height, fps_num, fps_den;
	int64_t duration_us;
	int playable;                         /* 1: the player can play it - a video track it decodes (VP9 / HEVC Main
	                                         8-bit), or (V0.0.2) no video track but a sound it decodes (music) */
	int has_video;                        /* V0.0.2: 1 if a video track is there (playable or not) */
	char title[96], artist[96], album[96];/* V0.0.2: the tags (mp_demux_tag), "" if none */
	int audio_rate, audio_channels;       /* V0.0.2: the best sound track's, 0 if none */
	char reason[96];                      /* why not, when playable is 0 (e.g. "H.264 wird noch nicht unterstützt";
	                                         a sound-only file whose sound cannot be decoded: "Ton: <why>", e.g.
	                                         "Ton: AC-3 wird noch nicht unterstützt"; no track at all: "keine Video-
	                                         oder Tonspur"); when playable is 1, a note on the sound if it cannot be
	                                         played (e.g. "Ton: DTS wird noch nicht unterstützt"), else "" */
} mp_probe_info;
int mp_demux_probe(const char *path, mp_probe_info *info);

/* V0.0.2: the file's tags - "TITLE", "ARTIST", "ALBUM", "DATE", "TRACKNUMBER" ("TRACK" is taken for it too)
   (Matroska Tags, MP4 ilst, Ogg / Opus comments, WAV LIST INFO - an id3 chunk in a WAV file wins over its INFO);
   TITLE falls back to the container's title (mp_demux_title); "" when the file has none (never NULL for a valid
   demuxer) */
const char *mp_demux_tag(const mp_demux *d, const char *key);

/* diagnostics: the next `lines` steps of the demuxers - the format tried, every read from the file (offset, size,
   bytes got), every Matroska element header (ID, size, offset) and master loaded - go to mp_log ("dmx: ..."); 0 = off.
   For a console run that looks at a file opening (src/ui/ui_test.c's PROBE entries). */
void mp_demux_trace(int lines);

#endif
