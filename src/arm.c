#include "arm.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- memory */
static Page *page(Arm *s, uint64_t no) {
  Page **b = &s->bucket[(no ^ no >> 14) & (ARM_BUCKETS - 1)], *p;
  for (p = *b; p; p = p->next) {
    if (p->no == no) {
      return p;
    }
  }
  if (s->n_pages >= ARM_MAX_PAGES) {
    s->state = ARM_MEMORY;
    return NULL;
  }
  p = calloc(1, sizeof *p);
  uint8_t *m = p ? calloc(1, 4096) : NULL;
  if (!m) {
    free(p);
    s->state = ARM_MEMORY;
    return NULL;
  }
  uint64_t a = no << 12;
  int own = (a >= ARM_STACK && a < ARM_STACK + 0x400000) ||
            (a >= ARM_TLS && a < ARM_TLS + 0x10000) || a == ARM_RET ||
            (a >= ARM_SCRATCH && a < ARM_SCRATCH + 0x10000);
  if (a == ARM_TLS) {
    uint64_t t = ARM_TLS + 0x1000;
    memcpy(m + 0x1f8, &t, 8);
  }
  if (!own && s->read(a, m, 4096)) {
    free(m);
    free(p);
    return NULL;
  }
  p->no = no;
  p->base = p->cur = m;
  p->next = *b;
  *b = p;
  s->n_pages++;
  return p;
}
static uint8_t *readable(Arm *s, uint64_t no) {
  Page *p = page(s, no);
  if (!p) {
    return NULL;
  }
  Tlb *t = &s->rt[no & (ARM_TLB - 1)];
  t->no = no;
  t->p = p->cur;
  return p->cur;
}
static uint8_t *writable(Arm *s, uint64_t no) {
  Page *p = page(s, no);
  if (!p) {
    return NULL;
  }
  if (p->cur == p->base) {
    if (s->n_dirty == s->cap_dirty) {
      int c = s->cap_dirty ? s->cap_dirty * 2 : 256;
      Page **d = realloc(s->dirty, c * sizeof *d);
      if (!d) {
        s->state = ARM_MEMORY;
        return NULL;
      }
      s->dirty = d;
      s->cap_dirty = c;
    }
    uint8_t *m = malloc(4096);
    if (!m) {
      s->state = ARM_MEMORY;
      return NULL;
    }
    memcpy(m, p->base, 4096);
    p->cur = m;
    s->dirty[s->n_dirty++] = p;
    Tlb *r = &s->rt[no & (ARM_TLB - 1)];
    if (r->no == no) {
      r->p = m;
    }
  }
  Tlb *t = &s->wt[no & (ARM_TLB - 1)];
  t->no = no;
  t->p = p->cur;
  return p->cur;
}
static void clear_tlb(Arm *s) {
  memset(s->rt, 0xff, sizeof s->rt);
  memset(s->wt, 0xff, sizeof s->wt);
}

int arm_get(Arm *s, uint64_t a, void *out, size_t n) {
  for (uint8_t *o = out; n;) {
    size_t k = 4096 - (a & 4095);
    if (k > n) {
      k = n;
    }
    const uint8_t *p = readable(s, a >> 12);
    if (!p) {
      return 0;
    }
    memcpy(o, p + (a & 4095), k);
    o += k;
    a += k;
    n -= k;
  }
  return 1;
}
int arm_put(Arm *s, uint64_t a, const void *in, size_t n) {
  for (const uint8_t *i = in; n;) {
    size_t k = 4096 - (a & 4095);
    if (k > n) {
      k = n;
    }
    uint8_t *p = writable(s, a >> 12);
    if (!p) {
      return 0;
    }
    memcpy(p + (a & 4095), i, k);
    i += k;
    a += k;
    n -= k;
  }
  return 1;
}
/* n bytes to read at a (n at most 16), or NULL */
static inline const uint8_t *rp(Arm *s, uint64_t a, unsigned n) {
  const Tlb *t = &s->rt[a >> 12 & (ARM_TLB - 1)];
  unsigned o = a & 4095;
  if (t->no == a >> 12 && o + n <= 4096) {
    return t->p + o;
  }
  if (o + n <= 4096) {
    const uint8_t *p = readable(s, a >> 12);
    return p ? p + o : NULL;
  }
  return arm_get(s, a, s->tmp, n) ? s->tmp : NULL;
}
static inline int wr(Arm *s, uint64_t a, const void *v, unsigned n) {
  const Tlb *t = &s->wt[a >> 12 & (ARM_TLB - 1)];
  unsigned o = a & 4095;
  if (t->no == a >> 12 && o + n <= 4096) {
    memcpy(t->p + o, v, n);
    return 1;
  }
  return arm_put(s, a, v, n);
}

Arm *arm_new(int (*read)(uint64_t, void *, size_t)) {
  Arm *s = calloc(1, sizeof *s);
  if (s) {
    s->read = read;
    clear_tlb(s);
  }
  return s;
}
void arm_reset(Arm *s) {
  for (int i = 0; i < s->n_dirty; i++) {
    Page *p = s->dirty[i];
    free(p->cur);
    p->cur = p->base;
  }
  s->n_dirty = 0;
  s->hooks_on = 0;
  clear_tlb(s);
  memset(s->x, 0, sizeof s->x);
  memset(s->v, 0, sizeof s->v);
  s->N = s->Z = s->C = s->V = 0;
  s->state = ARM_RUNNING;
}
void arm_forget(Arm *s) {
  arm_reset(s);
  for (int i = 0; i < ARM_BUCKETS; i++) {
    for (Page *p = s->bucket[i], *n; p; p = n) {
      n = p->next;
      free(p->base);
      free(p->ops);
      free(p);
    }
    s->bucket[i] = NULL;
  }
  memset(s->code, 0, sizeof s->code);
  s->n_pages = 0;
}
void arm_free(Arm *s) {
  if (s) {
    arm_forget(s);
    free(s->dirty);
    free(s);
  }
}
int arm_hook(Arm *s, uint64_t pc, void (*fn)(Arm *, void *), void *user) {
  if (s->hooks == ARM_HOOKS) {
    return -1;
  }
  s->hook[s->hooks].pc = pc;
  s->hook[s->hooks].fn = fn;
  s->hook[s->hooks].user = user;
  return s->hooks++;
}
void arm_call(Arm *s, uint64_t addr, int n, const uint64_t *args) {
  for (int i = 0; i < n; i++) {
    s->x[i] = args[i];
  }
  s->x[31] = ARM_STACK + 0x3f0000;
  s->x[29] = 0;
  s->x[30] = ARM_RET;
  s->x[32] = 0;
  s->pc = addr;
  s->state = ARM_RUNNING;
}

/* ---------------------------------------------------------------- numbers */
static int64_t sx(uint64_t v, int bits) {
  return (int64_t)(v << (64 - bits)) >> (64 - bits);
}
static uint64_t mulhi(uint64_t a, uint64_t b) {
  uint64_t al = (uint32_t)a, ah = a >> 32, bl = (uint32_t)b, bh = b >> 32,
           m = ah * bl + (al * bl >> 32), t = al * bh + (uint32_t)m;
  return ah * bh + (m >> 32) + (t >> 32);
}
static uint64_t ror(uint64_t v, int r, int bits) {
  if (bits == 32) {
    v &= 0xffffffff;
  }
  r &= bits - 1;
  if (r) {
    v = v >> r | v << (bits - r);
  }
  return bits == 32 ? (uint32_t)v : v;
}
static int clz64(uint64_t v, int bits) {
  int n = 0;
  for (uint64_t m = 1ull << (bits - 1); m && !(v & m); m >>= 1) {
    n++;
  }
  return n;
}
static uint64_t rbit(uint64_t v, int bits) {
  uint64_t r = 0;
  for (int i = 0; i < bits; i++) {
    r |= (v >> i & 1) << (bits - 1 - i);
  }
  return r;
}
static uint64_t bitmask(int n, int imms, int immr, int sf) { /* the immediate of and, orr, eor */
  int len = 6;
  uint32_t t = (uint32_t)n << 6 | (~imms & 63);
  while (len >= 0 && !(t >> len & 1)) {
    len--;
  }
  int size = 1 << len, l = size - 1, S = imms & l, R = immr & l;
  uint64_t e = S == 63 ? ~0ull : (1ull << (S + 1)) - 1;
  if (R) {
    e = (e >> R | e << (size - R)) & (size == 64 ? ~0ull : (1ull << size) - 1);
  }
  for (int i = size; i < 64; i *= 2) {
    e |= e << i;
  }
  return sf ? e : (uint32_t)e;
}
static uint64_t shift(uint64_t v, int type, int n, int sf) {
  if (sf) {
    return !n          ? v
           : type == 0 ? v << n
           : type == 1 ? v >> n
           : type == 2 ? (uint64_t)((int64_t)v >> n)
                       : ror(v, n, 64);
  }
  uint32_t w = (uint32_t)v;
  return !n          ? w
         : type == 0 ? (uint32_t)(w << n)
         : type == 1 ? w >> n
         : type == 2 ? (uint32_t)((int32_t)w >> n)
                     : ror(w, n, 32);
}
static uint64_t extend(uint64_t v, int type, int n) {
  switch (type) {
    case 0:
      v = (uint8_t)v;
      break;
    case 1:
      v = (uint16_t)v;
      break;
    case 2:
      v = (uint32_t)v;
      break;
    case 4:
      v = (uint64_t)(int8_t)v;
      break;
    case 5:
      v = (uint64_t)(int16_t)v;
      break;
    case 6:
      v = (uint64_t)(int32_t)v;
      break;
  }
  return v << n;
}
static inline int cond(const Arm *s, int c) {
  int r;
  switch (c >> 1) {
    case 0:
      r = s->Z;
      break;
    case 1:
      r = s->C;
      break;
    case 2:
      r = s->N;
      break;
    case 3:
      r = s->V;
      break;
    case 4:
      r = s->C && !s->Z;
      break;
    case 5:
      r = s->N == s->V;
      break;
    case 6:
      r = s->N == s->V && !s->Z;
      break;
    default:
      return 1;
  }
  return r ^ (c & 1);
}
static inline void flags_add(Arm *s, uint64_t a, uint64_t b, uint64_t r, int sf) {
  if (sf) {
    s->N = r >> 63;
    s->Z = !r;
    s->C = r < a;
    s->V = (~(a ^ b) & (a ^ r)) >> 63;
  } else {
    uint32_t x = (uint32_t)a, y = (uint32_t)b, z = (uint32_t)r;
    s->N = z >> 31;
    s->Z = !z;
    s->C = z < x;
    s->V = (~(x ^ y) & (x ^ z)) >> 31;
  }
}
static inline void flags_sub(Arm *s, uint64_t a, uint64_t b, uint64_t r, int sf) {
  if (sf) {
    s->N = r >> 63;
    s->Z = !r;
    s->C = a >= b;
    s->V = ((a ^ b) & (a ^ r)) >> 63;
  } else {
    uint32_t x = (uint32_t)a, y = (uint32_t)b, z = (uint32_t)r;
    s->N = z >> 31;
    s->Z = !z;
    s->C = x >= y;
    s->V = ((x ^ y) & (x ^ z)) >> 31;
  }
}
static inline void flags_fp(Arm *s, double a, double b) {
  if (a != a || b != b) {
    s->N = 0;
    s->Z = 0;
    s->C = 1;
    s->V = 1;
  } else {
    s->N = a < b;
    s->Z = a == b;
    s->C = a >= b;
    s->V = 0;
  }
}

