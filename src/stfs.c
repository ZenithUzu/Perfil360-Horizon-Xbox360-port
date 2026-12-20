// Read-only STFS. Layout from the public Free60 notes and Velocity's XboxInternals; levels 0 and 1 of the hash tree,
// which covers packages up to 0x70E4 blocks (about 115 MB), far more than a profile.
#include "stfs.h"
#include "sha1.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t be24(const uint8_t *p) { return (uint32_t)p[0] << 16 | p[1] << 8 | p[2]; }
static uint32_t le24(const uint8_t *p) { return (uint32_t)p[2] << 16 | p[1] << 8 | p[0]; }

static int read_at(Stfs *s, uint32_t address, void *out, size_t bytes)
{
	if (fseek(s->file, (long)address, SEEK_SET) != 0)
		return -1;
	return fread(out, 1, bytes, s->file) == bytes ? 0 : -1;
}

// Where data block n really sits, counting the hash tables between blocks.
static uint32_t backing_data_block(const Stfs *s, uint32_t n)
{
	uint32_t r = ((n + 0xAA) / 0xAA << s->sex) + n;
	if (n < 0xAA)
		return r;
	if (n < 0x70E4)
		return r + ((n + 0x70E4) / 0x70E4 << s->sex);
	return (1u << s->sex) + r + ((n + 0x70E4) / 0x70E4 << s->sex);
}

static uint32_t block_address(const Stfs *s, uint32_t n)
{
	return (backing_data_block(s, n) << 12) + s->first_hash_address;
}

static uint32_t level0_hash_block(const Stfs *s, uint32_t n)
{
	if (n < 0xAA)
		return 0;
	uint32_t r = n / 0xAA * s->step0 + ((n / 0x70E4 + 1) << s->sex);
	return n / 0x70E4 == 0 ? r : r + (1u << s->sex);
}

// The current copy of the level-0 hash table that holds block n's entry; 0 on error.
static uint32_t level0_table_address(Stfs *s, uint32_t n)
{
	uint32_t address = (level0_hash_block(s, n) << 12) + s->first_hash_address;
	if (s->top_level == 0)
		return address + ((uint32_t)(s->separation & 2) << 11);
	// The level-1 table's entry for this level-0 table says which of its two copies is current.
	uint8_t status;
	if (read_at(s, s->top_address + n / 0xAA * 0x18 + 0x14, &status, 1) != 0)
		return 0;
	return address + ((uint32_t)(status & 0x40) << 6);
}

static uint32_t hash_entry_address(Stfs *s, uint32_t n)
{
	const uint32_t table = level0_table_address(s, n);
	return table ? table + n % 0xAA * 0x18 : 0;
}

// The block after n in its file, from n's hash entry; 0xFFFFFF on error.
static uint32_t next_block(Stfs *s, uint32_t n)
{
	uint8_t entry[0x18];
	const uint32_t address = hash_entry_address(s, n);
	if (!address || read_at(s, address, entry, sizeof entry) != 0)
		return 0xFFFFFF;
	return be24(entry + 0x15);
}

int stfs_open(Stfs *s, const char *path)
{
	return stfs_open_mode(s, path, false);
}

