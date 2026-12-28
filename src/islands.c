#include "islands.h"
#include <string.h>

const Legendary LEGENDARY[LEGENDARIES] = {
    {"Suicune", "Eevee", "the story of area 1 finished", 0x61d, 0x3a2, 1, 1, 137, 189},
    {"Raikou", "Pikachu", "the story of area 4 started", 0x61c, 0x3ac, 16, 12, 135, 163},
    {"Entei", "Arcanine", "the story of area 4 started", 0x699, 0x3ad, 45, 13, 136, 188},
    {"Mewtwo", "Dragonite", "more of the story of area 4", 0x692, 0x3ae, 62, 14, 98, 84},
    {"Phione", "Starmie", "its DLC, probably", 0x21c, 0x3d3, 76, 65, 391, 579},
    {"Cresselia", "Butterfree", "its DLC, probably", 0x9c1, 0x3df, 85, 69, 432, 626},
};
/* The functions of the game that are used */
enum {
  F_THEME = 0xa68254,
  F_BEGIN = 0xa689f0,
  F_UNLOCKED = 0xa67a70,
  F_TERRAIN = 0x163de0,
  F_CAVES = 0xa6caa0
};
enum { AT_CENTRE = 0x164120, AT_ROOM = 0xa6d168, AT_ROOM_ROW = 0xa6d254 };
/* The corner of the 8x8 square the island grows from, in tiles: the terrain depends on it */
enum { CENTRE_X = 13, CENTRE_Y = 106 };
enum { ZONES = 0x125efc0, ZONE_X = 0x3400, ZONE_Y = 0x68, ZONE_KIND = 0x5c };

uint32_t seed_after(uint32_t x) {
  x ^= 0xBC602F;
  uint32_t a = x * 0x9E3779B9u, b = x * 0x8DDE6E40u, y = ((b & ~0x3fu) | a >> 26) ^ a,
           c = y * 0x9E3779B9u, d = y * 0xC6EF3720u;
  return (d ^ c >> 12) + c;
}
int game_is_known(int (*read)(uint64_t, void *, size_t)) {
  static const struct {
    uint32_t at, n;
  } part[] = {
      {0xa68254, 0x230}, {0x163de0, 0x320}, {0xa6caa0, 0x6c8}, {0xa6efa0, 0x620}, {0xa67a70, 0x228}
  };
  uint8_t b[0x6c8];
  uint64_t h = 14695981039346656037ull;
  for (int i = 0; i < 5; i++) {
    if (read(GAME + part[i].at, b, part[i].n)) {
      return 0;
    }
    for (uint32_t k = 0; k < part[i].n; k++) {
      h = (h ^ b[k]) * 1099511628211ull;
    }
  }
  return h == 0xb29a0ec14eb2a3a3ull;
}
int places_read(int (*read)(uint64_t, void *, size_t), Places *p) {
  uint64_t t;
#define PTR(a, v)                 \
  if (read((a), &(v), 8) || !(v)) \
  return 0
  PTR(GAME + 0x36e3c50, p->gm);
  PTR(p->gm + 0xb8, p->dream);
  PTR(GAME + 0x35fa5d0, t);
  PTR(t, p->island);
  PTR(GAME + 0x35fa568, t);
  PTR(t, p->root);
  PTR(GAME + 0x35fa518, t);
  PTR(t, p->sea);
  p->island += 0x342fc0;
  p->sea += 0x6c05038;
  return 1;
}

static void at_centre(Arm *a, void *u) {
  (void)u;
  a->x[2] = CENTRE_X;
  a->x[3] = CENTRE_Y;
}
static void at_room(Arm *a, void *u) {
  Islands *s = u;
  if (s->n_rooms == 16) {
    return;
  }
  s->room[s->n_rooms].x = (int16_t)a->x[1];
  s->room[s->n_rooms].y = (int16_t)(a->x[1] >> 16);
  s->room[s->n_rooms].level = (uint8_t)a->x[2];
  s->room[s->n_rooms++].row = 0;
}
static void at_room_row(Arm *a, void *u) {
  Islands *s = u;
  if (s->n_rooms) {
    s->room[s->n_rooms - 1].row = (uint8_t)a->x[0];
  }
}

