/* ui_settings.c - TEE Media Player PS3: the settings (ARCHITECTURE.md: UI sounds on / off and their volume, the
   statistics overlay by default, all files in the browser, the language) and the UI's sounds.

   The file mp_data_dir()/settings.cfg is plain text, one "key=value" a line, "#" a comment:
       # TEE Media Player PS3 - settings
       version=1
       sounds=1
       sound_volume=60
       stats=0
       all_files=0
       language=de
       shuffle=0                (V0.0.2: the music player's modes)
       repeat=off               (off, all, one)
   Unknown keys and broken lines are skipped, values are clamped, missing keys keep their defaults - a file written by a
   later version still loads. Saving goes through the worker (ui_worker_save: mp_save_file writes a temporary file
   and renames it), never on the UI thread. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"

#define CFG_MAX 4096

ui_settings ui_set;

void ui_settings_defaults(ui_settings *s)
{
	s->sounds = 1;
	s->sound_volume = 60;                 /* ARCHITECTURE.md: quiet by default (60 %) */
	s->stats = 0;
	s->all_files = 0;
	s->lang = UI_LANG_DE;
	s->shuffle = 0;
	s->repeat = UI_REPEAT_OFF;
}

static const char *repeat_name(int r)
{
	return r == UI_REPEAT_ONE ? "one" : r == UI_REPEAT_ALL ? "all" : "off";
}

static void cfg_path(char *b, int n)
{
	const char *d = mp_data_dir();
	const size_t l = d ? strlen(d) : 0;

	snprintf(b, (size_t)n, "%s%ssettings.cfg", d ? d : "", l && d[l - 1] == '/' ? "" : "/");
}

int ui_settings_format(const ui_settings *s, char *buf, int len)
{
	const int n = snprintf(buf, (size_t)len,
	                       "# TEE Media Player PS3 - settings\n"
	                       "version=1\n"
	                       "sounds=%d\n"
	                       "sound_volume=%d\n"
	                       "stats=%d\n"
	                       "all_files=%d\n"
	                       "language=%s\n"
	                       "shuffle=%d\n"
	                       "repeat=%s\n",
	                       s->sounds ? 1 : 0, s->sound_volume, s->stats ? 1 : 0, s->all_files ? 1 : 0,
	                       s->lang == UI_LANG_EN ? "en" : "de", s->shuffle ? 1 : 0, repeat_name(s->repeat));

	return n < 0 ? 0 : (n >= len ? len - 1 : n);
}

static int to_int(const char *v, int lo, int hi, int def)
{
	char *end;
	long x = strtol(v, &end, 10);

	if (end == v || *end)
		return def;
	return x < lo ? lo : (x > hi ? hi : (int)x);
}

int ui_settings_parse(ui_settings *s, const char *text, int len)
{
	char line[256];
	int i = 0, seen = 0;

	while (i < len) {
		int k = 0;
		char *eq, *key, *val, *e;

		while (i < len && text[i] != '\n' && k < (int)sizeof(line) - 1)
			line[k++] = text[i++];
		while (i < len && text[i] != '\n')     /* (an overlong line: the rest is skipped) */
			i++;
		i++;
		line[k] = 0;
		if ((e = strchr(line, '#')) != NULL)
			*e = 0;
		if (!(eq = strchr(line, '=')))
			continue;
		*eq = 0;
		key = line;
		val = eq + 1;
		while (*key == ' ' || *key == '\t')
			key++;
		for (e = eq - 1; e >= key && (*e == ' ' || *e == '\t'); e--)
			*e = 0;
		while (*val == ' ' || *val == '\t')
			val++;
		for (e = val + strlen(val) - 1; e >= val && (*e == ' ' || *e == '\t' || *e == '\r'); e--)
			*e = 0;
		if (!strcmp(key, "version"))
			seen = 1;
		else if (!strcmp(key, "sounds"))
			s->sounds = to_int(val, 0, 1, s->sounds);
		else if (!strcmp(key, "sound_volume"))
			s->sound_volume = to_int(val, 0, 100, s->sound_volume);
		else if (!strcmp(key, "stats"))
			s->stats = to_int(val, 0, 1, s->stats);
		else if (!strcmp(key, "all_files"))
			s->all_files = to_int(val, 0, 1, s->all_files);
		else if (!strcmp(key, "language"))
			s->lang = !strcmp(val, "en") ? UI_LANG_EN : !strcmp(val, "de") ? UI_LANG_DE : s->lang;
		else if (!strcmp(key, "shuffle"))
			s->shuffle = to_int(val, 0, 1, s->shuffle);
		else if (!strcmp(key, "repeat"))
			s->repeat = !strcmp(val, "one") ? UI_REPEAT_ONE : !strcmp(val, "all") ? UI_REPEAT_ALL :
			            !strcmp(val, "off") ? UI_REPEAT_OFF : s->repeat;
	}
	return seen ? 0 : -1;
}

static void apply(void)
{
	mp_sound_volume(ui_set.sounds ? (float)ui_set.sound_volume / 100.0f : 0.0f);
	ui_lang_set(ui_set.lang);
}

static void log_settings(const char *what)
{
	mp_log("ui: settings %s: sounds=%d volume=%d stats=%d all_files=%d language=%s shuffle=%d repeat=%s", what,
	       ui_set.sounds, ui_set.sound_volume, ui_set.stats, ui_set.all_files, ui_set.lang == UI_LANG_EN ? "en" : "de",
	       ui_set.shuffle, repeat_name(ui_set.repeat));
}

int ui_settings_load(void)
{
	static char buf[CFG_MAX];
	char path[UI_PATH];
	int64_t n;
	int rc = 0;

	ui_settings_defaults(&ui_set);
	cfg_path(path, (int)sizeof(path));
	n = mp_load_file(path, buf, CFG_MAX - 1);
	if (n == -1)
		rc = 1;
	else if (n < 0) {
		mp_log("ui: %s cannot be read (%d) - the defaults", path, (int)n);
		rc = -1;
	} else {
		ui_settings s = ui_set;

		buf[n] = 0;
		if (ui_settings_parse(&s, buf, (int)n) == 0)
			ui_set = s;
		else {
			mp_log("ui: %s is not a settings file - the defaults", path);
			rc = -1;
		}
	}
	apply();
	log_settings(rc == 0 ? "loaded" : "defaults");
	return rc;
}

void ui_settings_changed(void)
{
	char path[UI_PATH], text[512];
	const int n = ui_settings_format(&ui_set, text, (int)sizeof(text));

	apply();
	cfg_path(path, (int)sizeof(path));
	ui_worker_save(path, text, n);
	log_settings("saved");
}

/* ---- sounds ------------------------------------------------------------------------------------------------------ */
void ui_sound(int id, const char *why)
{
	/* (a sound mp_assets.h names later - MP_SND_NOTIFY, proposed - has its name here already) */
	static const char *const names[] = { "move", "select", "back", "error", "play", "toggle", "startup", "notify" };

	if (id < 0 || id >= MP_SND_COUNT)
		return;
	if (ui_set.sounds && ui_set.sound_volume > 0)
		mp_sound_play(id);
	mp_log("ui: sound %s (%s)%s", id < (int)(sizeof(names) / sizeof(names[0])) ? names[id] : "sound", why ? why : "",
	       ui_set.sounds && ui_set.sound_volume > 0 ? "" : " - off");
}
