- Dreamroq by Mike Melanson (mike -at- multimedia.cx)
- R2 update by Josh Pearson (ph3nom.dcmc@gmail.com)
- Library version by lerabot

## Introduction
Dreamroq is a RoQ playback library designed for the Sega Dreamcast video
game console. The original version can be found here: https://github.com/multimediamike/dreamroq

RoQ is a relatively simple video file format developed for video-heavy
CD-ROM games. Read more about the format here: http://wiki.multimedia.cx/index.php?title=RoQ

The Dreamroq library includes a player component that is designed to run
under the KallistiOS (KOS) open source operating system. Read more about
KOS at: http://gamedev.allusion.net/softprj/kos/

The library also includes sample testing utilities that can be built
and executed on PC/Unix systems (see "Testing on PC" below). These
are useful for debugging and validation without Dreamcast hardware.

RoQ sample files can be found at: http://samples.mplayerhq.hu/game-formats/idroq/

RoQ files can also be created using the Switchblade encoder: http://icculus.org/~riot/

A version of Switchblade is also included in FFmpeg and many derivative
programs: http://ffmpeg.org/


## License
Dreamroq is meant to be license-compatible with the rest of the KallistiOS
operating system, which is a BSD-style open source license. You can read
the specific text in LICENSE.KOS.


## Building the library
You can clone this repository anywhere; the build only requires a working
KallistiOS installation (`$(KOS_BASE)`).

Then, inside the libdreamroq folder, simply type
`make`

To install the library into your KOS sysroot (like `sh4zam`), type
`make install`

This symlinks `build/libdreamroq.a` to
`$(KOS_SYSROOT)/lib/libdreamroq.a` and the `include/` folder to
`$(KOS_SYSROOT)/include/dreamroq/`, so `dreamroqlib.h` is found as
`<dreamroq/dreamroqlib.h>` with no extra include/library paths. On older
KallistiOS versions without a sysroot (`KOS_SYSROOT` unset, pre-2.2.3), it
falls back to the equivalent `$(KOS_PORTS)/lib/` and
`$(KOS_PORTS)/include/dreamroq/` locations. Use `make uninstall` to remove
the links (do this before deleting or moving this tree, as the links point
back into it), `make reinstall` to redo the install, or override the
destination with `PREFIX` (defaults to `$(KOS_SYSROOT)`, or `$(KOS_PORTS)`
on older KOS).

You'll be able to include and link the library using
 `#include <dreamroq/dreamroqlib.h>` and `-ldreamroq`

There is a very simple exemple in the samples folder.

## Testing on PC (host build)

The decoder core is portable C; the Dreamcast player
(`src/dreamroq-player.c`, PVR/AICA/Maple) and the PC player
(`src/dreamroq-sdl.c`, SDL2 window + queued SDL audio) provide the same
default callbacks, so the same application code runs on both. The
cleanup hooks the core calls at the end of `roq_play` are weak
references: they are no-ops when no default player is linked, which
is what lets host tools and custom-callback applications link the
core alone.

With a normal C compiler (and SDL2 development files for the player
and the host library):

```
make -f Makefile.host            # build-host/roqtest, sdlplayer, libdreamroq.a (core only)
make -f Makefile.host test       # decode checks on the bundled .roq files
make -f Makefile.host asan       # same under ASan/UBSan (leak + malformed inputs)
```

- `build-host/roqtest` (`samples/unix/roqtest.c`) needs only libc: it
  decodes a file and prints frame/audio statistics, and can dump
  frames as PPM images (`--ppm DIR`) and decoded audio as WAV
  (`--wav FILE`). Its exit code is the `roq_play` return code.
- `build-host/sdlplayer` (`samples/sdl/main.c`) plays a file in an SDL
  window. ESC/Q or closing the window quits. The RoQ container has no
  reliable frame-rate field, so pacing is configurable: `--fps RATE`
  or the `DREAMROQ_FPS` environment variable (default 25; use 14 for
  cinematics encoded at 14 fps). Audio is 16-bit PCM at 22050 Hz,
  matching the encoder convention below.
- Applications with their own callbacks (for example an engine that
  renders to its own texture and submits audio to its own mixer) can
  link the core-only `build-host/libdreamroq.a` on PC and `-ldreamroq`
  on Dreamcast against the same core, or install it with
  `make -f Makefile.host install` (default prefix `/usr/local`:
  `lib/libdreamroq.a` + `include/dreamroq/*.h`, same layout as the
  Dreamcast sysroot install). Note the audio callback's size
  argument is a byte count. One decoder implementation serves both
  platforms; there is no need to maintain a second copy of the RoQ
  unpacking code per platform.
- Engines with their own main loop can also drive the core through
  the streaming (pull) API — `roq_player_open` /
  `roq_player_read_frame` / `roq_player_close` — instead of the
  blocking `roq_play`. `roqtest --pull` exercises it (its output must
  match the default push mode byte for byte).

## Encoding video using FFMPEG
You can encode your video using this handy ffmpeg command

`ffmpeg -i input_video.mp4 -ar 22050 output_video.roq`

The -ar argument is recommended if you're planning to have sound in your video.

Additional options :
* -s : Size
* -b:v : Video Bitrate
* -b:a : Audio Bitrate
* -vf scale=640:436,pad=640:448:0:6

## Bugs, Issues, and Future Development
: Notes by lerabot:

While the sound does work there are some dropouts here and there.

:R2 Release by PH3NOM:

I have updated the dreamroq library to support decoding of DPCM
audio samples encoded in the RoQ stream.

The K:OS Dreamcast player has been updated to support streaming
of the decoded samples, directly using the Dreamcast's AICA
audio hardware, running in a seperate thread.

Furthermore, a frame-rate timer has been implemented, so the video
should be played back at correct speed.  Also, the allocated PVR
memory is now freed on exit of the player.
