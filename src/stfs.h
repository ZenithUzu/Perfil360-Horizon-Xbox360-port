// STFS (CON/LIVE/PIRS packages): read-only access to the files inside a package.
#ifndef PERFIL360_STFS_H
#define PERFIL360_STFS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

enum { STFS_MAX_FILES = 512 };

typedef struct {
	char name[0x29];
	uint8_t consecutive;
	uint8_t directory;
	uint32_t blocks;
	uint32_t start_block;
	int16_t parent;
	uint32_t size;
} StfsEntry;

typedef struct {
	FILE *file;
	uint32_t header_size;
	uint32_t content_type;
	uint8_t separation;
	uint32_t allocated_blocks;
	uint32_t first_hash_address;
	int sex;
	uint32_t step0;
	int top_level;
	uint32_t top_address;
	char display_name[64]; // the package's display name, as ASCII
	uint32_t title_id;
	uint8_t profile_id[8];
	uint32_t entry_count;
	StfsEntry entries[STFS_MAX_FILES];
} Stfs;

// 0 on success, else a negative code; the file stays open until stfs_close.
int stfs_open(Stfs *stfs, const char *path);
int stfs_open_mode(Stfs *stfs, const char *path, bool writable);
// Signs a 20-byte hash: writes the console certificate and signature, 0x228 bytes; false on failure.
typedef bool (*StfsSign)(const uint8_t hash[20], uint8_t out[0x228]);
// How many hashes in the package don't match what they cover; 0 when the package is whole.
int stfs_verify(Stfs *stfs);
// Writes a file of the same size back in place, then its hashes, the header's hash and, with sign, the signature.
// 0 when all of it is written; 1 when all but the signature, which sign refused; negative on an error.
int stfs_write(Stfs *stfs, const StfsEntry *entry, const uint8_t *data, StfsSign sign);
void stfs_close(Stfs *stfs);
// The entry in the root folder named name (case-insensitive), or NULL.
const StfsEntry *stfs_find(const Stfs *stfs, const char *name);
// The whole file, malloc'd; NULL on failure.
uint8_t *stfs_read(Stfs *stfs, const StfsEntry *entry);

#endif
