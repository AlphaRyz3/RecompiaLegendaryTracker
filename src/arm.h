/* A small ARM64 interpreter. It runs the game's own functions on a private copy of the game's
 * memory: pages are read from the game the first time they are needed and every write stays in the
 * copy. Plain C11, the same on every system. */
#ifndef ARM_H
#define ARM_H
#include <stddef.h>
#include <stdint.h>

typedef union {
  uint8_t b[16];
  uint16_t h[8];
  uint32_t s[4];
  uint64_t d[2];
  float f[4];
  double g[2];
} Vec;
typedef struct {
  uint16_t op, aux;
  uint8_t d, n, m, a;
  int64_t imm;
} Op; /* one decoded instruction */
typedef struct Page {
  uint64_t no;
  uint8_t *base, *cur;
  Op *ops;
  struct Page *next;
} Page;
typedef struct {
  uint64_t no;
  uint8_t *p;
} Tlb;

enum { ARM_RUNNING = 0, ARM_DONE = 1, ARM_FAULT = -1, ARM_UNKNOWN = -2, ARM_MEMORY = -3 };
enum { ARM_TLB = 1024, ARM_BUCKETS = 16384, ARM_MAX_PAGES = 49152, ARM_HOOKS = 4 };
/* areas that exist only in the copy; they start at zero */
#define ARM_STACK 0x10000000ull
#define ARM_TLS 0x11000000ull
#define ARM_RET 0x12000000ull
#define ARM_SCRATCH 0x13000000ull

typedef struct Arm {
  uint64_t x[34]; /* x0-x30, 31 sp, 32 always zero, 33 a register nobody reads */
  Vec v[32];
  uint8_t N, Z, C, V;
  uint64_t pc, bad; /* bad: the address or the instruction that stopped it */
  int state;
  uint64_t steps;
  int (*read)(uint64_t addr, void *out, size_t n); /* the game's memory: 0 when it was read */
  struct {
    uint64_t pc;
    void (*fn)(struct Arm *, void *);
    void *user;
    Op op;
  } hook[ARM_HOOKS];
  int hooks, hooks_on; /* hooks_on: bit i set while hook i is wanted */
  Tlb rt[ARM_TLB], wt[ARM_TLB];
  Page *bucket[ARM_BUCKETS], *code[256];
  Page **dirty;
  int n_dirty, cap_dirty, n_pages;
  uint8_t tmp[16];
} Arm;

Arm *arm_new(int (*read)(uint64_t addr, void *out, size_t n));
void arm_free(Arm *s);
void arm_reset(Arm *s);  /* undo every write: memory as it was read from the game */
void arm_forget(Arm *s); /* drop the copy: the game's memory is read again */
int arm_hook(
    Arm *s, uint64_t pc, void (*fn)(Arm *, void *), void *user
); /* fn runs before the instruction at pc */
void arm_call(Arm *s, uint64_t addr, int n, const uint64_t *args);
int arm_run(Arm *s, int64_t steps); /* ARM_RUNNING when the steps ran out: call it again */
int arm_step(Arm *s);               /* one instruction (tests) */
int arm_get(Arm *s, uint64_t a, void *out, size_t n); /* 1 when done */
int arm_put(Arm *s, uint64_t a, const void *in, size_t n);
int arm_simd(Arm *s, uint32_t w); /* simd.c: one vector instruction, 0 when it is not known */
double arm_fma(double a, double b, double c);
float arm_fmaf(float a, float b, float c);
float arm_minmax_f(float a, float b, int min, int number);
double arm_minmax_d(double a, double b, int min, int number);
double arm_round(double v, int mode); /* 0 nearest even, 1 up, 2 down, 3 to zero, 4 nearest away */
uint64_t arm_to_int(double v, int is_unsigned, int bits);
#endif
