/* Legendary Tracker: says when a legendary will be on a Dream Island. Everything goes through
 * Modtopia: the game's memory is read with mem_read (never written), the calculation takes a little
 * of each frame, and the panel is drawn over the game. */
#include <modtopia/modtopia.h>
#include <stdio.h>
#include <string.h>
#include "islands.h"
#include "report.h"

MT_DECLARE_MOD()

enum {
  FLIGHTS = 40,
  WORTH_IT = 5,
  STEPS = 20000,
  TRIES = 3,
  STUCK = 8
}; /* flights looked at, how many are worth the wait, instructions between two looks at the clock,
      failures in a row before a flight is left out, and before the player is told */
#define SECOND 1000000000ull
enum {
  GREEN = 0x7CE38BFFu,
  LILAC = 0xD3B3FFFFu,
  RED = 0xFF8095FFu,
  GREY = 0xB3A3CFFFu,
  WHITE = 0xF5F0FFFFu,
  BACK = 0x25123FEBu,
  EDGE = 0x9B5CFFFFu,
  RULE = 0xC9A6FF33u
};
static const char *const VIEWS[] = {"Full panel", "One line", "Hidden"};
static const char *const DOLLS[LEGENDARIES] = {
    "doll_eevee",
    "doll_pikachu",
    "doll_arcanine",
    "doll_dragonite",
    "doll_starmie",
    "doll_butterfree"
};

static const MtHost *H;
static Islands isl;
static Places at;
static struct {
  uint8_t area, ready, island, arrived, n, owned[LEGENDARIES];
  uint16_t theme, who[WHO];
  uint32_t seed;
} live; /* the game now; ready: the map is loaded; island: on the dream island; owned: 1 lives with
           you, 2 only seen */
static struct {
  uint8_t area, ready, island, arrived, n;
  uint16_t who[WHO];
  uint32_t seed;
} seen; /* to notice when it stops changing */
static struct {
  int loaded, area, island, flights, known,
      checked; /* known: the story is known; checked: 0 no, 1 checking, 2 yes */
  uint32_t seed;
  uint64_t unlocked[2], story[2], asked, since, retry; /* story: the last reading, asked: when */
  Flight flight[FLIGHTS][LEGENDARIES],
      before[LEGENDARIES]; /* before: what was expected of the flight just taken */
  uint8_t have[FLIGHTS][LEGENDARIES], had[LEGENDARIES], again[FLIGHTS][LEGENDARIES];
  int fails, restarts; /* failures in a row; how often the results changed at this seed */
  const char *why;
  int here, match; /* on the island: which legendaries (bits, -1 not known yet), and 1 as expected,
                      0 not, -1 unknown */
} st;
static struct {
  int kind, i, l, forget;
  uint64_t steps, ns;
} job; /* 0 none, 1 the story, 2 a flight, 3 a flight again */
static int key_was_down,
    usable = -1, /* usable: the game version is the known one, -1 not looked yet */
    coop = -1;   /* coop: this is a player's game on a co-op server, -1 not looked yet */

static uint64_t clock_ns(void) {
  return MT_HOST_HAS(H, time_ns) && H->time_ns ? H->time_ns() : H->frame() * (SECOND / 60);
}
static int peek(uint64_t a, void *o, size_t n) {
  return H->mem_read(a, o, n) == MT_OK;
}
/* On a co-op server the server's own game makes the island, with a seed the players only get once
 * they have landed. Recompia keeps a player's game on a server apart from the solo one by its save
 * folder. In Link Play the guest's seed is sent along with the trip, so nothing changes there. */
static int on_a_server(MtMod *m) {
  const char *dir = MT_HOST_HAS(H, save_dir) && H->save_dir ? H->save_dir(m) : NULL;
  return dir && strstr(dir, "world-client-save");
}
static int is_unlocked(int l) {
  int b = LEGENDARY[l].bit;
  return (int)(st.unlocked[b >> 6] >> (b & 63) & 1);
}
static int has_doll(MtMod *m, int l) {
  return H->config_bool(m, DOLLS[l]);
}
static int wanted(MtMod *m, int l) {
  return is_unlocked(l) && live.owned[l] != 1 && has_doll(m, l);
}
static int shown(MtMod *m, int l) {
  return live.owned[l] != 1 || !H->config_bool(m, "hide_owned");
}