/* ---------------------------------------------------------------- instructions */
#define KINDS(X)                                                                               \
  X(ST8)                                                                                       \
  X(ST16) X(ST32) X(ST64) X(LD8) X(LD16) X(LD32) X(LD64) X(LS8X) X(LS16X) X(LS32X) X(LS8W)     \
      X(LS16W) X(VST8) X(VST16) X(VST32) X(VST64) X(VST128) X(VLD8) X(VLD16) X(VLD32) X(VLD64) \
          X(VLD128)
#define PAIRS(X)                                                                         \
  X(STP32)                                                                               \
  X(STP64) X(LDP32) X(LDP64) X(LDPSW) X(VSTP32) X(VSTP64) X(VSTP128) X(VLDP32) X(VLDP64) \
      X(VLDP128)
#define M3(k) k##_I, k##_R, k##_W, /* address: base + immediate, base + register, with write back \
                                    */
#define M2(k) k##_I, k##_W,
enum {
  O_DECODE = 0,
  O_PAGE_END,
  O_END,
  O_UNKNOWN,
  O_HOOK,
  O_NOP,
  O_SET,
  O_MOVK,
  O_ADDI,
  O_ADDI32,
  O_ADDSI,
  O_SUBSI,
  O_ANDI,
  O_ORRI,
  O_EORI,
  O_ANDSI,
  O_UBFX,
  O_UBFIZ,
  O_SBF,
  O_BFM,
  O_EXTR,
  O_B,
  O_BL,
  O_BC,
  O_CBZ,
  O_CBNZ,
  O_CBZ32,
  O_CBNZ32,
  O_TBZ,
  O_TBNZ,
  O_BR,
  O_BLR,
  O_MRS_TLS,
  O_FPCR,
  O_MOV,
  O_MOV32,
  O_AND,
  O_ORR,
  O_EOR,
  O_AND32,
  O_ORR32,
  O_EOR32,
  O_LOGIC,
  O_ADD,
  O_ADD32,
  O_SUB,
  O_SUB32,
  O_SUBS,
  O_SUBS32,
  O_ADDSUB,
  O_ADDSUBX,
  O_ADC,
  O_CCMP,
  O_CSEL,
  O_CSINC,
  O_CSINV,
  O_CSNEG,
  O_UDIV,
  O_SDIV,
  O_SHIFTV,
  O_RBIT,
  O_REV16,
  O_REV32,
  O_REV,
  O_CLZ,
  O_CLS,
  O_MADD,
  O_MSUB,
  O_MADD32,
  O_MSUB32,
  O_SMADDL,
  O_SMSUBL,
  O_UMADDL,
  O_UMSUBL,
  O_SMULH,
  O_UMULH,
  KINDS(M3) PAIRS(M2) O_LDLIT,
  O_EXCL,
  O_ATOMIC,
  O_SIMDMEM,
  O_FMOVI,
  O_FMOV_S,
  O_FMOV_D,
  O_F1,
  O_FCVT,
  O_FADD_S,
  O_FADD_D,
  O_FSUB_S,
  O_FSUB_D,
  O_FMUL_S,
  O_FMUL_D,
  O_FDIV_S,
  O_FDIV_D,
  O_F2,
  O_FCMP,
  O_FCCMP,
  O_FCSEL,
  O_FMA,
  O_FTOI,
  O_ITOF,
  O_FMOVG,
  O_SIMD
};
#define SF(w) ((w) >> 31)
#define F(w, hi, lo) ((w) >> (lo) & ((1u << ((hi) - (lo) + 1)) - 1))
static int zr(int r) {
  return r == 31 ? 32 : r;
} /* 31 read as zero */
static int zw(int r) {
  return r == 31 ? 33 : r;
} /* 31 written to nowhere */

static void decode_memory(Op *o, uint32_t w, uint64_t pc) {
  int size = w >> 30, vec = w >> 26 & 1, rt = F(w, 4, 0), rn = F(w, 9, 5), k = -1;
  o->n = rn;
  if (F(w, 29, 28) == 3) {
    int opc = F(w, 23, 22), scale = size;
    if (!vec && !(w >> 24 & 1) && w >> 21 & 1 && !F(w, 11, 10)) {
      int o3 = w >> 15 & 1, f = F(w, 14, 12);
      if (o3 && f == 4) {
        o->op = LD8_I + 3 * size;
        o->d = zw(rt);
        o->imm = 0;
        return;
      } /* ldapr */
      if (o3 && f) {
        return;
      }
      o->op = O_ATOMIC;
      o->aux = size | (o3 ? 8 : f) << 4;
      o->m = zr(F(w, 20, 16));
      o->d = zw(rt);
      return;
    }
    if (vec) {
      if (opc & 2) {
        if (size) {
          return;
        }
        scale = 4;
      }
      k = opc & 1 ? VLD8_I + 3 * scale : VST8_I + 3 * scale;
      o->d = rt;
    } else if (opc == 0) {
      k = ST8_I + 3 * size;
      o->d = zr(rt);
    } else if (opc == 1) {
      k = LD8_I + 3 * size;
      o->d = zw(rt);
    } else if (size == 3) {
      if (opc == 2) {
        o->op = O_NOP;
      }
      return;
    } /* prefetch */
    else if (opc == 2) {
      k = LS8X_I + 3 * size;
      o->d = zw(rt);
    } else {
      if (size > 1) {
        return;
      }
      k = LS8W_I + 3 * size;
      o->d = zw(rt);
    }
    if (w >> 24 & 1) {
      o->op = k;
      o->imm = (int64_t)F(w, 21, 10) << scale;
      return;
    }
    if (w >> 21 & 1) {
      if (F(w, 11, 10) == 2) {
        o->op = k + 1;
        o->m = zr(F(w, 20, 16));
        o->a = F(w, 15, 13) == 3 ? 7 : F(w, 15, 13);
        o->aux = w >> 12 & 1 ? scale : 0;
        return;
      }
      return;
    }
    o->imm = sx(F(w, 20, 12), 9);
    if (F(w, 11, 10) & 1) {
      o->op = k + 2;
      o->aux = F(w, 11, 10) == 1;
    } else {
      o->op = k;
    }
    return;
  }
  if (F(w, 29, 28) == 2) {
    int mode = F(w, 24, 23), load = w >> 22 & 1, scale = vec ? size + 2 : size == 2 ? 3 : 2;
    if (size == 3 || (!vec && size == 1 && !load)) {
      return;
    }
    k = vec         ? (load ? VLDP32_I : VSTP32_I) + 2 * size
        : size == 1 ? LDPSW_I
                    : (load ? LDP32_I : STP32_I) + size;
    o->d = vec ? rt : load ? zw(rt) : zr(rt);
    o->m = vec ? F(w, 14, 10) : load ? zw(F(w, 14, 10)) : zr(F(w, 14, 10));
    o->imm = sx(F(w, 21, 15), 7) * (1 << scale);
    o->op = k + (mode & 1);
    o->aux = mode == 1;
    return;
  }
  if (F(w, 29, 28) == 1) {
    if ((w & 0x3f200c00) == 0x19000000) { /* ldapur, stlur */
      int opc = F(w, 23, 22);
      if (size == 3 && opc > 1) {
        return;
      }
      o->op = opc == 0   ? ST8_I + 3 * size
              : opc == 1 ? LD8_I + 3 * size
              : opc == 2 ? LS8X_I + 3 * size
                         : LS8W_I + 3 * size;
      o->d = opc ? zw(rt) : zr(rt);
      o->imm = sx(F(w, 20, 12), 9);
      return;
    }
    if (w >> 24 & 1) {
      return;
    }
    if (size == 3) {
      if (!vec) {
        o->op = O_NOP;
      }
      return;
    }
    o->op = O_LDLIT;
    o->imm = pc + sx(F(w, 23, 5), 19) * 4;
    o->aux = vec ? 4 + size : size;
    o->d = vec ? rt : zw(rt);
    return;
  }
  if (vec) {
    o->op = O_SIMDMEM;
    o->imm = w;
    return;
  }
  if (w >> 24 & 1) {
    return;
  }
  o->op = O_EXCL;
  o->imm = w;
}

