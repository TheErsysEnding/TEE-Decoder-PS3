/* ui_text.c - TEE Media Player PS3: the UI's words in German (the default) and English, and the formats of numbers,
   sizes, times, dates and frame rates in each (German: decimal comma, "02.12.2026"; English: decimal point,
   "2 Dec 2026"). A number and its unit are joined by a no-break space (U+00A0) so that a line never breaks between
   them. Quotation marks are guillemets (»…«): the fonts carry no U+201E.

   The demuxer, the player and the picture module give their reasons in German ("H.264 wird noch nicht unterstützt",
   "Bild zu groß (9000 x 9000)"); ui_reason puts them into the UI's language by the phrases they are made of (and a
   size's "x" between two numbers becomes "×", as the UI writes sizes). */
#include <stdio.h>
#include <string.h>

#include "ui.h"

#define NBSP "\xC2\xA0"

static int lang = UI_LANG_DE;

static const char *const de[S_COUNT] = {
	[S_APP_NAME] = "TEE Media Player",
	[S_APP_FULL] = "TEE Media Player PS3",
	[S_VERSION_FMT] = "Version %s",
	[S_SETTINGS] = "Einstellungen",
	[S_SETTINGS_SUB] = "Töne und Sprache",
	[S_INFO] = "Info",
	[S_INFO_SUB] = "Version, Lizenzen",
	[S_MEDIA] = "Medien",
	[S_USB_FMT] = "USB %d",
	[S_HDD] = "Interne Festplatte",
	[S_FREE_FMT] = "%s frei",
	[S_FREE_OF_FMT] = "%s frei von %s",
	[S_NO_VOLUME] = "Kein Datenträger",
	[S_NO_VOLUME_SUB] = "USB-Stick einstecken",
	[S_SIZE_UNKNOWN] = "Größe wird ermittelt …",
	[S_OPEN] = "Öffnen",
	[S_PLAY] = "Abspielen",
	[S_BACK] = "Zurück",
	[S_QUIT] = "Beenden",
	[S_PAGE] = "Blättern",
	[S_SELECT] = "Auswählen",
	[S_CHANGE] = "Ändern",
	[S_SCROLL] = "Blättern",
	[S_CARD] = "Wechseln",
	[S_SEEK] = "Spulen",
	[S_STATS] = "Statistik",
	[S_FOLDER] = "Ordner",
	[S_ENTRIES_1] = "1 Eintrag",
	[S_ENTRIES_FMT] = "%d Einträge",
	[S_FILE] = "Datei",
	[S_VIDEO] = "Video",
	[S_SIZE] = "Größe",
	[S_MODIFIED] = "Geändert",
	[S_DURATION] = "Dauer",
	[S_FORMAT] = "Format",
	[S_LOADING] = "Wird geladen …",
	[S_EMPTY] = "Dieser Ordner ist leer",
	[S_EMPTY_SUB] = "Hier liegen keine Dateien.",
	[S_NO_MEDIA] = "Keine Videos in diesem Ordner",
	[S_NO_MEDIA_SUB] = "»Alle Dateien anzeigen« in den Einstellungen zeigt jede Datei.",
	[S_NOT_PLAYABLE] = "Datei kann nicht abgespielt werden",
	[S_NOT_MEDIA] = "Keine Videodatei",
	[S_CANNOT_READ] = "Ordner kann nicht gelesen werden",
	[S_VOLUME_GONE] = "Der Datenträger wurde entfernt",
	[S_NO_SOUND_NOTE] = "Ton: %s",
	[S_PLAYS_WITHOUT_SOUND] = "Wiedergabe ohne Ton",
	[S_NOT_PLAYABLE_SHORT] = "Nicht abspielbar",
	[S_CONTENTS] = "INHALT",
	[S_EMPTY_SHORT] = "leer",
	[S_MORE_FMT] = "und %d weitere",
	[S_QUIT_SUB] = "Zurück zum XMB",
	[S_QUIT_Q] = "TEE Media Player beenden?",
	[S_YES] = "Ja",
	[S_NO] = "Nein",
	[S_END] = "Ende",
	[S_PAUSED] = "Pause",
	[S_BUFFERING] = "Puffern …",
	[S_OPENING] = "Wird geöffnet …",
	[S_SEEKING] = "Springen …",
	[S_ERROR_PLAY] = "Wiedergabe abgebrochen",
	[S_ST_DECODER] = "Decoder",
	[S_ST_PICTURE] = "Bild",
	[S_ST_DECODED] = "Dekodiert",
	[S_ST_DROPPED] = "Verworfen",
	[S_ST_AV] = "A/V-Versatz",
	[S_ST_BUFFER] = "Puffer",
	[S_ST_SOUND] = "Ton",
	[S_ST_NONE] = "kein",
	[S_SET_SOUNDS] = "Töne der Oberfläche",
	[S_SET_SOUNDS_D] = "Kurze Klänge beim Bewegen, Öffnen und Zurückgehen.",
	[S_SET_VOLUME] = "Lautstärke der Töne",
	[S_SET_VOLUME_D] = "Wie laut die Klänge der Oberfläche sind. Der Ton der Videos bleibt davon unberührt.",
	[S_SET_STATS] = "Statistik beim Abspielen",
	[S_SET_STATS_D] = "Zeigt beim Abspielen die Werte des Decoders: Bilder pro Sekunde, SPEs, verworfene Bilder und "
	                  "den A/V-Versatz. Die Dreieck-Taste schaltet sie jederzeit um.",
	[S_SET_ALL] = "Alle Dateien anzeigen",
	[S_SET_ALL_D] = "Der Browser zeigt jede Datei, nicht nur Videos.",
	[S_SET_LANG] = "Sprache",
	[S_SET_LANG_D] = "Die Sprache der Oberfläche: Deutsch oder English. Sie wechselt sofort.",
	[S_ON] = "An",
	[S_OFF] = "Aus",
	[S_LANG_NAME] = "Deutsch",
	[S_INFO_APP_D] = "Ein Media Player für die PlayStation 3 auf TEEs eigenen Decodern: VP9 und HEVC laufen auf den "
	                 "SPEs des Cell.",
	[S_INFO_DECODERS] = "Decoder",
	[S_INFO_FORMATS] = "Formate",
	[S_INFO_FORMATS_D] = "Video: WebM, Matroska, MP4, MOV, IVF und HEVC-Rohdaten; Ton in Opus, AAC, MP3, FLAC oder "
	                     "Vorbis. Musik: MP3, FLAC, Ogg (Vorbis, Opus), WAV, AAC, M4A und MKA. Bilder: JPEG, PNG, BMP "
	                     "und GIF.",
	[S_INFO_CONTROLS] = "Steuerung",
	[S_INFO_CREDITS] = "Lizenzen",
	[S_CTL_OK] = "Auswählen, Pause",
	[S_CTL_BACK] = "Zurück, Stopp",
	[S_CTL_OPTIONS] = "Statistik ein / aus",
	[S_CTL_LR] = "10 Sekunden spulen",
	[S_CTL_L1R1] = "60 s spulen, blättern",
	[S_CTL_START] = "Pause",
	[S_CTL_UD] = "In Listen bewegen",
	[S_CR_FONTS] = "Lato · Source Code Pro",
	[S_CR_FONTS_D] = "SIL Open Font License 1.1. Der vollständige Text liegt als OFL.txt neben dem EBOOT.",
	[S_CR_OPUS] = "libopus",
	[S_CR_OPUS_D] = "BSD-Lizenz (3 Klauseln), Copyright Xiph.Org Foundation und die Opus-Mitwirkenden.",
	[S_CR_FAAD] = "FAAD2",
	[S_CR_FAAD_D] = "GNU GPL, Version 2 oder später. Code from FAAD2 is copyright (c) Nero AG, www.nero.com",
	[S_CR_APP] = "TEE Media Player PS3",
	[S_CR_APP_D] = "GNU GPL 3.0. Decoder, Icons und Klänge sind eigene Arbeit.",
	[S_CR_SINGLE] = "minimp3 · dr_flac · stb",
	[S_CR_SINGLE_D] = "MP3, FLAC, Vorbis (stb_vorbis) und Bilder (stb_image): gemeinfrei bzw. CC0 1.0, wahlweise MIT / "
	                  "MIT-0 – lieff, David Reid, Sean Barrett und Mitwirkende.",
	[S_GALLERY] = "Galerie",
	[S_GAL_VIDEOS] = "Videos",
	[S_GAL_MUSIC] = "Musik",
	[S_GAL_PICTURES] = "Bilder",
	[S_GAL_SCANNING] = "Wird durchsucht …",
	[S_GAL_NO_NEW] = "Keine neuen Dateien",
	[S_GAL_NEW_FMT] = "%d neu",
	[S_NEW_BADGE] = "NEU",
	[S_N_VIDEO_1] = "1 Video",
	[S_N_VIDEO_FMT] = "%d Videos",
	[S_N_TRACK_1] = "1 Titel",
	[S_N_TRACK_FMT] = "%d Titel",
	[S_N_PICTURE_1] = "1 Bild",
	[S_N_PICTURE_FMT] = "%d Bilder",
	[S_NEWS_VIDEO_1] = "1 neues Video",
	[S_NEWS_VIDEO_FMT] = "%d neue Videos",
	[S_NEWS_TRACK_1] = "1 neuer Titel",
	[S_NEWS_TRACK_FMT] = "%d neue Titel",
	[S_NEWS_PICTURE_1] = "1 neues Bild",
	[S_NEWS_PICTURE_FMT] = "%d neue Bilder",
	[S_AND] = "und",
	[S_FILES_1] = "1 Datei",
	[S_FILES_FMT] = "%d Dateien",
	[S_EMPTY_VIDEOS] = "Noch keine Videos",
	[S_EMPTY_MUSIC] = "Noch keine Musik",
	[S_EMPTY_PICTURES] = "Noch keine Bilder",
	[S_EMPTY_HINT_FMT] = "Lege sie in %s – sie erscheinen hier von selbst.",
	[S_EMPTY_FOLDER_SUB] = "Neue Dateien erscheinen hier von selbst.",
	[S_TABS] = "Bereich",
	[S_MORE_ITEMS_FMT] = "und %d weitere – zu viele für eine Ansicht",
	[S_ALL_FMT] = "%s · %s",
	[S_MUSIC] = "Musik",
	[S_UP_NEXT] = "ALS NÄCHSTES",
	[S_SHUFFLE] = "Zufall",
	[S_REPEAT] = "Wiederholen",
	[S_REPEAT_ONE] = "Titel wiederholen",
	[S_TRACK] = "Titel",
	[S_OF_FMT] = "%d von %d",
	[S_QUEUE_END] = "Ende der Wiedergabe",
	[S_UNKNOWN_ARTIST] = "Unbekannter Interpret",
	[S_PAUSE] = "Pause",
	[S_RESUME] = "Weiter",
	[S_NOW_PLAYING] = "LÄUFT GERADE",
	[S_STEREO] = "Stereo",
	[S_MONO] = "Mono",
	[S_CTL_TRIANGLE_SQUARE] = "Musik: Zufall, Wiederholen",
	/* leaf 2.7: the picture viewer */
	[S_VIEW] = "Ansehen",
	[S_BROWSE] = "Blättern",
	[S_ZOOM] = "Zoom",
	[S_PAN] = "Verschieben",
	[S_SLIDESHOW] = "Diashow",
	[S_SLIDESHOW_ON] = "Diashow läuft",
	[S_SLIDESHOW_OFF] = "Diashow beendet",
	[S_PIC_INFO] = "Info",
	[S_RESOLUTION] = "Auflösung",
	[S_MEGAPIXELS_FMT] = "%s" NBSP "Megapixel",
	[S_PIC_CANNOT] = "Dieses Bild kann nicht angezeigt werden.",
	[S_PIC_MAX_FMT] = "Höchstens %s Pixel",
};

