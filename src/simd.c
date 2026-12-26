/* The vector instructions of the interpreter, one lane at a time, and the arithmetic both files
 * share. */
#include "arm.h"
#include <math.h>
#include <string.h>
#define F(w, hi, lo) ((w) >> (lo) & ((1u << ((hi) - (lo) + 1)) - 1))

/* ---------------------------------------------------------------- arithmetic */
static uint64_t bits_d(double v) {
  uint64_t r;
  memcpy(&r, &v, 8);
  return r;
}
static double from_d(uint64_t v) {
  double r;
  memcpy(&r, &v, 8);
  return r;
}
static uint32_t bits_f(float v) {
  uint32_t r;
  memcpy(&r, &v, 4);
  return r;
}
static float from_f(uint32_t v) {
  float r;
  memcpy(&r, &v, 4);
  return r;
}

static double two_sum(double a, double b, double *e) {
  double s = a + b, t = s - a;
  *e = (a - (s - t)) + (b - t);
  return s;
}
/* the sum of a and b, with the last bit telling that something was cut: rounding it again to fewer
 * bits is then exact */
static double add_odd(double a, double b) {
  double e, s = two_sum(a, b, &e);
  if (s - s != 0) {
    return a + b;
  }
  if (e != 0 && !(bits_d(s) & 1)) {
    uint64_t u = bits_d(s);
    u += (e > 0) == (s > 0) ? 1 : (uint64_t)-1;
    s = from_d(u);
  }
  return s;
}
float arm_fmaf(float a, float b, float c) {
  double p = (double)a * b, s = p + c; /* the product is exact */
  if (s != s || s - s != 0 || s == 0) {
    return (float)s;
  }
  return (float)add_odd(p, c);
}
/* The system's fma is not always rounded once (old Windows runtimes), so it is done here with whole
 * numbers */
