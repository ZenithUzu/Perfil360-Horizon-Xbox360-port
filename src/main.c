// Perfil360: finds the profiles on the console, shows each one's games and achievements, and unlocks achievements.
// Before its first change to a profile it copies the whole package to game:/respaldos/, and it only writes to a
// package whose hashes it could check first. X copies the selected profile's GPD files to game:/gpd/.

#include <dirent.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "assets.h"
#include "games.h"
#include "img.h"
#include "stfs.h"
#include "xdbf.h"
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/splash.h"
#include "xsdk/text.h"

enum {
	BUFFERS = 2,
	SWAP_INTERVAL = 1,
	BEGIN_TIMEOUT_MS = 5000,
	MAX_PROFILES = 16,
	MAX_TITLES = 600,
	MAX_ACHIEVEMENTS = 300,
	// Layout, in pixels of the 1280x720 target.
	MARGIN = 48,
	HEADER_H = 92,
	FOOTER_H = 52,
	SIDE_W = 340,
	GAP = 20,
	ROW_H = 44,
	CW = XSDK_TEXT_CELL_WIDTH,
	CH = XSDK_TEXT_CELL_HEIGHT,
	// Hold-to-repeat for the d-pad and stick, in frames.
	REPEAT_DELAY = 18,
	REPEAT_RATE = 4,
	TOAST_FRAMES = 240,
};

// Colours, 0xAARRGGBB: Office 2010 Silver, the style horizon-v2's Forms/Main.cs gives Horizon by default.
enum {
	BG_TOP = 0xFFE9ECF0,
	BG_BOTTOM = 0xFFD5DBE2,
	PANEL = 0xFFFBFCFD,
	PANEL_EDGE = 0xFFB6BFC9,
	ROW_ALT = 0xFFF0F3F6,
	SELECT = 0xFFFDE6A8,
	SELECT_EDGE = 0xFFE2AE3C,
	ACCENT = 0xFF2B6CB4,
	TEXT = 0xFF20252C,
	MUTED = 0xFF56606C,
	FAINT = 0xFF9AA3AE,
	GOLD = 0xFFA36F00,
	RED = 0xFFC2352D,
	BLUE = 0xFF2B6CB4,
	YELLOW = 0xFFB97F00,
	BAR_BACK = 0xFFDDE2E8,
	GREEN = 0xFF3C9A3C,
	RIBBON_TOP = 0xFFFDFDFE,
	RIBBON_BOTTOM = 0xFFDFE4EA,
	TITLE_BAR = 0xFFCDD4DC,
	WHITE = 0xFFFFFFFF,
};

typedef struct {
	char path[160];
	char id[20];
	char drive[8];
	int games;
	uint32_t unlocked, achievements, score, score_max;
	bool read;
	bool backed_up;
} Profile;

typedef enum { HOME, TITLES, ACHIEVEMENTS, PACKAGES, PACKAGE, PROFILE_DATA, GAME_SAVES, GAME_EDIT } Screen;
// Which records the unlocker works on: achievements (namespace 1) or avatar awards (namespace 6).
static int records_ns = XDBF_ACHIEVEMENTS;
typedef enum { SHOW_ALL, SHOW_UNLOCKED, SHOW_LOCKED } Filter;

static Profile profiles[MAX_PROFILES];
static int profile_count;
static XdbfTitle titles[MAX_TITLES];
static int title_count;
static XdbfAchievement achievements[MAX_ACHIEVEMENTS];
static int achievement_count;
static int shown[MAX_ACHIEVEMENTS]; // indexes into achievements, after the filter
static int shown_count;
static char toast[160];
static int toast_frames;
static uint32_t toast_colour;
static uint32_t width, height;

static void notify(uint32_t colour, const char *format, ...) __attribute__((format(printf, 2, 3)));
static void notify(uint32_t colour, const char *format, ...)
{
	va_list args;
	va_start(args, format);
	vsnprintf(toast, sizeof toast, format, args);
	va_end(args);
	toast_frames = TOAST_FRAMES;
	toast_colour = colour;
	xsdk_log_write("perfil360: %s", toast);
}

// ---------------------------------------------------------------------------------------------------------------
// Reading profiles.

static uint8_t *read_gpd(const char *profile_path, const char *name, size_t *size)
{
	Stfs *stfs = malloc(sizeof *stfs);
	uint8_t *data = NULL;
	if (stfs && stfs_open(stfs, profile_path) == 0) {
		const StfsEntry *e = stfs_find(stfs, name);
		if (e) {
			data = stfs_read(stfs, e);
			*size = e->size;
		}
		stfs_close(stfs);
	}
	free(stfs);
	return data;
}

// Fills titles[] from the profile's dashboard GPD; false if it couldn't be read.
static bool load_titles(Profile *p)
{
	size_t size = 0;
	uint8_t *gpd = read_gpd(p->path, "FFFE07D1.gpd", &size);
	title_count = gpd ? xdbf_titles(gpd, size, titles, MAX_TITLES) : -1;
	free(gpd);
	if (title_count < 0) {
		title_count = 0;
		return false;
	}
	p->games = title_count;
	p->unlocked = p->achievements = p->score = p->score_max = 0;
	for (int i = 0; i < title_count; i++) {
		p->unlocked += titles[i].unlocked;
		p->achievements += titles[i].achievements;
		p->score += titles[i].gamerscore_unlocked;
		p->score_max += titles[i].gamerscore;
	}
	p->read = true;
	return true;
}

static void find_profiles(const char *drive)
{
	char path[160];
	snprintf(path, sizeof path, "%s/Content", drive);
	DIR *content = opendir(path);
	if (!content)
		return;
	struct dirent *user;
	while ((user = readdir(content)) && profile_count < MAX_PROFILES) {
		if (strlen(user->d_name) != 16 || (user->d_name[0] != 'E' && user->d_name[0] != 'e'))
			continue;
		char folder[160];
		snprintf(folder, sizeof folder, "%s/%s/FFFE07D1/00010000", path, user->d_name);
		DIR *packages = opendir(folder);
		if (!packages)
			continue;
		struct dirent *file;
		while ((file = readdir(packages)) && profile_count < MAX_PROFILES) {
			if (file->d_name[0] == '.')
				continue;
			Profile *p = &profiles[profile_count];
			memset(p, 0, sizeof *p);
			snprintf(p->path, sizeof p->path, "%s/%s", folder, file->d_name);
			snprintf(p->id, sizeof p->id, "%.16s", file->d_name);
			snprintf(p->drive, sizeof p->drive, "%s", drive);
			Stfs *stfs = malloc(sizeof *stfs);
			const bool ok = stfs && stfs_open(stfs, p->path) == 0;
			if (ok)
				stfs_close(stfs);
			free(stfs);
			if (!ok) {
				xsdk_log_write("perfil360: %s could not be opened (in use?)", p->path);
				continue;
			}
			load_titles(p); // for the totals on the profile screen
			xsdk_log_write("perfil360: profile %s: %d games, %u/%u G", p->path, p->games, (unsigned)p->score,
				(unsigned)p->score_max);
			profile_count++;
		}
		closedir(packages);
	}
	closedir(content);
}

static void apply_filter(Filter filter)
{
	shown_count = 0;
	for (int i = 0; i < achievement_count; i++) {
		const bool got = achievements[i].flags & XDBF_UNLOCKED;
		if (filter == SHOW_ALL || (filter == SHOW_UNLOCKED) == got)
			shown[shown_count++] = i;
	}
}

static bool load_achievements(const Profile *p, const XdbfTitle *t)
{
	char name[16];
	snprintf(name, sizeof name, "%08X.gpd", (unsigned)t->title_id);
	size_t size = 0;
	uint8_t *gpd = read_gpd(p->path, name, &size);
	achievement_count = gpd ? xdbf_records(gpd, size, records_ns, achievements, MAX_ACHIEVEMENTS) : -1;
	free(gpd);
	if (achievement_count < 0) {
		achievement_count = 0;
		return false;
	}
	return true;
}

static void dump_gpds(const Profile *p)
{
	Stfs *stfs = malloc(sizeof *stfs);
	if (!stfs || stfs_open(stfs, p->path) != 0) {
		free(stfs);
		notify(RED, "No se pudo abrir el perfil");
		return;
	}
	char folder[200];
	mkdir("game:/gpd", 0777);
	snprintf(folder, sizeof folder, "game:/gpd/%s", p->id);
	mkdir(folder, 0777);
	int copied = 0, failed = 0;
	for (uint32_t i = 0; i < stfs->entry_count; i++) {
		const StfsEntry *e = &stfs->entries[i];
		if (e->directory)
			continue;
		uint8_t *data = stfs_read(stfs, e);
		char out[260];
		snprintf(out, sizeof out, "%s/%s", folder, e->name);
		FILE *f = data ? fopen(out, "wb") : NULL;
		if (f && fwrite(data, 1, e->size, f) == e->size)
			copied++;
		else
			failed++;
		if (f)
			fclose(f);
		free(data);
	}
	stfs_close(stfs);
	free(stfs);
	if (failed)
		notify(RED, "Copiados %d archivos, %d fallaron", copied, failed);
	else
		notify(ACCENT, "Copiados %d archivos a gpd/%s", copied, p->id);
}

// ---------------------------------------------------------------------------------------------------------------
// Unlocking.

// xboxkrnl's 0x256: signs a SHA-1 hash with this console's key, writing its certificate then the signature.
uint32_t XeKeysConsolePrivateKeySign(const uint8_t *hash, uint8_t *certificate_and_signature);

static bool console_sign(const uint8_t hash[20], uint8_t out[0x228])
{
	const uint32_t ok = XeKeysConsolePrivateKeySign(hash, out);
	xsdk_log_write("perfil360: XeKeysConsolePrivateKeySign returned %u", (unsigned)ok);
	return ok != 0;
}

