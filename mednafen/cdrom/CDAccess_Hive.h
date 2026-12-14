/* Beehive support for Beetle PCE Fast. Copyright (c) 2026 Sean B. Moore.
   Released under the same licence as Beetle PCE Fast (see COPYING). */
/* CDAccess_Hive.h -- Beehive (.hive) PC Engine CD packs. See CDAccess_Hive.c. */
#ifndef __MDFN_CDACCESS_HIVE_H
#define __MDFN_CDACCESS_HIVE_H

#include "CDAccess.h"

#ifdef __cplusplus
extern "C" {
#endif

CDAccess *CDAccess_Hive_New(const char *path, bool image_memcache);

#ifdef __cplusplus
}
#endif

#endif
