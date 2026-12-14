/* Beehive support for Beetle PCE Fast. Copyright (c) 2026 Sean B. Moore.
   Released under the same licence as Beetle PCE Fast (see COPYING). */
/* Beetle PCE Fast - CD access for Beehive (.hive) packs.
 *
 * Presents a PC Engine CD pack (see beehive.h) as a disc. The layout of the
 * disc - track addresses, gaps, sub-channel Q, the sectors of gaps that aren't
 * stored, the lead-out - is worked out exactly as CDAccess_CHD.c does for the
 * CHD the pack was made from, so a game sees the same disc. Only where a
 * sector's contents come from differs:
 *
 *  - data sectors: one seekable zstd stream holding every data track (with its
 *    stored pregap) in disc order, as 2048-byte user data that encode_mode1_sector
 *    rebuilds exactly (the packer checked), or as raw 2352-byte sectors; the few
 *    sectors that can't be rebuilt are stored whole as "exceptions";
 *  - audio sectors: each track (with its stored pregap) is Ogg Vorbis, decoded
 *    by the AudioReader from a slice of the pack.
 *
 * Everything is allocated when the pack is opened; reading a sector allocates
 * nothing (Tremor's decoder aside, as for any Ogg track).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <stdlib.h>
#include <string.h>

#include <streams/file_stream.h>

#include "../mednafen-types.h"
#include "../mednafen-endian.h"
#include "../git.h"
#include "../cdstream.h"
#include "../mednafen.h"

#include "CDAccess.h"
#include "CDAccess_Hive.h"
#include "audioreader.h"
#include "beehive.h"

#include <zstd.h>

#define SEEK_TABLE_MAGIC   0x8F92EAB1u
#define SKIPPABLE_MAGIC    0x184D2A5Eu
#define FOOTER_SIZE        9
#define MAX_FRAMES         (1u << 22)
#define MAX_FRAME_SIZE     (16u << 20)

typedef struct HIVE_TRACK
{
   int32_t LBA;
   uint8_t subq_control;
   int32_t pregap;           /* gap sectors before the stored pregap, generated */
   int32_t pregap_dv;        /* stored pregap sectors */
   int32_t postgap;
   int32_t index[100];
   int32_t sectors;          /* not including pregap sectors */
   bool    audio;
   int32_t data_at;          /* data: first stored sector's index in the data stream */
   cdstream     stream;      /* audio: the track's Ogg Vorbis slice of the pack */
   AudioReader *reader;
} HIVE_TRACK;

typedef struct CDAccess_Hive
{
   CDAccess base;            /* vtable; must be first member */

   struct beehive hv;
   int32_t NumTracks;
   int32_t FirstTrack;
   int32_t LastTrack;
   int32_t total_sectors;
   TOC toc;
   HIVE_TRACK Tracks[100];   /* Track #0(HMM?) through 99 */

   /* the data stream: seekable zstd frames in the pack */
   RFILE    *file;
   int64_t   data_base;      /* where the data entry starts in the pack */
   uint32_t  frames;
   uint64_t *frame_at;       /* frames + 1 offsets of each frame in the entry */
   uint64_t *data_at;        /* frames + 1 offsets of each frame's data */
   uint8_t  *packed;         /* one compressed frame */
   uint8_t  *frame;          /* one decompressed frame */
   int64_t   decoded;        /* the frame in `frame`, or -1 */
   ZSTD_DCtx *dctx;

   uint8_t  *exceptions;     /* hv.exc_count whole sectors */
   bool      read_failed;    /* a read error was reported (once per disc) */
} CDAccess_Hive;

