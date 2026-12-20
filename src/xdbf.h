// XDBF (the GPD files inside a profile): titles, achievements and avatar awards, read and unlocked in place.
// Layouts follow horizon-v2's Library/Systems/Xbox DataBase File (public domain).
#ifndef PERFIL360_XDBF_H
#define PERFIL360_XDBF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
	uint32_t title_id;
	uint32_t achievements;
	uint32_t unlocked;
	uint32_t gamerscore;
	uint32_t gamerscore_unlocked;
	uint8_t awards, awards_earned;
	char name[64];
} XdbfTitle;

// An achievement (namespace 1) or an avatar award (namespace 6).
typedef struct {
	uint64_t id;
	int32_t gamerscore; // achievements only
	uint32_t flags;
	uint64_t unlock_time;
	uint8_t body; // avatar awards: 1 male, 2 female, 3 both
	char name[64];
	char unlocked_text[160];
	char locked_text[160];
} XdbfAchievement;

enum { XDBF_ACHIEVEMENTS = 1, XDBF_TITLES = 4, XDBF_AWARDS = 6 };
enum { XDBF_UNLOCKED = 0x20000, XDBF_UNLOCKED_ONLINE = 0x10000 };

int xdbf_titles(const uint8_t *gpd, size_t size, XdbfTitle *out, int max);
// Achievements or avatar awards (ns XDBF_ACHIEVEMENTS or XDBF_AWARDS); the count, or -1 if not XDBF.
int xdbf_records(const uint8_t *gpd, size_t size, int ns, XdbfAchievement *out, int max);
static inline int xdbf_achievements(const uint8_t *gpd, size_t size, XdbfAchievement *out, int max)
{
	return xdbf_records(gpd, size, XDBF_ACHIEVEMENTS, out, max);
}
// Marks record id unlocked at when (a FILETIME): its gamerscore (0 for an award); -1 if missing, -2 if unlocked.
int xdbf_unlock(uint8_t *gpd, size_t size, int ns, uint64_t id, uint64_t when);
// Adds unlocked achievements and gamerscore to a title's entry and the gamercard totals, in the dashboard's GPD.
bool xdbf_add_progress(uint8_t *gpd, size_t size, uint32_t title_id, uint32_t count, uint32_t score);
// Adds earned avatar awards to a title's entry in the dashboard's GPD: all of them, and those for one body type.
bool xdbf_add_awards(uint8_t *gpd, size_t size, uint32_t title_id, uint32_t all, uint32_t male, uint32_t female);

// A setting's record (namespace 3): id at 0, type at 8 (1 int32, 4 string, 5 float...), value from 0x10; or NULL.
uint8_t *xdbf_setting(uint8_t *gpd, size_t size, uint32_t id, size_t *length);

#endif