/* ---------------------------------------------------------------- the game now */
static int read_live(void) {
  uint32_t n;
  uint64_t trip;
  uint8_t loaded, dex, home[16];
  uint16_t who;
  if (!places_read(H->mem_read, &at) || !peek(at.gm + 0x30, &live.area, 1) ||
      !peek(at.dream + 0xa1ec, &live.seed, 4) || !live.seed) {
    return 0;
  }
  if (!peek(at.dream + 0xa1f0, &live.theme, 2) || !peek(at.dream + 0xa200, &live.arrived, 1) ||
      !peek(at.island + 0x10, &n, 4) || !peek(at.dream + 0xa1f3, &loaded, 1) ||
      !peek(at.dream + 0xa1f8, &trip, 8)) {
    return 0;
  }
  live.ready = loaded == live.area;
  /* the island is built on the map of Palette Town: only the trip tells the two apart */
  live.island = live.area == DREAM_ISLAND && (trip || live.arrived);
  live.n = (uint8_t)(n < WHO ? n : WHO);
  memset(live.who, 0, sizeof live.who);
  for (int i = 0; i < live.n; i++) {
    if (!peek(at.island + 0x16 + 4 * (uint64_t)i, &who, 2)) {
      return 0;
    }
    live.who[i] = who;
  }
  for (int l = 0; l < LEGENDARIES; l++) {
    if (!peek(at.root + 0x717e7c + LEGENDARY[l].dex, &dex, 1) ||
        !peek(at.root + 0x128 + 384 * (uint64_t)LEGENDARY[l].home, home, 16)) {
      return 0;
    }
    live.owned[l] = (dex & 3) == 3 ? 2 : 0;
    for (int i = 0; i < 16; i++) {
      if (home[i]) {
        live.owned[l] = 1;
      }
    }
  }
  return 1;
}
static void names(char *o, const uint16_t *who, int n) {
  *o = 0;
  for (int i = 0; i < n; i++) {
    snprintf(o + strlen(o), 6, " %x", who[i]);
  }
}
static void drop_job(void) {
  job.kind = 0;
  job.forget = 1;
}
static void drop_flights(void) {
  memset(st.have, 0, sizeof st.have);
  st.checked = 0;
}

static void look(MtMod *mod, uint64_t now) {
  if (!read_live()) {
    if (st.loaded) {
      memset(&st, 0, sizeof st);
      drop_job();
    }
    return;
  }
  int island = live.island, first = !st.loaded;
  if (first) {
    st.loaded = 1;
    st.area = -1;
    st.here = st.match = -1;
  }
  if (live.area != seen.area || live.ready != seen.ready || island != seen.island ||
      live.seed != seen.seed ||
      (island && (live.arrived != seen.arrived || live.n != seen.n ||
                  memcmp(live.who, seen.who, sizeof seen.who)))) {
    seen.area = live.area;
    seen.ready = live.ready;
    seen.island = live.island;
    seen.seed = live.seed;
    seen.arrived = live.arrived;
    seen.n = live.n;
    memcpy(seen.who, live.who, sizeof seen.who);
    st.since = now;
  }
  if (live.seed != st.seed) {
    if (!first &&
        live.seed == seed_after(st.seed)) { /* one flight taken: everything comes one closer */
      memcpy(st.before, st.flight[0], sizeof st.before);
      memcpy(st.had, st.have[0], sizeof st.had);
      memmove(st.flight[0], st.flight[1], sizeof st.flight - sizeof st.flight[0]);
      memmove(st.have[0], st.have[1], sizeof st.have - sizeof st.have[0]);
      memset(st.have[FLIGHTS - 1], 0, sizeof st.have[0]);
      st.flights++;
      st.checked = 0;
    } else {
      drop_flights();
      memset(st.had, 0, sizeof st.had);
      st.flights = 0;
    }
    st.restarts = st.fails = 0;
    st.seed = live.seed;
    st.known = 0; /* while the game loads, the story reads wrong */
    st.here = st.match = -1;
    drop_job();
    note(
        H,
        mod,
        MT_LOG_INFO,
        "area %d, seed %08x, flights %d",
        live.area,
        (unsigned)live.seed,
        st.flights
    );
  }
  if (live.area != st.area || island != st.island) {
    st.area = live.area;
    st.island = island;
    st.known = 0;
    st.checked = 0;
    drop_job();
  }
  if (island && live.arrived && live.n && now - st.since > SECOND * 5 / 2 &&
      st.here < 0) { /* the list fills up a few seconds after you land */
    st.here = 0;
    for (int i = 0; i < live.n; i++) {
      for (int l = 0; l < LEGENDARIES; l++) {
        if (live.who[i] == LEGENDARY[l].resident) {
          st.here |= 1 << l;
        }
      }
    }
    char found[WHO * 5 + 1], expected[WHO * 5 + 1] = " -";
    names(found, live.who, live.n);
    for (int l = 0; l < LEGENDARIES; l++) {
      const Flight *f = &st.before[l];
      if (st.had[l] && f->full && f->seed == live.seed && f->theme == live.theme) {
        st.match = f->n == live.n && !memcmp(f->who, live.who, sizeof f->who);
        names(expected, f->who, f->n);
        break;
      }
    }
    note(
        H,
        mod,
        MT_LOG_INFO,
        "island: theme %x, residents%s, expected%s, prediction %s",
        live.theme,
        found,
        expected,
        st.match < 0 ? "not known"
        : st.match   ? "right"
                     : "WRONG"
    );
  }
}

