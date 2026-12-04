/* mp_library.h - TEE Media Player PS3: the media library (src/library/), the gallery's content (V0.0.2).

   Its root (mp_library_root(): /dev_hdd0/TEE_mediaplayer on the PS3) holds three folders, made by the library's thread
   at its start when they are missing, and again when one disappears (nothing is ever deleted): video/, audio/,
   bilder/. A low-priority thread watches them live: every
   MP_LIB_SCAN_MS it looks at the folders - an unchanged folder (its mtime and its entries' names, sizes and mtimes as
   before) costs one listing - down to MP_LIB_DEPTH levels, and keeps for each kind a list of the folders and files
   that belong there (mp_library_kind_of: video files in video/, sound files in audio/, pictures in bilder/; other
   files are left out). Every media file gets the demuxer's quick look (mp_demux_probe: format, codecs, duration,
   tags, playable / why not) once, again when its size or mtime changes; pictures the picture module's look at their
   header instead (mp_image_info_why: format, size as displayed, whether the viewer shows it and why not - in the
   probe's fields), the same way and never while held. "New": a file that appeared and has not been opened since
   (mp_library_opened); a folder is new while something new is inside. The opened files are kept in
   mp_data_dir()/library.seen; the files there at the very first start count as seen (no flood of "new" on the first
   look). Whatever changes bumps the generation; the UI compares it once a frame and re-reads what it shows. Every
   function is thread-safe and returns at once (copies of the lists, never pointers into them). */
#ifndef MP_LIBRARY_H
#define MP_LIBRARY_H
#include <stdint.h>
#include "mp_demux.h"
#include "mp_plat.h"

enum { MP_LIB_VIDEO = 0, MP_LIB_AUDIO, MP_LIB_PICTURES, MP_LIB_KINDS };
#define MP_LIB_SCAN_MS   1500             /* a look every 1.5 s */
#define MP_LIB_DEPTH     4                /* folders inside folders: 4 levels */
#define MP_LIB_MAX       4096             /* items a kind (more: left out, mp_lib_stats.truncated) */

typedef struct {
	char path[512];                       /* the full path */
	char rel[384];                        /* relative to its kind's folder, e.g. "Serien/Staffel 1/Folge 1.mkv" */
	char name[MP_NAME_MAX];               /* the entry's own name */
	int is_dir;
	int depth;                            /* 0: right in the kind's folder */
	int64_t size;                         /* bytes (folders: the files inside, all levels) */
	int64_t mtime;                        /* seconds since 1970 (0: unknown) */
	int files;                            /* folders: the files inside, all levels */
	int is_new;                           /* files: appeared and not opened yet; folders: a new file inside */
	int probed;                           /* media files: info is filled */
	mp_probe_info info;                   /* media files: the demuxer's quick look */
	int width, height;                    /* pictures: their size (0: not known yet) */
	int playable;                         /* video / audio: info.playable; pictures: a format the viewer shows */
} mp_lib_item;

typedef struct {
	int files, folders, new_files;        /* in the whole kind */
	int64_t bytes;
	int truncated;                        /* more than MP_LIB_MAX items: some left out */
	int scanning;                         /* 1 until the first full look is done */
} mp_lib_stats;

int  mp_library_start(void);              /* starts the thread, which makes the folders when missing; 0 when it runs */
void mp_library_stop(void);               /* stops the thread (the app ends) */
void mp_library_hold(int on);             /* 1: no looks and no probes while a video plays (the disk is the reader's) */
uint32_t mp_library_generation(void);     /* changes whenever a list, an item or a count changes */
void mp_library_stats(int kind, mp_lib_stats *s);
/* the items of a kind right inside its folder `rel` ("" = the kind's folder itself): folders first, then files, by
   name in natural order ("Folge 2" before "Folge 10"); copies up to max into out; returns how many there are */
int  mp_library_list(int kind, const char *rel, mp_lib_item *out, int max);
/* the newest files of a kind (by mtime, all levels) - the gallery's "Neu" row; returns how many were copied */
int  mp_library_recent(int kind, mp_lib_item *out, int max);
int  mp_library_find(const char *path, mp_lib_item *out);   /* 1 and the item, or 0 */
void mp_library_opened(const char *path); /* no longer new (kept in library.seen) */
const char *mp_library_folder(int kind);  /* <root>/video, <root>/audio, <root>/bilder */
/* the kind a file belongs to by its name's extension, or -1 (video: webm mkv mk3d mp4 m4v mov ivf hevc h265 265 avi ts
   m2ts mpg mpeg; audio: opus ogg oga m4a aac mka mp3 mp2 flac wav, and webm / mp4 / mkv in audio/; pictures: jpg jpeg png
   bmp gif) - a sound container in audio/ is music even when its extension is a video one */
int  mp_library_kind_of(const char *name, int folder_kind);
/* the files that appeared since the last call, per kind (for the home screen's note "2 neue Videos"), then 0 */
void mp_library_take_news(int added[MP_LIB_KINDS]);

#endif
