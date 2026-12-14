/* Beehive support for Beetle PCE Fast. Copyright (c) 2026 Sean B. Moore.
   Released under the same licence as Beetle PCE Fast (see COPYING). */
/* Beetle PCE Fast - Beehive (.hive) pack tests.
 *
 * Links the core's own CD-layer objects and opens the fake discs in
 * tests/beehive/fixtures (no real game; see README.md there) through the same
 * code the core uses:
 *
 *  - the manifest reader gets the disc's layout right (stored pregaps, two
 *    data tracks, the exception sector);
 *  - the pack and the CHD it was made from give the same table of contents and
 *    the same sectors with the same sub-channel, from the first pregap to past
 *    the lead-out: data and gaps byte for byte, audio closely (it is Ogg Vorbis);
 *  - packs for other consoles are refused with a message naming their core;
 *  - a pack that can't be read gives a read error and a message, not a blank
 *    sector, and a pack replaced on disk after loading is read again.
 *
 * No BIOS is needed: nothing here boots a game.
 *
 * Build and run: make -C tests/beehive check
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#define HIVECMP_NO_MAIN
#include "hivecmp.c"

#include "mednafen/cdrom/beehive.h"

retro_log_printf_t log_cb;

static int failures;
static char last_message[256];   /* the last on-screen message, and how many */
static int messages;
static char fixtures[1024];

#define CHECK(cond) do { if (!(cond)) { printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static const char *fixture(const char *name)
{
   static char path[4][1100];
   static int next;
   char *p = path[next++ & 3];
   sprintf(p, "%s/%s", fixtures, name);
   return p;
}

static void reads_the_layout(void)
{
   struct beehive hv;
   char err[256];
   int r = beehive_open(&hv, fixture("test-pcecd.hive"), err, sizeof(err));
   printf("reads the layout\n");
   CHECK(r == BEEHIVE_OK);
   if (r != BEEHIVE_OK)
   {
      printf("  %s\n", err);
      return;
   }
   CHECK(hv.tracks == 5);
   CHECK(hv.toc[0].audio && hv.toc[0].start == 0 && hv.toc[0].end == 75);
   CHECK(!hv.toc[1].audio && hv.toc[1].start == 300 && hv.toc[1].pregap == 0 && hv.toc[1].data_at == 0);
   /* track 3's stored pregap holds sound, so the pack keeps it */
   CHECK(hv.toc[2].audio && hv.toc[2].start == 490 && hv.toc[2].pregap == 150 && hv.toc[2].entry >= 0);
   CHECK(!hv.toc[3].audio && hv.toc[3].start == 760 && hv.toc[3].data_at == 40);
   CHECK(hv.disc_end == 978);
   CHECK(hv.sector_size == 2048 && hv.data_sectors == 70);
   /* the all-zero last sector of track 4 can't be rebuilt from its user data */
   CHECK(hv.exc_count == 1 && hv.exc_lba[0] == 789);
   beehive_close(&hv);
}

static void same_disc_as_the_chd(void)
{
   double snr = 0;
   int bad;
   printf("same disc as the CHD\n  ");
   bad = hivecmp(fixture("test-pcecd.chd"), fixture("test-pcecd.hive"), 0, &snr);
   CHECK(bad == 0);
   /* pure tones at Handheld quality come back far better than this */
   CHECK(snr > 25);
}

static void refuses_other_consoles(void)
{
   struct beehive hv;
   char err[256];
   CDAccess *cd;
   int r = beehive_open(&hv, fixture("test-segacd.hive"), err, sizeof(err));
   printf("refuses other consoles' packs\n");
   CHECK(r == BEEHIVE_BROKEN);
   CHECK(strstr(err, "Genesis Plus GX Beehive") != NULL);
   cd = CDAccess_Open(fixture("test-segacd.hive"), false);
   CHECK(cd == NULL);
   if (cd)
      cd->destroy(cd);
}

static void refuses_what_isnt_a_pack(void)
{
   struct beehive hv;
   char err[256];
   printf("refuses a file that isn't a pack\n");
   CHECK(beehive_open(&hv, fixture("test-pcecd.chd"), err, sizeof(err)) == BEEHIVE_NOT_A_HIVE);
   CHECK(beehive_open(&hv, fixture("missing.hive"), err, sizeof(err)) == BEEHIVE_NOT_A_HIVE);
   CHECK(beehive_is_hive_name("Game.HIVE") && !beehive_is_hive_name("Game.chd") && !beehive_is_hive_name("hive"));
}

