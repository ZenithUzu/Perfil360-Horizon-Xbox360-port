#include "xdbf.h"

#include <string.h>

static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v; }

// The sync list and sync data records, which every namespace has, aren't titles, achievements or awards.
static bool is_sync(uint64_t id) { return id == 0x100000000ULL || id == 0x200000000ULL; }

// UTF-16BE to UTF-8, stopping at a 0 or the end; returns where the next string starts.
static const uint8_t *text(const uint8_t *p, const uint8_t *end, char *out, size_t max)
{
	size_t i = 0;
	while (p + 1 < end) {
		const uint32_t c = be16(p);
		p += 2;
		if (!c)
			break;
		if (c < 0x80 && i + 1 < max) {
			out[i++] = (char)c;
		} else if (c < 0x800 && i + 2 < max) {
			out[i++] = (char)(0xC0 | c >> 6);
			out[i++] = (char)(0x80 | (c & 0x3F));
		} else if (c >= 0x800 && i + 3 < max) {
			out[i++] = (char)(0xE0 | c >> 12);
			out[i++] = (char)(0x80 | (c >> 6 & 0x3F));
			out[i++] = (char)(0x80 | (c & 0x3F));
		}
	}
	out[i] = 0;
	return p;
}

typedef struct {
	const uint8_t *gpd;
	size_t size, base;
	uint32_t count;
} Table;

static bool table(const uint8_t *gpd, size_t size, Table *t)
{
	if (size < 0x18 || be32(gpd) != 0x58444246) // "XDBF"
		return false;
	const uint32_t slots = be32(gpd + 8), count = be32(gpd + 12), free_slots = be32(gpd + 16);
	t->gpd = gpd, t->size = size, t->count = count;
	t->base = 0x18 + (size_t)slots * 0x12 + (size_t)free_slots * 8;
	return count <= slots && t->base <= size;
}

// Entry i's namespace, id and data; false if it lies outside the file.
static bool entry(const Table *t, uint32_t i, uint32_t *ns, uint64_t *id, const uint8_t **data, size_t *length)
{
	const uint8_t *e = t->gpd + 0x18 + i * 0x12;
	*ns = be16(e), *id = be64(e + 2);
	const size_t offset = t->base + be32(e + 10);
	*length = be32(e + 14);
	*data = t->gpd + offset;
	return offset + *length <= t->size;
}

static uint8_t *find(uint8_t *gpd, size_t size, uint32_t want_ns, uint64_t want_id, size_t *length)
{
	Table t;
	if (!table(gpd, size, &t))
		return NULL;
	for (uint32_t i = 0; i < t.count; i++) {
		uint32_t ns;
		uint64_t id;
		const uint8_t *d;
		if (entry(&t, i, &ns, &id, &d, length) && ns == want_ns && id == want_id)
			return (uint8_t *)d;
	}
	return NULL;
}

int xdbf_titles(const uint8_t *gpd, size_t size, XdbfTitle *out, int max)
{
	Table t;
	if (!table(gpd, size, &t))
		return -1;
	int found = 0;
	for (uint32_t i = 0; i < t.count && found < max; i++) {
		uint32_t ns;
		uint64_t id;
		const uint8_t *d;
		size_t length;
		if (!entry(&t, i, &ns, &id, &d, &length) || ns != XDBF_TITLES || is_sync(id) || length < 0x28)
			continue;
		XdbfTitle *r = &out[found++];
		memset(r, 0, sizeof *r);
		r->title_id = be32(d);
		r->achievements = be32(d + 4);
		r->unlocked = be32(d + 8);
		r->gamerscore = be32(d + 12);
		r->gamerscore_unlocked = be32(d + 16);
		r->awards_earned = d[0x16];
		r->awards = d[0x17];
		text(d + 0x28, d + length, r->name, sizeof r->name);
	}
	return found;
}