static void decode_fp(Op *o, uint32_t w) {
  int type = F(w, 23, 22), dbl = type == 1;
  o->d = F(w, 4, 0);
  o->n = F(w, 9, 5);
  o->m = F(w, 20, 16);
  o->a = F(w, 14, 10);
  if ((w & 0x5f000000) == 0x1f000000 && !(w >> 29 & 1)) {
    if (type < 2 && !(w >> 31)) {
      o->op = O_FMA;
      o->aux = dbl | (w >> 15 & 1) << 1 | (w >> 21 & 1) << 2;
    }
    return;
  }
  if ((w & 0x7f000000) != 0x1e000000) {
    o->op = O_SIMD;
    o->imm = w;
    return;
  }
  int rm = F(w, 20, 19), op = F(w, 18, 16);
  if (!(w >> 21 & 1)) { /* fixed point */
    int fb = 64 - F(w, 15, 10);
    if (type > 1) {
      return;
    }
    if (rm == 3 && op < 2) {
      o->op = O_FTOI;
      o->aux = dbl | 3 << 1 | op << 4 | SF(w) << 5;
      o->imm = fb;
      o->d = zw(o->d);
    } else if (rm == 0 && (op & 6) == 2) {
      o->op = O_ITOF;
      o->aux = dbl | (op & 1) << 4 | SF(w) << 5;
      o->imm = fb;
      o->n = zr(o->n);
    }
    return;
  }
  if (F(w, 15, 10) == 0) {
    if (op == 6 || op == 7) { /* fmov between the two kinds of registers */
      int hi = type == 2 && rm == 1;
      if (type == 3 || (type == 2 && !hi) || (rm && !hi)) {
        return;
      }
      o->op = O_FMOVG;
      o->aux = (op & 1) | hi << 1 | SF(w) << 2;
      if (op == 6) {
        o->d = zw(o->d);
      } else {
        o->n = zr(o->n);
      }
      return;
    }
    if (type > 1) {
      return;
    }
    if (op < 2 || op == 4 || op == 5) {
      o->op = O_FTOI;
      o->aux = dbl | (op >= 4 ? 4 : rm) << 1 | (op & 1) << 4 | SF(w) << 5;
      o->imm = 0;
      o->d = zw(o->d);
      if (op >= 4 && rm) {
        o->op = O_UNKNOWN;
      }
    } else if (rm == 0) {
      o->op = O_ITOF;
      o->aux = dbl | (op & 1) << 4 | SF(w) << 5;
      o->imm = 0;
      o->n = zr(o->n);
    }
    return;
  }
  if (type > 1 && !(F(w, 14, 10) == 16 && F(w, 20, 17) == 1)) {
    return;
  }
  if (F(w, 14, 10) == 16) {
    int c = F(w, 20, 15);
    if (c == 0) {
      o->op = dbl ? O_FMOV_D : O_FMOV_S;
    } else if (c >= 4 && c < 8) {
      o->op = O_FCVT;
      o->aux = type | (c & 3) << 2;
    } else if (c < 16) {
      o->op = O_F1;
      o->aux = dbl | c << 1;
    }
  } else if (F(w, 13, 10) == 8) {
    if (!F(w, 15, 14)) {
      o->op = O_FCMP;
      o->aux = dbl | (w >> 3 & 1) << 1;
    }
  } else if (F(w, 12, 10) == 4) {
    int i = F(w, 20, 13);
    uint64_t e = i >> 4 & 7, m = i & 15, sg = i >> 7;
    o->op = O_FMOVI;
    o->imm =
        dbl ? (int64_t)(sg << 63 | (e & 4 ? 0x3fcull + (e & 3) : 0x400ull + (e & 3)) << 52 |
                        m << 48)
            : (int64_t)(sg << 31 | (e & 4 ? 0x7cull + (e & 3) : 0x80ull + (e & 3)) << 23 | m << 19);
  } else if (F(w, 11, 10) == 1) {
    o->op = O_FCCMP;
    o->aux = dbl | F(w, 15, 12) << 4 | F(w, 3, 0) << 8;
  } else if (F(w, 11, 10) == 3) {
    o->op = O_FCSEL;
    o->aux = dbl | F(w, 15, 12) << 4;
  } else if (F(w, 11, 10) == 2) {
    int c = F(w, 15, 12);
    if (c == 0) {
      o->op = dbl ? O_FMUL_D : O_FMUL_S;
    } else if (c == 1) {
      o->op = dbl ? O_FDIV_D : O_FDIV_S;
    } else if (c == 2) {
      o->op = dbl ? O_FADD_D : O_FADD_S;
    } else if (c == 3) {
      o->op = dbl ? O_FSUB_D : O_FSUB_S;
    } else if (c < 9) {
      o->op = O_F2;
      o->aux = dbl | c << 1;
    }
  }
}