static const char *const en[S_COUNT] = {
	[S_APP_NAME] = "TEE Media Player",
	[S_APP_FULL] = "TEE Media Player PS3",
	[S_VERSION_FMT] = "Version %s",
	[S_SETTINGS] = "Settings",
	[S_SETTINGS_SUB] = "Sounds, language",
	[S_INFO] = "About",
	[S_INFO_SUB] = "Version, licences",
	[S_MEDIA] = "Media",
	[S_USB_FMT] = "USB %d",
	[S_HDD] = "Internal hard disk",
	[S_FREE_FMT] = "%s free",
	[S_FREE_OF_FMT] = "%s free of %s",
	[S_NO_VOLUME] = "No storage",
	[S_NO_VOLUME_SUB] = "Plug in a USB stick",
	[S_SIZE_UNKNOWN] = "Measuring …",
	[S_OPEN] = "Open",
	[S_PLAY] = "Play",
	[S_BACK] = "Back",
	[S_QUIT] = "Quit",
	[S_PAGE] = "Page",
	[S_SELECT] = "Select",
	[S_CHANGE] = "Change",
	[S_SCROLL] = "Scroll",
	[S_CARD] = "Switch",
	[S_SEEK] = "Seek",
	[S_STATS] = "Statistics",
	[S_FOLDER] = "Folder",
	[S_ENTRIES_1] = "1 item",
	[S_ENTRIES_FMT] = "%d items",
	[S_FILE] = "File",
	[S_VIDEO] = "Video",
	[S_SIZE] = "Size",
	[S_MODIFIED] = "Modified",
	[S_DURATION] = "Duration",
	[S_FORMAT] = "Format",
	[S_LOADING] = "Loading …",
	[S_EMPTY] = "This folder is empty",
	[S_EMPTY_SUB] = "There are no files here.",
	[S_NO_MEDIA] = "No videos in this folder",
	[S_NO_MEDIA_SUB] = "\xE2\x80\x9C" "Show all files" "\xE2\x80\x9D" " in the settings lists every file.",
	[S_NOT_PLAYABLE] = "This file cannot be played",
	[S_NOT_MEDIA] = "Not a video file",
	[S_CANNOT_READ] = "The folder cannot be read",
	[S_VOLUME_GONE] = "The storage device was removed",
	[S_NO_SOUND_NOTE] = "Sound: %s",
	[S_PLAYS_WITHOUT_SOUND] = "Plays without sound",
	[S_NOT_PLAYABLE_SHORT] = "Cannot be played",
	[S_CONTENTS] = "CONTENTS",
	[S_EMPTY_SHORT] = "empty",
	[S_MORE_FMT] = "and %d more",
	[S_QUIT_SUB] = "Back to the XMB",
	[S_QUIT_Q] = "Quit TEE Media Player?",
	[S_YES] = "Yes",
	[S_NO] = "No",
	[S_END] = "End",
	[S_PAUSED] = "Paused",
	[S_BUFFERING] = "Buffering …",
	[S_OPENING] = "Opening …",
	[S_SEEKING] = "Seeking …",
	[S_ERROR_PLAY] = "Playback stopped",
	[S_ST_DECODER] = "Decoder",
	[S_ST_PICTURE] = "Picture",
	[S_ST_DECODED] = "Decoded",
	[S_ST_DROPPED] = "Dropped",
	[S_ST_AV] = "A/V offset",
	[S_ST_BUFFER] = "Buffer",
	[S_ST_SOUND] = "Sound",
	[S_ST_NONE] = "none",
	[S_SET_SOUNDS] = "Interface sounds",
	[S_SET_SOUNDS_D] = "Short sounds when you move, open and go back.",
	[S_SET_VOLUME] = "Sound volume",
	[S_SET_VOLUME_D] = "How loud the interface sounds are. The sound of the videos stays as it is.",
	[S_SET_STATS] = "Statistics during playback",
	[S_SET_STATS_D] = "Shows the decoder's figures during playback: frames per second, SPEs, dropped pictures and the "
	                  "A/V offset. The triangle button switches them at any time.",
	[S_SET_ALL] = "Show all files",
	[S_SET_ALL_D] = "The browser lists every file, not only videos.",
	[S_SET_LANG] = "Language",
	[S_SET_LANG_D] = "The language of the interface: Deutsch or English. It changes at once.",
	[S_ON] = "On",
	[S_OFF] = "Off",
	[S_LANG_NAME] = "English",
	[S_INFO_APP_D] = "A media player for the PlayStation 3 on TEE's own decoders: VP9 and HEVC run on the Cell's "
	                 "SPEs.",
	[S_INFO_DECODERS] = "Decoders",
	[S_INFO_FORMATS] = "Formats",
	[S_INFO_FORMATS_D] = "Video: WebM, Matroska, MP4, MOV, IVF and raw HEVC; sound in Opus, AAC, MP3, FLAC or Vorbis. "
	                     "Music: MP3, FLAC, Ogg (Vorbis, Opus), WAV, AAC, M4A and MKA. Pictures: JPEG, PNG, BMP and "
	                     "GIF.",
	[S_INFO_CONTROLS] = "Controls",
	[S_INFO_CREDITS] = "Licences",
	[S_CTL_OK] = "Select, pause",
	[S_CTL_BACK] = "Back, stop",
	[S_CTL_OPTIONS] = "Statistics on / off",
	[S_CTL_LR] = "Seek 10 seconds",
	[S_CTL_L1R1] = "Seek 60 s, page",
	[S_CTL_START] = "Pause",
	[S_CTL_UD] = "Move in lists",
	[S_CR_FONTS] = "Lato · Source Code Pro",
	[S_CR_FONTS_D] = "SIL Open Font License 1.1. The full text is in OFL.txt next to the EBOOT.",
	[S_CR_OPUS] = "libopus",
	[S_CR_OPUS_D] = "BSD licence (3 clauses), copyright the Xiph.Org Foundation and the Opus contributors.",
	[S_CR_FAAD] = "FAAD2",
	[S_CR_FAAD_D] = "GNU GPL, version 2 or later. Code from FAAD2 is copyright (c) Nero AG, www.nero.com",
	[S_CR_APP] = "TEE Media Player PS3",
	[S_CR_APP_D] = "GNU GPL 3.0. The decoders, icons and sounds are original work.",
	[S_CR_SINGLE] = "minimp3 · dr_flac · stb",
	[S_CR_SINGLE_D] = "MP3, FLAC, Vorbis (stb_vorbis) and pictures (stb_image): public domain or CC0 1.0, or MIT / "
	                  "MIT-0 – lieff, David Reid, Sean Barrett and contributors.",
	[S_GALLERY] = "Gallery",
	[S_GAL_VIDEOS] = "Videos",
	[S_GAL_MUSIC] = "Music",
	[S_GAL_PICTURES] = "Pictures",
	[S_GAL_SCANNING] = "Looking …",
	[S_GAL_NO_NEW] = "Nothing new",
	[S_GAL_NEW_FMT] = "%d new",
	[S_NEW_BADGE] = "NEW",
	[S_N_VIDEO_1] = "1 video",
	[S_N_VIDEO_FMT] = "%d videos",
	[S_N_TRACK_1] = "1 track",
	[S_N_TRACK_FMT] = "%d tracks",
	[S_N_PICTURE_1] = "1 picture",
	[S_N_PICTURE_FMT] = "%d pictures",
	[S_NEWS_VIDEO_1] = "1 new video",
	[S_NEWS_VIDEO_FMT] = "%d new videos",
	[S_NEWS_TRACK_1] = "1 new track",
	[S_NEWS_TRACK_FMT] = "%d new tracks",
	[S_NEWS_PICTURE_1] = "1 new picture",
	[S_NEWS_PICTURE_FMT] = "%d new pictures",
	[S_AND] = "and",
	[S_FILES_1] = "1 file",
	[S_FILES_FMT] = "%d files",
	[S_EMPTY_VIDEOS] = "No videos yet",
	[S_EMPTY_MUSIC] = "No music yet",
	[S_EMPTY_PICTURES] = "No pictures yet",
	[S_EMPTY_HINT_FMT] = "Put them into %s – they show up here by themselves.",
	[S_EMPTY_FOLDER_SUB] = "New files show up here by themselves.",
	[S_TABS] = "Section",
	[S_MORE_ITEMS_FMT] = "and %d more – too many for one view",
	[S_ALL_FMT] = "%s · %s",
	[S_MUSIC] = "Music",
	[S_UP_NEXT] = "UP NEXT",
	[S_SHUFFLE] = "Shuffle",
	[S_REPEAT] = "Repeat",
	[S_REPEAT_ONE] = "Repeat one",
	[S_TRACK] = "Track",
	[S_OF_FMT] = "%d of %d",
	[S_QUEUE_END] = "End of the queue",
	[S_UNKNOWN_ARTIST] = "Unknown artist",
	[S_PAUSE] = "Pause",
	[S_RESUME] = "Resume",
	[S_NOW_PLAYING] = "NOW PLAYING",
	[S_STEREO] = "Stereo",
	[S_MONO] = "Mono",
	[S_CTL_TRIANGLE_SQUARE] = "Music: shuffle, repeat",
	/* leaf 2.7: the picture viewer */
	[S_VIEW] = "View",
	[S_BROWSE] = "Browse",
	[S_ZOOM] = "Zoom",
	[S_PAN] = "Pan",
	[S_SLIDESHOW] = "Slideshow",
	[S_SLIDESHOW_ON] = "Slideshow running",
	[S_SLIDESHOW_OFF] = "Slideshow stopped",
	[S_PIC_INFO] = "Info",
	[S_RESOLUTION] = "Resolution",
	[S_MEGAPIXELS_FMT] = "%s" NBSP "megapixels",
	[S_PIC_CANNOT] = "This picture cannot be shown.",
	[S_PIC_MAX_FMT] = "At most %s pixels",
};

