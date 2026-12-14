/* Beehive support for Beetle PCE Fast. Copyright (c) 2026 Sean B. Moore.
   Released under the same licence as Beetle PCE Fast (see COPYING). */
/* Beetle PCE Fast - Beehive (.hive) packs. See beehive.h.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <streams/file_stream.h>

#include "beehive.h"
#include "json_min.h"

#define MANIFEST_NAME   "manifest.json"
#define MANIFEST_MAX    (1024 * 1024)
#define EOCD_MIN        22
#define EOCD_SEARCH     (0xFFFF + EOCD_MIN)
#define MAX_LBA         (99 * 60 * 75)

static int set_err(char *err, size_t err_size, const char *msg)
{
   if (err && err_size)
   {
      strncpy(err, msg, err_size - 1);
      err[err_size - 1] = 0;
   }
   return BEEHIVE_BROKEN;
}

static uint32_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

int beehive_is_hive_name(const char *path)
{
   size_t n = path ? strlen(path) : 0;
   const char *e;
   if (n < 5)
      return 0;
   e = path + n - 5;
   return e[0] == '.' && (e[1] | 0x20) == 'h' && (e[2] | 0x20) == 'i' &&
          (e[3] | 0x20) == 'v' && (e[4] | 0x20) == 'e';
}

/* Reads the zip's central directory: every entry's name, data offset and size.
 * Entries must be stored (method 0); packs over 4 GB (zip64) are refused, as no
 * PC Engine CD comes near that. */
static int read_directory(struct beehive *hv, RFILE *f)
{
   uint8_t *tail, *dir = NULL, *p;
   int64_t fsize, tail_len, i;
   uint32_t dir_off = 0, dir_size = 0, count = 0, n;
   int found = 0;

   filestream_seek(f, 0, RETRO_VFS_SEEK_POSITION_END);
   fsize = filestream_tell(f);
   if (fsize < EOCD_MIN)
      return 0;
   tail_len = fsize < EOCD_SEARCH ? fsize : EOCD_SEARCH;
   tail = (uint8_t *)malloc((size_t)tail_len);
   if (!tail)
      return 0;
   filestream_seek(f, fsize - tail_len, RETRO_VFS_SEEK_POSITION_START);
   if (filestream_read(f, tail, tail_len) != tail_len)
   {
      free(tail);
      return 0;
   }
   for (i = tail_len - EOCD_MIN; i >= 0; i--)
   {
      if (rd32(tail + i) == 0x06054b50)
      {
         count = rd16(tail + i + 10);
         dir_size = rd32(tail + i + 12);
         dir_off = rd32(tail + i + 16);
         found = 1;
         break;
      }
   }
   free(tail);
   if (!found || count == 0 || count == 0xFFFF || dir_off == 0xFFFFFFFF ||
       (int64_t)dir_off + dir_size > fsize)
      return 0;

   dir = (uint8_t *)malloc(dir_size);
   hv->entries = (struct beehive_entry *)calloc(count, sizeof(*hv->entries));
   if (!dir || !hv->entries)
      goto fail;
   filestream_seek(f, dir_off, RETRO_VFS_SEEK_POSITION_START);
   if (filestream_read(f, dir, dir_size) != (int64_t)dir_size)
      goto fail;

   for (p = dir, n = 0; n < count; n++)
   {
      uint32_t name_len, extra_len, comment_len, method, size, local;
      uint8_t lh[30];
      struct beehive_entry *e = &hv->entries[n];

      if (p + 46 > dir + dir_size || rd32(p) != 0x02014b50)
         goto fail;
      method = rd16(p + 10);
      size = rd32(p + 24);                         /* stored: compressed = uncompressed */
      name_len = rd16(p + 28);
      extra_len = rd16(p + 30);
      comment_len = rd16(p + 32);
      local = rd32(p + 42);
      if (p + 46 + name_len > dir + dir_size || name_len >= BEEHIVE_NAME_MAX)
         goto fail;
      if (method != 0 || size == 0xFFFFFFFF || local == 0xFFFFFFFF)
         goto fail;
      memcpy(e->name, p + 46, name_len);
      e->name[name_len] = 0;
      e->size = size;

      /* The data follows the local header, whose extra field can differ. */
      filestream_seek(f, local, RETRO_VFS_SEEK_POSITION_START);
      if (filestream_read(f, lh, 30) != 30 || rd32(lh) != 0x04034b50)
         goto fail;
      e->offset = (uint64_t)local + 30 + rd16(lh + 26) + rd16(lh + 28);
      if (e->offset + e->size > (uint64_t)fsize)
         goto fail;
      p += 46 + name_len + extra_len + comment_len;
   }
   hv->count = (int)count;
   free(dir);
   return 1;

fail:
   free(dir);
   free(hv->entries);
   hv->entries = NULL;
   return 0;
}