static void decode(Op *o, uint32_t w, uint64_t pc) {
  int rd = F(w, 4, 0), rn = F(w, 9, 5), rm = F(w, 20, 16), ra = F(w, 14, 10), sf = SF(w),
      g = F(w, 28, 25);
  memset(o, 0, sizeof *o);
  o->op = O_UNKNOWN;
  o->imm = w;
  if ((pc >> 12) == (ARM_RET >> 12)) {
    o->op = O_END;
    return;
  }
  if ((g & 5) == 4) {
    decode_memory(o, w, pc);
    if (o->op == O_UNKNOWN) {
      o->imm = w;
    }
    return;
  }
  if ((g & 7) == 7) {
    decode_fp(o, w);
    if (o->op == O_UNKNOWN) {
      o->imm = w;
    }
    return;
  }
  if ((g & 14) == 8) {
    switch (F(w, 25, 23)) {
      case 0:
      case 1: {
        int64_t i = sx(F(w, 23, 5) << 2 | F(w, 30, 29), 21);
        o->op = O_SET;
        o->d = zw(rd);
        o->imm = sf ? (int64_t)((pc & ~4095ull) + ((uint64_t)i << 12)) : (int64_t)(pc + i);
        return;
      }
      case 2: {
        int64_t i = (int64_t)F(w, 21, 10) << (w >> 22 & 1 ? 12 : 0);
        int sub = w >> 30 & 1;
        o->n = rn;
        o->imm = i;
        o->aux = sf;
        if (w >> 29 & 1) {
          o->op = sub ? O_SUBSI : O_ADDSI;
          o->d = zw(rd);
        } else {
          o->op = sf ? O_ADDI : O_ADDI32;
          o->d = rd;
          if (sub) {
            o->imm = -i;
          }
        }
        return;
      }
      case 4: {
        static const uint8_t k[] = {O_ANDI, O_ORRI, O_EORI, O_ANDSI};
        int c = F(w, 30, 29);
        if (!sf && w >> 22 & 1) {
          return;
        }
        o->op = k[c];
        o->d = c == 3 ? zw(rd) : rd;
        o->n = zr(rn);
        o->aux = sf;
        o->imm = (int64_t)bitmask(w >> 22 & 1, F(w, 15, 10), F(w, 21, 16), sf);
        return;
      }
      case 5: {
        int c = F(w, 30, 29), sh = F(w, 22, 21) * 16;
        uint64_t i = (uint64_t)F(w, 20, 5) << sh;
        if (c == 1 || (!sf && sh > 16)) {
          return;
        }
        o->d = zw(rd);
        if (c == 3) {
          o->op = O_MOVK;
          o->n = zr(rd);
          o->aux = sh | sf << 8;
          o->imm = (int64_t)i;
          return;
        }
        o->op = O_SET;
        if (c == 0) {
          i = ~i;
        }
        o->imm = (int64_t)(sf ? i : (uint32_t)i);
        return;
      }
      case 6: {
        int c = F(w, 30, 29), r = F(w, 21, 16), e = F(w, 15, 10), bits = sf ? 64 : 32;
        if (c == 3) {
          return;
        }
        o->d = zw(rd);
        o->n = zr(rn);
        o->a = r;
        o->m = e;
        o->aux = sf;
        if (c == 2 && e >= r) {
          o->op = O_UBFX;
          o->imm = (int64_t)(e - r == 63 ? ~0ull : (1ull << (e - r + 1)) - 1);
        } else if (c == 2) {
          o->op = O_UBFIZ;
          o->a = bits - r;
          o->imm = (int64_t)((1ull << (e + 1)) - 1);
        } else if (c == 0) {
          o->op = O_SBF;
        } else {
          o->op = O_BFM;
          o->imm = zr(rd);
        }
        return;
      }
      case 7:
        o->op = O_EXTR;
        o->d = zw(rd);
        o->n = zr(rn);
        o->m = zr(rm);
        o->a = F(w, 15, 10);
        o->aux = sf;
        return;
      default:
        return;
    }
  }
  if ((g & 14) == 10) {
    if ((w & 0x7c000000) == 0x14000000) {
      o->op = sf ? O_BL : O_B;
      o->imm = pc + sx(F(w, 25, 0), 26) * 4;
      return;
    }
    if ((w & 0x7e000000) == 0x34000000) {
      o->op = (sf ? O_CBZ : O_CBZ32) + (w >> 24 & 1);
      o->d = zr(rd);
      o->imm = pc + sx(F(w, 23, 5), 19) * 4;
      return;
    }
    if ((w & 0x7e000000) == 0x36000000) {
      o->op = w >> 24 & 1 ? O_TBNZ : O_TBZ;
      o->d = zr(rd);
      o->a = F(w, 23, 19) | sf << 5;
      o->imm = pc + sx(F(w, 18, 5), 14) * 4;
      return;
    }
    if ((w & 0xff000010) == 0x54000000) {
      o->op = (w & 14) == 14 ? O_B : O_BC;
      o->a = w & 15;
      o->imm = pc + sx(F(w, 23, 5), 19) * 4;
      return;
    }
    if ((w & 0xfe1f0000) == 0xd61f0000) {
      int c = F(w, 22, 21), pac = F(w, 15, 10); /* the signed forms go where the plain ones do */
      if (c == 3 || F(w, 24, 23) == 1 || (pac && (pac & 62) != 2)) {
        return;
      }
      o->op = c == 1 ? O_BLR : O_BR;
      o->n = c == 2 && pac ? 30 : rn;
      return;
    }
    if ((w & 0xfffff01f) == 0xd503201f || (w & 0xfffff01f) == 0xd503301f) {
      o->op = O_NOP;
      return;
    } /* hints, pointer signing on x30, barriers */
    if ((w & 0xffffffe0) == 0xd53bd060) {
      o->op = O_MRS_TLS;
      o->d = zw(rd);
      return;
    }
    if ((w & 0xffffffe0) == 0xd53bd040) {
      o->op = O_SET;
      o->d = zw(rd);
      o->imm = 0;
      return;
    } /* tpidr_el0: not used by the game's threads */
    if ((w & 0xffffffc0) == 0xd53b4400) {
      o->op = O_SET;
      o->d = zw(rd);
      o->imm = 0;
      return;
    } /* fpcr, fpsr: the default */
    if ((w & 0xffffffc0) == 0xd51b4400) {
      o->op = O_FPCR;
      o->aux = w >> 5 & 1;
      o->d = zr(rd);
      return;
    }
    return;
  }
  if (!(w >> 28 & 1)) {
    int ty = F(w, 23, 22), am = F(w, 15, 10), c = F(w, 30, 29), inv = w >> 21 & 1;
    o->aux = sf | c << 1 | inv << 3 | ty << 4;
    o->a = am;
    if (!(w >> 24 & 1)) {
      o->d = zw(rd);
      o->n = zr(rn);
      o->m = zr(rm);
      o->op = O_LOGIC;
      if (!sf && am > 31) {
        o->op = O_UNKNOWN;
        return;
      }
      if (!inv && !am && !ty && c < 3) {
        o->op = (sf ? O_AND : O_AND32) + c;
        if (c == 1 && rn == 31) {
          o->op = sf ? O_MOV : O_MOV32;
        }
      }
      return;
    }
    if (inv) {
      if (am & 7 && (am & 7) > 4) {
        return;
      }
      o->op = O_ADDSUBX;
      o->d = c & 1 ? zw(rd) : rd;
      o->n = rn;
      o->m = zr(rm);
      return;
    }
    if (ty == 3 || (!sf && am > 31)) {
      return;
    }
    o->d = zw(rd);
    o->n = zr(rn);
    o->m = zr(rm);
    o->op = O_ADDSUB;
    if (!am) {
      if (c == 0) {
        o->op = sf ? O_ADD : O_ADD32;
      } else if (c == 2) {
        o->op = sf ? O_SUB : O_SUB32;
      } else if (c == 3) {
        o->op = sf ? O_SUBS : O_SUBS32;
      }
    }
    return;
  }
  o->d = zw(rd);
  o->n = zr(rn);
  o->m = zr(rm);
  o->a = zr(ra);
  o->aux = sf;
  if (w >> 24 & 1) {
    int c = F(w, 23, 21) << 1 | (w >> 15 & 1);
    if (F(w, 30, 29)) {
      return;
    }
    if (!sf && c > 1) {
      return;
    }
    switch (c) {
      case 0:
        o->op = sf ? O_MADD : O_MADD32;
        break;
      case 1:
        o->op = sf ? O_MSUB : O_MSUB32;
        break;
      case 2:
        o->op = O_SMADDL;
        break;
      case 3:
        o->op = O_SMSUBL;
        break;
      case 4:
        o->op = O_SMULH;
        break;
      case 10:
        o->op = O_UMADDL;
        break;
      case 11:
        o->op = O_UMSUBL;
        break;
      case 12:
        o->op = O_UMULH;
        break;
    }
    return;
  }
  switch (F(w, 23, 21)) {
    case 0:
      if (!F(w, 15, 10)) {
        o->op = O_ADC;
        o->aux = sf | F(w, 30, 29) << 1;
      }
      return;
    case 2:
      if (!(w >> 29 & 1) || w >> 10 & 1 || w >> 4 & 1) {
        return;
      }
      o->op = O_CCMP;
      o->a = F(w, 15, 12);
      o->aux = sf | (w >> 30 & 1) << 1 | (w >> 11 & 1) << 2 | (w & 15) << 4;
      o->imm = rm;
      return;
    case 4:
      if (w >> 29 & 1 || w >> 11 & 1) {
        return;
      }
      o->a = F(w, 15, 12);
      o->op = O_CSEL + (w >> 30 & 1) * 2 + (w >> 10 & 1);
      return;
    case 6: {
      int c = F(w, 15, 10);
      if (w >> 29 & 1) {
        return;
      }
      if (!(w >> 30 & 1)) {
        if (c == 2) {
          o->op = O_UDIV;
        } else if (c == 3) {
          o->op = O_SDIV;
        } else if (c >= 8 && c < 12) {
          o->op = O_SHIFTV;
          o->a = c & 3;
        }
        return;
      }
      if (rm == 1) {
        if (sf && c < 18) {
          o->op = O_NOP;
        }
        return;
      } /* pointer signing: the pointer stays as it is */
      if (rm) {
        return;
      }
      if (c == 0) {
        o->op = O_RBIT;
      } else if (c == 1) {
        o->op = O_REV16;
      } else if (c == 2) {
        o->op = sf ? O_REV32 : O_REV;
      } else if (c == 3 && sf) {
        o->op = O_REV;
      } else if (c == 4) {
        o->op = O_CLZ;
      } else if (c == 5) {
        o->op = O_CLS;
      }
      return;
    }
  }
}

/* ---------------------------------------------------------------- loads and stores that are not
 * worth being quick about */
