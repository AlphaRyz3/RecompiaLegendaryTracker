#include "report.h"
#include <stdarg.h>
#include <string.h>

enum { NOTES = 120, WIDTH = 160 };
static struct {
  char text[WIDTH];
  uint64_t frame, last;
  int times;
} line[NOTES];
static int lines; /* how many so far: the oldest are written over */

void note(const MtHost *h, MtMod *mod, int level, const char *fmt, ...) {
  char t[WIDTH];
  va_list a;
  va_start(a, fmt);
  vsnprintf(t, sizeof t, fmt, a);
  va_end(a);
  uint64_t now = h->frame();
  for (int i = lines - 1; i >= 0 && i >= lines - 3; i--) { /* two lines can take turns */
    if (!strcmp(line[i % NOTES].text, t)) {
      line[i % NOTES].times++;
      line[i % NOTES].last = now;
      return;
    }
  }
  memcpy(line[lines % NOTES].text, t, sizeof t);
  line[lines % NOTES].frame = line[lines % NOTES].last = now;
  line[lines % NOTES].times = 1;
  lines++;
  h->log(mod, level, t);
}

void report_notes(FILE *f) {
  if (lines > NOTES) {
    fprintf(f, "(%d older lines left out)\n", lines - NOTES);
  }
  for (int i = lines > NOTES ? lines - NOTES : 0; i < lines; i++) {
    fprintf(f, "frame %8llu  %s", (unsigned long long)line[i % NOTES].frame, line[i % NOTES].text);
    if (line[i % NOTES].times > 1) {
      fprintf(
          f,
          "  (%d times, until frame %llu)",
          line[i % NOTES].times,
          (unsigned long long)line[i % NOTES].last
      );
    }
    fputc('\n', f);
  }
}

#ifdef _WIN32
/* Windows wants UTF-16 for a folder with letters outside the PC's own alphabet */
static FILE *open_utf8(const char *s) {
  wchar_t w[1024];
  size_t n = 0;
  while (*s && n < 1022) {
    unsigned c = (unsigned char)*s++;
    int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    c &= more ? 0x3Fu >> more : 0x7Fu;
    while (more-- && *s) {
      c = c << 6 | ((unsigned char)*s++ & 0x3Fu);
    }
    if (c > 0xFFFF) {
      w[n++] = (wchar_t)(0xD800 + ((c - 0x10000) >> 10));
      c = 0xDC00 + ((c - 0x10000) & 0x3FF);
    }
    w[n++] = (wchar_t)c;
  }
  w[n] = 0;
  return _wfopen(w, L"w");
}
#else
static FILE *open_utf8(const char *s) {
  return fopen(s, "w");
}
#endif

FILE *report_open(const MtHost *h, MtMod *mod, char *shown, size_t n) {
  const char *dir = MT_HOST_HAS(h, data_dir) && h->data_dir ? h->data_dir(mod) : NULL;
  char path[1000];
  if (!dir || snprintf(path, sizeof path, "%s/report.txt", dir) >= (int)sizeof path) {
    return NULL;
  }
  const char *p = path + strlen(path); /* the last two folders are enough, and give no name away */
  for (int k = 0; p > path; p--) {
    if ((p[-1] == '/' || p[-1] == '\\') && ++k == 3) {
      break;
    }
  }
  snprintf(shown, n, "%s", p);
  return open_utf8(path);
}