/* ---------------------------------------------------------------- the calculation, a little each
 * frame */
static int pick(
    MtMod *mod, int *i, int *l
) { /* the next flight to work out: those of legendaries you still need come first */
  for (int pass = 0; pass < 2; pass++) {
    for (*i = 0; *i < FLIGHTS; ++*i) {
      for (*l = 0; *l < LEGENDARIES; ++*l) {
        if (is_unlocked(*l) && shown(mod, *l) && wanted(mod, *l) == !pass &&
            (!st.have[*i][*l] || (!*i && !st.flight[0][*l].full))) {
          return 1;
        }
      }
    }
  }
  return 0;
}
static uint32_t seed_of(int i) {
  uint32_t s = st.seed;
  while (i-- > 0) {
    s = seed_after(s);
  }
  return s;
}
static int start_job(MtMod *mod, uint64_t now) {
  int i = 0, l = 0, kind = 0;
  if (!st.known || now - st.asked > 3 * SECOND) { /* the story goes on while you play */
    kind = 1;
    job.forget = 1;
  } else if (st.checked == 1) {
    for (i = 0; i < FLIGHTS && !kind; i++) {
      for (l = 0; l < LEGENDARIES; l++) {
        if (st.again[i][l]) {
          kind = 3;
          i--;
          break;
        }
      }
    }
    if (!kind) {
      st.checked = 2;
      return 0;
    }
  } else if (pick(mod, &i, &l)) {
    kind = 2;
  } else if (!st.checked && now - st.since > 10 * SECOND) { /* read the game again and recheck what
                                                               was found, and some of the rest */
    int n = 0;
    memset(st.again, 0, sizeof st.again);
    for (i = 0; i < FLIGHTS; i++) {
      for (l = 0; l < LEGENDARIES; l++) {
        if (st.have[i][l] &&
            (st.flight[i][l].legendary >= 0 || st.flight[i][l].failed || !(n++ % 24))) {
          st.again[i][l] = 1;
        }
      }
    }
    st.checked = 1;
    job.forget = 1;
    return 0;
  } else {
    return 0;
  }
  if (job.forget) {
    arm_forget(isl.arm);
    job.forget = 0;
  }
  if (kind == 1) {
    islands_unlocked(&isl, &at);
  } else {
    islands_flight(&isl, &at, seed_of(i), LEGENDARY[l].doll_id, !i);
  }
  job.kind = kind;
  job.i = i;
  job.l = l;
  job.steps = isl.arm->steps;
  job.ns = 0;
  return 1;
}
static void end_job(MtMod *mod, int r, uint64_t now) {
  Flight *f = &st.flight[job.i][job.l];
  int kind = job.kind;
  job.kind = 0;
  if (r < 0) {
    note(
        H,
        mod,
        MT_LOG_WARN,
        "%s %d with %s: %s (step %d, %llx at %llx)",
        kind == 1 ? "story" : "flight",
        kind == 1 ? 0 : job.i + 1,
        kind == 1 ? "-" : LEGENDARY[job.l].doll,
        isl.error,
        isl.step,
        (unsigned long long)isl.arm->bad,
        (unsigned long long)(isl.arm->pc - GAME)
    );
    job.forget = 1;
    st.why = isl.error;
    st.fails++;
    if (kind == 1 || st.fails < TRIES) {
      st.retry = now + 2 * SECOND;
    } else if (st.fails < STUCK) { /* leave this flight out and go on with the others */
      if (kind == 2) {
        memset(f, 0, sizeof *f);
        f->legendary = -1;
        f->full = f->failed = 1;
        st.have[job.i][job.l] = 1;
        st.checked = 0;
      }
      st.again[job.i][job.l] = 0;
    }
    if (st.fails >= STUCK) { /* nothing works here: wait, then start over */
      st.retry = now + 20 * SECOND;
      drop_flights();
    }
    return;
  }
  if (kind != 1 || !st.known) {
    st.fails = 0;
  }
  if (kind == 1) {
    /* a change counts when it is the first reading here, or when two in a row agree */
    if (memcmp(st.unlocked, isl.unlocked, sizeof st.unlocked) &&
        (!st.known || !memcmp(st.story, isl.unlocked, sizeof st.story))) {
      drop_flights();
      memcpy(st.unlocked, isl.unlocked, sizeof st.unlocked);
      note(H, mod, MT_LOG_INFO, "story %llx", (unsigned long long)st.unlocked[0]);
    }
    memcpy(st.story, isl.unlocked, sizeof st.story);
    st.asked = now;
    st.known = 1;
    return;
  }
  if (isl.out.full && job.i < 2) {
    note(
        H,
        mod,
        MT_LOG_DEBUG,
        "flight %d with %s: %llu instructions, %.0f ms",
        job.i + 1,
        LEGENDARY[job.l].doll,
        (unsigned long long)(isl.arm->steps - job.steps),
        job.ns / 1e6
    );
  }
  if (kind == 3) {
    st.again[job.i][job.l] = 0;
    if (f->failed) { /* now it worked */
      *f = isl.out;
    } else if (
        f->seed != isl.out.seed || f->theme != isl.out.theme || f->special != isl.out.special ||
        f->legendary != isl.out.legendary || f->x != isl.out.x || f->y != isl.out.y
    ) {
      note(
          H,
          mod,
          MT_LOG_WARN,
          "flight %d with %s came out different the second time",
          job.i + 1,
          LEGENDARY[job.l].doll
      );
      if (st.restarts++ < TRIES) { /* start over */
        drop_flights();
        job.forget = 1;
      } else { /* it would never end: the player is told not to trust it */
        *f = isl.out;
      }
    }
    return;
  }
  *f = isl.out;
  st.have[job.i][job.l] = 1;
  st.checked = 0;
}
static void work(MtMod *mod, uint64_t now) {
  const char *how = H->config_string(mod, "effort");
  uint64_t limit = how && !strcmp(how, "Gentle") ? 1000000
                   : how && !strcmp(how, "Fast") ? 6000000
                                                 : 2500000,
           t = now;
  if (!st.loaded || st.island || now - st.since < (live.ready ? 3 : 15) * SECOND ||
      now < st.retry) {
    return;
  }
  do {
    if (!job.kind && !start_job(mod, now)) {
      return;
    }
    int r = islands_run(&isl, STEPS);
    uint64_t u = clock_ns();
    job.ns += u - t;
    t = u;
    if (r) {
      end_job(mod, r, now);
    }
    if (st.retry > now) {
      return;
    }
  } while (t - now < limit);
}

