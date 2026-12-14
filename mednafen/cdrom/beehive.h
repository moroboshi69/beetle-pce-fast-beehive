/* Beehive support for Beetle PCE Fast. Copyright (c) 2026 Sean B. Moore.
   Released under the same licence as Beetle PCE Fast (see COPYING). */
/* Beetle PCE Fast - Beehive (.hive) packs.
 *
 * A .hive file is a zip archive with every entry stored (uncompressed) and
 * manifest.json as its first entry. A PC Engine CD pack ("system": "pcecd")
 * holds the disc's table of contents, every data track's sectors in one
 * seekable zstd stream, and every CD audio track as Ogg Vorbis.
 * Format: https://github.com/moroboshi69/beehive (SPEC.md, section 11).
 *
 * This reads the archive directory and the manifest; CDAccess_Hive.c presents
 * the disc to the emulator from them.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef __MDFN_CDROM_BEEHIVE_H
#define __MDFN_CDROM_BEEHIVE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BEEHIVE_OK            0
#define BEEHIVE_NOT_A_HIVE    1   /* not a zip, or no manifest.json first */
#define BEEHIVE_BROKEN        2   /* a hive, but unusable; see err */

#define BEEHIVE_NAME_MAX      256
#define BEEHIVE_MAX_TRACKS    99
#define BEEHIVE_MAX_EXCEPTIONS 4096

struct beehive_entry
{
   char     name[BEEHIVE_NAME_MAX];
   uint64_t offset;               /* of the entry's data in the pack */
   uint64_t size;
};

struct beehive_track
{
   int number;                    /* 1-99 */
   int audio;                     /* 0 = data track */
   int start;                     /* first sector (LBA) of index 1 */
   int end;                       /* one past the last sector */
   int pregap;                    /* sectors before start stored in the pack */
   int entry;                     /* audio: its Ogg Vorbis entry, or -1 */
   int data_at;                   /* data: its first stored sector in the data stream */
};

struct beehive
{
   char                  path[1024];
   struct beehive_entry *entries;
   int                   count;
   char                  title[BEEHIVE_NAME_MAX];

   int                   data_entry;         /* the seekable zstd data stream */
   int                   sector_size;        /* 2048 (user data) or 2352 (raw) */
   int                   data_sectors;

   /* Data sectors stored whole (2352 bytes each, in order) in exc_entry
      because they can't be rebuilt from their user data. */
   int                   exc_entry;
   int                   exc_count;
   int32_t              *exc_lba;            /* exc_count LBAs, ascending */

   struct beehive_track  toc[BEEHIVE_MAX_TRACKS];
   int                   tracks;
   int                   disc_end;           /* lead-out LBA */
};

/* Opens a pack and reads its manifest. Returns BEEHIVE_OK, or an error with a
 * message for the user in err. Nothing to close on error. */
int  beehive_open(struct beehive *hv, const char *path, char *err, size_t err_size);
void beehive_close(struct beehive *hv);

/* Reads up to max bytes of entry i into buf; returns the bytes read, or -1. */
int64_t beehive_read_entry(const struct beehive *hv, int i, void *buf, int64_t max);

/* Is path a .hive file name? */
int  beehive_is_hive_name(const char *path);

#ifdef __cplusplus
}
#endif

#endif