/* Copies the test pack to `to`; when `damage`, its data stream's first frame
 * header is overwritten, so no sector of the first data track decodes. */
static bool copy_pack(const char *to, bool damage)
{
   static uint8_t bytes[1 << 20];
   struct beehive hv;
   char err[256];
   size_t n;
   FILE *f = fopen(fixture("test-pcecd.hive"), "rb");
   if (!f)
      return false;
   n = fread(bytes, 1, sizeof(bytes), f);
   fclose(f);
   if (damage)
   {
      if (beehive_open(&hv, fixture("test-pcecd.hive"), err, sizeof(err)) != BEEHIVE_OK)
         return false;
      memset(bytes + hv.entries[hv.data_entry].offset, 0xEE, 4);
      beehive_close(&hv);
   }
   f = fopen(to, "wb");
   if (!f)
      return false;
   if (fwrite(bytes, 1, n, f) != n)
      n = 0;
   return fclose(f) == 0 && n > 0;
}

static bool is_sync(const uint8_t *s)
{
   static const uint8_t sync[12] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
   return memcmp(s, sync, 12) == 0;
}

static void a_damaged_pack_gives_a_read_error(void)
{
   static uint8_t sector[2352 + 96];
   const char *path = "damaged-test.hive";
   CDAccess *cd;
   printf("a damaged pack gives a read error, not a blank sector\n");
   CHECK(copy_pack(path, true));
   cd = CDAccess_Open(path, false);
   CHECK(cd != NULL);
   if (cd)
   {
      messages = 0;
      /* sector 1 of track 2, the one the System Card checks */
      CHECK(!cd->Read_Raw_Sector(cd, sector, 301));
      CHECK(!is_sync(sector));
      CHECK(messages == 1 && strstr(last_message, "may be damaged") != NULL);
      /* said once, not for every sector */
      CHECK(!cd->Read_Raw_Sector(cd, sector, 302));
      CHECK(messages == 1);
      /* the audio and the exception sector don't come from the data stream */
      CHECK(cd->Read_Raw_Sector(cd, sector, 10));
      CHECK(cd->Read_Raw_Sector(cd, sector, 789));
      cd->destroy(cd);
   }
   remove(path);
}

static void a_pack_copied_again_is_read_again(void)
{
   static uint8_t sector[2352 + 96], want[2352 + 96];
   const char *path = "replaced-test.hive", *fresh = "replaced-test.hive.new";
   CDAccess *cd, *good;
   printf("a pack replaced on disk after loading is read again\n");
   CHECK(copy_pack(path, true));
   cd = CDAccess_Open(path, false);
   good = CDAccess_Open(fixture("test-pcecd.hive"), false);
   CHECK(cd != NULL && good != NULL);
   if (cd && good)
   {
      /* a new file in its place, as when a copy is made again */
      CHECK(copy_pack(fresh, false));
      remove(path);
      CHECK(rename(fresh, path) == 0);
      messages = 0;
      CHECK(cd->Read_Raw_Sector(cd, sector, 301));
      CHECK(good->Read_Raw_Sector(good, want, 301));
      CHECK(is_sync(sector) && memcmp(sector, want, sizeof(want)) == 0);
      CHECK(messages == 0);
   }
   if (cd)
      cd->destroy(cd);
   if (good)
      good->destroy(good);
   remove(path);
}

int main(int argc, char **argv)
{
   log_cb = quiet_log;
   if (argc < 2 || strlen(argv[1]) > 1000)
   {
      fprintf(stderr, "usage: beehive_test fixtures-dir\n");
      return 2;
   }
   strcpy(fixtures, argv[1]);
   reads_the_layout();
   same_disc_as_the_chd();
   refuses_other_consoles();
   refuses_what_isnt_a_pack();
   a_damaged_pack_gives_a_read_error();
   a_pack_copied_again_is_read_again();
   printf(failures ? "%d check(s) failed\n" : "all checks passed\n", failures);
   return failures ? 1 : 0;
}

void MDFN_DispMessage(const char *format, ...)
{
   va_list ap;
   va_start(ap, format);
   vsnprintf(last_message, sizeof(last_message), format, ap);
   va_end(ap);
   messages++;
}
