/* What a flight to the Dream Islands will bring: the game's own island generator, run by the
 * interpreter on a copy. Game version 3.0.0. */
#ifndef ISLANDS_H
#define ISLANDS_H
#include "arm.h"
#define GAME 0x7100000000ull
enum { LEGENDARIES = 6, DREAM_ISLAND = 12, ISLAND_SEA = 32, WHO = 32 };
typedef struct {
  const char *name, *doll, *needs;
  uint16_t doll_id, resident;
  uint8_t row, bit;
  uint16_t dex, home;
} Legendary;
extern const Legendary LEGENDARY[LEGENDARIES];

typedef struct {
  uint64_t gm, dream, island, root, sea;
} Places;        /* where the game keeps what is needed */
typedef struct { /* one flight */
  uint32_t seed; /* the seed after it */
  uint16_t theme, who[WHO];
  uint8_t special, full, n,
      level;        /* special: the island has the big cave; full: the residents were worked out */
  int8_t legendary; /* which one is there, -1 none */
  int16_t x, y;
  uint8_t failed; /* it could not be worked out */
} Flight;
typedef struct {
  Arm *arm;
  Places at;
  int step, full, n_rooms;
  uint16_t doll;
  uint32_t seed;
  struct {
    int16_t x, y;
    uint8_t level, row;
  } room[16];
  Flight out;
  uint64_t unlocked[2];
  const char *error;
} Islands;

int places_read(int (*read)(uint64_t, void *, size_t), Places *p); /* 1 when a save is loaded */
int game_is_known(
    int (*read)(uint64_t, void *, size_t)
); /* 1 when the generator is the one of 3.0.0 */
uint32_t seed_after(uint32_t seed);
int islands_open(Islands *s, int (*read)(uint64_t, void *, size_t));
void islands_flight(Islands *s, const Places *p, uint32_t seed, uint16_t doll, int full);
void islands_unlocked(
    Islands *s, const Places *p
);                                          /* which legendaries the story allows: in unlocked */
int islands_run(Islands *s, int64_t steps); /* 0 call it again, 1 done, -1 failed (error) */
#endif