static uint64_t now_filetime(void)
{
	return ((uint64_t)time(NULL) + 11644473600ULL) * 10000000ULL;
}

static bool copy_file(const char *from, const char *to)
{
	FILE *in = fopen(from, "rb"), *out = in ? fopen(to, "wb") : NULL;
	bool ok = in && out;
	static uint8_t buffer[64 * 1024];
	size_t n;
	while (ok && (n = fread(buffer, 1, sizeof buffer, in)) > 0)
		ok = fwrite(buffer, 1, n, out) == n;
	if (in)
		fclose(in);
	if (out && fclose(out) != 0)
		ok = false;
	return ok;
}

// A copy of the whole profile package, once a run; false if it couldn't be made.
// A copy of the file at from in game:/respaldos/, named label and the time.
static bool backup_file(const char *from, const char *label)
{
	char path[200], stamp[32];
	const time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
	mkdir("game:/respaldos", 0777);
	snprintf(path, sizeof path, "game:/respaldos/%s_%s", label, stamp);
	const bool ok = copy_file(from, path);
	xsdk_log_write("perfil360: backup of %s to %s: %s", from, path, ok ? "done" : "FAILED");
	return ok;
}

static bool backup(Profile *p)
{
	if (!p->backed_up)
		p->backed_up = backup_file(p->path, p->id);
	return p->backed_up;
}

// Reads a GPD out of an open package; malloc'd, or NULL.
static uint8_t *take(Stfs *stfs, const char *name, const StfsEntry **entry)
{
	*entry = stfs_find(stfs, name);
	return *entry ? stfs_read(stfs, *entry) : NULL;
}

// Unlocks the achievements of title t whose ids are listed; how many it unlocked, or -1 on error (with a notice).
static int unlock(Profile *p, const XdbfTitle *t, const uint64_t *ids, int count)
{
	if (!backup(p)) {
		notify(RED, "No se pudo hacer el respaldo; no se cambi\xC3\xB3 nada");
		return -1;
	}
	Stfs *stfs = malloc(sizeof *stfs);
	if (!stfs || stfs_open_mode(stfs, p->path, true) != 0) {
		free(stfs);
		notify(RED, "El perfil est\xC3\xA1 en uso: cierra sesi\xC3\xB3n y vuelve a intentar");
		return -1;
	}
	int result = -1;
	uint8_t *game = NULL, *dash = NULL;
	const StfsEntry *game_entry, *dash_entry;
	char name[16];
	snprintf(name, sizeof name, "%08X.gpd", (unsigned)t->title_id);
	const int bad = stfs_verify(stfs);
	if (bad) {
		xsdk_log_write("perfil360: %s: %d hashes don't match; not writing", p->path, bad);
		notify(RED, "El paquete no pas\xC3\xB3 la revisi\xC3\xB3n (%d); no se cambi\xC3\xB3 nada", bad);
		goto done;
	}
	game = take(stfs, name, &game_entry);
	dash = take(stfs, "FFFE07D1.gpd", &dash_entry);
	if (!game || !dash) {
		notify(RED, "No se pudieron leer los GPD");
		goto done;
	}
	const uint64_t when = now_filetime();
	int unlocked = 0, score = 0, male = 0, female = 0;
	for (int i = 0; i < count; i++) {
		const int g = xdbf_unlock(game, game_entry->size, records_ns, ids[i], when);
		if (g < 0)
			continue;
		unlocked++, score += g;
		for (int j = 0; j < achievement_count; j++)
			if (achievements[j].id == ids[i])
				male += achievements[j].body == 1, female += achievements[j].body == 2;
	}
	if (!unlocked) {
		notify(MUTED, "Ya estaba desbloqueado");
		result = 0;
		goto done;
	}
	const bool counted = records_ns == XDBF_AWARDS
		? xdbf_add_awards(dash, dash_entry->size, t->title_id, (uint32_t)unlocked, (uint32_t)male, (uint32_t)female)
		: xdbf_add_progress(dash, dash_entry->size, t->title_id, (uint32_t)unlocked, (uint32_t)score);
	if (!counted)
		xsdk_log_write("perfil360: %08X has no entry in FFFE07D1.gpd; totals not updated", (unsigned)t->title_id);
	int w = stfs_write(stfs, game_entry, game, NULL);
	if (w == 0)
		w = stfs_write(stfs, dash_entry, dash, console_sign);
	const int after_bad = stfs_verify(stfs);
	xsdk_log_write("perfil360: %s: wrote %d achievements (%d G): write %d, %d bad hashes after", p->path, unlocked,
		score, w, after_bad);
	if (w == 1)
		xsdk_log_write("perfil360: the console didn't sign; the package keeps its old signature");
	if (w < 0 || after_bad) {
		notify(RED, "Error al escribir (%d); restaura el respaldo de game:/respaldos", w);
		goto done;
	}
	if (records_ns == XDBF_AWARDS)
		notify(GOLD, "%d premio%s de avatar desbloqueado%s", unlocked, unlocked == 1 ? "" : "s", unlocked == 1 ? "" : "s");
	else
		notify(GOLD, "%d logro%s desbloqueado%s  (+%d G)", unlocked, unlocked == 1 ? "" : "s",
			unlocked == 1 ? "" : "s", score);
	result = unlocked;
done:
	free(game);
	free(dash);
	stfs_close(stfs);
	free(stfs);
	return result;
}

// ---------------------------------------------------------------------------------------------------------------
// Drawing. Rectangles are the font's full block, scaled up and clipped by the scissor.

static void clip_all(void)
{
	xsdk_gpu_set_scissor(0, 0, width, height);
}

