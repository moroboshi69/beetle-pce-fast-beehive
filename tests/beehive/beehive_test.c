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
 *  - packs for other consoles are refused with a message naming their core.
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
   printf(failures ? "%d check(s) failed\n" : "all checks passed\n", failures);
   return failures ? 1 : 0;
}

void MDFN_DispMessage(const char *format, ...)
{
   (void)format;
}