/* ---------------------------------------------------------------- the picture */
static float ox, oy;
static float width(const char *t, float size) {
  /* Recompia's font gives every letter the same width: 0.53 of the size, up to 0.57 once rounded to
   * whole pixels */
  return 0.58f * size * (float)strlen(t);
}
static void place(MtMod *m, float w, float h) {
  const char *c = H->config_string(m, "corner");
  int right = c && strstr(c, "right"), bottom = c && strstr(c, "Bottom");
  ox = right ? 1890 - w : 30;
  oy = bottom ? 1050 - h : right ? 30.f : 100.f; /* top left: below the frame rate counter */
}
static void box(MtMod *m, float x, float y, float w, float h, uint32_t c) {
  H->draw_rect(m, ox + x, oy + y, w, h, c);
}
static void text(MtMod *m, float x, float y, float size, uint32_t c, const char *t) {
  if (*t) {
    H->draw_text(m, ox + x, oy + y, size, c, t);
  }
}
static int first_flight(int l) {
  for (int i = 0; i < FLIGHTS; i++) {
    if (st.have[i][l] && st.flight[i][l].legendary == l) {
      return i + 1;
    }
  }
  return 0;
}
static int worked_out(int l) {
  int i = 0;
  while (i < FLIGHTS && st.have[i][l]) {
    i++;
  }
  return i;
}