static void rect(int x, int y, int w, int h, uint32_t argb)
{
	if (w <= 0 || h <= 0)
		return;
	xsdk_gpu_set_scissor((uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h);
	char row[64] = "";
	const int cell_w = CW * 8, cell_h = CH * 8;
	const int cols = (w + cell_w - 1) / cell_w;
	for (int i = 0; i < cols && i < 21; i++)
		strcat(row, "\xE2\x96\x88");
	for (int yy = y; yy < y + h; yy += cell_h)
		xsdk_text_draw(x, yy, 8, argb, row);
	clip_all();
}

static void frame_rect(int x, int y, int w, int h, uint32_t fill, uint32_t edge)
{
	rect(x, y, w, h, edge);
	rect(x + 1, y + 1, w - 2, h - 2, fill);
}

// Text cut to at most max characters (UTF-8 aware), with "..." when it doesn't fit.
static void text(int x, int y, int scale, uint32_t argb, const char *s, int max)
{
	char out[256];
	int chars = 0;
	size_t i = 0, o = 0;
	while (s[i] && o + 4 < sizeof out) {
		const unsigned char c = (unsigned char)s[i];
		const size_t len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
		if (chars == max) {
			if (o >= 3) {
				// back up to make room for the dots
				int back = 3;
				while (back-- && o) {
					o--;
					while (o && ((unsigned char)out[o] & 0xC0) == 0x80)
						o--;
				}
			}
			memcpy(out + o, "...", 3);
			o += 3;
			break;
		}
		memcpy(out + o, s + i, len);
		o += len;
		i += len;
		chars++;
	}
	out[o] = 0;
	xsdk_text_draw(x, y, (uint32_t)scale, argb, out);
}

static void textf(int x, int y, int scale, uint32_t argb, const char *format, ...) __attribute__((format(printf, 5, 6)));
static void textf(int x, int y, int scale, uint32_t argb, const char *format, ...)
{
	char s[256];
	va_list args;
	va_start(args, format);
	vsnprintf(s, sizeof s, format, args);
	va_end(args);
	xsdk_text_draw(x, y, (uint32_t)scale, argb, s);
}

static int text_width(const char *s, int scale)
{
	uint32_t w, h;
	xsdk_text_measure(s, (uint32_t)scale, &w, &h);
	return (int)w;
}

static void progress(int x, int y, int w, int h, uint32_t done, uint32_t total, uint32_t colour)
{
	rect(x, y, w, h, BAR_BACK);
	if (total && done)
		rect(x, y, (int)((uint64_t)w * (done > total ? total : done) / total), h, colour);
}

// A vertical gradient from top to bottom colour, in bands.
static void gradient(int x, int y, int w, int h, uint32_t top, uint32_t bottom, int bands)
{
	for (int i = 0; i < bands; i++) {
		const uint32_t t = bands > 1 ? (uint32_t)i * 255 / (bands - 1) : 0;
		uint32_t c = 0xFF000000;
		for (int shift = 0; shift < 24; shift += 8) {
			const uint32_t a = top >> shift & 0xFF, b = bottom >> shift & 0xFF;
			c |= (a + (b - a) * t / 255) << shift;
		}
		rect(x, y + h * i / bands, w, h / bands + 1, c);
	}
}

static void background(void)
{
	gradient(0, 0, (int)width, (int)height, BG_TOP, BG_BOTTOM, 12);
}

// Horizon's window top: the title bar, then the ribbon with its tabs; crumb sits under them.
static const char *ribbon_tabs[4];
static int ribbon_tab = -1;

static void header(const char *crumb)
{
	rect(0, 0, (int)width, 30, TITLE_BAR);
	const char *title = "Horizon 360  -  por ZenithUzu";
	xsdk_text_draw(((int)width - text_width(title, 1)) / 2, 5, 1, TEXT, title);
	gradient(0, 30, (int)width, HEADER_H - 30, RIBBON_TOP, RIBBON_BOTTOM, 6);
	rect(0, HEADER_H - 1, (int)width, 1, PANEL_EDGE);
	// The blue button Office ribbons start with.
	rect(MARGIN - 20, 31, 110, 26, ACCENT);
	xsdk_text_draw(MARGIN - 20 + 18, 34, 1, WHITE, "Horizon");
	int x = MARGIN + 104;
	if (ribbon_tab >= 0) {
		for (int i = 0; i < 4; i++) {
			const int w = text_width(ribbon_tabs[i], 1) + 28;
			if (i == ribbon_tab)
				frame_rect(x, 31, w, 27, WHITE, PANEL_EDGE);
			xsdk_text_draw(x + 14, 34, 1, i == ribbon_tab ? TEXT : MUTED, ribbon_tabs[i]);
			x += w + 4;
		}
	}
	text(MARGIN, HEADER_H - 22, 1, MUTED, crumb, 100);
}

static void button(int *x, int y, uint32_t colour, const char *key, const char *label)
{
	xsdk_text_draw(*x, y - 4, 1, colour, "\xE2\x97\x8F"); // a filled circle
	xsdk_text_draw(*x + 3, y - 4, 1, WHITE, key);
	xsdk_text_draw(*x + CW + 8, y - 4, 1, TEXT, label);
	*x += CW + 8 + text_width(label, 1) + 28;
}

static void footer(Screen screen, Filter filter)
{
	const int y = (int)height - FOOTER_H;
	rect(0, y, (int)width, FOOTER_H, PANEL);
	rect(0, y, (int)width, 1, PANEL_EDGE);
	int x = MARGIN;
	const int ty = y + FOOTER_H / 2 - CH / 2 + 4;
	if (screen == HOME) {
		button(&x, ty, ACCENT, "A", "Abrir herramienta");
		button(&x, ty, YELLOW, "Y", "Cambiar perfil");
		button(&x, ty, BLUE, "X", "Copiar GPD");
		xsdk_text_draw(x, ty - 4, 1, MUTED, "LB/RB categor\xC3\xAD" "a   Back salir");
	} else if (screen == GAME_SAVES) {
		button(&x, ty, ACCENT, "A", "Abrir partida");
		button(&x, ty, RED, "B", "Volver");
	} else if (screen == GAME_EDIT) {
		button(&x, ty, ACCENT, "A", "Guardar");
		button(&x, ty, BLUE, "X", "M\xC3\xA1ximo");
		button(&x, ty, RED, "B", "Volver");
	} else if (screen == PROFILE_DATA) {
		button(&x, ty, ACCENT, "A", "Guardar");
		button(&x, ty, RED, "B", "Volver");
		xsdk_text_draw(x, ty - 4, 1, MUTED, "Izquierda/derecha cambian el valor");
	} else if (screen == PACKAGES) {
		button(&x, ty, ACCENT, "A", "Abrir paquete");
		button(&x, ty, RED, "B", "Volver");
		xsdk_text_draw(x, ty - 4, 1, MUTED, "LB/RB p\xC3\xA1gina");
	} else if (screen == PACKAGE) {
		button(&x, ty, BLUE, "X", "Extraer");
		button(&x, ty, YELLOW, "Y", "Reemplazar");
		button(&x, ty, RED, "B", "Volver");
		xsdk_text_draw(x, ty - 4, 1, TEXT, "START  Extraer todo");
	} else if (screen == TITLES) {
		button(&x, ty, ACCENT, "A", "Abrir juego");
		button(&x, ty, RED, "B", "Volver");
		xsdk_text_draw(x, ty - 4, 1, MUTED, "LB/RB p\xC3\xA1gina   Back salir");
	} else {
		static const char *names[] = { "Todos", "Desbloqueados", "Bloqueados" };
		button(&x, ty, ACCENT, "A", "Desbloquear");
		button(&x, ty, RED, "B", "Volver");
		button(&x, ty, YELLOW, "Y", names[filter]);
		xsdk_text_draw(x, ty - 4, 1, TEXT, "START  Todos");
		x += 12 * CW + 28;
		xsdk_text_draw(x, ty - 4, 1, MUTED, "LB/RB p\xC3\xA1gina");
	}
	if (toast_frames) {
		const int w = text_width(toast, 1) + 40;
		const int tx = (int)width - MARGIN - w, tyy = y - 56;
		frame_rect(tx, tyy, w, 40, PANEL, toast_colour);
		rect(tx, tyy, 5, 40, toast_colour);
		xsdk_text_draw(tx + 20, tyy + 10, 1, TEXT, toast);
	}
}

static void scrollbar(int x, int y, int h, int first, int visible, int count)
{
	if (count <= visible)
		return;
	rect(x, y, 6, h, BAR_BACK);
	const int bar = h * visible / count < 30 ? 30 : h * visible / count;
	const int top = y + (h - bar) * first / (count - visible);
	rect(x, top, 6, bar, MUTED);
}

// A panel with a title row; returns the y where its content starts.
static int panel(int x, int y, int w, int h, const char *title)
{
	frame_rect(x, y, w, h, PANEL, PANEL_EDGE);
	if (!title)
		return y + 16;
	xsdk_text_draw(x + 20, y + 16, 1, MUTED, title);
	rect(x + 20, y + 44, w - 40, 1, PANEL_EDGE);
	return y + 56;
}

static void profile_card(const Profile *p, int x, int y, int w, int h)
{
	int cy = panel(x, y, w, h, "User Profile");
	// An avatar tile with the profile's first letters.
	frame_rect(x + 20, cy + 4, 72, 72, BAR_BACK, ACCENT);
	textf(x + 20 + 16, cy + 20, 2, ACCENT, "%.2s", p->id + 14);
	text(x + 108, cy + 8, 1, TEXT, p->id, 22);
	textf(x + 108, cy + 34, 1, MUTED, "en %s", p->drive);
	cy += 100;
	if (!p->read) {
		xsdk_text_draw(x + 20, cy, 1, RED, "No se pudo leer");
		return;
	}
	xsdk_text_draw(x + 20, cy, 1, MUTED, "Gamerscore");
	textf(x + 20, cy + 22, 2, GOLD, "%u", (unsigned)p->score);
	textf(x + 20 + text_width("00000", 2) + 20, cy + 38, 1, MUTED, "de %u", (unsigned)p->score_max);
	cy += 74;
	progress(x + 20, cy, w - 40, 8, p->score, p->score_max, GOLD);
	cy += 30;
	xsdk_text_draw(x + 20, cy, 1, MUTED, "Logros");
	textf(x + w - 20 - text_width("0000/0000", 1), cy, 1, TEXT, "%u/%u", (unsigned)p->unlocked,
		(unsigned)p->achievements);
	cy += 26;
	progress(x + 20, cy, w - 40, 8, p->unlocked, p->achievements, ACCENT);
	cy += 30;
	xsdk_text_draw(x + 20, cy, 1, MUTED, "Juegos");
	textf(x + w - 20 - text_width("000", 1), cy, 1, TEXT, "%d", p->games);
}

static void list_row(int x, int y, int w, bool selected, int index)
{
	if (selected) {
		frame_rect(x, y, w, ROW_H - 4, SELECT, SELECT_EDGE);
		rect(x, y, 5, ROW_H - 4, SELECT_EDGE);
	} else if (index % 2) {
		rect(x, y, w, ROW_H - 4, ROW_ALT);
	}
}

static int visible_rows(int list_h)
{
	return list_h / ROW_H;
}

// Horizon's start page: its tools in four categories, as horizon-v2's Handles/FormConfig.cs lists them.
// Horizon's tabs and the form types each holds (FormConfig's Game_Modder 3, Profile_Modder 1, GPD_Modder 2,
// Tool 0, Misc 4).
static const char *const tabs[] = { "Game Modders", "Profile Mods", "Tools", "Miscellaneous" };
static const uint8_t tab_types[4][2] = { { 3, 3 }, { 1, 2 }, { 0, 0 }, { 4, 4 } };
enum { TABS = 4, TILE_W = 242, TILE_H = 86, TILE_GAP_X = 18, TILE_GAP_Y = 40, TILE_COLS = 3 };

static bool form_ready(const HorizonForm *f)
{
	return !strcmp(f->id, "AchievementUnlocker") || !strcmp(f->id, "AvatarAwardUnlocker") ||
		!strcmp(f->id, "PackageManager") || !strcmp(f->id, "FATX") || !strcmp(f->id, "ProfileDataEditor") ||
		game_editor(f->id) != NULL;
}

// The forms of tab, in order; their count.
static int tab_forms(int tab, const HorizonForm **out)
{
	int n = 0;
	for (size_t i = 0; i < HORIZON_FORM_COUNT; i++)
		if (horizon_forms[i].type == tab_types[tab][0] || horizon_forms[i].type == tab_types[tab][1])
			out[n++] = &horizon_forms[i];
	return n;
}

static void draw_home(int profile, int tab, int selected, int first_row)
{
	for (int i = 0; i < TABS; i++)
		ribbon_tabs[i] = tabs[i];
	ribbon_tab = tab;
	header(profile_count ? profiles[profile].id : "Sin perfiles");
	ribbon_tab = -1;
	const int top = HEADER_H + GAP, h = (int)height - FOOTER_H - GAP - top;
	if (profile_count)
		profile_card(&profiles[profile], MARGIN, top, SIDE_W, h);
	else
		panel(MARGIN, top, SIDE_W, h, "User Profile");
	const int lx = MARGIN + SIDE_W + GAP, lw = (int)width - MARGIN - lx;
	frame_rect(lx, top, lw, h, PANEL, PANEL_EDGE);
	const HorizonForm *forms[HORIZON_FORM_COUNT];
	const int count = tab_forms(tab, forms);
	const int gx = lx + (lw - (TILE_COLS * TILE_W + (TILE_COLS - 1) * TILE_GAP_X)) / 2, gy = top + 20;
	const int rows = (h - 30) / (TILE_H + TILE_GAP_Y);
	for (int i = first_row * TILE_COLS; i < count && i < (first_row + rows) * TILE_COLS; i++) {
		const int col = i % TILE_COLS, row = i / TILE_COLS - first_row;
		const int x = gx + col * (TILE_W + TILE_GAP_X), y = gy + row * (TILE_H + TILE_GAP_Y);
		const bool ready = form_ready(forms[i]);
		if (i == selected)
			rect(x - 4, y - 4, TILE_W + 8, TILE_H + 8, ready ? SELECT_EDGE : MUTED);
		img_draw(forms[i]->image, x, y, TILE_W, TILE_H, ready ? 0xFFFFFFFF : 0xFF5A5A5A);
		clip_all();
		text(x, y + TILE_H + 8, 1, i == selected ? TEXT : (ready ? MUTED : FAINT), forms[i]->name, 24);
		if (!ready && i == selected)
			xsdk_text_draw(x + TILE_W - 11 * CW, y + TILE_H + 8, 1, YELLOW, "Pr\xC3\xB3ximamente");
	}
	const int total_rows = (count + TILE_COLS - 1) / TILE_COLS;
	scrollbar(lx + lw - 14, gy, h - 40, first_row, rows, total_rows);
}

static void draw_titles(const Profile *p, int selected, int first)
{
	char crumb[80];
	snprintf(crumb, sizeof crumb, "%s  >  %s", records_ns == XDBF_AWARDS ? "Avatar Award Unlocker" : "Achievement Unlocker", p->id);
	header(crumb);
	const int top = HEADER_H + GAP, h = (int)height - FOOTER_H - GAP - top;
	const int lx = MARGIN + SIDE_W + GAP, lw = (int)width - MARGIN - lx;
	profile_card(p, MARGIN, top, SIDE_W, h);
	char title[48];
	snprintf(title, sizeof title, "JUEGOS (%d)", title_count);
	int y = panel(lx, top, lw, h, title);
	const int rows = visible_rows(top + h - 16 - y);
	for (int i = first; i < title_count && i < first + rows; i++, y += ROW_H) {
		const XdbfTitle *t = &titles[i];
		list_row(lx + 12, y, lw - 40, i == selected, i);
		const uint32_t c = i == selected ? TEXT : MUTED;
		text(lx + 32, y + 4, 1, c, t->name[0] ? t->name : "(sin nombre)", 38);
		textf(lx + 32, y + 22, 1, FAINT, "%08X", (unsigned)t->title_id);
		const int bx = lx + lw - 60 - 300;
		const bool awards = records_ns == XDBF_AWARDS;
		const uint32_t done = awards ? t->awards_earned : t->unlocked, all = awards ? t->awards : t->achievements;
		progress(bx, y + 26, 150, 6, done, all, done == all && all ? GOLD : ACCENT);
		textf(bx, y + 4, 1, c, "%u/%u%s", (unsigned)done, (unsigned)all, awards ? " premios" : "");
		if (!awards) {
			textf(bx + 170, y + 10, 1, GOLD, "%4u", (unsigned)t->gamerscore_unlocked);
			textf(bx + 170 + 4 * CW, y + 10, 1, FAINT, "/%u G", (unsigned)t->gamerscore);
		}
	}
	scrollbar(lx + lw - 18, top + 56, h - 72, first, rows, title_count);
}

static void format_time(uint64_t filetime, char *out, size_t size)
{
	if (!filetime) {
		snprintf(out, size, "sin fecha");
		return;
	}
	const time_t t = (time_t)(filetime / 10000000ULL - 11644473600ULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(out, size, "%d/%m/%Y %H:%M", &tm);
}

// Wraps s into lines of at most cols characters at spaces; draws up to max_lines.
static void paragraph(int x, int y, uint32_t colour, const char *s, int cols, int max_lines)
{
	char line[256];
	int line_no = 0;
	while (*s && line_no < max_lines) {
		int len = 0, chars = 0, cut = -1;
		while (s[len] && chars < cols) {
			if (s[len] == ' ')
				cut = len;
			const unsigned char c = (unsigned char)s[len];
			len += c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
			chars++;
		}
		if (s[len] && cut > 0)
			len = cut;
		snprintf(line, sizeof line, "%.*s", len, s);
		xsdk_text_draw(x, y + line_no * (CH + 4), 1, colour, line);
		s += len;
		while (*s == ' ')
			s++;
		line_no++;
	}
}

static void draw_achievements(const Profile *p, const XdbfTitle *t, int selected, int first, Filter filter)
{
	char crumb[120];
	snprintf(crumb, sizeof crumb, "%s  >  %s", p->id, t->name);
	header(crumb);
	const int top = HEADER_H + GAP, h = (int)height - FOOTER_H - GAP - top;
	const int lw = (int)width - 2 * MARGIN - SIDE_W - GAP, lx = MARGIN;
	const int dx = lx + lw + GAP;
	char title[64];
	snprintf(title, sizeof title, "%s  %d de %d", records_ns == XDBF_AWARDS ? "PREMIOS DE AVATAR" : "LOGROS", shown_count, achievement_count);
	int y = panel(lx, top, lw, h, title);
	const int rows = visible_rows(top + h - 16 - y);
	if (!shown_count)
		xsdk_text_draw(lx + 20, y + 10, 1, MUTED, filter == SHOW_ALL ? "Este juego no tiene logros guardados."
			: "Ning\xC3\xBAn logro con este filtro.");
	for (int i = first; i < shown_count && i < first + rows; i++, y += ROW_H) {
		const XdbfAchievement *a = &achievements[shown[i]];
		const bool got = a->flags & XDBF_UNLOCKED;
		list_row(lx + 12, y, lw - 40, i == selected, i);
		// Status tile: a check when unlocked, a lock square when not.
		frame_rect(lx + 28, y + 6, 28, 28, got ? ACCENT : BAR_BACK, got ? SELECT_EDGE : FAINT);
		xsdk_text_draw(lx + 37, y + 10, 1, got ? WHITE : FAINT, got ? "\xE2\x96\xA0" : "\xC2\xB7");
		text(lx + 72, y + 10, 1, got ? TEXT : (i == selected ? TEXT : MUTED), a->name[0] ? a->name : "(secreto)", 40);
		if (records_ns == XDBF_AWARDS)
			xsdk_text_draw(lx + lw - 60 - 8 * CW, y + 10, 1, got ? GOLD : FAINT,
				a->body == 1 ? "Hombre" : a->body == 2 ? "Mujer" : "Ambos");
		else
			textf(lx + lw - 60 - 6 * CW, y + 10, 1, got ? GOLD : FAINT, "%4d G", (int)a->gamerscore);
	}
	scrollbar(lx + lw - 18, top + 56, h - 72, first, rows, shown_count);

	// The detail panel for the selected achievement.
	int cy = panel(dx, top, SIDE_W, h, "DETALLE");
	if (!shown_count)
		return;
	const XdbfAchievement *a = &achievements[shown[selected]];
	const bool got = a->flags & XDBF_UNLOCKED;
	const int cols = (SIDE_W - 40) / CW;
	frame_rect(dx + 20, cy, SIDE_W - 40, 34, got ? SELECT : BAR_BACK, got ? SELECT_EDGE : FAINT);
	xsdk_text_draw(dx + 34, cy + 7, 1, got ? TEXT : MUTED, got ? "DESBLOQUEADO" : "BLOQUEADO");
	textf(dx + SIDE_W - 34 - 6 * CW, cy + 7, 1, GOLD, "%4d G", (int)a->gamerscore);
	cy += 52;
	paragraph(dx + 20, cy, TEXT, a->name[0] ? a->name : "(secreto)", cols, 3);
	cy += 3 * (CH + 4) + 8;
	rect(dx + 20, cy, SIDE_W - 40, 1, PANEL_EDGE);
	cy += 14;
	const char *desc = got && a->unlocked_text[0] ? a->unlocked_text : a->locked_text;
	paragraph(dx + 20, cy, MUTED, desc[0] ? desc : "Sin descripci\xC3\xB3n.", cols, 8);
	cy = top + h - 110;
	rect(dx + 20, cy, SIDE_W - 40, 1, PANEL_EDGE);
	char when[40];
	format_time(a->unlock_time, when, sizeof when);
	xsdk_text_draw(dx + 20, cy + 14, 1, FAINT, "Desbloqueado el");
	xsdk_text_draw(dx + 20, cy + 38, 1, got ? TEXT : FAINT, got ? when : "-");
	textf(dx + 20, cy + 64, 1, FAINT, "ID %u   %s", (unsigned)a->id,
		got ? ((a->flags & XDBF_UNLOCKED_ONLINE) ? "en l\xC3\xADnea" : "sin conexi\xC3\xB3n") : "");
}

static void draw_confirm(const XdbfTitle *t, bool all, const XdbfAchievement *a)
{
	rect(0, 0, (int)width, (int)height, 0xC0000000);
	const int w = 640, h = 230, x = ((int)width - w) / 2, y = ((int)height - h) / 2;
	frame_rect(x, y, w, h, PANEL, GOLD);
	rect(x, y, w, 6, GOLD);
	xsdk_text_draw(x + 30, y + 30, 2, TEXT, all ? "Desbloquear todos" : "Desbloquear logro");
	if (all)
		text(x + 30, y + 90, 1, MUTED, t->name, 58);
	else
		text(x + 30, y + 90, 1, MUTED, a->name, 58);
	xsdk_text_draw(x + 30, y + 120, 1, FAINT, "Se hace un respaldo del perfil antes del primer cambio.");
	int bx = x + 30;
	button(&bx, y + h - 50, ACCENT, "A", "S\xC3\xAD, desbloquear");
	button(&bx, y + h - 50, RED, "B", "Cancelar");
}


// ---------------------------------------------------------------------------------------------------------------
// Package Manager: every STFS package in Content on the hard disk and USB, the files inside, extracted to
// game:/extraido/ and replaced from game:/inyectar/ (same size), rehashed and signed as the unlocker does.

enum { MAX_PACKAGES = 400, MAX_NAMES = 400 };

typedef struct {
	char path[200];
	char file[48];
	char drive[8];
	char owner[17];
	char name[64];
	uint32_t title_id, type;
} Package;

static Package packages[MAX_PACKAGES];
static int package_count;
static Stfs *open_package; // the package PACKAGE shows, kept open read-only
static int open_index;
static struct { uint32_t id; char name[48]; } names[MAX_NAMES];
static int name_count;

static const char *type_name(uint32_t type)
{
	switch (type) {
	case 0x00000001: return "Partida guardada";
	case 0x00000002: return "Contenido descargable";
	case 0x00000003: return "Contenido del editor";
	case 0x00001000: return "T\xC3\xADtulo de Xbox 360";
	case 0x00004000: return "Juego instalado";
	case 0x00007000: return "Juego bajo demanda";
	case 0x00009000: return "Art\xC3\xAD" "culo de avatar";
	case 0x00010000: return "Perfil";
	case 0x00020000: return "Imagen de jugador";
	case 0x00030000: return "Tema";
	case 0x00040000: return "Archivo de cach\xC3\xA9";
	case 0x00080000: return "Demo";
	case 0x000B0000: return "Actualizaci\xC3\xB3n";
	case 0x000D0000: return "Juego Arcade";
	default: return "Otro";
	}
}

// A title's name from any profile's played list, or "".
static const char *title_name(uint32_t id)
{
	for (int i = 0; i < name_count; i++)
		if (names[i].id == id)
			return names[i].name;
	return "";
}

static void collect_names(void)
{
	name_count = 0;
	for (int p = 0; p < profile_count; p++) {
		if (!load_titles(&profiles[p]))
			continue;
		for (int i = 0; i < title_count && name_count < MAX_NAMES; i++) {
			if (*title_name(titles[i].title_id))
				continue;
			names[name_count].id = titles[i].title_id;
			snprintf(names[name_count].name, sizeof names[name_count].name, "%s", titles[i].name);
			name_count++;
		}
	}
}

static void scan_drive(const char *drive)
{
	char root[64];
	snprintf(root, sizeof root, "%s/Content", drive);
	DIR *owners = opendir(root);
	if (!owners)
		return;
	struct dirent *o;
	while ((o = readdir(owners)) && package_count < MAX_PACKAGES) {
		if (o->d_name[0] == '.' || strlen(o->d_name) != 16)
			continue;
		char owner_path[128];
		snprintf(owner_path, sizeof owner_path, "%s/%s", root, o->d_name);
		DIR *ts = opendir(owner_path);
		struct dirent *t;
		while (ts && (t = readdir(ts)) && package_count < MAX_PACKAGES) {
			if (t->d_name[0] == '.' || strlen(t->d_name) != 8)
				continue;
			char title_path[160];
			snprintf(title_path, sizeof title_path, "%s/%s", owner_path, t->d_name);
			DIR *types = opendir(title_path);
			struct dirent *ty;
			while (types && (ty = readdir(types)) && package_count < MAX_PACKAGES) {
				if (ty->d_name[0] == '.' || strlen(ty->d_name) != 8)
					continue;
				char type_path[180];
				snprintf(type_path, sizeof type_path, "%s/%s", title_path, ty->d_name);
				DIR *files = opendir(type_path);
				struct dirent *f;
				while (files && (f = readdir(files)) && package_count < MAX_PACKAGES) {
					if (f->d_name[0] == '.')
						continue;
					Package *k = &packages[package_count];
					snprintf(k->path, sizeof k->path, "%s/%s", type_path, f->d_name);
					Stfs *stfs = malloc(sizeof *stfs);
					if (!stfs || stfs_open(stfs, k->path) != 0) {
						free(stfs);
						continue; // SVOD games, in-use profiles and anything else that isn't readable STFS
					}
					snprintf(k->file, sizeof k->file, "%.47s", f->d_name);
					snprintf(k->drive, sizeof k->drive, "%s", drive);
					snprintf(k->owner, sizeof k->owner, "%.16s", o->d_name);
					snprintf(k->name, sizeof k->name, "%s", stfs->display_name);
					k->title_id = stfs->title_id;
					k->type = stfs->content_type;
					stfs_close(stfs);
					free(stfs);
					package_count++;
				}
				if (files)
					closedir(files);
			}
			if (types)
				closedir(types);
		}
		if (ts)
			closedir(ts);
	}
	closedir(owners);
}

static void scan_packages(void)
{
	package_count = 0;
	collect_names();
	scan_drive("hdd:");
	scan_drive("usb:");
	xsdk_log_write("perfil360: %d packages", package_count);
}

static bool open_pkg(int index)
{
	if (open_package) {
		stfs_close(open_package);
		free(open_package);
	}
	open_package = malloc(sizeof *open_package);
	if (!open_package || stfs_open(open_package, packages[index].path) != 0) {
		free(open_package);
		open_package = NULL;
		return false;
	}
	open_index = index;
	return true;
}

// The entry's path inside the package, folders joined with '/'.
static void entry_path(const Stfs *stfs, const StfsEntry *e, char *out, size_t size)
{
	char parts[8][0x29];
	int n = 0;
	for (const StfsEntry *x = e; x && n < 8;) {
		snprintf(parts[n++], sizeof parts[0], "%s", x->name);
		x = x->parent >= 0 && (uint32_t)x->parent < stfs->entry_count ? &stfs->entries[x->parent] : NULL;
	}
	out[0] = 0;
	for (int i = n - 1; i >= 0; i--) {
		strncat(out, parts[i], size - strlen(out) - 1);
		if (i)
			strncat(out, "/", size - strlen(out) - 1);
	}
}

static bool extract(const Package *k, const StfsEntry *e, int *copied)
{
	char inner[200], out[320], folder[260];
	entry_path(open_package, e, inner, sizeof inner);
	snprintf(folder, sizeof folder, "game:/extraido/%s", k->file);
	mkdir("game:/extraido", 0777);
	mkdir(folder, 0777);
	// Make the package's own folders on the way.
	for (char *slash = strchr(inner, '/'); slash; slash = strchr(slash + 1, '/')) {
		*slash = 0;
		snprintf(out, sizeof out, "%s/%s", folder, inner);
		mkdir(out, 0777);
		*slash = '/';
	}
	snprintf(out, sizeof out, "%s/%s", folder, inner);
	uint8_t *data = stfs_read(open_package, e);
	FILE *f = data ? fopen(out, "wb") : NULL;
	const bool ok = f && fwrite(data, 1, e->size, f) == e->size;
	if (f)
		fclose(f);
	free(data);
	*copied += ok;
	return ok;
}

// Replaces e with game:/inyectar/<its name>, which must be the same size.
static void inject(const Package *k, const StfsEntry *e)
{
	char from[200];
	snprintf(from, sizeof from, "game:/inyectar/%s", e->name);
	FILE *f = fopen(from, "rb");
	if (!f) {
		notify(RED, "Pon el archivo nuevo en inyectar/%s", e->name);
		return;
	}
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *data = size == (long)e->size ? malloc((size_t)size + 1) : NULL;
	const bool read = data && fread(data, 1, (size_t)size, f) == (size_t)size;
	fclose(f);
	if (!read) {
		free(data);
		notify(RED, "Debe medir lo mismo: %u bytes (el nuevo mide %ld)", (unsigned)e->size, size);
		return;
	}
	const uint32_t index = (uint32_t)(e - open_package->entries);
	if (!backup_file(k->path, k->file)) {
		free(data);
		notify(RED, "No se pudo hacer el respaldo; no se cambi\xC3\xB3 nada");
		return;
	}
	Stfs *w = malloc(sizeof *w);
	int result = -100, bad = -1;
	if (w && stfs_open_mode(w, k->path, true) == 0) {
		bad = stfs_verify(w);
		if (!bad && index < w->entry_count)
			result = stfs_write(w, &w->entries[index], data, console_sign);
		stfs_close(w);
	}
	free(w);
	free(data);
	xsdk_log_write("perfil360: inject %s into %s: verify %d, write %d", from, k->path, bad, result);
	if (bad)
		notify(RED, bad < 0 ? "El paquete est\xC3\xA1 en uso" : "El paquete no pas\xC3\xB3 la revisi\xC3\xB3n; no se cambi\xC3\xB3 nada");
	else if (result < 0)
		notify(RED, "Error al escribir (%d); restaura el respaldo", result);
	else
		notify(GREEN, "%s reemplazado y rehasheado", e->name);
	open_pkg(open_index);
}

static void draw_packages(int selected, int first)
{
	header("Package Manager  >  Contenido del disco duro y USB");
	const int top = HEADER_H + GAP, h = (int)height - FOOTER_H - GAP - top;
	const int lx = MARGIN, lw = (int)width - 2 * MARGIN;
	char title[48];
	snprintf(title, sizeof title, "PAQUETES (%d)", package_count);
	int y = panel(lx, top, lw, h, title);
	const int rows = visible_rows(top + h - 16 - y);
	if (!package_count)
		xsdk_text_draw(lx + 20, y + 10, 1, MUTED, "No se encontraron paquetes.");
	for (int i = first; i < package_count && i < first + rows; i++, y += ROW_H) {
		const Package *k = &packages[i];
		list_row(lx + 12, y, lw - 40, i == selected, i);
		const uint32_t c = i == selected ? TEXT : MUTED;
		text(lx + 32, y + 4, 1, c, k->name[0] ? k->name : k->file, 40);
		const char *game = title_name(k->title_id);
		textf(lx + 32, y + 22, 1, FAINT, "%08X  %.36s", (unsigned)k->title_id, game);
		text(lx + 480, y + 10, 1, c, type_name(k->type), 24);
		textf(lx + 760, y + 10, 1, FAINT, "%s  %s", k->drive, k->owner);
	}
	scrollbar(lx + lw - 18, top + 56, h - 72, first, rows, package_count);
}

static void draw_package(int selected, int first)
{
	const Package *k = &packages[open_index];
	char crumb[120];
	snprintf(crumb, sizeof crumb, "Package Manager  >  %s", k->name[0] ? k->name : k->file);
	header(crumb);
	const int top = HEADER_H + GAP, h = (int)height - FOOTER_H - GAP - top;
	int cy = panel(MARGIN, top, SIDE_W, h, "Package Info");
	const int cols = (SIDE_W - 40) / CW;
	static const char *labels[] = { "Nombre", "Juego", "Title ID", "Tipo", "Perfil due\xC3\xB1o", "Archivo", "Unidad" };
	char values[7][80];
	snprintf(values[0], 80, "%s", k->name);
	snprintf(values[1], 80, "%s", title_name(k->title_id));
	snprintf(values[2], 80, "%08X", (unsigned)k->title_id);
	snprintf(values[3], 80, "%s", type_name(k->type));
	snprintf(values[4], 80, "%s", k->owner);
	snprintf(values[5], 80, "%s", k->file);
	snprintf(values[6], 80, "%s", k->drive);
	for (int i = 0; i < 7; i++, cy += 52) {
		xsdk_text_draw(MARGIN + 20, cy, 1, FAINT, labels[i]);
		text(MARGIN + 20, cy + 22, 1, TEXT, values[i][0] ? values[i] : "-", cols);
	}
	const int lx = MARGIN + SIDE_W + GAP, lw = (int)width - MARGIN - lx;
	char title[48];
	snprintf(title, sizeof title, "ARCHIVOS (%u)", (unsigned)open_package->entry_count);
	int y = panel(lx, top, lw, h, title);
	const int rows = visible_rows(top + h - 16 - y);
	for (int i = first; i < (int)open_package->entry_count && i < first + rows; i++, y += ROW_H) {
		const StfsEntry *e = &open_package->entries[i];
		list_row(lx + 12, y, lw - 40, i == selected, i);
		char path[200];
		entry_path(open_package, e, path, sizeof path);
		text(lx + 32, y + 10, 1, i == selected ? TEXT : MUTED, path, 48);
		if (e->directory)
			xsdk_text_draw(lx + lw - 60 - 8 * CW, y + 10, 1, FAINT, "carpeta");
		else
			textf(lx + lw - 60 - 12 * CW, y + 10, 1, FAINT, "%10u B", (unsigned)e->size);
	}
	scrollbar(lx + lw - 18, top + 56, h - 72, first, rows, (int)open_package->entry_count);
}


// ---------------------------------------------------------------------------------------------------------------
// Profile Data Editor: the gamercard settings horizon-v2's ProfileDataEditor reads, in the dashboard's GPD. The
// numbers are edited in place; the texts are shown.

typedef enum { FIELD_TEXT, FIELD_INT, FIELD_FLOAT } FieldKind;
typedef struct {
	const char *label;
	uint32_t id;
	FieldKind kind;
	int min, max, step;
	bool exists, changed;
	int32_t number;
	float real;
	char text[200];
} Field;

static Field fields[] = {
	{ "Lema", 0x402C0011, FIELD_TEXT, 0, 0, 0, false, false, 0, 0, "" },
	{ "Nombre", 0x41040040, FIELD_TEXT, 0, 0, 0, false, false, 0, 0, "" },
	{ "Ubicaci\xC3\xB3n", 0x40520041, FIELD_TEXT, 0, 0, 0, false, false, 0, 0, "" },
	{ "Biograf\xC3\xAD" "a", 0x43E80043, FIELD_TEXT, 0, 0, 0, false, false, 0, 0, "" },
	{ "Zona", 0x10040004, FIELD_INT, 0, 4, 1, false, false, 0, 0, "" },
	{ "Reputaci\xC3\xB3n", 0x5004000B, FIELD_FLOAT, 0, 100, 5, false, false, 0, 0, "" },
	{ "Corona (a\xC3\xB1os de Live)", 0x10040047, FIELD_INT, 0, 20, 1, false, false, 0, 0, "" },
};
enum { FIELD_COUNT = sizeof fields / sizeof fields[0] };
static const char *const zones[] = { "Ninguna", "Recreativa", "Pro", "Familiar", "Underground" };

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v; }

static bool load_profile_data(const Profile *p)
{
	size_t size = 0;
	uint8_t *dash = read_gpd(p->path, "FFFE07D1.gpd", &size);
	if (!dash)
		return false;
	for (int i = 0; i < FIELD_COUNT; i++) {
		Field *f = &fields[i];
		size_t length;
		const uint8_t *r = xdbf_setting(dash, size, f->id, &length);
		f->exists = r != NULL, f->changed = false, f->text[0] = 0;
		if (!r)
			continue;
		if (f->kind == FIELD_INT) {
			f->number = (int32_t)rd32(r + 0x10);
		} else if (f->kind == FIELD_FLOAT) {
			const uint32_t bits = rd32(r + 0x10);
			memcpy(&f->real, &bits, 4);
		} else {
			// A string: its byte count at 0x10, then UTF-16BE from 0x18.
			const uint32_t bytes = rd32(r + 0x10);
			size_t o = 0;
			for (size_t at = 0x18; at + 1 < length && at < 0x18 + bytes && o + 4 < sizeof f->text; at += 2) {
				const uint32_t c = (uint32_t)r[at] << 8 | r[at + 1];
				if (!c)
					break;
				if (c < 0x80)
					f->text[o++] = (char)c;
				else if (c < 0x800)
					f->text[o++] = (char)(0xC0 | c >> 6), f->text[o++] = (char)(0x80 | (c & 0x3F));
				else
					f->text[o++] = (char)(0xE0 | c >> 12), f->text[o++] = (char)(0x80 | (c >> 6 & 0x3F)),
					f->text[o++] = (char)(0x80 | (c & 0x3F));
			}
			f->text[o] = 0;
		}
	}
	free(dash);
	return true;
}

// Writes the changed numbers into the profile, as unlock() writes achievements: backup, check, write, check.
static void save_profile_data(Profile *p)
{
	if (!backup(p)) {
		notify(RED, "No se pudo hacer el respaldo; no se cambi\xC3\xB3 nada");
		return;
	}
	Stfs *stfs = malloc(sizeof *stfs);
	if (!stfs || stfs_open_mode(stfs, p->path, true) != 0) {
		free(stfs);
		notify(RED, "El perfil est\xC3\xA1 en uso: cierra sesi\xC3\xB3n y vuelve a intentar");
		return;
	}
	const StfsEntry *entry;
	uint8_t *dash = NULL;
	int w = -100;
	const int bad = stfs_verify(stfs);
	if (!bad && (dash = take(stfs, "FFFE07D1.gpd", &entry))) {
		for (int i = 0; i < FIELD_COUNT; i++) {
			const Field *f = &fields[i];
			size_t length;
			uint8_t *r = f->changed ? xdbf_setting(dash, entry->size, f->id, &length) : NULL;
			if (!r)
				continue;
			if (f->kind == FIELD_INT)
				wr32(r + 0x10, (uint32_t)f->number);
			else if (f->kind == FIELD_FLOAT) {
				uint32_t bits;
				memcpy(&bits, &f->real, 4);
				wr32(r + 0x10, bits);
			}
		}
		w = stfs_write(stfs, entry, dash, console_sign);
	}
	const int after = stfs_verify(stfs);
	xsdk_log_write("perfil360: profile data of %s: verify %d, write %d, %d bad after", p->path, bad, w, after);
	free(dash);
	stfs_close(stfs);
	free(stfs);
	if (bad)
		notify(RED, "El perfil no pas\xC3\xB3 la revisi\xC3\xB3n; no se cambi\xC3\xB3 nada");
	else if (w < 0 || after)
		notify(RED, "Error al escribir (%d); restaura el respaldo", w);
	else {
		notify(GREEN, "Datos del perfil guardados");
		for (int i = 0; i < FIELD_COUNT; i++)
			fields[i].changed = false;
	}
}

static void draw_profile_data(const Profile *p, int selected)
{
	char crumb[80];
	snprintf(crumb, sizeof crumb, "Profile Data Editor  >  %s", p->id);
	header(crumb);
	const int top = HEADER_H + GAP, h = (int)height - FOOTER_H - GAP - top;
	profile_card(p, MARGIN, top, SIDE_W, h);
	const int lx = MARGIN + SIDE_W + GAP, lw = (int)width - MARGIN - lx;
	int y = panel(lx, top, lw, h, "Profile Data");
	for (int i = 0; i < FIELD_COUNT; i++, y += 62) {
		const Field *f = &fields[i];
		const bool sel = i == selected;
		if (sel)
			frame_rect(lx + 12, y - 4, lw - 24, 58, SELECT, SELECT_EDGE);
		textf(lx + 28, y, 1, MUTED, "%s%s", f->label, f->changed ? "  *" : "");
		char value[220];
		if (!f->exists)
			snprintf(value, sizeof value, "(no est\xC3\xA1 en este perfil)");
		else if (f->kind == FIELD_TEXT)
			snprintf(value, sizeof value, "%s", f->text[0] ? f->text : "(vac\xC3\xAD" "o)");
		else if (f->id == 0x10040004)
			snprintf(value, sizeof value, "%s%s%s", sel ? "<  " : "", f->number >= 0 && f->number <= 4 ? zones[f->number] : "?",
				sel ? "  >" : "");
		else if (f->kind == FIELD_INT)
			snprintf(value, sizeof value, "%s%d%s", sel ? "<  " : "", (int)f->number, sel ? "  >" : "");
		else
			snprintf(value, sizeof value, "%s%.0f%s", sel ? "<  " : "", (double)f->real, sel ? "  >" : "");
		text(lx + 28, y + 24, 1, f->exists ? TEXT : FAINT, value, (lw - 60) / CW);
	}
	xsdk_text_draw(lx + 28, top + h - 40, 1, FAINT, "Los textos solo se muestran; los n\xC3\xBAmeros se cambian con izquierda/derecha.");
}


// ---------------------------------------------------------------------------------------------------------------
// Game editors: the save packages of one game, then its values, written back as the Package Manager does.

static const GameEditor *editor;
static const char *editor_name;
static int saves[MAX_PACKAGES], save_count, save_index;
static GameValue values[GAME_MAX_VALUES];
static int value_count;

static void find_saves(void)
{
	scan_packages();
	save_count = 0;
	for (int i = 0; i < package_count; i++)
		if (packages[i].title_id == editor->title_id && packages[i].type == 0x00000001)
			saves[save_count++] = i;
}

// The save's first file, as horizon-v2's OpenStfsFile(0) takes; malloc'd, or NULL.
static uint8_t *save_data(Stfs *stfs, const StfsEntry **entry)
{
	for (uint32_t i = 0; i < stfs->entry_count; i++)
		if (!stfs->entries[i].directory) {
			*entry = &stfs->entries[i];
			return stfs_read(stfs, *entry);
		}
	return NULL;
}

static bool load_save(int index)
{
	Stfs *stfs = malloc(sizeof *stfs);
	if (!stfs || stfs_open(stfs, packages[index].path) != 0) {
		free(stfs);
		notify(RED, "No se pudo abrir la partida");
		return false;
	}
	const StfsEntry *entry;
	uint8_t *data = save_data(stfs, &entry);
	const char *reason = "No se pudo leer la partida";
	const bool ok = data && editor->load(data, entry->size, values, &value_count, &reason);
	xsdk_log_write("perfil360: %s: load %s: %s", editor_name, packages[index].path, ok ? "ok" : reason);
	free(data);
	stfs_close(stfs);
	free(stfs);
	if (!ok)
		notify(RED, "%s", reason);
	else
		save_index = index;
	return ok;
}

static void store_save(void)
{
	const Package *k = &packages[save_index];
	if (!backup_file(k->path, k->file)) {
		notify(RED, "No se pudo hacer el respaldo; no se cambi\xC3\xB3 nada");
		return;
	}
	Stfs *stfs = malloc(sizeof *stfs);
	int bad = -1, w = -100;
	if (stfs && stfs_open_mode(stfs, k->path, true) == 0) {
		bad = stfs_verify(stfs);
		const StfsEntry *entry;
		uint8_t *data = bad ? NULL : save_data(stfs, &entry);
		if (data) {
			game_store(data, entry->size, values, value_count);
			w = stfs_write(stfs, entry, data, console_sign);
		}
		free(data);
		stfs_close(stfs);
	}
	free(stfs);
	xsdk_log_write("perfil360: %s: save %s: verify %d, write %d", editor_name, k->path, bad, w);
	if (bad)
		notify(RED, bad < 0 ? "La partida est\xC3\xA1 en uso" : "La partida no pas\xC3\xB3 la revisi\xC3\xB3n; no se cambi\xC3\xB3 nada");
	else if (w < 0)
		notify(RED, "Error al escribir (%d); restaura el respaldo", w);
	else
		notify(GREEN, "Partida guardada");
}

static void draw_game_saves(int selected, int first)
{
	char crumb[96];
	snprintf(crumb, sizeof crumb, "%s  >  Partidas", editor_name);
	header(crumb);
	const int top = HEADER_H + GAP, h = (int)height - FOOTER_H - GAP - top;
	const int lx = MARGIN, lw = (int)width - 2 * MARGIN;
	char title[48];
	snprintf(title, sizeof title, "PARTIDAS (%d)", save_count);
	int y = panel(lx, top, lw, h, title);
	const int rows = visible_rows(top + h - 16 - y);
	if (!save_count)
		xsdk_text_draw(lx + 20, y + 10, 1, MUTED, "No hay partidas de este juego en el disco duro ni en USB.");
	for (int i = first; i < save_count && i < first + rows; i++, y += ROW_H) {
		const Package *k = &packages[saves[i]];
		list_row(lx + 12, y, lw - 40, i == selected, i);
		text(lx + 32, y + 10, 1, i == selected ? TEXT : MUTED, k->name[0] ? k->name : k->file, 50);
		textf(lx + 600, y + 10, 1, FAINT, "%s  %s", k->drive, k->owner);
	}
	scrollbar(lx + lw - 18, top + 56, h - 72, first, rows, save_count);
}

static void draw_game_edit(int selected)
{
	const Package *k = &packages[save_index];
	char crumb[160];
	snprintf(crumb, sizeof crumb, "%s  >  %s", editor_name, k->name[0] ? k->name : k->file);
	header(crumb);
	const int top = HEADER_H + GAP, h = (int)height - FOOTER_H - GAP - top;
	int y = panel(MARGIN, top, (int)width - 2 * MARGIN, h, editor_name);
	for (int i = 0; i < value_count; i++, y += 70) {
		const GameValue *v = &values[i];
		if (i == selected)
			frame_rect(MARGIN + 12, y - 4, (int)width - 2 * MARGIN - 24, 64, SELECT, SELECT_EDGE);
		xsdk_text_draw(MARGIN + 28, y, 1, MUTED, v->label);
		textf(MARGIN + 28, y + 26, 2, TEXT, "%s%lld%s", i == selected ? "<  " : "", (long long)v->value,
			i == selected ? "  >" : "");
	}
	xsdk_text_draw(MARGIN + 28, top + h - 40, 1, FAINT, "Izquierda/derecha cambian el valor; LT/RT de 100 en 100 veces m\xC3\xA1s; X pone el m\xC3\xA1ximo.");
}

// ---------------------------------------------------------------------------------------------------------------
// Input and the main loop.

// Buttons pressed this frame, with up/down repeating while held (d-pad or left stick).
static uint16_t read_pad(void)
{
	static uint16_t was;
	static int held;
	INPUT_STATE input = { 0 };
	uint16_t down = XamInputGetState(0, 0, &input) == ERROR_SUCCESS ? input.gamepad.buttons : 0;
	if (input.gamepad.thumb_ly > 16000)
		down |= INPUT_GAMEPAD_DPAD_UP;
	if (input.gamepad.thumb_ly < -16000)
		down |= INPUT_GAMEPAD_DPAD_DOWN;
	uint16_t pressed = down & ~was;
	const uint16_t moves = INPUT_GAMEPAD_DPAD_UP | INPUT_GAMEPAD_DPAD_DOWN;
	if (down & moves & was) {
		held++;
		if (held > REPEAT_DELAY && (held - REPEAT_DELAY) % REPEAT_RATE == 0)
			pressed |= down & moves;
	} else {
		held = 0;
	}
	was = down;
	return pressed;
}

static int run(void)
{
	Screen screen = HOME;
	Filter filter = SHOW_ALL;
	int selected = 0, first = 0, profile = 0, title = 0, tab = 1, home_selected = 0;
	int confirm = 0; // 1: the selected record, 2: all of the title's
	const int list_rows = visible_rows((int)height - FOOTER_H - GAP - (HEADER_H + GAP) - 72);
	const int home_rows = ((int)height - FOOTER_H - GAP - (HEADER_H + GAP) - 30) / (TILE_H + TILE_GAP_Y);
	const HorizonForm *forms[HORIZON_FORM_COUNT];
	int form_count = tab_forms(tab, forms);
	selected = home_selected;
	for (;;) {
		uint16_t pressed = read_pad();
		if (pressed & INPUT_GAMEPAD_BACK)
			return 0;
		if (confirm) {
			if (pressed & INPUT_GAMEPAD_A) {
				static uint64_t ids[MAX_ACHIEVEMENTS];
				int n = 0;
				if (confirm == 1)
					ids[n++] = achievements[shown[selected]].id;
				else
					for (int i = 0; i < achievement_count; i++)
						if (!(achievements[i].flags & XDBF_UNLOCKED))
							ids[n++] = achievements[i].id;
				if (unlock(&profiles[profile], &titles[title], ids, n) > 0) {
					const uint32_t id = titles[title].title_id;
					load_titles(&profiles[profile]);
					for (int i = 0; i < title_count; i++)
						if (titles[i].title_id == id)
							title = i;
					load_achievements(&profiles[profile], &titles[title]);
					apply_filter(filter);
					if (selected >= shown_count)
						selected = shown_count ? shown_count - 1 : 0;
				}
				confirm = 0;
			} else if (pressed & INPUT_GAMEPAD_B) {
				confirm = 0;
			}
			pressed = 0;
		}

		if (screen == HOME) {
			// A grid: left and right move by one, up and down by a row.
			if ((pressed & INPUT_GAMEPAD_DPAD_RIGHT) && selected + 1 < form_count)
				selected++;
			if ((pressed & INPUT_GAMEPAD_DPAD_LEFT) && selected > 0)
				selected--;
			if ((pressed & INPUT_GAMEPAD_DPAD_DOWN) && selected + TILE_COLS < form_count)
				selected += TILE_COLS;
			if ((pressed & INPUT_GAMEPAD_DPAD_UP) && selected >= TILE_COLS)
				selected -= TILE_COLS;
			if (pressed & (INPUT_GAMEPAD_LEFT_SHOULDER | INPUT_GAMEPAD_RIGHT_SHOULDER)) {
				tab = (tab + (pressed & INPUT_GAMEPAD_RIGHT_SHOULDER ? 1 : TABS - 1)) % TABS;
				form_count = tab_forms(tab, forms);
				selected = first = 0;
			}
			if ((pressed & INPUT_GAMEPAD_Y) && profile_count) {
				profile = (profile + 1) % profile_count;
				notify(ACCENT, "Perfil: %s", profiles[profile].id);
			}
			if ((pressed & INPUT_GAMEPAD_X) && profile_count)
				dump_gpds(&profiles[profile]);
			if ((pressed & INPUT_GAMEPAD_A) && form_count) {
				const HorizonForm *f = forms[selected];
				if (game_editor(f->id)) {
					editor = game_editor(f->id);
					editor_name = f->name;
					find_saves();
					home_selected = selected;
					screen = GAME_SAVES, selected = first = 0;
				} else if (!strcmp(f->id, "ProfileDataEditor")) {
					if (!profile_count) {
						notify(RED, "No hay perfiles");
					} else if (load_profile_data(&profiles[profile])) {
						home_selected = selected;
						screen = PROFILE_DATA, selected = first = 0;
					} else {
						notify(RED, "No se pudo leer el perfil");
					}
				} else if (!strcmp(f->id, "PackageManager") || !strcmp(f->id, "FATX")) {
					scan_packages();
					home_selected = selected;
					screen = PACKAGES, selected = first = 0;
				} else if (!form_ready(f)) {
					notify(YELLOW, "%s llegar\xC3\xA1 en una pr\xC3\xB3xima versi\xC3\xB3n", f->name);
				} else if (!profile_count) {
					notify(RED, "No hay perfiles en el disco duro ni en USB");
				} else if (!load_titles(&profiles[profile])) {
					notify(RED, "No se pudo leer la lista de juegos");
				} else {
					records_ns = !strcmp(f->id, "AvatarAwardUnlocker") ? XDBF_AWARDS : XDBF_ACHIEVEMENTS;
					home_selected = selected;
					screen = TITLES, selected = first = 0;
				}
			}
			const int row = selected / TILE_COLS;
			if (row < first)
				first = row;
			if (row >= first + home_rows)
				first = row - home_rows + 1;
		} else {
			const int count = screen == GAME_SAVES ? save_count : screen == GAME_EDIT ? value_count :
				screen == PROFILE_DATA ? FIELD_COUNT : screen == TITLES ? title_count : screen == ACHIEVEMENTS ? shown_count
				: screen == PACKAGES ? package_count : (open_package ? (int)open_package->entry_count : 0);
			if ((pressed & INPUT_GAMEPAD_DPAD_DOWN) && selected + 1 < count)
				selected++;
			if ((pressed & INPUT_GAMEPAD_DPAD_UP) && selected > 0)
				selected--;
			if (pressed & INPUT_GAMEPAD_RIGHT_SHOULDER)
				selected = selected + list_rows < count ? selected + list_rows : (count ? count - 1 : 0);
			if (pressed & INPUT_GAMEPAD_LEFT_SHOULDER)
				selected = selected > list_rows ? selected - list_rows : 0;
			if (screen == GAME_SAVES && (pressed & INPUT_GAMEPAD_A) && save_count) {
				if (load_save(saves[selected]))
					screen = GAME_EDIT, selected = first = 0;
			} else if (screen == GAME_EDIT && value_count) {
				GameValue *v = &values[selected];
				INPUT_STATE in = { 0 };
				XamInputGetState(0, 0, &in);
				const int64_t mult = in.gamepad.right_trigger > 128 ? 100 : in.gamepad.left_trigger > 128 ? 10 : 1;
				const int dir = pressed & INPUT_GAMEPAD_DPAD_RIGHT ? 1 : pressed & INPUT_GAMEPAD_DPAD_LEFT ? -1 : 0;
				if (dir) {
					const int64_t n = v->value + dir * v->step * mult;
					v->value = n < v->min ? v->min : n > v->max ? v->max : n;
				}
				if (pressed & INPUT_GAMEPAD_X)
					v->value = v->max;
				if (pressed & INPUT_GAMEPAD_A)
					store_save();
			} else if (screen == PROFILE_DATA) {
				Field *f = &fields[selected];
				const int dir = pressed & INPUT_GAMEPAD_DPAD_RIGHT ? 1 : pressed & INPUT_GAMEPAD_DPAD_LEFT ? -1 : 0;
				if (dir && f->exists && f->kind == FIELD_INT) {
					const int v = (int)f->number + dir * f->step;
					f->number = v < f->min ? f->min : v > f->max ? f->max : v;
					f->changed = true;
				} else if (dir && f->exists && f->kind == FIELD_FLOAT) {
					const float v = f->real + (float)(dir * f->step);
					f->real = v < f->min ? (float)f->min : v > f->max ? (float)f->max : v;
					f->changed = true;
				}
				if (pressed & INPUT_GAMEPAD_A) {
					bool any = false;
					for (int i = 0; i < FIELD_COUNT; i++)
						any |= fields[i].changed;
					if (any)
						save_profile_data(&profiles[profile]);
					else
						notify(MUTED, "No hay cambios que guardar");
				}
			} else if (screen == PACKAGES && (pressed & INPUT_GAMEPAD_A) && package_count) {
				if (open_pkg(selected)) {
					screen = PACKAGE, selected = first = 0;
				} else {
					notify(RED, "No se pudo abrir el paquete");
				}
			} else if (screen == PACKAGE && open_package && open_package->entry_count) {
				const StfsEntry *e = &open_package->entries[selected];
				const Package *k = &packages[open_index];
				if ((pressed & INPUT_GAMEPAD_X) && !e->directory) {
					int copied = 0;
					if (extract(k, e, &copied))
						notify(GREEN, "Extra\xC3\xAD" "do a extraido/%s", k->file);
					else
						notify(RED, "No se pudo extraer %s", e->name);
				}
				if (pressed & INPUT_GAMEPAD_START) {
					int copied = 0, failed = 0;
					for (uint32_t i = 0; i < open_package->entry_count; i++)
						if (!open_package->entries[i].directory && !extract(k, &open_package->entries[i], &copied))
							failed++;
					notify(failed ? RED : GREEN, "Extra\xC3\xAD" "dos %d archivos a extraido/%s%s", copied, k->file,
						failed ? " (con fallas)" : "");
				}
				if ((pressed & INPUT_GAMEPAD_Y) && !e->directory)
					inject(k, e);
			} else if (screen == TITLES && (pressed & INPUT_GAMEPAD_A) && title_count) {
				title = selected;
				if (load_achievements(&profiles[profile], &titles[title])) {
					filter = SHOW_ALL;
					apply_filter(filter);
					screen = ACHIEVEMENTS, selected = first = 0;
				} else {
					notify(RED, "Este juego no tiene archivo GPD en el perfil");
				}
			} else if (screen == ACHIEVEMENTS) {
				if ((pressed & INPUT_GAMEPAD_A) && shown_count) {
					if (achievements[shown[selected]].flags & XDBF_UNLOCKED)
						notify(MUTED, "Ya est\xC3\xA1 desbloqueado");
					else
						confirm = 1;
				}
				if ((pressed & INPUT_GAMEPAD_START) && achievement_count) {
					int locked = 0;
					for (int i = 0; i < achievement_count; i++)
						locked += !(achievements[i].flags & XDBF_UNLOCKED);
					if (locked)
						confirm = 2;
					else
						notify(MUTED, "Ya est\xC3\xA1 todo desbloqueado en este juego");
				}
				if (pressed & INPUT_GAMEPAD_Y) {
					filter = (Filter)((filter + 1) % 3);
					apply_filter(filter);
					selected = first = 0;
				}
			}
			if (pressed & INPUT_GAMEPAD_B) {
				if (screen == ACHIEVEMENTS)
					screen = TITLES, selected = title, first = 0;
				else if (screen == PACKAGE)
					screen = PACKAGES, selected = open_index, first = 0;
				else if (screen == GAME_EDIT)
					screen = GAME_SAVES, selected = first = 0;
				else
					screen = HOME, selected = home_selected, first = 0;
			}
			if (screen != HOME) {
				if (selected < first)
					first = selected;
				if (selected >= first + list_rows)
					first = selected - list_rows + 1;
			}
		}
		if (toast_frames)
			toast_frames--;

		uint32_t address;
		const NTSTATUS st = xsdk_present_begin(&address, BEGIN_TIMEOUT_MS);
		if (!NT_SUCCESS(st)) {
			xsdk_log_write("perfil360: xsdk_present_begin failed: 0x%08X", (unsigned)st);
			return 1;
		}
		xsdk_gpu_set_target(width, height);
		clip_all();
		background();
		if (screen == HOME)
			draw_home(profile, tab, selected, first);
		else if (screen == TITLES)
			draw_titles(&profiles[profile], selected, first);
		else if (screen == PACKAGES)
			draw_packages(selected, first);
		else if (screen == PROFILE_DATA)
			draw_profile_data(&profiles[profile], selected);
		else if (screen == GAME_SAVES)
			draw_game_saves(selected, first);
		else if (screen == GAME_EDIT)
			draw_game_edit(selected);
		else if (screen == PACKAGE && open_package)
			draw_package(selected, first);
		else if (screen == ACHIEVEMENTS)
			draw_achievements(&profiles[profile], &titles[title], selected, first, filter);
		footer(screen, filter);
		if (confirm)
			draw_confirm(&titles[title], confirm == 2, &achievements[shown[selected]]);
		xsdk_gpu_resolve(address, width, height, BG_BOTTOM);
		xsdk_present_end();
	}
}

int main(void)
{
	xsdk_log_write("perfil360: start");
	(void)xsdk_splash_show(1000);
	find_profiles("hdd:");
	find_profiles("usb:");
	xsdk_log_write("perfil360: %d profiles", profile_count);
	const bool opened = NT_SUCCESS(xsdk_gpu_open()) && NT_SUCCESS(xsdk_text_open()) &&
		NT_SUCCESS(xsdk_present_open(XSDK_DISPLAY_720P, BUFFERS, SWAP_INTERVAL, &width, &height));
	if (!opened) {
		xsdk_log_write("perfil360: the GPU, the text or the display did not open");
		return 1;
	}
	if (!img_open(width, height))
		xsdk_log_write("perfil360: images unavailable; drawing without them");
	if (profile_count)
		notify(ACCENT, "%d perfiles encontrados", profile_count);
	else
		notify(RED, "No se encontraron perfiles");
	const int result = run();
	xsdk_present_close();
	xsdk_text_close();
	(void)xsdk_gpu_close();
	xsdk_log_write("perfil360: done");
	return result;
}
