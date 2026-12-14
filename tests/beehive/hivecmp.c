/* Beehive support for Beetle PCE Fast. Copyright (c) 2026 Sean B. Moore.
   Released under the same licence as Beetle PCE Fast (see COPYING). */
/* hivecmp: opens one PC Engine CD as a CD image (.chd) and as a Beehive pack
 * (.hive) through the core's CD layer, and compares what a game would see:
 * the table of contents, and every sector with its sub-channel from the first
 * pregap to past the lead-out. Data sectors, gaps and sub-channel must match
 * byte for byte. CD audio in a pack is lossy (Ogg Vorbis), so audio sectors
 * are compared by signal-to-noise ratio instead (or must match exactly with -x).
 *
 * Usage: hivecmp [-x] disc.chd disc.hive
 * Exit status 0 if everything matches.
 *
 * beehive_test.c includes this file with HIVECMP_NO_MAIN defined and calls
 * hivecmp() itself. */

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mednafen/cdrom/CDAccess.h"
#include "mednafen/mednafen-types.h"
#include "mednafen/git.h"

#ifndef HIVECMP_NO_MAIN
retro_log_printf_t log_cb;
#endif

static void quiet_log(enum retro_log_level level, const char *fmt, ...)
{
   va_list ap;
   if (level < RETRO_LOG_WARN)
      return;
   va_start(ap, fmt);
   vfprintf(stderr, fmt, ap);
   va_end(ap);
}

/* Compares the two discs; returns the number of differences (-1 if one
 * can't be opened) and, through snr, the audio's signal-to-noise ratio in dB
 * (1000 if identical). */
static int hivecmp(const char *chd, const char *hive, int exact_audio, double *snr)
{
   CDAccess *a, *b;
   TOC ta, tb;
   static uint8_t sa[2352 + 96], sb[2352 + 96];
   int32_t lba, end;
   int i, bad = 0;
   long data_sectors = 0, audio_sectors = 0, gap_sectors = 0;
   double signal = 0, noise = 0;

   a = CDAccess_Open(chd, false);
   b = CDAccess_Open(hive, false);
   if (!a || !b)
   {
      printf("can't open %s\n", !a ? chd : hive);
      if (a)
         a->destroy(a);
      if (b)
         b->destroy(b);
      return -1;
   }

   a->Read_TOC(a, &ta);
   b->Read_TOC(b, &tb);
   if (ta.first_track != tb.first_track || ta.last_track != tb.last_track)
   {
      printf("TOC: tracks %d-%d vs %d-%d\n", ta.first_track, ta.last_track, tb.first_track, tb.last_track);
      a->destroy(a);
      b->destroy(b);
      return 1;
   }
   for (i = 0; i <= 100; i++)
   {
      if (i > ta.last_track && i < 100)
         continue;
      if (ta.tracks[i].lba != tb.tracks[i].lba || ta.tracks[i].control != tb.tracks[i].control ||
          ta.tracks[i].adr != tb.tracks[i].adr || ta.tracks[i].valid != tb.tracks[i].valid)
      {
         printf("TOC track %d: lba %d control %d vs lba %d control %d\n", i, ta.tracks[i].lba,
               ta.tracks[i].control, tb.tracks[i].lba, tb.tracks[i].control);
         bad++;
      }
   }

   end = ta.tracks[100].lba + 300;
   for (lba = -150; lba < end; lba++)
   {
      int t, audio = 0, in_track = 0;
      memset(sa, 0, sizeof(sa));
      memset(sb, 0, sizeof(sb));
      a->Read_Raw_Sector(a, sa, lba);
      b->Read_Raw_Sector(b, sb, lba);
      if (memcmp(sa + 2352, sb + 2352, 96))
      {
         if (bad++ < 10)
            printf("sector %d: sub-channel differs\n", lba);
         continue;
      }
      /* Audio or data as the drive reports it: the control field of the
       * sector's own Q sub-channel (bit 6 of each P-W byte; control is the
       * high nibble of Q's first byte), so a track's pregap counts as its
       * track's kind. */
      {
         int q0 = 0;
         for (i = 0; i < 8; i++)
            q0 |= ((sa[2352 + i] >> 6) & 1) << (7 - i);
         audio = !(q0 & 0x40);
      }
      for (t = ta.first_track; t <= ta.last_track; t++)
      {
         int32_t next = t < ta.last_track ? ta.tracks[t + 1].lba : ta.tracks[100].lba;
         if (lba >= ta.tracks[t].lba && lba < next)
            in_track = 1;
      }
      if (audio && memcmp(sa, sb, 2352) && !exact_audio)
      {
         /* lossy: measure instead */
         for (i = 0; i < 1176; i++)
         {
            double x = (int16_t)(sa[2 * i] | (sa[2 * i + 1] << 8));
            double y = (int16_t)(sb[2 * i] | (sb[2 * i + 1] << 8));
            signal += x * x;
            noise += (x - y) * (x - y);
         }
         audio_sectors++;
         continue;
      }
      if (memcmp(sa, sb, 2352))
      {
         if (bad++ < 10)
            printf("sector %d (%s): contents differ\n", lba, audio ? "audio" : in_track ? "data" : "gap/lead-out");
         continue;
      }
      if (audio)
         audio_sectors++;
      else if (in_track)
         data_sectors++;
      else
         gap_sectors++;
   }
   *snr = noise > 0 ? 10 * log10(signal / noise) : 1000;
   printf("compared %d sectors: %ld data and %ld gap/lead-out identical, %ld audio",
         end + 150, data_sectors, gap_sectors, audio_sectors);
   if (noise > 0)
      printf(" at %.1f dB SNR", *snr);
   else
      printf(" identical");
   printf("; %d differences\n", bad);
   a->destroy(a);
   b->destroy(b);
   return bad;
}

#ifndef HIVECMP_NO_MAIN
int main(int argc, char **argv)
{
   int exact_audio = 0, arg = 1;
   double snr;

   log_cb = quiet_log;
   if (argc > 1 && !strcmp(argv[1], "-x"))
      exact_audio = 1, arg++;
   if (argc - arg != 2)
   {
      fprintf(stderr, "usage: hivecmp [-x] disc.chd disc.hive\n");
      return 2;
   }
   return hivecmp(argv[arg], argv[arg + 1], exact_audio, &snr) == 0 ? 0 : 1;
}

/* The CD layer reports some errors on screen through the frontend. */
void MDFN_DispMessage(const char *format, ...)
{
   va_list ap;
   va_start(ap, format);
   vfprintf(stderr, format, ap);
   va_end(ap);
   fputc('\n', stderr);
}
#endif