double arm_fma(double a, double b, double c) {
  double r = a * b + c;
  if (a != a || b != b || c != c || a - a != 0 || b - b != 0 || c - c != 0) {
    return r;
  }
  if (a == 0 || b == 0) {
    return a * b + c;
  }
  if (c == 0) {
    double p = a * b;
    if (p != 0 && fabs(p) > 1e-290 && fabs(p) < 1e300) {
      return p;
    }
  }
  int ea, eb, ec = -5000;
  uint64_t ma = (uint64_t)ldexp(frexp(fabs(a), &ea), 53),
           mb = (uint64_t)ldexp(frexp(fabs(b), &eb), 53), mc = 0;
  if (c != 0) {
    mc = (uint64_t)ldexp(frexp(fabs(c), &ec), 53);
  }
  int sp = (a < 0) != (b < 0), sc = c < 0;
  ea += eb - 106;
  ec -= 53; /* a*b = ma*mb * 2^ea, c = mc * 2^ec */
  uint64_t al = (uint32_t)ma, ah = ma >> 32, bl = (uint32_t)mb, bh = mb >> 32,
           m = ah * bl + (al * bl >> 32), t = al * bh + (uint32_t)m;
  uint64_t ph = ah * bh + (m >> 32) + (t >> 32), pl = ma * mb, ch = 0, cl = 0;
  int sticky = 0, e = ea;
  /* bring the product to 126 bits, and c next to it */
  while (!(ph >> 61)) {
    ph = ph << 1 | pl >> 63;
    pl <<= 1;
    e--;
  }
  if (mc) {
    int d = ec - e; /* c = mc * 2^d in units of the product */
    if (d > 72) {   /* c is far bigger: the product only decides the rounding */
      int k = d - 72;
      d = 72;
      e += k;
      while (k > 0) {
        int j = k > 63 ? 63 : k;
        if (pl & ((1ull << j) - 1)) {
          sticky = 1;
        }
        pl = pl >> j | ph << (64 - j);
        ph >>= j;
        k -= j;
      }
    }
    if (d >= 64) {
      ch = mc << (d - 64);
    } else if (d > 0) {
      ch = mc >> (64 - d);
      cl = mc << d;
    } else if (d == 0) {
      cl = mc;
    } else if (d > -64) {
      cl = mc >> -d;
      if (mc & ((1ull << -d) - 1)) {
        if (sp == sc) {
          sticky = 1;
        } else {
          sticky = 1;
          cl++;
          if (!cl) {
            ch++;
          }
        }
      }
    } else if (sp == sc) {
      sticky = 1;
    } else {
      sticky = 1;
      cl = 1;
    }
    if (d > 0 && sticky && sp != sc) {
      pl++;
      if (!pl) {
        ph++;
      }
    }
  }
  int sg;
  uint64_t rh, rl;
  if (sp == sc) {
    rl = pl + cl;
    rh = ph + ch + (rl < pl);
    sg = sp;
  } else if (ph > ch || (ph == ch && pl >= cl)) {
    rl = pl - cl;
    rh = ph - ch - (pl < cl);
    sg = sp;
  } else {
    rl = cl - pl;
    rh = ch - ph - (cl < pl);
    sg = sc;
  }
  if (!rh && !rl) {
    return sticky ? (sg ? -4.9406564584124654e-324 : 4.9406564584124654e-324) * 0 : 0.0;
  }
  while (!(rh >> 63)) {
    rh = rh << 1 | rl >> 63;
    rl <<= 1;
    e--;
  }
  if (rl) {
    sticky = 1;
  }
  int drop = 11, top = e + 127 + 1; /* value = rh * 2^(e+64), its top bit is worth 2^(top-1) */
  if (top - 1 < -1022) {
    drop += -1022 - (top - 1);
  }
  if (drop > 64) {
    return sg ? -0.0 : 0.0;
  }
  uint64_t q = drop == 64 ? 0 : rh >> drop, rest = drop == 64 ? rh : rh & ((1ull << drop) - 1),
           half = 1ull << (drop - 1);
  if (rest > half || (rest == half && (sticky || q & 1))) {
    q++;
  }
  r = ldexp((double)q, e + 64 + drop);
  return sg ? -r : r;
}
float arm_minmax_f(float a, float b, int min, int number) {
  if ((a != a && !(bits_f(a) & 0x400000)) || (b != b && !(bits_f(b) & 0x400000))) {
    return a + b; /* a signalling NaN always wins */
  }
  if (a != a || b != b) {
    if (number && a == a) {
      return a;
    }
    if (number && b == b) {
      return b;
    }
    return a != a ? a : b;
  }
  if (a == 0 && b == 0) {
    return min ? (bits_f(a) >> 31 ? a : b) : (bits_f(a) >> 31 ? b : a);
  }
  return min ? (a < b ? a : b) : (a > b ? a : b);
}
double arm_minmax_d(double a, double b, int min, int number) {
  if ((a != a && !(bits_d(a) >> 51 & 1)) || (b != b && !(bits_d(b) >> 51 & 1))) {
    return a + b;
  }
  if (a != a || b != b) {
    if (number && a == a) {
      return a;
    }
    if (number && b == b) {
      return b;
    }
    return a != a ? a : b;
  }
  if (a == 0 && b == 0) {
    return min ? (bits_d(a) >> 63 ? a : b) : (bits_d(a) >> 63 ? b : a);
  }
  return min ? (a < b ? a : b) : (a > b ? a : b);
}
double arm_round(double v, int mode) {
  switch (mode) {
    case 1:
      return ceil(v);
    case 2:
      return floor(v);
    case 3:
      return trunc(v);
    case 4:
      return round(v);
    default: {
      double r = floor(v), d = v - r;
      if (d > 0.5 || (d == 0.5 && fmod(r, 2) != 0)) {
        r += 1;
      }
      return r == 0 ? copysign(0, v) : r;
    }
  }
}
uint64_t arm_to_int(double v, int u, int bits) {
  if (v != v) {
    return 0;
  }
  if (u) {
    double top = ldexp(1, bits);
    return v <= 0 ? 0 : v >= top ? (bits == 64 ? ~0ull : 0xffffffffull) : (uint64_t)v;
  }
  double top = ldexp(1, bits - 1);
  int64_t r = v >= top    ? (bits == 64 ? INT64_MAX : INT32_MAX)
              : v <= -top ? (bits == 64 ? INT64_MIN : INT32_MIN)
                          : (int64_t)v;
  return bits == 64 ? (uint64_t)r : (uint32_t)r;
}
/* the estimates of 1/x and 1/sqrt(x), from the ARM manual */
static uint64_t estimate(uint64_t v, int dbl, int root) {
  int eb = dbl ? 11 : 8, fb = dbl ? 52 : 23, exp = (int)(v >> fb) & ((1 << eb) - 1),
      all = (1 << eb) - 1;
  uint64_t sign = v & 1ull << (eb + fb), frac = (v & ((1ull << fb) - 1)) << (52 - fb),
           nan = (uint64_t)all << fb | 1ull << (fb - 1);
  if (exp == all && frac) {
    return v | 1ull << (fb - 1);
  }
  if (!exp && !frac) {
    return sign | (uint64_t)all << fb;
  }
  if (root && sign) {
    return nan;
  }
  if (exp == all) {
    return sign;
  }
  if (root) {
    if (!exp) {
      while (!(frac >> 51 & 1)) {
        frac = frac << 1 & 0xfffffffffffffull;
        exp--;
      }
      frac = frac << 1 & 0xfffffffffffffull;
    }
    int a = exp & 1 ? 128 | (int)(frac >> 45) : 256 | (int)(frac >> 44);
    int re = ((dbl ? 3068 : 380) - exp) / 2;
    a = a < 256 ? a * 2 + 1 : (a >> 1 << 1) * 2 + 2;
    int b = 512;
    while ((int64_t)a * (b + 1) * (b + 1) < 1 << 28) {
      b++;
    }
    return (uint64_t)re << fb | (uint64_t)((b + 1) / 2 & 255) << (fb - 8);
  }
  if (!dbl && !exp && frac < 1ull << 50) {
    return sign | 0x7f800000;
  }
  if (dbl && !exp && frac < 1ull << 50) {
    return sign | 0x7ffull << 52;
  }
  if (!exp) {
    if (!(frac >> 51 & 1)) {
      exp = -1;
      frac = frac << 2 & 0xfffffffffffffull;
    } else {
      frac = frac << 1 & 0xfffffffffffffull;
    }
  }
  int a = (256 | (int)(frac >> 44)) * 2 + 1, e = ((1 << 19) / a + 1) / 2,
      re = (dbl ? 2045 : 253) - exp;
  uint64_t f = (uint64_t)(e & 255) << 44;
  if (re == 0) {
    f = 1ull << 51 | f >> 1;
  } else if (re == -1) {
    f = 1ull << 50 | f >> 2;
    re = 0;
  }
  return sign | (uint64_t)re << fb | f >> (52 - fb);
}

