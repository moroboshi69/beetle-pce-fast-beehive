# Beehive (.hive) tests. "make check" builds the core, links its CD-layer
# objects into beehive_test, and runs it on fixtures/.
#
# Anything after "make check" is passed to the core's build too, e.g.
#   make -C tests/beehive check SYSTEM_ZLIB=1        (macOS: the bundled zlib
#                                                    doesn't build on new SDKs)
#   make -C tests/beehive all platform=win CC=x86_64-w64-mingw32-gcc

ROOT := ../..

ifeq ($(OS),Windows_NT)
   EXE := .exe
else ifneq ($(findstring mingw,$(CC)),)
   EXE := .exe
endif

CFLAGS_TEST := -O2 -Wall -Wdeclaration-after-statement -I. -I$(ROOT) -I$(ROOT)/mednafen \
	-I$(ROOT)/mednafen/include -I$(ROOT)/libretro-common/include
LIBS := -lm
ifeq ($(SYSTEM_ZLIB),1)
   LIBS += -lz
else
   ZLIB_OBJECTS = $(ROOT)/deps/zlib-1.2.11/*.o
endif

# Found after the core is built (see "objects" below).
OBJECTS = $(wildcard $(ROOT)/mednafen/cdrom/*.o $(ROOT)/mednafen/cdstream.o $(ROOT)/mednafen/general.o \
	$(ROOT)/mednafen/mednafen-endian.o $(ROOT)/mednafen/tremor/*.o \
	$(ROOT)/deps/lzma-19.00/src/*.o $(ROOT)/deps/libchdr/src/*.o $(ROOT)/deps/zstd/lib/*/*.o \
	$(ZLIB_OBJECTS) \
	$(ROOT)/libretro-common/streams/*.o $(ROOT)/libretro-common/vfs/vfs_implementation.o \
	$(ROOT)/libretro-common/file/*.o $(ROOT)/libretro-common/string/*.o \
	$(ROOT)/libretro-common/compat/*.o $(ROOT)/libretro-common/encodings/*.o \
	$(ROOT)/libretro-common/time/*.o $(ROOT)/libretro-common/lists/*.o \
	$(ROOT)/libretro-common/memmap/*.o \
	$(ROOT)/libretro-common/cdrom/*.o $(ROOT)/libretro-common/vfs/vfs_implementation_cdrom.o)
# (the last two exist where the core is built with physical CD support,
# HAVE_CDROM: Linux and Windows)

all:
	$(MAKE) -C $(ROOT) $(MAKEOVERRIDES)
	$(MAKE) objects

objects: beehive_test$(EXE)

beehive_test$(EXE): beehive_test.c hivecmp.c $(OBJECTS)
	$(CC) -o $@ beehive_test.c $(CFLAGS_TEST) $(OBJECTS) $(LIBS)

hivecmp$(EXE): hivecmp.c $(OBJECTS)
	$(CC) -o $@ hivecmp.c $(CFLAGS_TEST) $(OBJECTS) $(LIBS)

check: all
	./beehive_test$(EXE) fixtures

clean:
	rm -f beehive_test beehive_test.exe hivecmp hivecmp.exe

.PHONY: all objects check clean
