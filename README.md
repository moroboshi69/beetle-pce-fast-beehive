# Beetle PCE Fast Beehive

This fork of the Beetle PCE Fast libretro core also plays **Beehive packs** (`.hive`) of
PC Engine CD games, made with the [Beehive packager](https://github.com/moroboshi69/beehive)
(format: its `SPEC.md`, section 11). Everything else is stock Beetle PCE Fast.

- A pack holds a disc's data tracks, compressed with seekable zstd, and its CD audio as
  Ogg Vorbis, in one file: typically a fifth of the `.chd`. The core rebuilds every sector
  (header, EDC/ECC, sub-channel, pregaps) exactly as it reads them from the `.chd`, so games
  see the same disc.
- Load a `.hive` like any other game. It needs the same PC Engine CD BIOS as the `.chd`
  (`syscard3.pce` by default) in the system folder. Multi-disc games work with an `.m3u`
  list of packs.
- The core is named "Beetle PCE Fast Beehive" (`mednafen_pce_fast_beehive_libretro`), so it
  installs alongside the stock core.
- Builds for ARM64 Linux handhelds and Android come from CI (`.github/workflows/beehive.yml`).
- Tests: `make -C tests/beehive check` (on macOS add `SYSTEM_ZLIB=1`). No BIOS or real game
  needed; see `tests/beehive/beehive_test.c`. `make -C tests/beehive hivecmp` builds a tool
  that compares a `.chd` with its pack sector by sector.

Where the code is: `mednafen/cdrom/beehive.c` reads the pack's directory and manifest;
`mednafen/cdrom/CDAccess_Hive.c` is the disc (`CDAccess_Open` picks it for `.hive` files),
laid out the way `CDAccess_CHD.c` lays out a `.chd`; `cdstream_open_slice` in
`mednafen/cdstream.c` reads each audio track as a slice of the pack.

The Beehive support is by Sean B. Moore (2026) and, like the rest of the core, is under the
GNU General Public License version 2 (`COPYING`).

----

[![Build Status](https://travis-ci.org/libretro/beetle-pce-fast-libretro.svg?branch=master)](https://travis-ci.org/libretro/beetle-pce-fast-libretro)
[![Build status](https://ci.appveyor.com/api/projects/status/6hii7ljchwjp80la/branch/master?svg=true)](https://ci.appveyor.com/project/bparker06/beetle-pce-fast-libretro/branch/master)

# Beetle PC Engine Fast libretro

Beetle PC Engine Fast is a port/fork of Mednafen's PC Engine Fast "pce_fast" module to the libretro API. This libretro core contains CD-ROM<sup>2</sup> support but unlike Mednafen's PCE Fast module, lacks SuperGrafx support. SuperGrafx support is available in the [Beetle SuperGrafx core](https://github.com/libretro/beetle-supergrafx-libretro) or the [Beetle PC Engine "pce" core](https://github.com/libretro/beetle-pce-libretro).

## Building

This core can be built with `make`.

## Documentation

https://docs.libretro.com/library/beetle_pce_fast/

## Related Cores

Beetle PC Engine: https://github.com/libretro/beetle-pce-libretro

Beetle SuperGrafx: https://github.com/libretro/beetle-supergrafx-libretro