int xdbf_records(const uint8_t *gpd, size_t size, int want_ns, XdbfAchievement *out, int max)
{
	Table t;
	if (!table(gpd, size, &t))
		return -1;
	int found = 0;
	for (uint32_t i = 0; i < t.count && found < max; i++) {
		uint32_t ns;
		uint64_t id;
		const uint8_t *d;
		size_t length;
		if (!entry(&t, i, &ns, &id, &d, &length) || ns != (uint32_t)want_ns || is_sync(id))
			continue;
		const uint8_t *end = d + length;
		XdbfAchievement *a = &out[found];
		memset(a, 0, sizeof *a);
		a->id = id;
		const uint32_t cb = length >= 4 ? be32(d) : 0;
		if (want_ns == XDBF_ACHIEVEMENTS && length >= 0x1C) {
			a->gamerscore = (int32_t)be32(d + 12);
			a->flags = be32(d + 16);
			a->unlock_time = be64(d + 20);
		} else if (want_ns == XDBF_AWARDS && length >= 0x2C) {
			a->flags = be32(d + 0x18);
			a->unlock_time = be64(d + 0x1C);
			a->body = d[4 + 7] & 15;
		} else {
			continue;
		}
		found++;
		if (cb >= 0x1C && cb < length) {
			const uint8_t *p = text(d + cb, end, a->name, sizeof a->name);
			p = text(p, end, a->unlocked_text, sizeof a->unlocked_text);
			text(p, end, a->locked_text, sizeof a->locked_text);
		}
	}
	return found;
}

int xdbf_unlock(uint8_t *gpd, size_t size, int ns, uint64_t id, uint64_t when)
{
	size_t length;
	uint8_t *d = find(gpd, size, (uint32_t)ns, id, &length);
	const size_t flags_at = ns == XDBF_AWARDS ? 0x18 : 16;
	if (!d || length < flags_at + 12)
		return -1;
	const uint32_t flags = be32(d + flags_at);
	if (flags & XDBF_UNLOCKED)
		return -2;
	// As horizon-v2's AchievementTracker and AvatarAssetTracker do: achieved, with the 0x100000 bit.
	put32(d + flags_at, flags | XDBF_UNLOCKED | 0x100000);
	put32(d + flags_at + 4, (uint32_t)(when >> 32));
	put32(d + flags_at + 8, (uint32_t)when);
	return ns == XDBF_ACHIEVEMENTS ? (int)be32(d + 12) : 0;
}

bool xdbf_add_progress(uint8_t *gpd, size_t size, uint32_t title_id, uint32_t count, uint32_t score)
{
	size_t length;
	uint8_t *t = find(gpd, size, XDBF_TITLES, title_id, &length);
	if (!t || length < 0x28)
		return false;
	put32(t + 8, be32(t + 8) + count);
	put32(t + 16, be32(t + 16) + score);
	// The gamercard's totals: settings 0x10040006 (gamerscore) and 0x10040013 (achievements), int32 at 0x10.
	static const uint32_t settings[2] = { 0x10040006, 0x10040013 };
	const uint32_t add[2] = { score, count };
	for (int i = 0; i < 2; i++) {
		uint8_t *s = find(gpd, size, 3, settings[i], &length);
		if (s && length >= 0x14 && s[8] == 1)
			put32(s + 0x10, be32(s + 0x10) + add[i]);
	}
	return true;
}

bool xdbf_add_awards(uint8_t *gpd, size_t size, uint32_t title_id, uint32_t all, uint32_t male, uint32_t female)
{
	size_t length;
	uint8_t *t = find(gpd, size, XDBF_TITLES, title_id, &length);
	if (!t || length < 0x28)
		return false;
	// As AvatarAssetTracker does: all earned at 0x16, male at 0x18, female at 0x1A, and flag 0x10 at 0x1C.
	t[0x16] = (uint8_t)(t[0x16] + all);
	t[0x18] = (uint8_t)(t[0x18] + male);
	t[0x1A] = (uint8_t)(t[0x1A] + female);
	put32(t + 0x1C, be32(t + 0x1C) | 0x10);
	return true;
}

uint8_t *xdbf_setting(uint8_t *gpd, size_t size, uint32_t id, size_t *length)
{
	uint8_t *s = find(gpd, size, 3, id, length);
	return s && *length >= 0x18 ? s : NULL;
}