static int exclusive(Arm *s, uint32_t w) {
  int size = w >> 30, o2 = w >> 23 & 1, L = w >> 22 & 1, o1 = w >> 21 & 1, rs = F(w, 20, 16),
      rt2 = F(w, 14, 10), rn = F(w, 9, 5), rt = F(w, 4, 0);
  uint64_t a = s->x[rn], v = 0, v2 = 0;
  int n = 1 << size;
  if (o2 && o1) { /* cas */
    if (rt2 != 31) {
      return ARM_UNKNOWN;
    }
    if (!arm_get(s, a, &v, n)) {
      return ARM_FAULT;
    }
    uint64_t want = s->x[zr(rs)], put = s->x[zr(rt)];
    if (size < 3) {
      want &= (1ull << 8 * n) - 1;
    }
    if (v == want && !arm_put(s, a, &put, n)) {
      return ARM_FAULT;
    }
    s->x[zw(rs)] = v;
    return 0;
  }
  if (o1) {
    if (size < 2) {
      return ARM_UNKNOWN; /* casp */
    }
    if (L) {
      if (!arm_get(s, a, &v, n) || !arm_get(s, a + n, &v2, n)) {
        return ARM_FAULT;
      }
      s->x[zw(rt)] = v;
      s->x[zw(rt2)] = v2;
    } else {
      if (!arm_put(s, a, &s->x[zr(rt)], n) || !arm_put(s, a + n, &s->x[zr(rt2)], n)) {
        return ARM_FAULT;
      }
      s->x[zw(rs)] = 0;
    }
    return 0;
  }
  if (L) {
    if (!arm_get(s, a, &v, n)) {
      return ARM_FAULT;
    }
    s->x[zw(rt)] = v;
  } else {
    v = s->x[zr(rt)];
    if (!arm_put(s, a, &v, n)) {
      return ARM_FAULT;
    }
    if (!o2) {
      s->x[zw(rs)] = 0;
    }
  } /* there is one thread here: it always works */
  return 0;
}
static int atomic(Arm *s, const Op *o) {
  int size = o->aux & 15, n = 1 << size, f = o->aux >> 4, bits = 8 * n;
  uint64_t a = s->x[o->n], v = 0, b = s->x[o->m], r;
  if (!arm_get(s, a, &v, n)) {
    return ARM_FAULT;
  }
  if (size < 3) {
    b &= (1ull << bits) - 1;
  }
  switch (f) {
    case 0:
      r = v + b;
      break;
    case 1:
      r = v & ~b;
      break;
    case 2:
      r = v ^ b;
      break;
    case 3:
      r = v | b;
      break;
    case 4:
      r = sx(v, bits) > sx(b, bits) ? v : b;
      break;
    case 5:
      r = sx(v, bits) < sx(b, bits) ? v : b;
      break;
    case 6:
      r = v > b ? v : b;
      break;
    case 7:
      r = v < b ? v : b;
      break;
    default:
      r = b;
  }
  if (!arm_put(s, a, &r, n)) {
    return ARM_FAULT;
  }
  s->x[o->d] = v;
  return 0;
}
static int simd_memory(Arm *s, uint32_t w) {
  int Q = w >> 30 & 1, L = w >> 22 & 1, post = w >> 23 & 1, rm = F(w, 20, 16), rn = F(w, 9, 5),
      rt = F(w, 4, 0), size = F(w, 11, 10);
  uint64_t a = s->x[rn], start = a;
  if (w >> 31 || (!post && rm)) {
    return ARM_UNKNOWN;
  }
  if (!(w >> 24 & 1)) { /* whole registers */
    if (w >> 21 & 1) {
      return ARM_UNKNOWN;
    }
    int op = F(w, 15, 12), regs, sel, bytes = Q ? 16 : 8;
    switch (op) {
      case 0:
        regs = 1;
        sel = 4;
        break;
      case 2:
        regs = 4;
        sel = 1;
        break;
      case 4:
        regs = 1;
        sel = 3;
        break;
      case 6:
        regs = 3;
        sel = 1;
        break;
      case 7:
        regs = 1;
        sel = 1;
        break;
      case 8:
        regs = 1;
        sel = 2;
        break;
      case 10:
        regs = 2;
        sel = 1;
        break;
      default:
        return ARM_UNKNOWN;
    }
    if (L) {
      for (int i = 0; i < regs * sel; i++) {
        if (!Q || sel == 1) {
          s->v[(rt + i) & 31].d[1] = 0;
        }
      }
    }
    for (int r = 0; r < regs; r++) {
      for (int e = 0; e < bytes >> size; e++) {
        for (int k = 0; k < sel; k++) {
          uint8_t *p = s->v[(rt + r + k) & 31].b + (e << size);
          if (!(L ? arm_get(s, a, p, 1u << size) : arm_put(s, a, p, 1u << size))) {
            return ARM_FAULT;
          }
          a += 1ull << size;
        }
      }
    }
  } else { /* one lane */
    int R = w >> 21 & 1, op = F(w, 15, 13), S = w >> 12 & 1, sel = ((op & 1) << 1 | R) + 1,
        sc = op >> 1, idx = 0, rep = 0;
    if (sc == 3) {
      if (!L || S) {
        return ARM_UNKNOWN;
      }
      rep = 1;
      sc = size;
    } else if (sc == 0) {
      idx = Q << 3 | S << 2 | size;
    } else if (sc == 1) {
      if (size & 1) {
        return ARM_UNKNOWN;
      }
      idx = Q << 2 | S << 1 | size >> 1;
    } else if (size == 0) {
      idx = Q << 1 | S;
    } else if (size == 1 && !S) {
      idx = Q;
      sc = 3;
    } else {
      return ARM_UNKNOWN;
    }
    for (int k = 0; k < sel; k++) {
      Vec *v = &s->v[(rt + k) & 31];
      uint8_t t[8];
      if (rep) {
        if (!arm_get(s, a, t, 1u << sc)) {
          return ARM_FAULT;
        }
        memset(v, 0, 16);
        for (int i = 0; i < (Q ? 16 : 8); i += 1 << sc) {
          memcpy(v->b + i, t, 1u << sc);
        }
      } else if (!(L ? arm_get(s, a, v->b + (idx << sc), 1u << sc)
                     : arm_put(s, a, v->b + (idx << sc), 1u << sc))) {
        return ARM_FAULT;
      }
      a += 1ull << sc;
    }
  }
  if (post) {
    s->x[rn] = start + (rm == 31 ? a - start : s->x[rm]);
  }
  return 0;
}

/* ---------------------------------------------------------------- the loop */
static Page *code_page(Arm *s, uint64_t no) {
  Page *p = page(s, no);
  if (!p) {
    return NULL;
  }
  if (!p->ops) {
    p->ops = calloc(1025, sizeof(Op));
    if (!p->ops) {
      s->state = ARM_MEMORY;
      return NULL;
    }
    p->ops[1024].op = O_PAGE_END;
  }
  return s->code[no & 255] = p;
}
static inline float fs(const Arm *s, int r) {
  return s->v[r].f[0];
}
static inline double fd(const Arm *s, int r) {
  return s->v[r].g[0];
}
static inline void ws(Arm *s, int r, float v) {
  Vec t;
  t.d[0] = t.d[1] = 0;
  t.f[0] = v;
  s->v[r] = t;
}
static inline void wd(Arm *s, int r, double v) {
  Vec t;
  t.d[1] = 0;
  t.g[0] = v;
  s->v[r] = t;
}
static inline void wq(Arm *s, int r, uint64_t v) {
  s->v[r].d[0] = v;
  s->v[r].d[1] = 0;
}