static int find_entry(const struct beehive *hv, const char *name)
{
   int i;
   for (i = 0; i < hv->count; i++)
      if (!strcmp(hv->entries[i].name, name))
         return i;
   return -1;
}

static int path_ok(const char *p)
{
   return p[0] && p[0] != '/' && !strstr(p, "..") && !strchr(p, '\\');
}

int64_t beehive_read_entry(const struct beehive *hv, int i, void *buf, int64_t max)
{
   RFILE *f;
   int64_t n;
   if (i < 0 || i >= hv->count)
      return -1;
   n = (int64_t)hv->entries[i].size < max ? (int64_t)hv->entries[i].size : max;
   f = filestream_open(hv->path, RETRO_VFS_FILE_ACCESS_READ, RETRO_VFS_FILE_ACCESS_HINT_NONE);
   if (!f)
      return -1;
   filestream_seek(f, (int64_t)hv->entries[i].offset, RETRO_VFS_SEEK_POSITION_START);
   n = filestream_read(f, buf, n);
   filestream_close(f);
   return n;
}

/* "toc": [ {number, type, start, end, pregap}, ... ] */
static int parse_toc(struct json_cur *c, struct beehive *hv, char *err, size_t err_size)
{
   char key[32], str[16];
   uint64_t v;
   if (!beehive_json_array_begin(c))
      return 0;
   while (beehive_json_array_next(c))
   {
      struct beehive_track *t;
      int have = 0;
      if (hv->tracks >= BEEHIVE_MAX_TRACKS)
         return set_err(err, err_size, "the disc has more than 99 tracks"), 0;
      t = &hv->toc[hv->tracks];
      t->entry = -1;
      if (!beehive_json_object_begin(c))
         return 0;
      while (beehive_json_object_next(c, key, sizeof(key)))
      {
         if (!strcmp(key, "type"))
         {
            if (beehive_json_read_string(c, str, sizeof(str)))
               t->audio = !strcmp(str, "audio"), have |= 2;
         }
         else if (!strcmp(key, "number") || !strcmp(key, "start") || !strcmp(key, "end") || !strcmp(key, "pregap"))
         {
            if (!beehive_json_read_uint(c, &v))
               return 0;
            if (v > MAX_LBA || (key[0] == 'n' && (v < 1 || v > 99)))
               return set_err(err, err_size, "a disc track entry is out of range"), 0;
            if (key[0] == 'n')
               t->number = (int)v, have |= 1;
            else if (key[0] == 's')
               t->start = (int)v, have |= 4;
            else if (key[0] == 'e')
               t->end = (int)v, have |= 8;
            else
               t->pregap = (int)v;
         }
         else
            beehive_json_skip_value(c);
      }
      if (c->err || have != 15)
         return set_err(err, err_size, "a disc track entry is incomplete"), 0;
      hv->tracks++;
   }
   return !c->err;
}