/* ---------------------------------------------------------------- lanes */
static uint64_t get(const Vec *v, int sz, int i) {
  return sz == 0 ? v->b[i] : sz == 1 ? v->h[i] : sz == 2 ? v->s[i] : v->d[i];
}
static void set(Vec *v, int sz, int i, uint64_t x) {
  if (sz == 0) {
    v->b[i] = (uint8_t)x;
  } else if (sz == 1) {
    v->h[i] = (uint16_t)x;
  } else if (sz == 2) {
    v->s[i] = (uint32_t)x;
  } else {
    v->d[i] = x;
  }
}
static int64_t se(uint64_t v, int sz) {
  int k = 64 - (8 << sz);
  return (int64_t)(v << k) >> k;
}
static uint64_t ones(int sz) {
  return sz == 3 ? ~0ull : (1ull << (8 << sz)) - 1;
}
static uint64_t ext(uint64_t v, int sz, int u) {
  return u ? v : (uint64_t)se(v, sz);
}
static int64_t sat(int64_t v, int sz, int u, int *hit) { /* to the narrower size sz */
  int64_t lo = u ? 0 : -(1ll << ((8 << sz) - 1)),
          hi = u ? (int64_t)ones(sz) : (1ll << ((8 << sz) - 1)) - 1;
  (void)hit;
  return v < lo ? lo : v > hi ? hi : v;
}
/* lanes as numbers: z is 0 for float, 1 for double */
#define NUM(z, x) ((z) ? from_d(x) : (double)from_f((uint32_t)(x)))

static uint64_t fp3(int z, int op, uint64_t a, uint64_t b, uint64_t d) {
  enum {
    ADD,
    SUB,
    MUL,
    MULX,
    DIV,
    MAX,
    MIN,
    MAXNM,
    MINNM,
    MLA,
    MLS,
    EQ,
    GE,
    GT,
    AGE,
    AGT,
    ABD,
    RECPS,
    RSQRTS
  };
  if (z) {
    double x = from_d(a), y = from_d(b), r;
    switch (op) {
      case ADD:
        r = x + y;
        break;
      case SUB:
        r = x - y;
        break;
      case DIV:
        r = x / y;
        break;
      case ABD:
        r = fabs(x - y);
        break;
      case MULX:
        if ((x == 0 && isinf(y)) || (y == 0 && isinf(x))) {
          r = signbit(x) != signbit(y) ? -2.0 : 2.0;
          break;
        } /* fall through */
      case MUL:
        r = x * y;
        break;
      case MAX:
        r = arm_minmax_d(x, y, 0, 0);
        break;
      case MIN:
        r = arm_minmax_d(x, y, 1, 0);
        break;
      case MAXNM:
        r = arm_minmax_d(x, y, 0, 1);
        break;
      case MINNM:
        r = arm_minmax_d(x, y, 1, 1);
        break;
      case MLA:
        r = arm_fma(x, y, from_d(d));
        break;
      case MLS:
        r = arm_fma(-x, y, from_d(d));
        break;
      case EQ:
        return x == y ? ~0ull : 0;
      case GE:
        return x >= y ? ~0ull : 0;
      case GT:
        return x > y ? ~0ull : 0;
      case AGE:
        return fabs(x) >= fabs(y) ? ~0ull : 0;
      case AGT:
        return fabs(x) > fabs(y) ? ~0ull : 0;
      case RECPS:
        r = (x == 0 && isinf(y)) || (y == 0 && isinf(x)) ? 2.0 : arm_fma(-x, y, 2.0);
        break;
      default:
        r = (x == 0 && isinf(y)) || (y == 0 && isinf(x)) ? 1.5 : arm_fma(-x, y, 3.0) / 2;
        break;
    }
    return bits_d(r);
  }
  float x = from_f((uint32_t)a), y = from_f((uint32_t)b), r;
  switch (op) {
    case ADD:
      r = x + y;
      break;
    case SUB:
      r = x - y;
      break;
    case DIV:
      r = x / y;
      break;
    case ABD:
      r = fabsf(x - y);
      break;
    case MULX:
      if ((x == 0 && isinf(y)) || (y == 0 && isinf(x))) {
        r = signbit(x) != signbit(y) ? -2.0f : 2.0f;
        break;
      } /* fall through */
    case MUL:
      r = x * y;
      break;
    case MAX:
      r = arm_minmax_f(x, y, 0, 0);
      break;
    case MIN:
      r = arm_minmax_f(x, y, 1, 0);
      break;
    case MAXNM:
      r = arm_minmax_f(x, y, 0, 1);
      break;
    case MINNM:
      r = arm_minmax_f(x, y, 1, 1);
      break;
    case MLA:
      r = arm_fmaf(x, y, from_f((uint32_t)d));
      break;
    case MLS:
      r = arm_fmaf(-x, y, from_f((uint32_t)d));
      break;
    case EQ:
      return x == y ? 0xffffffff : 0;
    case GE:
      return x >= y ? 0xffffffff : 0;
    case GT:
      return x > y ? 0xffffffff : 0;
    case AGE:
      return fabsf(x) >= fabsf(y) ? 0xffffffff : 0;
    case AGT:
      return fabsf(x) > fabsf(y) ? 0xffffffff : 0;
    case RECPS:
      r = (x == 0 && isinf(y)) || (y == 0 && isinf(x)) ? 2.0f : arm_fmaf(-x, y, 2.0f);
      break;
    default:
      r = (x == 0 && isinf(y)) || (y == 0 && isinf(x)) ? 1.5f
                                                       : (float)(add_odd(-(double)x * y, 3.0) / 2);
      if (x != x || y != y) {
        r = x + y;
      }
      break;
  }
  return bits_f(r);
}
/* the floating point operation of a "three same" instruction, -1 when there is none; *pair for the
 * pairwise ones */