int stfs_open_mode(Stfs *s, const char *path, bool writable)
{
	memset(s, 0, sizeof *s);
	s->file = fopen(path, writable ? "r+b" : "rb");
	if (!s->file)
		return -1;
	uint8_t h[0x412 + 0x80];
	if (read_at(s, 0, h, sizeof h) != 0)
		goto fail;
	const uint32_t magic = be32(h);
	if (magic != 0x434F4E20 && magic != 0x4C495645 && magic != 0x50495253) // "CON ", "LIVE", "PIRS"
		goto fail;
	s->header_size = be32(h + 0x340);
	s->title_id = be32(h + 0x360);
	memcpy(s->profile_id, h + 0x371, 8);
	s->content_type = be32(h + 0x344);
	if (be32(h + 0x3A9) != 0) // 0 is STFS; 1 is SVOD, which this doesn't read
		goto fail;
	const uint8_t *vd = h + 0x379;
	s->separation = vd[2];
	const uint32_t table_blocks = (uint32_t)vd[3] | (uint32_t)vd[4] << 8;
	const uint32_t table_start = le24(vd + 5);
	s->allocated_blocks = be32(vd + 0x1C);
	s->sex = ~s->separation & 1;
	s->step0 = s->sex ? 0xAC : 0xAB;
	s->first_hash_address = (s->header_size + 0xFFF) & 0xFFFFF000;
	if (s->allocated_blocks > 0x70E4)
		goto fail; // level 2 not handled
	s->top_level = s->allocated_blocks <= 0xAA ? 0 : 1;
	if (s->top_level == 1)
		s->top_address = (s->step0 << 12) + s->first_hash_address + ((uint32_t)(s->separation & 2) << 11);
	// Display name: UTF-16BE at 0x411, kept as ASCII.
	for (int i = 0; i < 63; i++) {
		const uint16_t c = (uint16_t)(h[0x411 + i * 2] << 8 | h[0x412 + i * 2]);
		if (!c)
			break;
		s->display_name[i] = c < 0x80 ? (char)c : '?';
	}
	uint32_t block = table_start;
	for (uint32_t b = 0; b < table_blocks && block < 0xFFFFFF; b++) {
		uint8_t table[0x1000];
		if (read_at(s, block_address(s, block), table, sizeof table) != 0)
			goto fail;
		for (int i = 0; i < 0x40; i++) {
			const uint8_t *e = table + i * 0x40;
			const uint8_t name_length = e[0x28] & 0x3F;
			if (!name_length)
				goto listed;
			if (s->entry_count == STFS_MAX_FILES)
				goto listed;
			StfsEntry *out = &s->entries[s->entry_count++];
			memcpy(out->name, e, name_length);
			out->name[name_length] = 0;
			out->consecutive = (e[0x28] & 0x40) != 0;
			out->directory = (e[0x28] & 0x80) != 0;
			out->blocks = le24(e + 0x29);
			out->start_block = le24(e + 0x2F);
			out->parent = (int16_t)(e[0x32] << 8 | e[0x33]);
			out->size = be32(e + 0x34);
		}
		block = next_block(s, block);
	}
listed:
	return 0;
fail:
	stfs_close(s);
	return -2;
}

void stfs_close(Stfs *s)
{
	if (s->file)
		fclose(s->file);
	s->file = NULL;
}

const StfsEntry *stfs_find(const Stfs *s, const char *name)
{
	for (uint32_t i = 0; i < s->entry_count; i++) {
		const StfsEntry *e = &s->entries[i];
		if (e->directory || e->parent != -1)
			continue;
		const char *a = e->name, *b = name;
		while (*a && *b && toupper((unsigned char)*a) == toupper((unsigned char)*b))
			a++, b++;
		if (!*a && !*b)
			return e;
	}
	return NULL;
}

uint8_t *stfs_read(Stfs *s, const StfsEntry *e)
{
	uint8_t *data = malloc(e->size ? e->size : 1);
	if (!data)
		return NULL;
	uint32_t block = e->start_block;
	for (uint32_t done = 0; done < e->size;) {
		const uint32_t chunk = e->size - done < 0x1000 ? e->size - done : 0x1000;
		if (block >= 0xFFFFFF || read_at(s, block_address(s, block), data + done, chunk) != 0) {
			free(data);
			return NULL;
		}
		done += chunk;
		block = e->consecutive ? block + 1 : next_block(s, block);
	}
	return data;
}

static int write_at(Stfs *s, uint32_t address, const void *data, size_t bytes)
{
	if (fseek(s->file, (long)address, SEEK_SET) != 0)
		return -1;
	return fwrite(data, 1, bytes, s->file) == bytes ? 0 : -1;
}

static int hash_matches(Stfs *s, uint32_t block_address, uint32_t entry_address)
{
	uint8_t block[0x1000], want[20], got[20];
	if (read_at(s, block_address, block, sizeof block) != 0 || read_at(s, entry_address, want, 20) != 0)
		return 0;
	sha1(block, sizeof block, got);
	return memcmp(want, got, 20) == 0;
}