/* "exceptions": { "path": ..., "sectors": [lba, ...] } */
static int parse_exceptions(struct json_cur *c, struct beehive *hv, char *err, size_t err_size)
{
   char key[32], str[BEEHIVE_NAME_MAX];
   uint64_t v;
   if (!beehive_json_object_begin(c))
      return 0;
   while (beehive_json_object_next(c, key, sizeof(key)))
   {
      if (!strcmp(key, "path") && beehive_json_read_string(c, str, sizeof(str)))
      {
         if (!path_ok(str) || (hv->exc_entry = find_entry(hv, str)) < 0)
            return set_err(err, err_size, "the disc's exception sectors are missing"), 0;
      }
      else if (!strcmp(key, "sectors"))
      {
         if (!hv->exc_lba)
            hv->exc_lba = (int32_t *)malloc(BEEHIVE_MAX_EXCEPTIONS * sizeof(*hv->exc_lba));
         if (!hv->exc_lba || !beehive_json_array_begin(c))
            return 0;
         while (beehive_json_array_next(c))
         {
            if (!beehive_json_read_uint(c, &v))
               return 0;
            if (hv->exc_count >= BEEHIVE_MAX_EXCEPTIONS || v > MAX_LBA ||
                (hv->exc_count > 0 && (int32_t)v <= hv->exc_lba[hv->exc_count - 1]))
               return set_err(err, err_size, "the disc's exception sectors are damaged"), 0;
            hv->exc_lba[hv->exc_count++] = (int32_t)v;
         }
      }
      else if (!c->err)
         beehive_json_skip_value(c);
   }
   return !c->err;
}

/* "data": { path, codec, sector_size, mode, sectors, exceptions } */
static int parse_data(struct json_cur *c, struct beehive *hv, char *err, size_t err_size)
{
   char key[32], str[BEEHIVE_NAME_MAX];
   uint64_t v;
   if (!beehive_json_object_begin(c))
      return 0;
   while (beehive_json_object_next(c, key, sizeof(key)))
   {
      if (!strcmp(key, "path") && beehive_json_read_string(c, str, sizeof(str)))
      {
         if (!path_ok(str) || (hv->data_entry = find_entry(hv, str)) < 0)
            return set_err(err, err_size, "the disc's data is missing"), 0;
      }
      else if (!strcmp(key, "codec") && beehive_json_read_string(c, str, sizeof(str)))
      {
         if (strcmp(str, "zstd-seekable"))
            return set_err(err, err_size, "the disc's data is stored in a way this core can't read"), 0;
      }
      else if (!strcmp(key, "sector_size") || !strcmp(key, "mode") || !strcmp(key, "sectors"))
      {
         if (!beehive_json_read_uint(c, &v))
            return 0;
         if (v > MAX_LBA)
            return set_err(err, err_size, "the disc's data is out of range"), 0;
         if (!strcmp(key, "sector_size"))
            hv->sector_size = (int)v;
         else if (!strcmp(key, "mode"))
         {
            if (v != 1)
               return set_err(err, err_size, "the disc's data isn't Mode 1"), 0;
         }
         else
            hv->data_sectors = (int)v;
      }
      else if (!strcmp(key, "exceptions"))
      {
         if (!parse_exceptions(c, hv, err, err_size))
            return 0;
      }
      else if (!c->err)
         beehive_json_skip_value(c);
   }
   return !c->err;
}

/* "disc": { "data": {...}, "toc": [...], "end": N } */
static int parse_disc(struct json_cur *c, struct beehive *hv, int *has_disc, char *err, size_t err_size)
{
   char key[32];
   uint64_t v;
   if (!beehive_json_object_begin(c))
      return 0;
   while (beehive_json_object_next(c, key, sizeof(key)))
   {
      if (!strcmp(key, "data"))
      {
         if (!parse_data(c, hv, err, err_size))
            return 0;
      }
      else if (!strcmp(key, "toc"))
      {
         if (!parse_toc(c, hv, err, err_size))
            return 0;
      }
      else if (!strcmp(key, "end"))
      {
         if (!beehive_json_read_uint(c, &v))
            return 0;
         if (v > MAX_LBA)
            return set_err(err, err_size, "the disc is too long"), 0;
         hv->disc_end = (int)v;
      }
      else if (!c->err)
         beehive_json_skip_value(c);
   }
   *has_disc = !c->err;
   return !c->err;
}