const char *ui_s(int id)
{
	const char *s;

	if (id < 0 || id >= S_COUNT)
		return "?";
	s = (lang == UI_LANG_EN ? en : de)[id];
	if (!s)
		s = de[id];
	return s ? s : "?";
}

int ui_lang(void)
{
	return lang;
}

void ui_lang_set(int l)
{
	lang = l == UI_LANG_EN ? UI_LANG_EN : UI_LANG_DE;
}

/* ---- numbers ---------------------------------------------------------------------------------------------------- */
/* "%.*f" with the language's decimal mark */
static void fmt_dec(char *b, int n, double v, int decimals)
{
	char *p;

	snprintf(b, (size_t)n, "%.*f", decimals, v);
	if (lang == UI_LANG_DE)
		for (p = b; *p; p++)
			if (*p == '.')
				*p = ',';
}

void ui_fmt_size(char *b, int n, int64_t bytes)
{
	static const char *const unit[5] = { "B", "KB", "MB", "GB", "TB" };
	double v = (double)(bytes < 0 ? 0 : bytes);
	char num[32];
	int u = 0;

	while (v >= 1000.0 && u < 4) {          /* (1000 x 1024: "1000 MB" reads worse than "0,98 GB") */
		v /= 1024.0;
		u++;
	}
	if (u == 0)
		snprintf(num, sizeof(num), "%d", (int)v);
	else
		fmt_dec(num, (int)sizeof(num), v, v < 100.0 ? 1 : 0);
	snprintf(b, (size_t)n, "%s" NBSP "%s", num, unit[u]);
}