int stfs_verify(Stfs *s)
{
	int bad = 0;
	for (uint32_t i = 0; i < s->entry_count; i++) {
		const StfsEntry *e = &s->entries[i];
		if (e->directory)
			continue;
		uint32_t block = e->start_block;
		for (uint32_t b = 0; b < e->blocks && block < 0xFFFFFF; b++) {
			const uint32_t entry = hash_entry_address(s, block);
			if (!entry || !hash_matches(s, block_address(s, block), entry))
				bad++;
			block = e->consecutive ? block + 1 : next_block(s, block);
		}
	}
	// The level-0 tables against the level-1 table, then the top table against the header.
	if (s->top_level == 1) {
		for (uint32_t t = 0; t * 0xAA < s->allocated_blocks; t++)
			if (!hash_matches(s, level0_table_address(s, t * 0xAA), s->top_address + t * 0x18))
				bad++;
	}
	const uint32_t top = s->top_level == 0 ? level0_table_address(s, 0) : s->top_address;
	if (!top || !hash_matches(s, top, 0x381))
		bad++;
	return bad;
}

int stfs_write(Stfs *s, const StfsEntry *e, const uint8_t *data, StfsSign sign)
{
	// Each data block, then its hash in its level-0 table.
	uint32_t block = e->start_block;
	uint32_t touched[64];
	int touched_count = 0;
	for (uint32_t done = 0; done < e->size;) {
		const uint32_t chunk = e->size - done < 0x1000 ? e->size - done : 0x1000;
		uint8_t buffer[0x1000];
		const uint32_t address = block_address(s, block);
		if (block >= 0xFFFFFF || read_at(s, address, buffer, sizeof buffer) != 0)
			return -1;
		memcpy(buffer, data + done, chunk);
		uint8_t hash[20];
		sha1(buffer, sizeof buffer, hash);
		const uint32_t entry = hash_entry_address(s, block);
		if (!entry || write_at(s, address, buffer, sizeof buffer) != 0 || write_at(s, entry, hash, 20) != 0)
			return -2;
		int seen = 0;
		for (int i = 0; i < touched_count; i++)
			seen |= touched[i] == block / 0xAA;
		if (!seen && touched_count < 64)
			touched[touched_count++] = block / 0xAA;
		done += chunk;
		block = e->consecutive ? block + 1 : next_block(s, block);
	}
	// Each level-0 table's hash into the level-1 table.
	uint8_t table[0x1000], hash[20];
	if (s->top_level == 1) {
		for (int i = 0; i < touched_count; i++) {
			const uint32_t address = level0_table_address(s, touched[i] * 0xAA);
			if (!address || read_at(s, address, table, sizeof table) != 0)
				return -3;
			sha1(table, sizeof table, hash);
			if (write_at(s, s->top_address + touched[i] * 0x18, hash, 20) != 0)
				return -3;
		}
	}
	// The top table's hash into the volume descriptor.
	const uint32_t top = s->top_level == 0 ? level0_table_address(s, 0) : s->top_address;
	if (!top || read_at(s, top, table, sizeof table) != 0)
		return -4;
	sha1(table, sizeof table, hash);
	if (write_at(s, 0x381, hash, 20) != 0)
		return -4;
	// The header's hash, from 0x344 to the first hash table.
	const uint32_t header_bytes = s->first_hash_address - 0x344;
	uint8_t *header = malloc(header_bytes);
	if (!header || read_at(s, 0x344, header, header_bytes) != 0) {
		free(header);
		return -5;
	}
	sha1(header, header_bytes, hash);
	free(header);
	if (write_at(s, 0x32C, hash, 20) != 0)
		return -5;
	// The signature: a CON package is signed by the console that owns it.
	if (sign) {
		uint8_t signed_part[0x118];
		if (read_at(s, 0x22C, signed_part, sizeof signed_part) != 0)
			return -6;
		sha1(signed_part, sizeof signed_part, hash);
		uint8_t signature[0x228];
		if (!sign(hash, signature)) {
			fflush(s->file);
			return 1; // everything written but the signature, which stays as it was
		}
		if (write_at(s, 4, signature, sizeof signature) != 0)
			return -6;
	}
	fflush(s->file);
	return 0;
}