/* One element of "tracks": an audio track's entry, matched to the TOC. */
static int parse_track(struct json_cur *c, struct beehive *hv, char *err, size_t err_size)
{
   char key[32], str[BEEHIVE_NAME_MAX];
   uint64_t v, number = 0, samples = 0;
   int entry = -1, vorbis = 0, i;
   if (!beehive_json_object_begin(c))
      return 0;
   while (beehive_json_object_next(c, key, sizeof(key)))
   {
      if (!strcmp(key, "number") && beehive_json_read_uint(c, &v))
         number = v;
      else if (!strcmp(key, "path") && beehive_json_read_string(c, str, sizeof(str)))
      {
         if (!path_ok(str) || (entry = find_entry(hv, str)) < 0)
            return set_err(err, err_size, "a track listed in the manifest is missing"), 0;
      }
      else if (!strcmp(key, "codec") && beehive_json_read_string(c, str, sizeof(str)))
         vorbis = !strcmp(str, "vorbis");
      else if (!strcmp(key, "samples") && beehive_json_read_uint(c, &v))
         samples = v;
      else if (!c->err)
         beehive_json_skip_value(c);
   }
   if (c->err)
      return 0;
   if (!vorbis)
      return set_err(err, err_size, "this pack's CD audio isn't Ogg Vorbis, which is all this core plays"), 0;
   for (i = 0; i < hv->tracks; i++)
   {
      struct beehive_track *t = &hv->toc[i];
      if (t->audio && (uint64_t)t->number == number)
      {
         if (samples != (uint64_t)(t->end - t->start + t->pregap) * 588)
            return set_err(err, err_size, "a track's length doesn't match the disc's table of contents"), 0;
         t->entry = entry;
         return 1;
      }
   }
   return set_err(err, err_size, "a track isn't on the disc"), 0;
}

/* The rules the disc layout relies on (SPEC.md section 11). */
static int check_disc(struct beehive *hv, char *err, size_t err_size)
{
   int i, j, stored = 0, prev_end = 0;
   if (hv->tracks < 1 || hv->data_entry < 0)
      return set_err(err, err_size, "this PC Engine CD pack has no disc data");
   if (hv->sector_size != 2048 && hv->sector_size != 2352)
      return set_err(err, err_size, "the disc's data sector size isn't supported");
   for (i = 0; i < hv->tracks; i++)
   {
      struct beehive_track *t = &hv->toc[i];
      if (t->number != i + 1 || t->end < t->start || t->start < prev_end ||
          t->start - prev_end < t->pregap || (i == 0 && (t->start != 0 || t->pregap != 0)))
         return set_err(err, err_size, "the disc's table of contents is damaged");
      if (t->audio && t->entry < 0)
         return set_err(err, err_size, "an audio track on the disc has no audio in the pack");
      if (!t->audio)
      {
         t->data_at = stored;
         stored += t->end - t->start + t->pregap;
      }
      prev_end = t->end;
   }
   if (stored == 0 || stored != hv->data_sectors || hv->disc_end < prev_end)
      return set_err(err, err_size, "the disc's table of contents is damaged");
   if (hv->exc_count > 0 && hv->exc_entry < 0)
      return set_err(err, err_size, "the disc's exception sectors are missing");
   if (hv->exc_entry >= 0 && hv->entries[hv->exc_entry].size != (uint64_t)hv->exc_count * 2352)
      return set_err(err, err_size, "the disc's exception sectors are the wrong size");
   for (j = 0; j < hv->exc_count; j++)
   {
      int32_t lba = hv->exc_lba[j];
      int inside = 0;
      for (i = 0; i < hv->tracks && !inside; i++)
      {
         const struct beehive_track *t = &hv->toc[i];
         inside = !t->audio && lba >= t->start - t->pregap && lba < t->end;
      }
      if (!inside)
         return set_err(err, err_size, "an exception sector isn't in a data track");
   }
   return BEEHIVE_OK;
}