static uint32_t advice(MtMod *m, char *o, size_t n) {
  char up[32], who[96] = "";
  int best = 0, which = 0, done = 0, all = 0;
#define UPPER(s)                                                             \
  do {                                                                       \
    size_t k = 0;                                                            \
    for (; (s)[k] && k < sizeof up - 1; k++)                                 \
      up[k] = (char)((s)[k] >= 'a' && (s)[k] <= 'z' ? (s)[k] - 32 : (s)[k]); \
    up[k] = 0;                                                               \
  } while (0)
  if (coop > 0) {
    snprintf(
        o,
        n,
        "No predictions on a co-op server: the islands come from the server's seed, which this mod "
        "cannot read."
    );
    return LILAC;
  }
  if (usable < 0) {
    snprintf(o, n, "Starting...");
    return LILAC;
  }
  if (!usable) {
    snprintf(o, n, "This game version is not known: Legendary Tracker works with 3.0.0");
    return RED;
  }
  if (!st.loaded) {
    snprintf(o, n, "Waiting for you to load your save");
    return LILAC;
  }
  if (st.island) {
    if (st.here < 0) {
      snprintf(o, n, "Checking who is on this island...");
      return LILAC;
    }
    for (int l = 0; l < LEGENDARIES; l++) {
      if (st.here >> l & 1) {
        UPPER(LEGENDARY[l].name);
        snprintf(who + strlen(who), sizeof who - strlen(who), "%s%s", *who ? " AND " : "", up);
      }
    }
    if (*who) {
      snprintf(o, n, "%s HERE! Look in the deepest room of the cave.", who);
      return GREEN;
    }
    snprintf(o, n, "No legendary on this island: you can go back.");
    return WHITE;
  }
  if (st.fails >= STUCK) {
    snprintf(
        o,
        n,
        "This cannot be worked out here: try from another area. To tell the author, save a report "
        "in "
        "the settings."
    );
    return RED;
  }
  if (!st.known && !(st.unlocked[0] | st.unlocked[1])) {
    snprintf(o, n, "Reading the game...");
    return LILAC;
  }
  for (int l = 0; l < LEGENDARIES; l++) {
    if (wanted(m, l)) {
      int q = first_flight(l), k = worked_out(l);
      all += FLIGHTS;
      done += k;
      if (q && (!best || q < best)) {
        best = q;
        which = l;
      }
    }
  }
  int sure = best > 0;
  for (int l = 0; l < LEGENDARIES && sure; l++) {
    if (wanted(m, l) && worked_out(l) < best - 1) {
      sure = 0; /* nothing sooner can still turn up */
    }
  }
  if (!sure && done < all) {
    snprintf(o, n, "Calculating the next %d flights... %d%%", FLIGHTS, done * 100 / all);
    return LILAC;
  }
  if (!all) {
    for (int l = 0; l < LEGENDARIES; l++) {
      if (is_unlocked(l) && live.owned[l] != 1) {
        snprintf(
            o,
            n,
            "%s needs the %s doll: got it? Turn it on in the settings.",
            LEGENDARY[l].name,
            LEGENDARY[l].doll
        );
        return LILAC;
      }
    }
    for (int l = 0; l < LEGENDARIES; l++) {
      if (live.owned[l] != 1) {
        snprintf(
            o, n, "Nothing to look for now: go on with the story to unlock %s.", LEGENDARY[l].name
        );
        return LILAC;
      }
    }
    snprintf(o, n, "You own all the legendaries of the Dream Islands!");
    return GREEN;
  }
  if (!best) {
    snprintf(o, n, "None you need in the next %d flights with your dolls: change area.", FLIGHTS);
    return LILAC;
  }
  UPPER(LEGENDARY[which].doll);
  if (best == 1) {
    snprintf(who, sizeof who, "%s", up);
    UPPER(LEGENDARY[which].name);
    snprintf(o, n, "FLY NOW WITH THE %s DOLL: %s SHOWS UP!", who, up);
    return GREEN;
  }
  if (best <= WORTH_IT) {
    snprintf(
        o,
        n,
        "Take %d flight%s with any doll, then fly with %s: %s shows up.",
        best - 1,
        best == 2 ? "" : "s",
        up,
        LEGENDARY[which].name
    );
    return GREEN;
  }
  snprintf(
      o, n, "%s only on flight %d: better change area for a new seed.", LEGENDARY[which].name, best
  );
  return LILAC;
}
static void draw(MtMod *m, int line) {
  static const float COL[] = {24, 165, 315, 410, 545};
  enum {
    WIDE = 860,
    SAY = 18,
    DATA = 23,
    ROW = 36
  }; /* the table is what matters: its letters are the big ones */
  char say[200], t[120];
  uint32_t c = advice(m, say, sizeof say);
  const char *key = H->config_string(m, "key");
  if (line) {
    float w = 40 + width(say, 20);
    place(m, w, 36);
    box(m, 0, 0, w, 36, BACK);
    box(m, 0, 0, 5, 36, EDGE);
    text(m, 20, 7, 20, c, say);
    return;
  }
  char *part[4];
  int parts = 0, rows = 0; /* parts: the advice, on as many lines as it needs */
  for (char *p = say; p && parts < 4;) {
    char *cut = NULL;
    part[parts++] = p;
    for (char *q = p; (q = strchr(q, ' ')); q++) {
      *q = 0;
      int fits = width(p, SAY) <= WIDE - 48;
      *q = ' ';
      if (!fits) {
        break;
      }
      cut = q;
    }
    if (width(p, SAY) <= WIDE - 48 || !cut) {
      break;
    }
    *cut = 0;
    p = cut + 1;
  }
  if (st.loaded && usable > 0 && (st.unlocked[0] | st.unlocked[1])) {
    for (int l = 0; l < LEGENDARIES; l++) {
      rows += shown(m, l);
    }
  }
  float y = 42, tall = y + 24 * (float)parts + (rows ? 38 + ROW * (float)rows : 0) + 30;
  place(m, WIDE, tall);
  box(m, 0, 0, WIDE, tall, BACK);
  box(m, 0, 0, 6, tall, EDGE);
  text(m, 24, 12, 20, WHITE, "Dream Island legendaries");
  if (st.loaded) {
    if (st.area == DREAM_ISLAND) {
      snprintf(
          t, sizeof t, "%s   flights: %d", st.island ? "Dream Island" : "Palette Town", st.flights
      );
    } else {
      snprintf(t, sizeof t, "Area %d   flights: %d", st.area, st.flights);
    }
    text(m, WIDE - 24 - width(t, 17), 14, 17, GREY, t);
  }
  for (int i = 0; i < parts; i++, y += 24) {
    text(m, 24, y, SAY, c, part[i]);
  }
  if (rows) {
    static const char *const HEAD[] = {"Legendary", "Doll", "Own doll", "Own it", "Shows up"};
    y += 12;
    for (int i = 0; i < 5; i++) {
      text(m, COL[i], y, 16, GREY, HEAD[i]);
    }
    y += 24;
    for (int l = 0; l < LEGENDARIES; l++) {
      int doll = has_doll(m, l), q = first_flight(l);
      uint32_t k = GREY;
      if (!shown(m, l)) {
        continue;
      }
      if (!is_unlocked(l)) {
        snprintf(t, sizeof t, "locked");
      } else if (q && !doll) {
        snprintf(t, sizeof t, "you need the doll");
      } else if (q) {
        k = q <= WORTH_IT ? GREEN : WHITE;
        if (q == 1) {
          snprintf(t, sizeof t, "YES, next flight");
        } else {
          snprintf(t, sizeof t, "yes, after %d flight%s", q - 1, q == 2 ? "" : "s");
        }
      } else if (worked_out(l) < FLIGHTS) {
        k = LILAC;
        snprintf(t, sizeof t, "calculating");
      } else {
        k = WHITE;
        snprintf(t, sizeof t, "none in the next %d", FLIGHTS);
      }
      const char *own = live.owned[l] == 1 ? "yes" : live.owned[l] ? "only seen" : "no";
      box(m, 16, y, WIDE - 32, 1, RULE);
      text(m, COL[0], y + 6, DATA, k, LEGENDARY[l].name);
      text(m, COL[1], y + 6, DATA, k, LEGENDARY[l].doll);
      text(m, COL[2], y + 6, DATA, doll ? GREY : RED, doll ? "yes" : "no");
      text(m, COL[3], y + 6, DATA, live.owned[l] == 1 ? GREEN : GREY, own);
      text(m, COL[4], y + 6, DATA, k, t);
      y += ROW;
    }
    y += 2;
  }
  int wrong = 0;
  const char *say_too = "";
  if (rows && st.island) {
    wrong = !st.match;
    if (st.match >= 0) {
      say_too = wrong ? "The Pokemon in the caves do NOT match the prediction!   "
                      : "The Pokemon in the caves match the prediction.   ";
    }
  } else if (rows && st.restarts > TRIES) {
    wrong = 1;
    say_too = "The results keep changing here: do not trust them.   ";
  } else if (rows && st.checked == 2) {
    say_too = "Results checked twice.   ";
  }
  snprintf(t, sizeof t, "%s%s%s", say_too, key ? key : "", key && *key ? ": change view" : "");
  text(m, 24, y + 5, 15, wrong ? RED : GREY, t);
}

