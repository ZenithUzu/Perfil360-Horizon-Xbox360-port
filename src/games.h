// Game editors, ported from horizon-v2's PackageEditors (public domain). Each finds its values in a save's data
// and writes them back in place.
#ifndef PERFIL360_GAMES_H
#define PERFIL360_GAMES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { GAME_MAX_VALUES = 8 };

typedef struct {
	const char *label;
	int64_t value, min, max, step;
	size_t offset; // where the value sits in the save's data
	bool little_endian;
	bool found;
} GameValue;

typedef struct {
	const char *form_id;  // horizon-v2's FormID, as in assets.h
	uint32_t title_id;
	// Fills values; false (with a reason) if the save isn't one it can read.
	bool (*load)(const uint8_t *data, size_t size, GameValue *values, int *count, const char **reason);
} GameEditor;

const GameEditor *game_editor(const char *form_id);
// Writes each found value back into data at its offset.
void game_store(uint8_t *data, size_t size, const GameValue *values, int count);

#endif