static uint32_t le32(const uint8_t *p)
{
   return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool read_at(CDAccess_Hive *self, int64_t at, void *buf, int64_t n)
{
   return filestream_seek(self->file, self->data_base + at, RETRO_VFS_SEEK_POSITION_START) == 0 &&
          filestream_read(self->file, buf, n) == n;
}

/* Reopens the pack, in case it changed on disk since it was opened (still being
 * copied, say): the frame decoded last is read again. */
static bool reopen_data(CDAccess_Hive *self)
{
   if (self->file)
      filestream_close(self->file);
   self->decoded = -1;
   self->file = filestream_open(self->hv.path, RETRO_VFS_FILE_ACCESS_READ, RETRO_VFS_FILE_ACCESS_HINT_NONE);
   return self->file != NULL;
}

/* Says, once per disc, that the pack can't be read: in the log and on screen. A
 * game then gets a read error from the drive, as from a scratched disc, rather
 * than a blank sector it might take for real data. */
static void report_read_error(CDAccess_Hive *self, int32_t lba)
{
   if (self->read_failed)
      return;
   self->read_failed = true;
   log_cb(RETRO_LOG_ERROR, "Beehive: can't read sector %d of %s; the pack may be damaged or not fully copied\n",
         (int)lba, self->hv.path);
   MDFN_DispMessage("Can't read the disc's data: the .hive may be damaged or not fully copied");
}

/* Reads the data entry's seek table and allocates what decoding needs. */
static bool open_data(CDAccess_Hive *self)
{
   const struct beehive_entry *e = &self->hv.entries[self->hv.data_entry];
   int64_t size = (int64_t)e->size, table_size;
   uint8_t footer[FOOTER_SIZE], *table = NULL;
   uint32_t n, i, entry, biggest_packed = 0, biggest = 0;

   self->decoded = -1;
   self->data_base = (int64_t)e->offset;
   self->file = filestream_open(self->hv.path, RETRO_VFS_FILE_ACCESS_READ, RETRO_VFS_FILE_ACCESS_HINT_NONE);
   if (!self->file || size < FOOTER_SIZE + 8)
      return false;

   /* footer: frame count, descriptor, magic */
   if (!read_at(self, size - FOOTER_SIZE, footer, FOOTER_SIZE) || le32(footer + 5) != SEEK_TABLE_MAGIC ||
       (footer[4] & 0x7C))
      return false;
   n = le32(footer);
   entry = (footer[4] & 0x80) ? 12 : 8;   /* with or without a checksum per frame */
   if (n == 0 || n > MAX_FRAMES)
      return false;
   table_size = 8 + (int64_t)n * entry + FOOTER_SIZE;
   if (table_size > size)
      return false;

   table = (uint8_t *)malloc((size_t)table_size);
   self->frame_at = (uint64_t *)malloc((n + 1) * sizeof(uint64_t));
   self->data_at = (uint64_t *)malloc((n + 1) * sizeof(uint64_t));
   if (!table || !self->frame_at || !self->data_at || !read_at(self, size - table_size, table, table_size) ||
       le32(table) != SKIPPABLE_MAGIC || le32(table + 4) != (uint32_t)(table_size - 8))
   {
      free(table);
      return false;
   }

   self->frame_at[0] = self->data_at[0] = 0;
   for (i = 0; i < n; i++)
   {
      uint32_t packed = le32(table + 8 + (size_t)i * entry);
      uint32_t data = le32(table + 12 + (size_t)i * entry);
      if (packed == 0 || data == 0 || data > MAX_FRAME_SIZE || packed > ZSTD_COMPRESSBOUND(data))
      {
         free(table);
         return false;
      }
      self->frame_at[i + 1] = self->frame_at[i] + packed;
      self->data_at[i + 1] = self->data_at[i] + data;
      if (packed > biggest_packed)
         biggest_packed = packed;
      if (data > biggest)
         biggest = data;
   }
   free(table);
   /* the frames fill the entry up to the seek table, and hold every sector */
   if ((int64_t)self->frame_at[n] != size - table_size ||
       self->data_at[n] != (uint64_t)self->hv.data_sectors * (uint64_t)self->hv.sector_size)
      return false;

   self->frames = n;
   self->packed = (uint8_t *)malloc(biggest_packed);
   self->frame = (uint8_t *)malloc(biggest);
   self->dctx = ZSTD_createDCtx();
   return self->packed && self->frame && self->dctx;
}

/* Copies n bytes at position pos of the decompressed data stream into out. */
static bool read_data(CDAccess_Hive *self, uint64_t pos, uint8_t *out, uint64_t n)
{
   while (n > 0)
   {
      uint32_t lo = 0, hi = self->frames;
      uint64_t at, len;
      while (hi - lo > 1)
      {
         uint32_t mid = lo + (hi - lo) / 2;
         if (self->data_at[mid] <= pos)
            lo = mid;
         else
            hi = mid;
      }
      if (self->decoded != (int64_t)lo)
      {
         size_t packed = (size_t)(self->frame_at[lo + 1] - self->frame_at[lo]);
         size_t data = (size_t)(self->data_at[lo + 1] - self->data_at[lo]);
         self->decoded = -1;
         if (!read_at(self, (int64_t)self->frame_at[lo], self->packed, (int64_t)packed) ||
             ZSTD_decompressDCtx(self->dctx, self->frame, data, self->packed, packed) != data)
            return false;
         self->decoded = lo;
      }
      at = pos - self->data_at[lo];
      len = self->data_at[lo + 1] - pos;
      if (len > n)
         len = n;
      memcpy(out, self->frame + at, (size_t)len);
      out += len;
      pos += len;
      n -= len;
   }
   return true;
}

/* The index of lba in the exception list, or -1. */
static int find_exception(const CDAccess_Hive *self, int32_t lba)
{
   int lo = 0, hi = self->hv.exc_count;
   while (lo < hi)
   {
      int mid = lo + (hi - lo) / 2;
      if (self->hv.exc_lba[mid] < lba)
         lo = mid + 1;
      else
         hi = mid;
   }
   return lo < self->hv.exc_count && self->hv.exc_lba[lo] == lba ? lo : -1;
}

static bool CDAccess_Hive_Load(CDAccess_Hive *self, const char *path)
{
   char err[256];
   int i, x, prev_end = 0;

   if (beehive_open(&self->hv, path, err, sizeof(err)) != BEEHIVE_OK)
   {
      log_cb(RETRO_LOG_ERROR, "Can't load %s: %s\n", path, err[0] ? err : "not a Beehive pack");
      return false;
   }
   if (!open_data(self))
   {
      log_cb(RETRO_LOG_ERROR, "Can't load %s: the disc's data is damaged\n", path);
      return false;
   }
   if (self->hv.exc_count > 0)
   {
      self->exceptions = (uint8_t *)malloc((size_t)self->hv.exc_count * 2352);
      if (!self->exceptions ||
          beehive_read_entry(&self->hv, self->hv.exc_entry, self->exceptions, (int64_t)self->hv.exc_count * 2352) !=
             (int64_t)self->hv.exc_count * 2352)
      {
         log_cb(RETRO_LOG_ERROR, "Can't load %s: can't read the disc's exception sectors\n", path);
         return false;
      }
   }

   /* As CDAccess_CHD_Load: track 1 at LBA 0 behind a 150-sector pregap; every
    * other track's gap is the stored pregap (pregap_dv) plus, before it, any
    * gap the image didn't store (pregap). */
   for (i = 0; i < self->hv.tracks; i++)
   {
      const struct beehive_track *bt = &self->hv.toc[i];
      HIVE_TRACK *t;
      int n = i + 1, k;

      self->NumTracks = n;
      t = &self->Tracks[n];
      self->toc.tracks[n].adr = 1;
      self->toc.tracks[n].control = bt->audio ? 0 : 4;
      self->toc.tracks[n].valid = true;
      self->toc.tracks[n].lba = bt->start;

      t->LBA = bt->start;
      t->pregap_dv = bt->pregap;
      t->pregap = (n == 1) ? 150 : bt->start - prev_end - bt->pregap;
      t->postgap = 0;
      t->sectors = bt->end - bt->start;
      t->subq_control = bt->audio ? 0 : 4;
      t->audio = bt->audio != 0;
      t->data_at = bt->data_at;
      t->index[0] = -1;
      t->index[1] = 0;
      for (k = 2; k < 100; k++)
         t->index[k] = -1;

      if (t->audio)
      {
         const struct beehive_entry *e = &self->hv.entries[bt->entry];
         if (!cdstream_open_slice(&t->stream, path, (int64_t)e->offset, (int64_t)e->size) ||
             !(t->reader = AR_Open(&t->stream)))
         {
            log_cb(RETRO_LOG_ERROR, "Can't load %s: track %d isn't playable Ogg Vorbis\n", path, n);
            return false;
         }
      }
      prev_end = bt->end;
   }
   self->toc.first_track = 1;
   self->toc.last_track = self->NumTracks;
   self->FirstTrack = 1;
   self->LastTrack = self->NumTracks;
   self->total_sectors = self->hv.disc_end;

   self->toc.tracks[100].adr = 1;
   self->toc.tracks[100].control = 0;
   self->toc.tracks[100].lba = self->total_sectors;
   self->toc.tracks[100].valid = true;

   for (x = self->FirstTrack; x < (self->FirstTrack + self->NumTracks); x++)
   {
      const int32_t base = self->Tracks[x].index[1];
      int32_t k;
      for (k = 0; k < 100; k++)
      {
         if (k == 0 || self->Tracks[x].index[k] == -1)
            self->Tracks[x].index[k] = INT32_MAX;
         else
            self->Tracks[x].index[k] = self->Tracks[x].LBA + (self->Tracks[x].index[k] - base);
      }
   }
   log_cb(RETRO_LOG_INFO, "Beehive pack '%s': %d tracks\n", self->hv.title, self->NumTracks);
   return true;
}

/* Note: this function makes use of the current contents(as in |=) in SubPWBuf.
 * (Identical to CDAccess_CHD_MakeSubPQ.) */
static int32_t CDAccess_Hive_MakeSubPQ(CDAccess_Hive *self, int32_t lba, uint8_t *SubPWBuf)
{
   uint8_t buf[0xC];
   int32_t track;
   uint32_t lba_relative;
   uint32_t ma, sa, fa;
   uint32_t m, s, f;
   uint8_t pause_or = 0x00;
   uint8_t adr;
   uint8_t control;
   int index;
   int32_t i;
   int i2;

   for (track = self->FirstTrack; track < (self->FirstTrack + self->NumTracks); track++)
   {
      if (lba >= (self->Tracks[track].LBA - self->Tracks[track].pregap_dv - self->Tracks[track].pregap) && lba < (self->Tracks[track].LBA + self->Tracks[track].sectors + self->Tracks[track].postgap))
         break;
   }

   if (lba < self->Tracks[track].LBA)
      lba_relative = self->Tracks[track].LBA - 1 - lba;
   else
      lba_relative = lba - self->Tracks[track].LBA;

   f = (lba_relative % 75);
   s = ((lba_relative / 75) % 60);
   m = (lba_relative / 75 / 60);

   fa = (lba + 150) % 75;
   sa = ((lba + 150) / 75) % 60;
   ma = ((lba + 150) / 75 / 60);

   adr = 0x1;
   control = self->Tracks[track].subq_control;

   if ((lba < self->Tracks[track].LBA) || (lba >= self->Tracks[track].LBA + self->Tracks[track].sectors))
      pause_or = 0x80;

   {
      int32_t pg_offset = (int32_t)lba - self->Tracks[track].LBA;
      if (pg_offset < -150)
      {
         if ((self->Tracks[track].subq_control & SUBQ_CTRLF_DATA) && (self->FirstTrack < track) && !(self->Tracks[track - 1].subq_control & SUBQ_CTRLF_DATA))
            control = self->Tracks[track - 1].subq_control;
      }
   }

   memset(buf, 0, 0xC);
   buf[0] = (adr << 0) | (control << 4);
   buf[1] = U8_to_BCD(track);

   index = 0;
   for (i = 0; i < 100; i++)
   {
      if (lba >= self->Tracks[track].index[i])
         index = i;
   }
   buf[2] = U8_to_BCD(index);

   buf[3] = U8_to_BCD(m);
   buf[4] = U8_to_BCD(s);
   buf[5] = U8_to_BCD(f);

   buf[6] = 0;

   buf[7] = U8_to_BCD(ma);
   buf[8] = U8_to_BCD(sa);
   buf[9] = U8_to_BCD(fa);

   subq_generate_checksum(buf);

   for (i2 = 0; i2 < 96; i2++)
      SubPWBuf[i2] |= (((buf[i2 >> 3] >> (7 - (i2 & 0x7))) & 1) ? 0x40 : 0x00) | pause_or;

   return track;
}

/* A stored sector: from the data stream (or exceptions), or decoded audio. False
 * if the data can't be read: then the sector is left without a valid header or
 * EDC, so the drive reports a read error. */
static bool read_stored(CDAccess_Hive *self, HIVE_TRACK *ct, uint8_t *buf, int32_t lba)
{
   int32_t rel = lba - (ct->LBA - ct->pregap_dv);   /* index within the stored sectors */

   if (ct->audio)
   {
      int16_t AudioBuf[588 * 2];
      int64_t frames_read = AR_Read(ct->reader, (int64_t)rel * 588, AudioBuf, 588);
      int i;
      if (frames_read < 0 || frames_read > 588)
      {
         if (frames_read < 0)
            report_read_error(self, lba);
         frames_read = 0;
      }
      if (frames_read < 588)
         memset((uint8_t *)AudioBuf + frames_read * 2 * sizeof(int16_t), 0, (588 - frames_read) * 2 * sizeof(int16_t));
      for (i = 0; i < 588 * 2; i++)
         MDFN_en16lsb(buf + i * 2, AudioBuf[i]);
      return true;
   }

   {
      int exc = self->hv.exc_count ? find_exception(self, lba) : -1;
      uint64_t at = (uint64_t)(ct->data_at + rel) * (uint64_t)self->hv.sector_size;
      uint32_t size = self->hv.sector_size;
      uint8_t *to = size == 2352 ? buf : buf + 16;
      if (exc >= 0)
      {
         memcpy(buf, self->exceptions + (size_t)exc * 2352, 2352);
         return true;
      }
      /* a failed read is tried once more on the pack reopened */
      if (!read_data(self, at, to, size) && !(reopen_data(self) && read_data(self, at, to, size)))
      {
         report_read_error(self, lba);
         memset(buf, 0, 2352);
         return false;
      }
      if (size == 2048)
         encode_mode1_sector(lba + 150, buf);
      return true;
   }
}

static bool CDAccess_Hive_Read_Raw_Sector(CDAccess *cda, uint8_t *buf, int32_t lba)
{
   CDAccess_Hive *self = (CDAccess_Hive *)cda;
   uint8_t SimuQ[0xC];
   int32_t track;
   HIVE_TRACK *ct;

   if (lba >= self->total_sectors)
   {
      /* Mode 1 whether the last track is audio or Mode 1 data, as for a CHD. */
      synth_leadout_sector_lba(0x01, &self->toc, lba, buf);
      return true;
   }

   memset(buf + 2352, 0, 96);
   track = CDAccess_Hive_MakeSubPQ(self, lba, buf + 2352);
   subq_deinterleave(buf + 2352, SimuQ);

   ct = &self->Tracks[track];

   if (lba < (ct->LBA - ct->pregap_dv) || lba >= (ct->LBA + ct->sectors))
   {
      /* A gap the pack doesn't store: generated as CDAccess_CHD does. */
      int32_t pg_offset = lba - ct->LBA;
      HIVE_TRACK *et = ct;

      if (pg_offset < -150)
      {
         if ((self->Tracks[track].subq_control & SUBQ_CTRLF_DATA) && (self->FirstTrack < track) && !(self->Tracks[track - 1].subq_control & SUBQ_CTRLF_DATA))
            et = &self->Tracks[track - 1];
      }

      memset(buf, 0, 2352);
      if (!et->audio)
         encode_mode1_sector(lba + 150, buf);
   }
   else
      return read_stored(self, ct, buf, lba);

   return true;
}

static bool CDAccess_Hive_Fast_Read_Raw_PW_TSRE(CDAccess *cda, uint8_t *pwbuf, int32_t lba)
{
   CDAccess_Hive *self = (CDAccess_Hive *)cda;

   if (lba >= self->total_sectors)
   {
      subpw_synth_leadout_lba(&self->toc, lba, pwbuf);
      return true;
   }

   memset(pwbuf, 0, 96);
   CDAccess_Hive_MakeSubPQ(self, lba, pwbuf);
   return true;
}

static bool CDAccess_Hive_Read_TOC(CDAccess *cda, TOC *toc)
{
   CDAccess_Hive *self = (CDAccess_Hive *)cda;
   *toc = self->toc;
   return true;
}

static void CDAccess_Hive_destroy(CDAccess *cda)
{
   CDAccess_Hive *self = (CDAccess_Hive *)cda;
   int i;
   if (!self)
      return;
   for (i = 1; i <= self->NumTracks; i++)
   {
      if (self->Tracks[i].reader)
         AR_Close(self->Tracks[i].reader);
      cdstream_close(&self->Tracks[i].stream);
   }
   if (self->file)
      filestream_close(self->file);
   if (self->dctx)
      ZSTD_freeDCtx(self->dctx);
   free(self->frame_at);
   free(self->data_at);
   free(self->packed);
   free(self->frame);
   free(self->exceptions);
   beehive_close(&self->hv);
   free(self);
}

CDAccess *CDAccess_Hive_New(const char *path, bool image_memcache)
{
   CDAccess_Hive *self = (CDAccess_Hive *)calloc(1, sizeof(*self));
   (void)image_memcache;
   if (!self)
      return NULL;

   self->base.Read_Raw_Sector       = CDAccess_Hive_Read_Raw_Sector;
   self->base.Fast_Read_Raw_PW_TSRE = CDAccess_Hive_Fast_Read_Raw_PW_TSRE;
   self->base.Read_TOC              = CDAccess_Hive_Read_TOC;
   self->base.destroy               = CDAccess_Hive_destroy;

   if (!CDAccess_Hive_Load(self, path))
   {
      CDAccess_Hive_destroy(&self->base);
      return NULL;
   }
   return &self->base;
}