static int fp3_op(int u, int a, int c, int *pair) {
  static const int8_t t[4][8] = {
      {7, 9, 0, 3, 11, -1, 5, 17},
      {8, 10, 1, -1, -1, -1, 6, 18},
      {7, -1, 0, 2, 12, 14, 5, 4},
      {8, -1, 16, -1, 13, 15, 6, -1}
  };
  *pair = u && (c == 24 || c == 30 || (c == 26 && !a));
  return t[u * 2 + a][c - 24];
}

static int same3(Vec *d, const Vec *n, const Vec *m, int u, int sz, int c, int lanes, Vec *r) {
  if (c >= 24) {
    int z = sz & 1, pair, op = fp3_op(u, sz >> 1, c, &pair), k = 2 + z;
    if (op < 0) {
      return 0;
    }
    lanes = lanes == 1 ? 1 : lanes * (1 << sz) >> k;
    if (!lanes) {
      return 0;
    }
    for (int i = 0; i < lanes; i++) {
      if (pair) {
        const Vec *v = i < lanes / 2 ? n : m;
        int j = i % (lanes / 2) * 2;
        set(r, k, i, fp3(z, op, get(v, k, j), get(v, k, j + 1), 0));
      } else {
        set(r, k, i, fp3(z, op, get(n, k, i), get(m, k, i), get(d, k, i)));
      }
    }
    return 1;
  }
  if (c == 3) {
    int bytes = lanes << sz;
    for (int i = 0; i < 2; i++) {
      uint64_t a = n->d[i], b = m->d[i], o = d->d[i], x;
      switch (u << 2 | sz) {
        case 0:
          x = a & b;
          break;
        case 1:
          x = a & ~b;
          break;
        case 2:
          x = a | b;
          break;
        case 3:
          x = a | ~b;
          break;
        case 4:
          x = a ^ b;
          break;
        case 5:
          x = (o & a) | (~o & b);
          break;
        case 6:
          x = (a & b) | (o & ~b);
          break;
        default:
          x = (a & ~b) | (o & b);
      }
      r->d[i] = i && bytes < 16 ? 0 : x;
    }
    return 1;
  }
  for (int i = 0; i < lanes; i++) {
    uint64_t a = get(n, sz, i), b = get(m, sz, i), o = get(d, sz, i), x;
    if (c >= 20 && c <= 23) {
      if (lanes == 1) {
        return 0;
      }
      const Vec *v = i < lanes / 2 ? n : m;
      int j = i % (lanes / 2) * 2;
      a = get(v, sz, j);
      b = get(v, sz, j + 1);
    }
    int64_t p = (int64_t)ext(a, sz, u), q = (int64_t)ext(b, sz, u);
    int less = u ? a < b : p < q;
    switch (c) {
      case 0:
      case 2:
        if (sz == 3) {
          return 0;
        }
        x = (uint64_t)((p + q + (c == 2)) >> 1);
        break;
      case 4:
        if (sz == 3) {
          return 0;
        }
        x = (uint64_t)((p - q) >> 1);
        break;
      case 1:
      case 5:
        if (sz == 3) {
          return 0;
        }
        x = (uint64_t)sat(c == 1 ? p + q : p - q, sz, u, NULL);
        break;
      case 6:
        x = u ? (a > b ? ~0ull : 0) : (p > q ? ~0ull : 0);
        break;
      case 7:
        x = less ? 0 : ~0ull;
        break;
      case 8: {
        int s = (int8_t)b, w = 8 << sz;
        if (s >= 0) {
          x = s >= w ? 0 : a << s;
        } else {
          x = u ? (-s >= w ? 0 : a >> -s) : (uint64_t)(p >> (-s >= w ? w - 1 : -s));
        }
        break;
      }
      case 12:
      case 20:
        x = less ? b : a;
        break;
      case 13:
      case 21:
        x = less ? a : b;
        break;
      case 14:
      case 15:
        x = less ? b - a : a - b;
        if (c == 15) {
          x += o;
        }
        break;
      case 16:
        x = u ? a - b : a + b;
        break;
      case 17:
        x = u ? (a == b ? ~0ull : 0) : (a & b ? ~0ull : 0);
        break;
      case 18:
        x = u ? o - a * b : o + a * b;
        break;
      case 19:
        if (u) {
          return 0;
        }
        x = a * b;
        break;
      case 23:
        if (u) {
          return 0;
        }
        x = a + b;
        break;
      default:
        return 0;
    }
    set(r, sz, i, x);
  }
  return 1;
}
static int misc2(
    const Vec *d, const Vec *n, int u, int sz, int c, int lanes, int Q, int scalar, Vec *r
) {
  int a = sz >> 1, z = sz & 1, k = 2 + z, fl = scalar ? 1 : (Q ? 16 : 8) >> k, w = 8 << sz;
  if (c == 0 || c == 1) { /* rev */
    int group = c == 1 ? 2 : u ? 4 : 8, e = 1 << sz;
    if (e >= group) {
      return 0;
    }
    for (int i = 0; i < lanes; i++) {
      set(r, sz, i ^ (group / e - 1), get(n, sz, i));
    }
    return 1;
  }
  if (c == 5) {
    if (u && sz == 0) {
      r->d[0] = ~n->d[0];
      r->d[1] = Q ? ~n->d[1] : 0;
      return 1;
    }
    for (int i = 0; i < (Q ? 16 : 8); i++) {
      int t = 0;
      for (int j = 0; j < 8; j++) {
        if (n->b[i] >> j & 1) {
          t += u ? 128 >> j : 1;
        }
      }
      r->b[i] = (uint8_t)t;
    }
    return u ? sz == 1 : sz == 0;
  }
  if (c == 2 || c == 6) {
    if (sz == 3) {
      return 0;
    }
    for (int i = 0; i < lanes / 2; i++) {
      set(r,
          sz + 1,
          i,
          ext(get(n, sz, 2 * i), sz, u) + ext(get(n, sz, 2 * i + 1), sz, u) +
              (c == 6 ? get(d, sz + 1, i) : 0));
    }
    return 1;
  }
  if (c == 18 || c == 20) { /* narrow */
    if (sz == 3) {
      return 0;
    }
    int cnt = scalar ? 1 : 8 >> sz, off = Q && !scalar ? cnt : 0;
    if (off) {
      r->d[0] = d->d[0];
    }
    for (int i = 0; i < cnt; i++) {
      uint64_t v = get(n, sz + 1, i), x;
      if (c == 18 && !u) {
        x = v;
      } else if (c == 18) {
        x = (uint64_t)sat(se(v, sz + 1), sz, 1, NULL);
      } else if (u) {
        x = v > ones(sz) ? ones(sz) : v;
      } else {
        x = (uint64_t)sat(se(v, sz + 1), sz, 0, NULL);
      }
      set(r, sz, i + off, x);
    }
    return 1;
  }
  if (c == 19) {
    if (!u || sz == 3) {
      return 0;
    }
    for (int i = 0; i < 8 >> sz; i++) {
      set(r, sz + 1, i, get(n, sz, i + (Q ? 8 >> sz : 0)) << w);
    }
    return 1;
  }
  if (c == 4 || (c >= 8 && c < 12)) {
    for (int i = 0; i < lanes; i++) {
      uint64_t v = get(n, sz, i), x;
      int64_t p = se(v, sz);
      switch (c) {
        case 4: {
          uint64_t t = u ? v : (uint64_t)(p < 0 ? ~p : p);
          int q = 0;
          while (q < w && !(t >> (w - 1 - q) & 1)) {
            q++;
          }
          x = (uint64_t)(u ? q : q - 1);
          break;
        }
        case 8:
          x = (u ? p >= 0 : p > 0) ? ~0ull : 0;
          break;
        case 9:
          x = (u ? p <= 0 : p == 0) ? ~0ull : 0;
          break;
        case 10:
          if (u) {
            return 0;
          }
          x = p < 0 ? ~0ull : 0;
          break;
        default:
          x = u || p < 0 ? 0 - v : v;
      }
      set(r, sz, i, x);
      if (i == lanes - 1) {
        return 1;
      }
    }
  }
  if (c == 22) {
    if (u || a || !z) {
      return 0;
    }
    if (Q) {
      r->d[0] = d->d[0];
    }
    for (int i = 0; i < 2; i++) {
      r->s[i + (Q ? 2 : 0)] = bits_f((float)n->g[i]);
    }
    return 1;
  }
  if (c == 23) {
    if (u || a || !z) {
      return 0;
    }
    for (int i = 0; i < 2; i++) {
      r->g[i] = n->f[i + (Q ? 2 : 0)];
    }
    return 1;
  }
  if (!fl || (c == 28 && a && !scalar && z)) {
    return 0;
  }
  for (int i = 0; i < fl; i++) {
    uint64_t v = get(n, k, i), x, t = z ? ~0ull : 0xffffffff, top = z ? 1ull << 63 : 0x80000000u;
    double f = NUM(z, v);
    int mode = -1;
    switch (c << 1 | a) {
      case 25:
        x = (u ? f >= 0 : f > 0) ? t : 0;
        break;
      case 27:
        x = (u ? f <= 0 : f == 0) ? t : 0;
        break;
      case 29:
        if (u) {
          return 0;
        }
        x = f < 0 ? t : 0;
        break;
      case 31:
        x = u ? v ^ top : v & ~top;
        break;
      case 48:
      case 49:
      case 50:
      case 51:
        if (scalar) {
          return 0;
        }
        {
          static const int8_t m[] = {0, 1, 2, 3, 4, -1, 0, 0};
          int q = u << 2 | (c & 1) << 1 | a;
          if (m[q] < 0) {
            return 0;
          }
          f = arm_round(f, m[q]);
          x = z ? bits_d(f) : bits_f((float)f);
          break;
        }
      case 52:
        mode = 0;
        x = 0;
        break;
      case 53:
        mode = 1;
        x = 0;
        break;
      case 54:
        mode = 2;
        x = 0;
        break;
      case 55:
        mode = 3;
        x = 0;
        break;
      case 56:
        mode = 4;
        x = 0;
        break;
      case 58:
        if (z) {
          x = bits_d(u ? (double)v : (double)(int64_t)v);
        } else {
          x = bits_f(u ? (float)(uint32_t)v : (float)(int32_t)v);
        }
        break;
      case 59:
        x = estimate(v, z, u);
        break;
      case 63:
        if (!u || scalar) {
          return 0;
        }
        x = z ? bits_d(sqrt(from_d(v))) : bits_f(sqrtf(from_f((uint32_t)v)));
        break;
      default:
        return 0;
    }
    if (mode >= 0) {
      x = arm_to_int(arm_round(f, mode), u, z ? 64 : 32);
    }
    set(r, k, i, x);
  }
  return 1;
}
static int shift_imm(
    const Vec *d, const Vec *n, int u, int immh, int immb, int c, int Q, int scalar, Vec *r
) {
  int sz = immh >> 3   ? 3
           : immh >> 2 ? 2
           : immh >> 1 ? 1
                       : 0,
      w = 8 << sz, v = immh << 3 | immb, right = 2 * w - v, left = v - w,
      lanes = scalar ? 1 : (Q ? 16 : 8) >> sz;
  if (c == 28 || c == 31) { /* fixed point */
    if (sz < 2) {
      return 0;
    }
    for (int i = 0; i < lanes; i++) {
      uint64_t a = get(n, sz, i), x;
      if (c == 28) {
        if (sz == 3) {
          x = bits_d(ldexp(u ? (double)a : (double)(int64_t)a, -right));
        } else {
          x = bits_f(ldexpf(u ? (float)(uint32_t)a : (float)(int32_t)a, -right));
        }
      } else {
        x = arm_to_int(trunc(ldexp(NUM(sz == 3, a), right)), u, w);
      }
      set(r, sz, i, x);
    }
    return 1;
  }
  if (c == 16 || c == 17 || c == 18 || c == 19) { /* shift right and narrow */
    if (sz == 3 || (c < 18 && scalar && !u)) {
      return 0;
    }
    int cnt = scalar ? 1 : 8 >> sz, off = Q && !scalar ? cnt : 0;
    if (off) {
      r->d[0] = d->d[0];
    }
    for (int i = 0; i < cnt; i++) {
      uint64_t a = get(n, sz + 1, i), x, half = c & 1 ? 1ull << (right - 1) : 0;
      if (c < 18 && !u) {
        x = (a + half) >> right;
      } else if (c >= 18 && u) {
        x = (a >> right) + (half && a >> (right - 1) & 1);
        if (x > ones(sz)) {
          x = ones(sz);
        }
      } else {
        int64_t p = se(a, sz + 1);
        p = (p >> right) + (half && p >> (right - 1) & 1);
        x = (uint64_t)sat(p, sz, c < 18, NULL);
      }
      set(r, sz, i + off, x);
    }
    return 1;
  }
  if (c == 20) {
    if (sz == 3 || scalar) {
      return 0;
    }
    for (int i = 0; i < 8 >> sz; i++) {
      set(r, sz + 1, i, ext(get(n, sz, i + (Q ? 8 >> sz : 0)), sz, u) << left);
    }
    return 1;
  }
  for (int i = 0; i < lanes; i++) {
    uint64_t a = get(n, sz, i), o = get(d, sz, i), x;
    int64_t p = se(a, sz);
    switch (c) {
      case 0:
      case 2:
        x = u ? (right == 64 ? 0 : a >> right) : (uint64_t)(p >> (right == 64 ? 63 : right));
        if (c == 2) {
          x += o;
        }
        break;
      case 4:
      case 6:
        x = u ? (right == 64 ? 0 : a >> right) : (uint64_t)(p >> (right == 64 ? 63 : right));
        x += a >> (right - 1) & 1;
        if (right == w && !u) {
          x = 0;
        }
        if (c == 6) {
          x += o;
        }
        break;
      case 8:
        if (!u) {
          return 0;
        }
        {
          uint64_t m = right == w ? 0 : ones(sz) >> right;
          x = (o & ~m) | (right == w ? 0 : a >> right);
        }
        break;
      case 10:
        x = a << left;
        if (u) {
          x |= o & ((1ull << left) - 1);
        }
        break;
      default:
        return 0;
    }
    set(r, sz, i, x);
  }
  return 1;
}