static int parse_manifest(struct beehive *hv, const char *text, size_t len, char *err, size_t err_size)
{
   struct json_cur c;
   char key[32], str[BEEHIVE_NAME_MAX];
   uint64_t v;
   int have_format = 0, have_version = 0, have_system = 0, has_disc = 0;

   beehive_json_init(&c, text, len);
   if (!beehive_json_object_begin(&c))
      return set_err(err, err_size, "manifest.json is not a JSON object");
   while (beehive_json_object_next(&c, key, sizeof(key)))
   {
      if (!strcmp(key, "format") && beehive_json_read_string(&c, str, sizeof(str)))
      {
         if (strcmp(str, "beehive"))
            return BEEHIVE_NOT_A_HIVE;
         have_format = 1;
      }
      else if (!strcmp(key, "version") && beehive_json_read_uint(&c, &v))
      {
         if (v != 1)
            return set_err(err, err_size, "this pack uses a newer Beehive format; update the core");
         have_version = 1;
      }
      else if (!strcmp(key, "system") && beehive_json_read_string(&c, str, sizeof(str)))
      {
         if (!strcmp(str, "snes"))
            return set_err(err, err_size, "this is an SNES (MSU-1) pack; load it with the Snes9x Beehive core");
         if (!strcmp(str, "megadrive") || !strcmp(str, "megacd"))
            return set_err(err, err_size, "this is a Mega Drive or Sega CD pack; load it with the Genesis Plus GX Beehive core");
         if (strcmp(str, "pcecd"))
            return set_err(err, err_size, "this pack is for a system this core doesn't emulate");
         have_system = 1;
      }
      else if (!strcmp(key, "title"))
         beehive_json_read_string(&c, hv->title, sizeof(hv->title));
      else if (!strcmp(key, "rom"))
         return set_err(err, err_size, "manifest.json is damaged: a PC Engine CD pack has no ROM");
      else if (!strcmp(key, "disc"))
      {
         if (!parse_disc(&c, hv, &has_disc, err, err_size))
            return BEEHIVE_BROKEN;
      }
      else if (!strcmp(key, "tracks"))
      {
         /* "disc" comes before "tracks" in packs Beehive writes; a pack with
          * them the other way round is refused rather than half read. */
         if (!has_disc)
            return set_err(err, err_size, "manifest.json lists tracks before the disc");
         if (!beehive_json_array_begin(&c))
            break;
         while (beehive_json_array_next(&c))
            if (!parse_track(&c, hv, err, err_size))
               return BEEHIVE_BROKEN;
      }
      else if (!c.err)
         beehive_json_skip_value(&c);
   }
   if (c.err)
      return set_err(err, err_size, "manifest.json is damaged");
   if (!have_format || !have_version)
      return set_err(err, err_size, "manifest.json has no format or version");
   if (!have_system)
      return set_err(err, err_size, "this is an SNES (MSU-1) pack; load it with the Snes9x Beehive core");
   if (!has_disc)
      return set_err(err, err_size, "this PC Engine CD pack has no disc");
   return check_disc(hv, err, err_size);
}

static void reset(struct beehive *hv)
{
   memset(hv, 0, sizeof(*hv));
   hv->data_entry = hv->exc_entry = -1;
}

int beehive_open(struct beehive *hv, const char *path, char *err, size_t err_size)
{
   RFILE *f;
   char *manifest;
   int result;

   reset(hv);
   if (err && err_size)
      err[0] = 0;
   if (!path || strlen(path) >= sizeof(hv->path))
      return BEEHIVE_NOT_A_HIVE;
   strcpy(hv->path, path);

   f = filestream_open(path, RETRO_VFS_FILE_ACCESS_READ, RETRO_VFS_FILE_ACCESS_HINT_NONE);
   if (!f)
      return BEEHIVE_NOT_A_HIVE;
   if (!read_directory(hv, f))
   {
      filestream_close(f);
      return BEEHIVE_NOT_A_HIVE;
   }
   filestream_close(f);

   /* The manifest must be the first entry: that is what makes a zip a hive. */
   if (strcmp(hv->entries[0].name, MANIFEST_NAME) || hv->entries[0].size > MANIFEST_MAX)
   {
      beehive_close(hv);
      return BEEHIVE_NOT_A_HIVE;
   }
   manifest = (char *)malloc((size_t)hv->entries[0].size + 1);
   if (!manifest || beehive_read_entry(hv, 0, manifest, (int64_t)hv->entries[0].size) != (int64_t)hv->entries[0].size)
   {
      free(manifest);
      beehive_close(hv);
      return set_err(err, err_size, "can't read manifest.json");
   }
   result = parse_manifest(hv, manifest, (size_t)hv->entries[0].size, err, err_size);
   free(manifest);
   if (result != BEEHIVE_OK)
      beehive_close(hv);
   return result;
}

void beehive_close(struct beehive *hv)
{
   free(hv->entries);
   free(hv->exc_lba);
   reset(hv);
}
