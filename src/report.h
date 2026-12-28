/* What happened, kept in memory while you play, and the file a player can attach to a bug report.
 * No names, no account; of the save, only which legendaries you own and have unlocked. */
#ifndef REPORT_H
#define REPORT_H
#include <modtopia/modtopia.h>
#include <stdio.h>

/* One line, to the game's log and to the report. The same line again only counts one more */
void note(const MtHost *h, MtMod *mod, int level, const char *fmt, ...);
/* Opens report.txt in the mod's own folder; shown: how to call it when talking to the player */
FILE *report_open(const MtHost *h, MtMod *mod, char *shown, size_t n);
void report_notes(FILE *f); /* the lines so far, oldest first */
#endif