/* ---------------------------------------------------------------- the report */
static int report_wanted; /* the button was pressed: the menu may run on a thread of its own */
static void on_config(MtMod *mod, const char *key, void *user) {
  (void)mod;
  (void)user;
  if (key && !strcmp(key, "report")) {
    report_wanted = 1;
  }
}
static void bytes(FILE *f, const char *name, uint64_t a, int n) {
  uint8_t b;
  fprintf(f, "%s:", name);
  for (int i = 0; i < n; i++) {
    if (peek(a + (uint64_t)i, &b, 1)) {
      fprintf(f, " %02x", b);
    } else {
      fprintf(f, " ??");
    }
  }
  fputc('\n', f);
}
static void save_report(MtMod *mod) {
  char shown[200], say[260];
  FILE *f = report_open(H, mod, shown, sizeof shown);
  if (!f) {
    note(H, mod, MT_LOG_ERROR, "the report could not be written");
    if (MT_HOST_HAS(H, notify) && H->notify) {
      H->notify(mod, "The report could not be saved", 6);
    }
    return;
  }
  const char *effort = H->config_string(mod, "effort");
  fprintf(
      f,
      "Legendary Tracker report. No names, no account; of the save, only what is about the "
      "legendaries.\n\n"
  );
  fprintf(f, "mod %s, game %s, %s\n", H->mod_version(mod), H->game_version, H->platform);
  fprintf(f, "%s, Modtopia API %x\n", H->host_name, (unsigned)H->api_version);
  fprintf(
      f,
      "frame %llu, game known %d, co-op server %d, overlay %d, speed %s, hide owned %d\n\n",
      (unsigned long long)H->frame(),
      usable,
      coop,
      H->config_bool(mod, "overlay"),
      effort ? effort : "?",
      H->config_bool(mod, "hide_owned")
  );
  fprintf(
      f,
      "loaded %d, area %d%s, seed %08x, flights %d\n",
      st.loaded,
      st.area,
      st.island ? " (dream island)" : "",
      (unsigned)st.seed,
      st.flights
  );
  fprintf(
      f,
      "story %016llx %016llx, known %d, checked %d\n",
      (unsigned long long)st.unlocked[0],
      (unsigned long long)st.unlocked[1],
      st.known,
      st.checked
  );
  fprintf(
      f,
      "failures in a row %d (%s), restarts %d, pages %d\n",
      st.fails,
      st.why ? st.why : "none",
      st.restarts,
      isl.arm->n_pages
  );
  if (st.loaded) { /* what tells the dream island from Palette Town, and the state of the trip */
    bytes(f, "trip", at.dream + 0xa1e8, 28);
    bytes(f, "sea", at.sea, 1);
  }
  fprintf(f, "\nlegendary  story  doll  own  flights done / failed  shows up on flight\n");
  for (int l = 0; l < LEGENDARIES; l++) {
    int failed = 0;
    for (int i = 0; i < FLIGHTS; i++) {
      failed += st.have[i][l] && st.flight[i][l].failed;
    }
    fprintf(
        f,
        "%-9s  %-5s  %-4s  %-4s %d / %d  ",
        LEGENDARY[l].name,
        is_unlocked(l) ? "yes" : "no",
        has_doll(mod, l) ? "yes" : "no",
        live.owned[l] == 1 ? "yes"
        : live.owned[l]    ? "seen"
                           : "no",
        worked_out(l),
        failed
    );
    for (int i = 0; i < FLIGHTS; i++) {
      const Flight *q = &st.flight[i][l];
      if (st.have[i][l] && q->legendary == l) {
        fprintf(f, " %d (room at %d,%d level %d)", i + 1, q->x, q->y, q->level);
      }
    }
    fputc('\n', f);
  }
  fprintf(f, "\nWhat happened\n");
  report_notes(f);
  fclose(f);
  snprintf(say, sizeof say, "Report saved in Recompia's folder: %s", shown);
  if (MT_HOST_HAS(H, notify) && H->notify) {
    H->notify(mod, say, 10);
  }
}