static inline int loop(Arm *s, int64_t left, const int single) {
  uint64_t no = s->pc >> 12, a, b, r;
  Page *cp;
  Op *o, *from;
  const Op *i;
  uint64_t *x = s->x;
  if (s->state != ARM_RUNNING) {
    return s->state;
  }
#define PC() ((no << 12) + ((uint64_t)(o - cp->ops) << 2))
#define JUMP(t)                           \
  do {                                    \
    a = (t);                              \
    left -= o - from + 1;                 \
    if (single || left <= 0) {            \
      s->pc = a;                          \
      goto pause;                         \
    }                                     \
    if (a >> 12 != no) {                  \
      no = a >> 12;                       \
      cp = s->code[no & 255];             \
      if (!cp || cp->no != no) {          \
        cp = code_page(s, no);            \
        if (!cp) {                        \
          s->pc = a;                      \
          goto fault_code;                \
        }                                 \
      }                                   \
    }                                     \
    o = from = cp->ops + (a >> 2 & 1023); \
    goto next;                            \
  } while (0)
  int64_t given = left;
  cp = code_page(s, no);
  if (!cp) {
    a = s->pc;
    goto fault_code;
  }
  o = from = cp->ops + (s->pc >> 2 & 1023);
  for (;;) {
  next:
    i = o;
  again:
    switch (i->op) {
      case O_DECODE: {
        uint32_t w;
        uint64_t pc = PC();
        memcpy(&w, cp->cur + (pc & 4095), 4);
        decode(o, w, pc);
        for (int k = 0; k < s->hooks; k++) {
          if (s->hook[k].pc == pc) {
            s->hook[k].op = *o;
            o->op = O_HOOK;
            o->imm = k;
          }
        }
        goto next;
      }
      case O_PAGE_END: {
        uint64_t t = (no + 1) << 12;
        left -= o - from;
        no++;
        cp = code_page(s, no);
        if (!cp) {
          s->pc = t;
          goto fault_code;
        }
        o = from = cp->ops;
        goto next;
      }
      case O_END:
        s->pc = PC();
        left -= o - from;
        s->state = ARM_DONE;
        goto stop;
      case O_HOOK: {
        int k = (int)i->imm;
        if (s->hooks_on >> k & 1) {
          s->hook[k].fn(s, s->hook[k].user);
        }
        i = &s->hook[k].op;
        goto again;
      }
      case O_NOP:
        break;
      case O_SET:
        x[i->d] = (uint64_t)i->imm;
        break;
      case O_MOVK:
        r = (x[i->n] & ~(0xffffull << (i->aux & 255))) | (uint64_t)i->imm;
        x[i->d] = i->aux >> 8 ? r : (uint32_t)r;
        break;
      case O_ADDI:
        x[i->d] = x[i->n] + (uint64_t)i->imm;
        break;
      case O_ADDI32:
        x[i->d] = (uint32_t)(x[i->n] + (uint64_t)i->imm);
        break;
      case O_ADDSI:
        a = x[i->n];
        b = (uint64_t)i->imm;
        r = a + b;
        flags_add(s, a, b, r, i->aux);
        x[i->d] = i->aux ? r : (uint32_t)r;
        break;
      case O_SUBSI:
        a = x[i->n];
        b = (uint64_t)i->imm;
        r = a - b;
        flags_sub(s, a, b, r, i->aux);
        x[i->d] = i->aux ? r : (uint32_t)r;
        break;
      case O_ANDI:
        x[i->d] = x[i->n] & (uint64_t)i->imm;
        break;
      case O_ORRI:
        r = x[i->n] | (uint64_t)i->imm;
        x[i->d] = i->aux ? r : (uint32_t)r;
        break;
      case O_EORI:
        r = x[i->n] ^ (uint64_t)i->imm;
        x[i->d] = i->aux ? r : (uint32_t)r;
        break;
      case O_ANDSI:
        r = x[i->n] & (uint64_t)i->imm;
        s->N = i->aux ? r >> 63 : r >> 31 & 1;
        s->Z = !r;
        s->C = s->V = 0;
        x[i->d] = r;
        break;
      case O_UBFX:
        x[i->d] = (i->aux ? x[i->n] : (uint32_t)x[i->n]) >> i->a & (uint64_t)i->imm;
        break;
      case O_UBFIZ:
        r = (x[i->n] & (uint64_t)i->imm) << i->a;
        x[i->d] = i->aux ? r : (uint32_t)r;
        break;
      case O_SBF: {
        int R = i->a, S = i->m;
        int64_t t = sx(x[i->n], S + 1);
        t = S >= R ? t >> R : (int64_t)((uint64_t)t << ((i->aux ? 64 : 32) - R));
        x[i->d] = i->aux ? (uint64_t)t : (uint32_t)t;
        break;
      }
      case O_BFM: {
        int R = i->a, S = i->m;
        uint64_t m, d = x[i->imm];
        if (S >= R) {
          m = S - R == 63 ? ~0ull : (1ull << (S - R + 1)) - 1;
          r = (d & ~m) | (x[i->n] >> R & m);
        } else {
          int sh = (i->aux ? 64 : 32) - R;
          m = ((1ull << (S + 1)) - 1) << sh;
          r = (d & ~m) | (x[i->n] << sh & m);
        }
        x[i->d] = i->aux ? r : (uint32_t)r;
        break;
      }
      case O_EXTR:
        if (i->aux) {
          r = i->a ? x[i->m] >> i->a | x[i->n] << (64 - i->a) : x[i->m];
        } else {
          r = (uint32_t)(i->a ? (uint32_t)x[i->m] >> i->a | (uint32_t)x[i->n] << (32 - i->a)
                              : x[i->m]);
        }
        x[i->d] = r;
        break;
      case O_B:
        JUMP((uint64_t)i->imm);
      case O_BL:
        x[30] = PC() + 4;
        JUMP((uint64_t)i->imm);
      case O_BC:
        if (cond(s, i->a)) {
          JUMP((uint64_t)i->imm);
        }
        break;
      case O_CBZ:
        if (!x[i->d]) {
          JUMP((uint64_t)i->imm);
        }
        break;
      case O_CBNZ:
        if (x[i->d]) {
          JUMP((uint64_t)i->imm);
        }
        break;
      case O_CBZ32:
        if (!(uint32_t)x[i->d]) {
          JUMP((uint64_t)i->imm);
        }
        break;
      case O_CBNZ32:
        if ((uint32_t)x[i->d]) {
          JUMP((uint64_t)i->imm);
        }
        break;
      case O_TBZ:
        if (!(x[i->d] >> i->a & 1)) {
          JUMP((uint64_t)i->imm);
        }
        break;
      case O_TBNZ:
        if (x[i->d] >> i->a & 1) {
          JUMP((uint64_t)i->imm);
        }
        break;
      case O_BR:
        JUMP(x[zr(i->n)]);
      case O_BLR:
        b = x[zr(i->n)];
        x[30] = PC() + 4;
        JUMP(b);
      case O_MRS_TLS:
        x[i->d] = ARM_TLS;
        break;
      case O_FPCR:
        if (!i->aux && x[i->d]) {
          goto unknown;
        }
        break; /* another rounding mode: never seen, so not handled */
      case O_MOV:
        x[i->d] = x[i->m];
        break;
      case O_MOV32:
        x[i->d] = (uint32_t)x[i->m];
        break;
      case O_AND:
        x[i->d] = x[i->n] & x[i->m];
        break;
      case O_ORR:
        x[i->d] = x[i->n] | x[i->m];
        break;
      case O_EOR:
        x[i->d] = x[i->n] ^ x[i->m];
        break;
      case O_AND32:
        x[i->d] = (uint32_t)(x[i->n] & x[i->m]);
        break;
      case O_ORR32:
        x[i->d] = (uint32_t)(x[i->n] | x[i->m]);
        break;
      case O_EOR32:
        x[i->d] = (uint32_t)(x[i->n] ^ x[i->m]);
        break;
      case O_LOGIC: {
        int sf = i->aux & 1, c = i->aux >> 1 & 3;
        b = shift(x[i->m], i->aux >> 4, i->a, sf);
        if (i->aux & 8) {
          b = ~b;
        }
        r = c == 1 ? x[i->n] | b : c == 2 ? x[i->n] ^ b : x[i->n] & b;
        if (!sf) {
          r = (uint32_t)r;
        }
        if (c == 3) {
          s->N = sf ? r >> 63 : r >> 31;
          s->Z = !r;
          s->C = s->V = 0;
        }
        x[i->d] = r;
        break;
      }
      case O_ADD:
        x[i->d] = x[i->n] + x[i->m];
        break;
      case O_ADD32:
        x[i->d] = (uint32_t)(x[i->n] + x[i->m]);
        break;
      case O_SUB:
        x[i->d] = x[i->n] - x[i->m];
        break;
      case O_SUB32:
        x[i->d] = (uint32_t)(x[i->n] - x[i->m]);
        break;
      case O_SUBS:
        a = x[i->n];
        b = x[i->m];
        r = a - b;
        flags_sub(s, a, b, r, 1);
        x[i->d] = r;
        break;
      case O_SUBS32:
        a = x[i->n];
        b = x[i->m];
        r = a - b;
        flags_sub(s, a, b, r, 0);
        x[i->d] = (uint32_t)r;
        break;
      case O_ADDSUB:
      case O_ADDSUBX: {
        int sf = i->aux & 1;
        a = x[i->n];
        b = i->op == O_ADDSUB ? shift(x[i->m], i->aux >> 4, i->a, sf)
                              : extend(x[i->m], i->a >> 3, i->a & 7);
        r = i->aux & 4 ? a - b : a + b;
        if (i->aux & 2) {
          if (i->aux & 4) {
            flags_sub(s, a, b, r, sf);
          } else {
            flags_add(s, a, b, r, sf);
          }
        }
        x[i->d] = sf ? r : (uint32_t)r;
        break;
      }
      case O_ADC: {
        int sf = i->aux & 1;
        a = x[i->n];
        b = i->aux & 4 ? ~x[i->m] : x[i->m];
        if (!sf) {
          a = (uint32_t)a;
          b = (uint32_t)b;
        }
        uint64_t c = s->C, t = a + b;
        r = t + c;
        if (i->aux & 2) {
          if (sf) {
            s->C = t < a || r < t;
            s->V = (~(a ^ b) & (a ^ r)) >> 63;
            s->N = r >> 63;
            s->Z = !r;
          } else {
            s->C = r >> 32 & 1;
            s->V = (~(a ^ b) & (a ^ r)) >> 31 & 1;
            s->N = r >> 31 & 1;
            s->Z = !(uint32_t)r;
          }
        }
        x[i->d] = sf ? r : (uint32_t)r;
        break;
      }
      case O_CCMP: {
        int sf = i->aux & 1, f = i->aux >> 4;
        if (!cond(s, i->a)) {
          s->N = f >> 3;
          s->Z = f >> 2 & 1;
          s->C = f >> 1 & 1;
          s->V = f & 1;
          break;
        }
        a = x[i->n];
        b = i->aux & 4 ? (uint64_t)i->imm : x[i->m];
        if (i->aux & 2) {
          flags_sub(s, a, b, a - b, sf);
        } else {
          flags_add(s, a, b, a + b, sf);
        }
        break;
      }
      case O_CSEL:
        r = cond(s, i->a) ? x[i->n] : x[i->m];
        x[i->d] = i->aux ? r : (uint32_t)r;
        break;
      case O_CSINC:
        r = cond(s, i->a) ? x[i->n] : x[i->m] + 1;
        x[i->d] = i->aux ? r : (uint32_t)r;
        break;
      case O_CSINV:
        r = cond(s, i->a) ? x[i->n] : ~x[i->m];
        x[i->d] = i->aux ? r : (uint32_t)r;
        break;
      case O_CSNEG:
        r = cond(s, i->a) ? x[i->n] : 0 - x[i->m];
        x[i->d] = i->aux ? r : (uint32_t)r;
        break;
      case O_UDIV:
        if (i->aux) {
          x[i->d] = x[i->m] ? x[i->n] / x[i->m] : 0;
        } else {
          x[i->d] = (uint32_t)x[i->m] ? (uint32_t)x[i->n] / (uint32_t)x[i->m] : 0;
        }
        break;
      case O_SDIV:
        if (i->aux) {
          int64_t p = (int64_t)x[i->n], q = (int64_t)x[i->m];
          x[i->d] = !q ? 0 : q == -1 ? 0 - (uint64_t)p : (uint64_t)(p / q);
        } else {
          int32_t p = (int32_t)x[i->n], q = (int32_t)x[i->m];
          x[i->d] = !q ? 0 : q == -1 ? (uint32_t)(0 - (uint32_t)p) : (uint32_t)(p / q);
        }
        break;
      case O_SHIFTV:
        x[i->d] = shift(x[i->n], i->a, (int)(x[i->m] & (i->aux ? 63 : 31)), i->aux);
        break;
      case O_RBIT:
        x[i->d] = rbit(x[i->n], i->aux ? 64 : 32);
        break;
      case O_REV16:
        r = x[i->n];
        r = (r & 0x00ff00ff00ff00ffull) << 8 | (r >> 8 & 0x00ff00ff00ff00ffull);
        x[i->d] = i->aux ? r : (uint32_t)r;
        break;
      case O_REV32:
      case O_REV:
        r = x[i->n];
        r = (r & 0x00ff00ff00ff00ffull) << 8 | (r >> 8 & 0x00ff00ff00ff00ffull);
        r = (r & 0x0000ffff0000ffffull) << 16 | (r >> 16 & 0x0000ffff0000ffffull);
        if (i->op == O_REV && i->aux) {
          r = r << 32 | r >> 32;
        }
        x[i->d] = i->aux ? r : (uint32_t)r;
        break;
      case O_CLZ:
        x[i->d] = clz64(x[i->n], i->aux ? 64 : 32);
        break;
      case O_CLS: {
        int n = i->aux ? 64 : 32;
        int64_t t = sx(x[i->n], n);
        x[i->d] = clz64((uint64_t)(t < 0 ? ~t : t), n) - 1;
        break;
      }
      case O_MADD:
        x[i->d] = x[i->a] + x[i->n] * x[i->m];
        break;
      case O_MSUB:
        x[i->d] = x[i->a] - x[i->n] * x[i->m];
        break;
      case O_MADD32:
        x[i->d] = (uint32_t)(x[i->a] + x[i->n] * x[i->m]);
        break;
      case O_MSUB32:
        x[i->d] = (uint32_t)(x[i->a] - x[i->n] * x[i->m]);
        break;
      case O_SMADDL:
        x[i->d] = x[i->a] + (uint64_t)((int64_t)(int32_t)x[i->n] * (int32_t)x[i->m]);
        break;
      case O_SMSUBL:
        x[i->d] = x[i->a] - (uint64_t)((int64_t)(int32_t)x[i->n] * (int32_t)x[i->m]);
        break;
      case O_UMADDL:
        x[i->d] = x[i->a] + (uint64_t)(uint32_t)x[i->n] * (uint32_t)x[i->m];
        break;
      case O_UMSUBL:
        x[i->d] = x[i->a] - (uint64_t)(uint32_t)x[i->n] * (uint32_t)x[i->m];
        break;
      case O_UMULH:
        x[i->d] = mulhi(x[i->n], x[i->m]);
        break;
      case O_SMULH:
        a = x[i->n];
        b = x[i->m];
        r = mulhi(a, b);
        if (a >> 63) {
          r -= b;
        }
        if (b >> 63) {
          r -= a;
        }
        x[i->d] = r;
        break;

#define LOAD(T, set)                        \
  {                                         \
    const uint8_t *p = rp(s, a, sizeof(T)); \
    T t;                                    \
    if (!p)                                 \
      goto fault;                           \
    memcpy(&t, p, sizeof t);                \
    set;                                    \
  }
#define STORE(T, v)              \
  {                              \
    T t = (T)(v);                \
    if (!wr(s, a, &t, sizeof t)) \
      goto fault;                \
  }
#define MODES(k, body)                                 \
  case k##_I:                                          \
    a = x[i->n] + (uint64_t)i->imm;                    \
    body;                                              \
    break;                                             \
  case k##_R:                                          \
    a = x[i->n] + extend(x[i->m], i->a, i->aux);       \
    body;                                              \
    break;                                             \
  case k##_W:                                          \
    a = i->aux ? x[i->n] : x[i->n] + (uint64_t)i->imm; \
    b = x[i->n] + (uint64_t)i->imm;                    \
    body;                                              \
    x[i->n] = b;                                       \
    break;
      MODES(ST8, STORE(uint8_t, x[i->d]))
      MODES(ST16, STORE(uint16_t, x[i->d])) MODES(ST32, STORE(uint32_t, x[i->d])) MODES(
          ST64, STORE(uint64_t, x[i->d])
      ) MODES(LD8, LOAD(uint8_t, x[i->d] = t)) MODES(LD16, LOAD(uint16_t, x[i->d] = t))
          MODES(LD32, LOAD(uint32_t, x[i->d] = t)) MODES(LD64, LOAD(uint64_t, x[i->d] = t)) MODES(
              LS8X, LOAD(int8_t, x[i->d] = (uint64_t)(int64_t)t)
          ) MODES(LS16X, LOAD(int16_t, x[i->d] = (uint64_t)(int64_t)t))
              MODES(LS32X, LOAD(int32_t, x[i->d] = (uint64_t)(int64_t)t)) MODES(
                  LS8W, LOAD(int8_t, x[i->d] = (uint32_t)(int32_t)t)
              ) MODES(LS16W, LOAD(int16_t, x[i->d] = (uint32_t)(int32_t)t))
                  MODES(VST8, STORE(uint8_t, s->v[i->d].b[0])) MODES(
                      VST16, STORE(uint16_t, s->v[i->d].h[0])
                  ) MODES(VST32, STORE(uint32_t, s->v[i->d].s[0]))
                      MODES(VST64, STORE(uint64_t, s->v[i->d].d[0])) MODES(
                          VST128, if (!wr(s, a, &s->v[i->d], 16)) goto fault
                      ) MODES(VLD8, LOAD(uint8_t, wq(s, i->d, t)))
                          MODES(VLD16, LOAD(uint16_t, wq(s, i->d, t))) MODES(
                              VLD32, LOAD(uint32_t, wq(s, i->d, t))
                          ) MODES(VLD64, LOAD(uint64_t, wq(s, i->d, t)))
                              MODES(VLD128, LOAD(Vec, s->v[i->d] = t))
#define PAIR(k, body)                                  \
  case k##_I:                                          \
    a = x[i->n] + (uint64_t)i->imm;                    \
    body;                                              \
    break;                                             \
  case k##_W:                                          \
    a = i->aux ? x[i->n] : x[i->n] + (uint64_t)i->imm; \
    b = x[i->n] + (uint64_t)i->imm;                    \
    body;                                              \
    x[i->n] = b;                                       \
    break;
#define STORE2(T, p, q)                                                                          \
  {                                                                                              \
    T t[2];                                                                                      \
    t[0] = p;                                                                                    \
    t[1] = q;                                                                                    \
    if (sizeof t <= 16 ? !wr(s, a, t, sizeof t)                                                  \
                       : !wr(s, a, &t[0], sizeof(T)) || !wr(s, a + sizeof(T), &t[1], sizeof(T))) \
      goto fault;                                                                                \
  }
#define LOAD2(T, set)                       \
  {                                         \
    T t, u;                                 \
    const uint8_t *p = rp(s, a, sizeof(T)); \
    if (!p)                                 \
      goto fault;                           \
    memcpy(&t, p, sizeof t);                \
    a += sizeof(T);                         \
    p = rp(s, a, sizeof(T));                \
    if (!p)                                 \
      goto fault;                           \
    memcpy(&u, p, sizeof u);                \
    set;                                    \
  }
                                  PAIR(
                                      STP32, STORE2(uint32_t, (uint32_t)x[i->d], (uint32_t)x[i->m])
                                  ) PAIR(STP64, STORE2(uint64_t, x[i->d], x[i->m]))
                                      PAIR(LDP32, LOAD2(uint32_t, x[i->d] = t; x[i->m] = u)) PAIR(
                                          LDP64, LOAD2(uint64_t, x[i->d] = t; x[i->m] = u)
                                      )
                                          PAIR(
                                              LDPSW,
                                              LOAD2(
                                                  int32_t, x[i->d] = (uint64_t)(int64_t)t;
                                                  x[i->m] = (uint64_t)(int64_t)u
                                              )
                                          )
                                              PAIR(
                                                  VSTP32,
                                                  STORE2(uint32_t, s->v[i->d].s[0], s->v[i->m].s[0])
                                              )
                                                  PAIR(
                                                      VSTP64,
                                                      STORE2(
                                                          uint64_t, s->v[i->d].d[0], s->v[i->m].d[0]
                                                      )
                                                  )
                                                      PAIR(
                                                          VSTP128,
                                                          STORE2(Vec, s->v[i->d], s->v[i->m])
                                                      )
                                                          PAIR(
                                                              VLDP32,
                                                              LOAD2(
                                                                  uint32_t, wq(s, i->d, t);
                                                                  wq(s, i->m, u)
                                                              )
                                                          )
                                                              PAIR(
                                                                  VLDP64,
                                                                  LOAD2(
                                                                      uint64_t, wq(s, i->d, t);
                                                                      wq(s, i->m, u)
                                                                  )
                                                              )
                                                                  PAIR(
                                                                      VLDP128,
                                                                      LOAD2(
                                                                          Vec, s->v[i->d] = t;
                                                                          s->v[i->m] = u
                                                                      )
                                                                  ) case O_LDLIT:
        a = (uint64_t)i->imm;
        switch (i->aux) {
          case 0:
            LOAD(uint32_t, x[i->d] = t) break;
          case 1:
            LOAD(uint64_t, x[i->d] = t) break;
          case 2:
            LOAD(int32_t, x[i->d] = (uint64_t)(int64_t)t) break;
          case 4:
            LOAD(uint32_t, wq(s, i->d, t)) break;
          case 5:
            LOAD(uint64_t, wq(s, i->d, t)) break;
          case 6:
            LOAD(Vec, s->v[i->d] = t) break;
          default:
            goto unknown;
        }
        break;
      case O_EXCL: {
        int e = exclusive(s, (uint32_t)i->imm);
        if (e == ARM_UNKNOWN) {
          goto unknown;
        }
        a = x[F((uint32_t)i->imm, 9, 5)];
        if (e) {
          goto fault;
        }
        break;
      }
      case O_ATOMIC:
        a = x[i->n];
        if (atomic(s, i)) {
          goto fault;
        }
        break;
      case O_SIMDMEM: {
        int e = simd_memory(s, (uint32_t)i->imm);
        if (e == ARM_UNKNOWN) {
          goto unknown;
        }
        a = x[F((uint32_t)i->imm, 9, 5)];
        if (e) {
          goto fault;
        }
        break;
      }

      case O_FMOVI:
        wq(s, i->d, (uint64_t)i->imm);
        break;
      case O_FMOV_S:
        wq(s, i->d, s->v[i->n].s[0]);
        break;
      case O_FMOV_D:
        wq(s, i->d, s->v[i->n].d[0]);
        break;
      case O_FADD_S:
        ws(s, i->d, fs(s, i->n) + fs(s, i->m));
        break;
      case O_FADD_D:
        wd(s, i->d, fd(s, i->n) + fd(s, i->m));
        break;
      case O_FSUB_S:
        ws(s, i->d, fs(s, i->n) - fs(s, i->m));
        break;
      case O_FSUB_D:
        wd(s, i->d, fd(s, i->n) - fd(s, i->m));
        break;
      case O_FMUL_S:
        ws(s, i->d, fs(s, i->n) * fs(s, i->m));
        break;
      case O_FMUL_D:
        wd(s, i->d, fd(s, i->n) * fd(s, i->m));
        break;
      case O_FDIV_S:
        ws(s, i->d, fs(s, i->n) / fs(s, i->m));
        break;
      case O_FDIV_D:
        wd(s, i->d, fd(s, i->n) / fd(s, i->m));
        break;
      case O_F1: {
        int c = i->aux >> 1;
        if (c == 1 || c == 2) {
          if (i->aux & 1) {
            r = s->v[i->n].d[0];
            wq(s, i->d, c == 1 ? r & ~(1ull << 63) : r ^ 1ull << 63);
          } else {
            r = s->v[i->n].s[0];
            wq(s, i->d, c == 1 ? r & 0x7fffffff : r ^ 0x80000000u);
          }
          break;
        }
        if (c == 3) {
          if (i->aux & 1) {
            wd(s, i->d, sqrt(fd(s, i->n)));
          } else {
            ws(s, i->d, sqrtf(fs(s, i->n)));
          }
          break;
        }
        static const int8_t mode[] = {0, 1, 2, 3, 4, -1, 0, 0};
        if (c < 8 || mode[c - 8] < 0) {
          goto unknown;
        }
        if (i->aux & 1) {
          wd(s, i->d, arm_round(fd(s, i->n), mode[c - 8]));
        } else {
          ws(s, i->d, (float)arm_round(fs(s, i->n), mode[c - 8]));
        }
        break;
      }
      case O_FCVT:
        if (i->aux == (1 << 2 | 0)) {
          wd(s, i->d, fs(s, i->n));
        } else if (i->aux == (0 << 2 | 1)) {
          ws(s, i->d, (float)fd(s, i->n));
        } else {
          goto unknown;
        }
        break;
      case O_F2: {
        int c = i->aux >> 1;
        if (c == 8) {
          if (i->aux & 1) {
            wd(s, i->d, -(fd(s, i->n) * fd(s, i->m)));
          } else {
            ws(s, i->d, -(fs(s, i->n) * fs(s, i->m)));
          }
          break;
        }
        if (i->aux & 1) {
          wd(s, i->d, arm_minmax_d(fd(s, i->n), fd(s, i->m), c & 1, c >= 6));
        } else {
          ws(s, i->d, arm_minmax_f(fs(s, i->n), fs(s, i->m), c & 1, c >= 6));
        }
        break;
      }
      case O_FCMP:
        if (i->aux & 1) {
          flags_fp(s, fd(s, i->n), i->aux & 2 ? 0 : fd(s, i->m));
        } else {
          flags_fp(s, fs(s, i->n), i->aux & 2 ? 0 : fs(s, i->m));
        }
        break;
      case O_FCCMP:
        if (cond(s, i->aux >> 4 & 15)) {
          if (i->aux & 1) {
            flags_fp(s, fd(s, i->n), fd(s, i->m));
          } else {
            flags_fp(s, fs(s, i->n), fs(s, i->m));
          }
        } else {
          int f = i->aux >> 8;
          s->N = f >> 3;
          s->Z = f >> 2 & 1;
          s->C = f >> 1 & 1;
          s->V = f & 1;
        }
        break;
      case O_FCSEL: {
        int k = cond(s, i->aux >> 4) ? i->n : i->m;
        wq(s, i->d, i->aux & 1 ? s->v[k].d[0] : s->v[k].s[0]);
        break;
      }
      case O_FMA: {
        int neg = i->aux >> 1 & 1,
            all = i->aux >> 2; /* fmadd a+n*m, fmsub a-n*m, fnmadd -a-n*m, fnmsub -a+n*m */
        if (i->aux & 1) {
          double p = fd(s, i->n), q = fd(s, i->a);
          if (neg != all) {
            p = -p;
          }
          if (all) {
            q = -q;
          }
          wd(s, i->d, arm_fma(p, fd(s, i->m), q));
        } else {
          float p = fs(s, i->n), q = fs(s, i->a);
          if (neg != all) {
            p = -p;
          }
          if (all) {
            q = -q;
          }
          ws(s, i->d, arm_fmaf(p, fs(s, i->m), q));
        }
        break;
      }
      case O_FTOI: {
        int bits = i->aux >> 5 ? 64 : 32;
        double v = i->aux & 1 ? fd(s, i->n) : fs(s, i->n);
        if (i->imm) {
          v = ldexp(v, (int)i->imm);
        }
        x[i->d] = arm_to_int(arm_round(v, i->aux >> 1 & 7), i->aux >> 4 & 1, bits);
        break;
      }
      case O_ITOF: {
        int wide = i->aux >> 5, u = i->aux >> 4 & 1;
        uint64_t t = x[i->n];
        if (i->aux & 1) {
          double v = wide ? u ? (double)t : (double)(int64_t)t
                     : u  ? (double)(uint32_t)t
                          : (double)(int32_t)t;
          wd(s, i->d, i->imm ? ldexp(v, -(int)i->imm) : v);
        } else {
          float v = wide ? u ? (float)t : (float)(int64_t)t
                    : u  ? (float)(uint32_t)t
                         : (float)(int32_t)t;
          ws(s, i->d, i->imm ? ldexpf(v, -(int)i->imm) : v);
        }
        break;
      }
      case O_FMOVG:
        if (i->aux & 1) {
          if (i->aux & 2) {
            s->v[i->d].d[1] = x[i->n];
          } else {
            wq(s, i->d, i->aux & 4 ? x[i->n] : (uint32_t)x[i->n]);
          }
        } else {
          x[i->d] = i->aux & 2 ? s->v[i->n].d[1] : i->aux & 4 ? s->v[i->n].d[0] : s->v[i->n].s[0];
        }
        break;
      case O_SIMD:
        if (!arm_simd(s, (uint32_t)i->imm)) {
          goto unknown;
        }
        break;
      default:
        goto unknown;
    }
    o++;
    if (single) {
      s->pc = PC();
      left--;
      goto stop;
    }
  }
pause:
stop:
  s->steps += (uint64_t)(given - left);
  return s->state;
fault:
  s->pc = PC();
fault_code:
  s->bad = a;
  s->steps += (uint64_t)(given - left);
  if (s->state == ARM_RUNNING) {
    s->state = ARM_FAULT;
  }
  return s->state;
unknown:
  s->pc = PC();
  {
    uint32_t w;
    memcpy(&w, cp->cur + (s->pc & 4095), 4);
    s->bad = w;
  }
  s->steps += (uint64_t)(given - left);
  s->state = ARM_UNKNOWN;
  return s->state;
}
int arm_run(Arm *s, int64_t steps) {
  return loop(s, steps, 0);
}
int arm_step(Arm *s) {
  return loop(s, 1, 1);
}