int islands_open(Islands *s, int (*read)(uint64_t, void *, size_t)) {
  memset(s, 0, sizeof *s);
  if (!(s->arm = arm_new(read))) {
    return 0;
  }
  arm_hook(s->arm, GAME + AT_CENTRE, at_centre, s);
  arm_hook(s->arm, GAME + AT_ROOM, at_room, s);
  arm_hook(s->arm, GAME + AT_ROOM_ROW, at_room_row, s);
  return 1;
}
static int put(Islands *s, uint64_t a, uint32_t v, int n) {
  return arm_put(s->arm, a, &v, n);
}
static uint32_t get(Islands *s, uint64_t a, int n) {
  uint32_t v = 0;
  arm_get(s->arm, a, &v, n);
  return v;
}
static void call(
    Islands *s, uint32_t f, int n, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e
) {
  uint64_t v[5] = {a, b, c, d, e};
  arm_call(s->arm, GAME + f, n, v);
}

void islands_flight(Islands *s, const Places *p, uint32_t seed, uint16_t doll, int full) {
  s->at = *p;
  s->seed = seed;
  s->doll = doll;
  s->full = full;
  s->error = NULL;
  s->n_rooms = 0;
  memset(&s->out, 0, sizeof s->out);
  s->out.legendary = -1;
  arm_reset(s->arm);
  put(s, p->dream + 0xa1ec, seed, 4);
  put(s, ARM_SCRATCH, doll, 2);
  call(s, F_THEME, 2, doll, ARM_SCRATCH, 0, 0, 0);
  s->step = 1;
}
void islands_unlocked(Islands *s, const Places *p) {
  s->at = *p;
  s->error = NULL;
  arm_reset(s->arm);
  put(s, p->gm + 0x30, DREAM_ISLAND, 1);
  call(s, F_UNLOCKED, 1, p->island, 0, 0, 0, 0);
  s->step = 10;
}
/* The game's function has returned: what comes next. 1 when there is nothing more */
static int next(Islands *s) {
  const Places *p = &s->at;
  Flight *o = &s->out;
  switch (s->step++) {
    case 1:
      call(s, F_BEGIN, 1, p->island, 0, 0, 0, 0);
      return 0;
    case 2:
      o->theme = (uint16_t)get(s, p->dream + 0xa1f0, 2);
      o->special = (uint8_t)get(s, p->dream + 0xa1f2, 1);
      o->seed = get(s, p->dream + 0xa1ec, 4);
      if (!o->special && !s->full) {
        return 1; /* no big cave, no legendary */
      }
      put(s, p->gm + 0x30, DREAM_ISLAND, 1);
      put(s, p->dream + 0xa1f3, DREAM_ISLAND, 1);
      put(s, p->sea, ISLAND_SEA, 1); /* the area you fly from may have another one */
      call(s, F_UNLOCKED, 1, p->island, 0, 0, 0, 0);
      return 0;
    case 3:
      put(s, p->dream + 0xa200, 0, 4);
      /* the island's zone exists only while you are on it */
      for (int x = 3; x < 32; x++) {
        for (int y = 96; y < 125; y++) {
          put(s, p->root + ZONES + (uint64_t)x * ZONE_X + (uint64_t)y * ZONE_Y + ZONE_KIND, 10, 1);
        }
      }
      s->arm->hooks_on = 1;
      call(s, F_TERRAIN, 5, p->dream, 0, 1, 1, 0);
      return 0;
    case 4:
      s->arm->hooks_on = 7;
      call(s, F_CAVES, 1, p->island, 0, 0, 0, 0);
      return 0;
    case 5: {
      uint32_t n = get(s, p->island + 0x10, 4);
      o->n = (uint8_t)(n < WHO ? n : WHO);
      o->full = 1;
      for (int i = 0; i < o->n; i++) {
        o->who[i] = (uint16_t)get(s, p->island + 0x16 + 4 * (uint64_t)i, 2);
      }
      if (!o->n) {
        s->error = "no residents came out";
        return 1;
      }
      for (int r = 0; r < s->n_rooms; r++) {
        for (int l = 0; l < LEGENDARIES; l++) {
          if (s->room[r].row == LEGENDARY[l].row) {
            for (int i = 0; i < o->n; i++) {
              if (o->who[i] == LEGENDARY[l].resident) {
                o->legendary = (int8_t)l;
                o->x = s->room[r].x;
                o->y = s->room[r].y;
                o->level = s->room[r].level;
              }
            }
          }
        }
      }
      return 1;
    }
    default:
      arm_get(s->arm, p->island + 0x1c0, s->unlocked, 16);
      return 1;
  }
}
int islands_run(Islands *s, int64_t steps) {
  int r = arm_run(s->arm, steps);
  if (r == ARM_DONE) {
    if (!next(s)) {
      return 0;
    }
    s->arm->hooks_on = 0;
    return s->error ? -1 : 1;
  }
  if (r == ARM_RUNNING) {
    return 0;
  }
  s->error = r == ARM_FAULT    ? "the game's memory changed"
             : r == ARM_MEMORY ? "not enough memory"
                               : "an unknown instruction";
  return -1;
}