static int asleep;
static int on_frame(MtMod *mod, const MtEvent *ev, void *user) {
  if (report_wanted) {
    report_wanted = 0;
    save_report(mod);
  }
  if (!H->config_bool(mod, "overlay")) {
    asleep = 1;
    return MT_EVENT_CONTINUE; /* switched off: nothing is read, worked out or drawn */
  }
  const char *key = H->config_string(mod, "key"), *v = H->config_string(mod, "view");
  int down = key && *key && H->key_down(mod, key) == 1, view = 1;
  (void)user;
  for (int i = 0; i < 3; i++) {
    if (v && !strcmp(v, VIEWS[i])) {
      view = i;
    }
  }
  if (down && !key_was_down) {
    view = (view + 1) % 3;
    H->config_set(mod, "view", VIEWS[view]);
  }
  key_was_down = down;
  if (view == 2) {
    asleep = 1;
    return MT_EVENT_CONTINUE;
  }
  if (coop < 0) {
    coop = on_a_server(mod);
    if (coop) {
      note(H, mod, MT_LOG_INFO, "co-op server: no predictions");
    }
  }
  if (usable < 1 && !(ev->frame % 60)) {
    usable = game_is_known(H->mem_read);
  }
  if (usable > 0 && !coop) {
    uint64_t now = clock_ns();
    if (asleep) { /* the game went on in the meantime: read it again and recheck the results */
      drop_job();
      job.forget = 1;
      st.known = st.checked = 0;
      st.since = now;
    }
    if (asleep || !(ev->frame % 15)) {
      look(mod, now);
    }
    asleep = 0;
    work(mod, now);
  }
  draw(mod, view == 1);
  return MT_EVENT_CONTINUE;
}

MT_EXPORT int mod_init(const MtHost *host, MtMod *mod) {
  H = host;
  if (!MT_HOST_HAS(host, draw_text) || !host->draw_text || !host->draw_rect || !host->key_down) {
    host->log(mod, MT_LOG_ERROR, "this game build cannot draw for mods: update Recompia");
    return MT_ERR_VERSION;
  }
  if (!islands_open(&isl, host->mem_read)) {
    host->log(mod, MT_LOG_ERROR, "not enough memory");
    return MT_ERR;
  }
  if (host->on_config_changed) {
    host->on_config_changed(mod, on_config, NULL);
  }
  return host->subscribe(mod, "FrameStart", MT_PRIORITY_NORMAL, on_frame, NULL);
}
