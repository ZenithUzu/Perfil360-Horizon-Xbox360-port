#include "games.h"

#include <string.h>

// A reader over a save's data that stops, rather than reads past the end.
typedef struct {
	const uint8_t *d;
	size_t n, p;
	bool bad;
} Reader;

static bool need(Reader *r, size_t bytes)
{
	if (r->bad || r->p + bytes > r->n) {
		r->bad = true;
		return false;
	}
	return true;
}
static uint32_t le32(Reader *r)
{
	if (!need(r, 4))
		return 0;
	const uint8_t *p = r->d + r->p;
	r->p += 4;
	return (uint32_t)p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint32_t peek_le32(Reader *r)
{
	const size_t at = r->p;
	const uint32_t v = le32(r);
	r->p = at;
	return v;
}
static uint8_t u8(Reader *r)
{
	return need(r, 1) ? r->d[r->p++] : 0;
}
static void skip(Reader *r, size_t bytes)
{
	if (need(r, bytes))
		r->p += bytes;
}
static uint32_t be32_at(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

// ---------------------------------------------------------------------------------------------------------------
// Ubisoft's object format (PackageClasses/AssassinsCreed.cs and ACRevelations_Savegame.cs).

// A ManagedObject; with header_only, its value isn't skipped. The value's start, or 0.
static size_t managed_object(Reader *r, bool header_only)
{
	const int32_t len = (int32_t)peek_le32(r);
	if (len > 0) {
		const uint32_t size = le32(r);
		le32(r);	// name
		skip(r, 8);	// properties
		u8(r);		// flags
		const size_t value = r->p;
		if (!header_only)
			skip(r, size - 0xD);
		return value;
	}
	skip(r, 8);
	u8(r);
	return 0;
}

static int load_object_type1(Reader *r)
{
	managed_object(r, true);
	int size = 0;
	if (u8(r) == 1)
		size = (int)le32(r);
	return size & 0x3FFF;
}

typedef struct {
	uint32_t type;
	int32_t object_length, properties_length;
} Entry;

static Entry sg_entry(Reader *r)
{
	Entry e;
	u8(r);
	le32(r);
	le32(r);
	if (u8(r) == 1)
		le32(r);
	e.type = le32(r);
	e.object_length = (int32_t)le32(r);
	e.properties_length = (int32_t)le32(r);
	return e;
}

static Entry ppg_entry(Reader *r)
{
	Entry e;
	u8(r);
	const int versions = u8(r);
	for (int i = 0; i < versions; i++)
		skip(r, 6);
	le32(r);
	le32(r);
	if (u8(r) == 1)
		le32(r);
	e.type = le32(r);
	e.object_length = (int32_t)le32(r);
	e.properties_length = (int32_t)le32(r);
	return e;
}

static void class_versions(Reader *r)
{
	const int n = u8(r);
	for (int i = 0; i < n; i++)
		skip(r, 6);
}

// ---------------------------------------------------------------------------------------------------------------
// Assassin's Creed II (PackageEditors/Assassin's Creed II/ACIISaveGame.cs): the money.

// The money is the third object's value; once found, parsing stops, so the rest of the save isn't walked.
static void ac2_rechargeable(Reader *r, GameValue *money)
{
	managed_object(r, false);
	managed_object(r, false);
	managed_object(r, false);
	if (r->bad || r->p < 4)
		return;
	money->offset = r->p - 4;
	const uint8_t *p = r->d + money->offset;
	money->value = (int32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24);
	money->found = true;
}

static void ac2_logical_inventory(Reader *r, GameValue *money)
{
	sg_entry(r);
	const int count = load_object_type1(r);
	for (int x = 0; x < count && !r->bad && !money->found; x++) {
		const Entry e = ppg_entry(r);
		// As Horizon does: only the rechargeable container is read, and nothing is skipped for the others.
		if (e.type == 0x08CE3886)
			ac2_rechargeable(r, money);
	}
}

static void ac2_progression(Reader *r, GameValue *money)
{
	int ct = load_object_type1(r);
	for (int x = 0; x < ct && !r->bad; x++)
		le32(r);
	ct = load_object_type1(r);
	for (int x = 0; x < ct && !r->bad; x++) {
		const Entry e = ppg_entry(r);
		if (x == 0) {
			const size_t pos = r->p;
			managed_object(r, false);
			managed_object(r, true);
			ac2_logical_inventory(r, money);
			if (money->found)
				return;
			r->p = pos + (size_t)e.properties_length + 4;
		} else {
			skip(r, (size_t)e.object_length - 4);
		}
	}
}

static bool ac2_load(const uint8_t *data, size_t size, GameValue *values, int *count, const char **reason)
{
	*count = 0;
	if (size < 8 || be32_at(data) != 0x10 || be32_at(data + 4) != 0x00FEDBAC) {
		*reason = "No es una partida de Assassin's Creed II";
		return false;
	}
	Reader r = { data, size, 8, false };
	class_versions(&r);
	le32(&r);
	le32(&r);
	if (u8(&r) == 1)
		le32(&r);
	const uint32_t type = le32(&r);
	const int32_t total = (int32_t)le32(&r);
	le32(&r);
	GameValue *money = &values[0];
	*money = (GameValue){ "Dinero (florines)", 0, 0, 0x7FFFFFFF, 1000, 0, true, false };
	if (type == 0xBDBE3B52 && total > 0) {
		for (int x = 0; x < 15 && !r.bad; x++)
			managed_object(&r, false);
		const int a = load_object_type1(&r);
		(void)a;
		const int n = load_object_type1(&r);
		for (int i = 0; i < n && !r.bad && !money->found; i++) {
			u8(&r);
			class_versions(&r);
			le32(&r);
			le32(&r);
			if (u8(&r) == 1)
				le32(&r);
			const uint32_t t = le32(&r);
			if ((int32_t)t <= 0)
				continue;
			le32(&r);
			le32(&r);
			if (t == 0x94D6F8F1) {
				for (int k = 0; k < 11; k++)
					managed_object(&r, false);
				managed_object(&r, true);
				sg_entry(&r);
				ac2_progression(&r, money);
			}
		}
	}
	if (!money->found) {
		*reason = "No se encontr\xC3\xB3 el dinero en la partida";
		return false;
	}
	*count = 1;
	return true;
}

// ---------------------------------------------------------------------------------------------------------------

static const GameEditor editors[] = {
	{ "AssassinsCreedII", 0x5553083B, ac2_load },
};

const GameEditor *game_editor(const char *form_id)
{
	for (size_t i = 0; i < sizeof editors / sizeof editors[0]; i++)
		if (!strcmp(editors[i].form_id, form_id))
			return &editors[i];
	return NULL;
}

void game_store(uint8_t *data, size_t size, const GameValue *values, int count)
{
	for (int i = 0; i < count; i++) {
		const GameValue *v = &values[i];
		if (!v->found || v->offset + 4 > size)
			continue;
		const uint32_t x = (uint32_t)v->value;
		uint8_t *p = data + v->offset;
		if (v->little_endian)
			p[0] = (uint8_t)x, p[1] = (uint8_t)(x >> 8), p[2] = (uint8_t)(x >> 16), p[3] = (uint8_t)(x >> 24);
		else
			p[0] = (uint8_t)(x >> 24), p[1] = (uint8_t)(x >> 16), p[2] = (uint8_t)(x >> 8), p[3] = (uint8_t)x;
	}
}
