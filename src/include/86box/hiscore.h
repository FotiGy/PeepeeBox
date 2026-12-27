/*
 * PeepeeBox - shared high scores.
 *
 * Every game keeps a top ten in \FOTO\HISCORE\<GAME>.HIS inside the disk image.
 * These read those tables out as text, and merge other cabinets' scores in.
 * One line per score, tab separated:
 *
 *     GAME <TAB> score <TAB> name, as hex <TAB> day, from 1 January 1990 <TAB> language
 */
#ifndef EMU_HISCORE_H
#define EMU_HISCORE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define HISCORE_TEXT_MAX (128 * 1024)

/* The scores played on this image (never the factory ones). Returns how many, or
   -1 if the image has no readable tables. Safe while the cabinet runs. */
extern int  hiscore_export(const char *image, char *out, size_t sz);
/* Merge lines into the image's tables. Only with the disk closed. Returns how
   many tables changed, or -1. */
extern int  hiscore_import(const char *image, const char *text);
/* Keep lines for the emulation thread, which merges them at the next (re)start or,
   if the cabinet runs, before its next slice. Any thread. */
extern void hiscore_set_pending(const char *text);
extern int  hiscore_have_pending(void);
extern void hiscore_apply_pending(const char *image);
/* The same into a running cabinet's disk, through the emulator's own sector
   functions (0 = ok), and into the copies of the tables in the guest's memory:
   PTS-DOS keeps a 3 MB disk cache, which would otherwise go on answering with the
   old ones. Emulation thread, between slices. */
typedef int (*hiscore_io_t)(uint32_t lba, uint32_t count, uint8_t *buf);
extern int hiscore_apply_live(hiscore_io_t rd, hiscore_io_t wr, uint8_t *mem, size_t memsz);
#ifdef __cplusplus
}
#endif
#endif