void ui_fmt_time(char *b, int n, int64_t us)
{
	int64_t s = us < 0 ? 0 : us / 1000000;

	if (s >= 3600)
		snprintf(b, (size_t)n, "%d:%02d:%02d", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
	else
		snprintf(b, (size_t)n, "%d:%02d", (int)(s / 60), (int)(s % 60));
}

void ui_fmt_date(char *b, int n, int64_t t)
{
	static const char *const mon[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov",
	                                     "Dec" };
	/* days since 1970 -> the civil date (Howard Hinnant's algorithm) */
	int64_t z = (t >= 0 ? t : t - 86399) / 86400 + 719468, era, doe, yoe, doy, mp;
	int y, m, d;

	if (t <= 0) {
		snprintf(b, (size_t)n, "–");
		return;
	}
	era = (z >= 0 ? z : z - 146096) / 146097;
	doe = z - era * 146097;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	d = (int)(doy - (153 * mp + 2) / 5 + 1);
	m = (int)(mp < 10 ? mp + 3 : mp - 9);
	y = (int)(yoe + era * 400 + (m <= 2));
	if (lang == UI_LANG_DE)
		snprintf(b, (size_t)n, "%02d.%02d.%04d", d, m, y);
	else
		snprintf(b, (size_t)n, "%d %s %04d", d, mon[m - 1], y);
}

void ui_fmt_fps(char *b, int n, double fps)
{
	char num[32];

	if (!(fps > 0.0)) {
		snprintf(b, (size_t)n, "–");
		return;
	}
	if (fps - (double)(int)(fps + 0.5) < 0.005 && (double)(int)(fps + 0.5) - fps < 0.005)
		snprintf(num, sizeof(num), "%d", (int)(fps + 0.5));
	else
		fmt_dec(num, (int)sizeof(num), fps, 2);
	snprintf(b, (size_t)n, "%s" NBSP "fps", num);
}

void ui_fmt_entries(char *b, int n, int count)
{
	if (count == 0)
		snprintf(b, (size_t)n, "%s", ui_s(S_EMPTY_SHORT));
	else if (count == 1)
		snprintf(b, (size_t)n, "%s", ui_s(S_ENTRIES_1));
	else if (count > UI_LIST_MAX)
		snprintf(b, (size_t)n, ui_s(S_ENTRIES_FMT), UI_LIST_MAX);
	else
		snprintf(b, (size_t)n, ui_s(S_ENTRIES_FMT), count);
}

/* ---- reasons ---------------------------------------------------------------------------------------------------- */
static const char *const reason_en[][2] = {
	{ "wird noch nicht unterstützt", "is not supported yet" },
	{ "wird nicht unterstützt", "is not supported" },
	{ "Datei kann nicht geöffnet werden", "the file cannot be opened" },
	{ "Datei kann nicht gelesen werden", "the file cannot be read" },
	{ "Datei ist leer", "the file is empty" },
	{ "unbekanntes Dateiformat", "unknown file format" },
	{ "keine Videospur", "no video track" },
	{ "Ton: ", "sound: " },
	{ "HEVC-Profil", "HEVC profile" },
	{ "Profil", "profile" },
	{ "Objekttyp", "object type" },
	{ "mit Tiles", "with tiles" },
	{ " Bit)", "-bit)" },
	{ "Lesefehler der Datei", "read error" },
	{ "Lesefehler", "read error" },
	{ "Paket zu groß", "packet too large" },
	{ "Datei beschädigt", "file damaged" },
	{ "zu wenig Speicher für den moov", "not enough memory for the moov" },
	{ "zu wenig Speicher für ein Paket von", "not enough memory for a packet of" },
	{ "zu wenig Speicher", "not enough memory" },
	{ "kein Schlüsselbild zum Springen", "no key frame to seek to" },
	{ "kein IRAP-Bild zum Springen", "no IRAP picture to seek to" },
	{ "keine Parameter-Sets am Anfang des Datenstroms", "no parameter sets at the start of the stream" },
	{ "Fragment nicht lesbar", "fragment unreadable" },
	{ "kein Segment", "no segment" },
	{ "keine Spur in der Datei", "no track in the file" },
	{ "keine Spurliste", "no track list" },
	{ "moov fehlt (Datei unvollständig?)", "moov missing (file incomplete?)" },
	{ "moov nicht lesbar", "moov unreadable" },
	{ "moov zu groß", "moov too large" },
	{ "Kopf ungültig", "header invalid" },
	{ "Kopf unvollständig", "header incomplete" },
	{ "EBML-Kopf fehlt", "EBML header missing" },
	{ "EBML-Kopf unvollständig", "EBML header incomplete" },
	{ "kein Pfad", "no path" },
	/* the playback engine's (src/playback) */
	{ "kann nicht dekodiert werden", "cannot be decoded" },
	{ "kein Audiogerät", "no audio device" },
	{ "Bildgröße", "picture size" },
	{ "Springen nicht möglich", "cannot seek" },
	{ "HEVC-Decoder: ", "HEVC decoder: " },
	{ "VP9-Decoder: ", "VP9 decoder: " },
	/* the picture module's (src/image) and the pictures' textures (ui_pics.c) */
	{ "Bild zu groß", "picture too large" },
	{ "; höchstens ", "; at most " },
	{ "Bild ist beschädigt", "the picture is damaged" },
	{ "kein Bild", "not a picture" },
	{ "JPEG mit ", "" },                                  /* "JPEG mit 12 Bit wird ..." -> "12-bit JPEG is ..." */
	{ " Bit is not", "-bit JPEG is not" },
	{ "Verlustfreies JPEG", "lossless JPEG" },
	{ "Hierarchisches JPEG", "hierarchical JPEG" },
	{ "Arithmetisch codiertes JPEG", "arithmetic-coded JPEG" },
	{ "zu wenig Grafikspeicher", "not enough graphics memory" },
	{ "abgebrochen", "stopped" },
};

/* "9000 x 9000" -> "9000 × 9000" (only between digits) */
static void times_sign(char *b, int n)
{
	char tmp[256];
	char *p = b;

	while ((p = strstr(p, " x ")) != NULL) {
		if (p > b && p[-1] >= '0' && p[-1] <= '9' && p[3] >= '0' && p[3] <= '9') {
			const size_t pre = (size_t)(p - b);

			snprintf(tmp, sizeof(tmp), "%.*s \xC3\x97 %s", (int)pre, b, p + 3);
			snprintf(b, (size_t)n, "%s", tmp);
			p = b + pre + 4;
		} else
			p += 3;
	}
}

static void capitalise(char *s)
{
	unsigned char *u = (unsigned char *)s;

	if (u[0] >= 'a' && u[0] <= 'z')
		u[0] = (unsigned char)(u[0] - 32);
	else if (u[0] == 0xC3u && u[1] >= 0xA0u && u[1] <= 0xBEu && u[1] != 0xB7u)   /* à .. þ -> À .. Þ (not ÷) */
		u[1] = (unsigned char)(u[1] - 0x20u);
}

void ui_reason(char *b, int n, const char *src)
{
	char tmp[256];
	size_t i;

	if (!b || n <= 0)
		return;
	snprintf(b, (size_t)n, "%s", src && *src ? src : ui_s(S_NOT_PLAYABLE));
	if (lang == UI_LANG_EN)
		for (i = 0; i < sizeof(reason_en) / sizeof(reason_en[0]); i++) {
			char *p = strstr(b, reason_en[i][0]);

			if (p) {
				const size_t pre = (size_t)(p - b), l0 = strlen(reason_en[i][0]);

				snprintf(tmp, sizeof(tmp), "%.*s%s%s", (int)pre, b, reason_en[i][1], p + l0);
				snprintf(b, (size_t)n, "%s", tmp);
			}
		}
	times_sign(b, n);
	capitalise(b);
}

int ui_reason_max(char *head, int hn, char *max, int mn, const char *de)
{
	static const char sep[] = "; höchstens ";
	const char *p = de ? strstr(de, sep) : NULL;
	char tmp[256];
	int mw, mh;

	if (max && mn > 0)
		max[0] = 0;
	if (!p || sscanf(p + sizeof(sep) - 1, "%d x %d", &mw, &mh) != 2 || mw < 1 || mh < 1) {
		ui_reason(head, hn, de);
		return 0;
	}
	snprintf(tmp, sizeof(tmp), "%.*s)", (int)(p - de), de);
	ui_reason(head, hn, tmp);
	if (max && mn > 0)
		snprintf(max, (size_t)mn, "%d \xC3\x97 %d", mw, mh);
	return 1;
}

/* ---- V0.0.2: counts, news, names ----------------------------------------------------------------------------- */
void ui_fmt_count(char *b, int n, int kind, int count)
{
	static const int one[MP_LIB_KINDS] = { S_N_VIDEO_1, S_N_TRACK_1, S_N_PICTURE_1 };
	static const int many[MP_LIB_KINDS] = { S_N_VIDEO_FMT, S_N_TRACK_FMT, S_N_PICTURE_FMT };

	if (kind < 0 || kind >= MP_LIB_KINDS) {
		snprintf(b, (size_t)n, "%d", count);
		return;
	}
	if (count == 1)
		snprintf(b, (size_t)n, "%s", ui_s(one[kind]));
	else
		snprintf(b, (size_t)n, ui_s(many[kind]), count);
}

void ui_fmt_counts(char *b, int n, const int count[MP_LIB_KINDS])
{
	char c[MP_LIB_KINDS][48];
	int k;

	for (k = 0; k < MP_LIB_KINDS; k++)
		ui_fmt_count(c[k], (int)sizeof(c[k]), k, count[k]);
	snprintf(b, (size_t)n, "%s \xC2\xB7 %s \xC2\xB7 %s", c[0], c[1], c[2]);
}

int ui_fmt_news(char *b, int n, const int added[MP_LIB_KINDS])
{
	static const int one[MP_LIB_KINDS] = { S_NEWS_VIDEO_1, S_NEWS_TRACK_1, S_NEWS_PICTURE_1 };
	static const int many[MP_LIB_KINDS] = { S_NEWS_VIDEO_FMT, S_NEWS_TRACK_FMT, S_NEWS_PICTURE_FMT };
	char part[MP_LIB_KINDS][64];
	int k, np = 0;

	b[0] = 0;
	for (k = 0; k < MP_LIB_KINDS; k++)
		if (added[k] > 0) {
			if (added[k] == 1)
				snprintf(part[np], sizeof(part[np]), "%s", ui_s(one[k]));
			else
				snprintf(part[np], sizeof(part[np]), ui_s(many[k]), added[k]);
			np++;
		}
	/* "A", "A und B", "A, B und C" */
	if (np == 1)
		snprintf(b, (size_t)n, "%s", part[0]);
	else if (np == 2)
		snprintf(b, (size_t)n, "%s %s %s", part[0], ui_s(S_AND), part[1]);
	else if (np == 3)
		snprintf(b, (size_t)n, "%s, %s %s %s", part[0], part[1], ui_s(S_AND), part[2]);
	return np;
}

void ui_copy(char *dst, int n, const char *src)
{
	int l;

	if (!dst || n <= 0)
		return;
	l = src ? (int)strlen(src) : 0;
	if (l >= n) {
		l = n - 1;
		while (l > 0 && ((unsigned char)src[l] & 0xC0u) == 0x80u)
			l--;
	}
	if (l > 0)
		memcpy(dst, src, (size_t)l);
	dst[l] = 0;
}

void ui_strip_ext(char *dst, int n, const char *name)
{
	const char *dot = name ? strrchr(name, '.') : NULL;

	ui_copy(dst, n, name ? name : "");
	if (dot && dot != name && dot - name < n)
		dst[dot - name] = 0;
}

void ui_volume_label(char *b, int n, const mp_volume *v)
{
	if (v->kind == MP_VOL_HDD)
		snprintf(b, (size_t)n, "%s", ui_s(S_HDD));
	else
		snprintf(b, (size_t)n, "%s", v->label[0] ? v->label : v->path);
}