int arm_simd(Arm *s, uint32_t w) {
  int Q = w >> 30 & 1, u = w >> 29 & 1, sz = F(w, 23, 22), rd = F(w, 4, 0), scalar = w >> 28 & 1,
      c5 = F(w, 15, 11), g = F(w, 28, 24);
  const Vec *n = &s->v[F(w, 9, 5)], *m = &s->v[F(w, 20, 16)];
  Vec *d = &s->v[rd], r;
  int lanes = scalar ? 1 : (Q ? 16 : 8) >> sz;
  r.d[0] = r.d[1] = 0;
  if (w >> 31 || (scalar && !Q)) {
    return 0;
  }
  if ((g & 15) == 14) {
    if (w >> 21 & 1) {
      if (w >> 10 & 1) {
        if (scalar && c5 < 24 && sz != 3) {
          return 0;
        }
        if (!scalar && sz == 3 && !Q && c5 != 3 && c5 < 24) {
          return 0;
        }
        int pair;
        if (scalar && ((c5 >= 24 && (fp3_op(u, sz >> 1, c5, &pair) < 0 || pair)) || c5 == 3)) {
          return 0;
        }
        if (!same3(d, n, m, u, sz, c5, lanes, &r)) {
          return 0;
        }
        goto done;
      }
      if (!(w >> 11 & 1)) { /* long, wide, narrow */
        int c = F(w, 15, 12), hi = Q ? 8 >> sz : 0;
        if (sz == 3 || scalar) {
          return 0;
        }
        if (c == 4 || c == 6) {
          if (Q) {
            r.d[0] = d->d[0];
          }
          for (int i = 0; i < 8 >> sz; i++) {
            uint64_t a = get(n, sz + 1, i), b = get(m, sz + 1, i);
            a = c == 4 ? a + b : a - b;
            if (u) {
              a += 1ull << ((8 << sz) - 1);
            }
            set(&r, sz, i + hi, a >> (8 << sz));
          }
          goto done;
        }
        for (int i = 0; i < 8 >> sz; i++) {
          uint64_t a = ext(get(n, sz, i + hi), sz, u), b = ext(get(m, sz, i + hi), sz, u),
                   o = get(d, sz + 1, i), x;
          if (c == 1 || c == 3) {
            a = get(n, sz + 1, i);
          }
          uint64_t diff = (int64_t)a < (int64_t)b ? b - a : a - b;
          switch (c) {
            case 0:
            case 1:
              x = a + b;
              break;
            case 2:
            case 3:
              x = a - b;
              break;
            case 5:
              x = o + diff;
              break;
            case 7:
              x = diff;
              break;
            case 8:
              x = o + a * b;
              break;
            case 10:
              x = o - a * b;
              break;
            case 12:
              x = a * b;
              break;
            default:
              return 0;
          }
          set(&r, sz + 1, i, x);
        }
        goto done;
      }
      int c = F(w, 16, 12);
      if (F(w, 20, 17) == 0) {
        if (scalar && !(c >= 24 || (c >= 8 && c < 16) || c == 18 || c == 20)) {
          return 0;
        }
        if (scalar && c >= 8 && c < 12 && sz != 3) {
          return 0;
        }
        if (scalar && c == 18 && !u) {
          return 0;
        }
        if (!scalar && !Q && sz == 3 && c < 12 && c != 2 && c != 6) {
          return 0;
        }
        if (!misc2(d, n, u, sz, c, lanes, Q, scalar, &r)) {
          return 0;
        }
        goto done;
      }
      if (F(w, 20, 17) != 8) {
        return 0;
      }
      if (scalar) {
        if (!u && c == 27 && sz == 3) {
          r.d[0] = n->d[0] + n->d[1];
          goto done;
        }
        int z = sz & 1, k = 2 + z,
            op = !u                  ? -1
                 : c == 12           ? 7 + (sz >> 1)
                 : c == 13 && sz < 2 ? 0
                 : c == 15           ? 5 + (sz >> 1)
                                     : -1;
        if (op < 0) {
          return 0;
        }
        set(&r, k, 0, fp3(z, op, get(n, k, 0), get(n, k, 1), 0));
        goto done;
      }
      if (u && (c == 12 || c == 15)) {
        if (sz & 1 || !Q) {
          return 0;
        }
        int op = (c == 12 ? 7 : 5) + (sz >> 1);
        r.s[0] = (uint32_t)fp3(
            0, op, fp3(0, op, n->s[0], n->s[1], 0), fp3(0, op, n->s[2], n->s[3], 0), 0
        );
        goto done;
      }
      if (sz == 3 || (sz == 2 && !Q)) {
        return 0;
      }
      uint64_t t = ext(get(n, sz, 0), sz, u);
      for (int i = 1; i < lanes; i++) {
        uint64_t v = ext(get(n, sz, i), sz, u);
        if (c == 3 || c == 27) {
          t += v;
        } else if (c == 10) {
          if ((int64_t)v > (int64_t)t) {
            t = v;
          }
        } else if (c == 26) {
          if ((int64_t)v < (int64_t)t) {
            t = v;
          }
        } else {
          return 0;
        }
      }
      set(&r, c == 3 ? sz + 1 : sz, 0, t);
      goto done;
    }
    if (!(w >> 15 & 1) && w >> 10 & 1 && !sz) { /* copies between lanes and registers */
      int i5 = F(w, 20, 16), i4 = F(w, 14, 11),
          k = i5 & 1   ? 0
              : i5 & 2 ? 1
              : i5 & 4 ? 2
              : i5 & 8 ? 3
                       : -1,
          idx, gp = F(w, 9, 5);
      uint64_t x = gp == 31 ? 0 : s->x[gp];
      if (k < 0) {
        return 0;
      }
      idx = i5 >> (k + 1);
      if (scalar) {
        if (i4 || u) {
          return 0;
        }
        set(&r, k, 0, get(n, k, idx));
        goto done;
      }
      if (u) {
        r = *d;
        if (!Q) {
          return 0;
        }
        set(&r, k, idx, get(n, k, i4 >> k));
        goto done;
      }
      if (i4 == 0 || i4 == 1) {
        if (i4 == 0) {
          x = get(n, k, idx);
        }
        if (k == 3 && !Q) {
          return 0;
        }
        for (int i = 0; i < (Q ? 16 : 8) >> k; i++) {
          set(&r, k, i, x);
        }
        goto done;
      }
      if (i4 == 3) {
        if (!Q) {
          return 0;
        }
        r = *d;
        set(&r, k, idx, x);
        goto done;
      }
      if (i4 == 7 || i4 == 5) {
        x = get(n, k, idx);
        if (i4 == 5) {
          x = (uint64_t)se(x, k);
          if (!Q) {
            x = (uint32_t)x;
          }
        }
        if (rd != 31) {
          s->x[rd] = x;
        }
        return 1;
      }
      return 0;
    }
    if (scalar || w >> 15 & 1 || w >> 10 & 1) {
      if (!scalar && u && !sz && !(w >> 15 & 1) && !(w >> 10 & 1)) {
        goto extract;
      }
      return 0;
    }
    if (u) {
    extract:
      if (sz) {
        return 0;
      }
      int k = F(w, 14, 11), b = Q ? 16 : 8;
      if (!Q && k > 7) {
        return 0;
      }
      for (int i = 0; i < b; i++) {
        r.b[i] = i + k < b ? n->b[i + k] : m->b[i + k - b];
      }
      goto done;
    }
    if (!(w >> 11 & 1)) { /* tables */
      int len = F(w, 14, 13) + 1, x = w >> 12 & 1;
      if (sz) {
        return 0;
      }
      for (int i = 0; i < (Q ? 16 : 8); i++) {
        int k = m->b[i];
        r.b[i] = k < 16 * len ? s->v[(F(w, 9, 5) + k / 16) & 31].b[k % 16] : x ? d->b[i] : 0;
      }
      goto done;
    }
    {
      int c = F(w, 14, 12), h = lanes / 2, p = c >> 2;
      if (sz == 3 && !Q) {
        return 0;
      }
      for (int i = 0; i < h; i++) {
        switch (c & 3) {
          case 1:
            set(&r, sz, i, get(n, sz, 2 * i + p));
            set(&r, sz, h + i, get(m, sz, 2 * i + p));
            break;
          case 2:
            set(&r, sz, 2 * i, get(n, sz, 2 * i + p));
            set(&r, sz, 2 * i + 1, get(m, sz, 2 * i + p));
            break;
          case 3:
            set(&r, sz, 2 * i, get(n, sz, i + p * h));
            set(&r, sz, 2 * i + 1, get(m, sz, i + p * h));
            break;
          default:
            return 0;
        }
      }
      goto done;
    }
  }
  if ((g & 15) != 15) {
    return 0;
  }
  if (w >> 10 & 1) {
    if (w >> 23 & 1) {
      return 0;
    }
    if (F(w, 22, 19)) {
      int q = w >> 22 & 1;
      if (scalar && !q && c5 != 28 && c5 != 31 && (c5 < 16 || c5 > 19)) {
        return 0;
      }
      if (!scalar && q && !Q) {
        return 0;
      }
      if (!shift_imm(d, n, u, F(w, 22, 19), F(w, 18, 16), c5, Q, scalar, &r)) {
        return 0;
      }
      goto done;
    }
    if (scalar || w >> 11 & 1) {
      return 0;
    }
    uint64_t i = F(w, 18, 16) << 5 | F(w, 9, 5), x;
    int c = F(w, 15, 12); /* an immediate in every lane */
    if (c < 8) {
      x = i << (c >> 1) * 8;
      x |= x << 32;
    } else if (c < 12) {
      x = i << (c >> 1 & 1) * 8;
      x |= x << 16;
      x |= x << 32;
    } else if (c < 14) {
      x = c & 1 ? i << 16 | 0xffff : i << 8 | 0xff;
      x |= x << 32;
    } else if (c == 14) {
      if (u) {
        x = 0;
        for (int b = 0; b < 8; b++) {
          if (i >> b & 1) {
            x |= 0xffull << 8 * b;
          }
        }
      } else {
        x = i * 0x0101010101010101ull;
      }
    } else {
      uint64_t e = i >> 4 & 7, f = i & 15, sg = i >> 7;
      if (u) {
        if (!Q) {
          return 0;
        }
        x = sg << 63 | (e & 4 ? 0x3fc + (e & 3) : 0x400 + (e & 3)) << 52 | f << 48;
      } else {
        x = sg << 31 | (e & 4 ? 0x7c + (e & 3) : 0x80 + (e & 3)) << 23 | f << 19;
        x |= x << 32;
      }
    }
    int logic = c < 12 && c & 1;
    for (int b = 0; b < (Q ? 2 : 1); b++) {
      r.d[b] = logic ? (u ? d->d[b] & ~x : d->d[b] | x) : u && c != 14 && c != 15 ? ~x : x;
    }
    goto done;
  }
  { /* by one lane of the second register */
    int c = F(w, 15, 12), L = w >> 21 & 1, M = w >> 20 & 1, H = w >> 11 & 1;
    if (c == 1 || c == 5 || c == 9) {
      int z = sz & 1, k = 2 + z, op = c == 1 ? 9 : c == 5 ? 10 : u ? 3 : 2;
      if (sz < 2 || (u && c != 9) || (z && (L || (!Q && !scalar)))) {
        return 0;
      }
      uint64_t b = get(m, k, z ? H : H << 1 | L);
      int cnt = scalar ? 1 : (Q ? 16 : 8) >> k;
      for (int i = 0; i < cnt; i++) {
        set(&r, k, i, fp3(z, op, get(n, k, i), b, get(d, k, i)));
      }
      goto done;
    }
    if (scalar || sz == 0 || sz == 3) {
      return 0;
    }
    const Vec *e = sz == 1 ? &s->v[F(w, 19, 16)] : m;
    int idx = sz == 1 ? H << 2 | L << 1 | M : H << 1 | L;
    uint64_t b = get(e, sz, idx);
    if ((c == 8 && !u) || (c == 0 && u) || (c == 4 && u)) {
      for (int i = 0; i < lanes; i++) {
        uint64_t p = get(n, sz, i) * b, o = get(d, sz, i);
        set(&r, sz, i, c == 8 ? p : c == 0 ? o + p : o - p);
      }
      goto done;
    }
    if (c == 2 || c == 6 || c == 10) {
      for (int i = 0; i < 8 >> sz; i++) {
        uint64_t p = ext(get(n, sz, i + (Q ? 8 >> sz : 0)), sz, u) * ext(b, sz, u),
                 o = get(d, sz + 1, i);
        set(&r, sz + 1, i, c == 10 ? p : c == 2 ? o + p : o - p);
      }
      goto done;
    }
    return 0;
  }
done:
  *d = r;
  return 1;
}
