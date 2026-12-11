# libdreamroq — Agent Instructions

## What this project is

`libdreamroq` is a RoQ video playback library for the Sega Dreamcast,
built on KallistiOS (KOS). It decodes RoQ (`.roq`) video and DPCM audio
and renders decoded frames through caller-supplied callbacks.

- Origin: Dreamroq by Mike Melanson; R2 audio update by Josh Pearson
  ("PH3NOM"); packaging as a library by lerabot.
- License: BSD-style, see `LICENSE.KOS`. Keep the existing attribution
  headers in source files when editing them.
- End users include the header as `#include <dreamroq/dreamroqlib.h>`
  and link with `-ldreamroq`.

This is a small, old, performance-sensitive C codebase (~1,900 lines).
Treat it as legacy embedded code: prefer minimal, targeted fixes over
refactors or wholesale reformatting.

## Repository layout

| Path | Purpose |
| --- | --- |
| `include/dreamroqlib.h` | Public API: `roq_play()`, callback typedefs, `ROQ_*` error codes, default KOS callbacks. |
| `src/dreamroqlib.c` | Core RoQ decoder / playback engine: chunk parsing, YUV→RGB565 codebook unpacking, vector-quantization (VQ) frame decode, DPCM audio decode. Depends only on stdio/stdlib/string. |
| `src/dreamroq-player.c` | Default KOS callbacks: PVR texture rendering (`roq_render_cb`), AICA audio streaming thread (`roq_audio_cb`, `snd_thd`), Maple controller quit check (`roq_quit_cb`, START button), and cleanup helpers (`roq_free_texture`, `roq_free_audio`, `free_variables`). Compiled **into** `libdreamroq.a`, not a standalone binary. |
| `src/libdcmc/timer.c`, `src/libdcmc/dc_timer.h` | Hardware timer + frame-rate regulation (`dc_get_time`, `frame_delay`). |
| `src/libdcmc/snddrv.c`, `src/libdcmc/snddrv.h` | AICA sound driver glue (from Dreamcast Media Center) between the PCM buffer and KOS SPU streaming. |
| `src/libdcmc/roq_audio.c` | Renamed copy of the old KOS `snd_stream.c` (`roq_snd_stream_*` symbols). See the namespace warning below. |
| `src/libdcmc/arm/aica_cmd_iface.h` | AICA command interface types, included by `roq_audio.c`. |
| `src/dreamroq-sdl.c`, `include/dreamroq-sdl.h` | PC/SDL2 backend with the same default callback names as the DC player; host builds only, not compiled into the Dreamcast library. |
| `samples/basic/` | Minimal Dreamcast sample program (`basic.c`) using the default callbacks and a romdisk-packaged `video.roq`. |
| `samples/sdl/` | Minimal PC sample player (`sdlplayer`) using the SDL backend. |
| `samples/unix/` | Dependency-free host test tool (`roqtest`: PPM/WAV dump + stats) and the malformed-input generator for regressions. |
| `Makefile.host` | PC build (no KOS needed): `make -f Makefile.host [test\|asan]`. Outputs go to `build-host/`. |
| `tests/fixtures/test.roq` | Host-test fixture `.roq` (512x256, no audio); not wired into any romdisk build. |

## Prerequisites

- A working KallistiOS installation. The root `Makefile` ends with
  `include $(KOS_BASE)/Makefile.rules` and uses `kos-cc` / `$(KOS_AR)`,
  so **nothing builds without `KOS_BASE` set** to a KOS checkout with
  the Dreamcast toolchain (`kos-cc`, `kos-ar`, `KOS_MAKE`, `KOS_LOADER`,
  `KOS_GENROMFS`, ...).
- There is no host/Unix build in this repo and no CI. Do not assume
  plain `gcc` can build it: `src/dreamroq-player.c` and `src/libdcmc/` use
  KOS/Dreamcast headers (`<dc/pvr.h>`, `<dc/maple.h>`, `<kos/thread.h>`,
  `<dc/sound/...>`, `<arch/timer.h>`, ...).
- If `KOS_BASE` is unset or `kos-cc` is not on `PATH`, say so explicitly
  instead of claiming a build succeeded. The `Makefile` aborts with a
  clear error when `KOS_BASE` is not set (source `environ.sh` first).

## Build, install, sample

Run from the repository root:

```sh
make              # build build/libdreamroq.a (objects under build/)
make install      # install into the KOS sysroot (sh4zam-style symlinks)
make uninstall    # remove the sysroot links again
make reinstall    # uninstall + install
make samples      # install, then build samples/basic (dreamroq_basic.elf)
make clean        # remove build/ and output.bin
```

- Install destination is the KOS sysroot, like `sh4zam`:
  `PREFIX` defaults to `$(KOS_SYSROOT)` (`$(KOS_BASE)/sysroot/$(KOS_ARCH)`
  on KOS >= 2.2.3, where `environ.sh` puts its `lib/` and `include/` on
  the compiler search paths). Older KOS has no sysroot, so `PREFIX`
  falls back to `$(KOS_PORTS)` there. Either way the archive lands at
  `$(PREFIX)/lib/libdreamroq.a` and headers at
  `$(PREFIX)/include/dreamroq/` — flat `lib/`, no arch subdirectory.
  Override with `PREFIX`, `INCLUDEDIR`, or `LIBDIR`.
- Install uses symlinks pointing back into this tree (archive →
  `build/libdreamroq.a`, `include/dreamroq` → `include/`), so rebuilds
  are picked up downstream without reinstalling. Run `make uninstall`
  before deleting or moving the tree, or the links dangle.
- `make samples` depends on `make install` and builds
  `samples/basic/dreamroq_basic.elf`. The sample Makefile packs
  `samples/basic/romdisk/` into `romdisk.img` and embeds it via
  `bin2o`, so the sample plays `/rd/video.roq` from the romdisk.
- `make -C samples/basic run` runs the ELF via `$(KOS_LOADER)`
  (emulator/hardware/network loader, machine-dependent).
- Encode test videos with FFmpeg, e.g.
  `ffmpeg -i input.mp4 -ar 22050 output.roq`. Width and height must be
  multiples of 16 (the decoder rejects other sizes with
  `ROQ_INVALID_PIC_SIZE`).

## Architecture and data flow

`roq_play(filename, loop, render_cb, audio_cb, quit_cb)` in
`src/dreamroqlib.c` is the entry point:

1. Verifies the RoQ signature chunk (`0x1084`, size `0xFFFFFFFF`).
2. Iterates chunks (8-byte header: id, size, arg — all little-endian):
   `RoQ_INFO` (`0x1001`), `RoQ_QUAD_CODEBOOK` (`0x1002`),
   `RoQ_QUAD_VQ` (`0x1011`), `RoQ_SOUND_MONO` (`0x1020`),
   `RoQ_SOUND_STEREO` (`0x1021`).
3. On `RoQ_INFO`, allocates two frame buffers sized by the next
   power-of-two stride/texture height; width/height must be in
   8..1024 and divisible by 16.
4. Decodes codebooks (YUV → RGB565) and VQ frames (motion
   compensation, 4x4/2x2 vector upsampling) into the alternating
   frame buffers, then calls `render_cb(frame, width, height, stride,
   texture_height)`.
5. Decodes DPCM audio inline (square lookup table) and calls
   `audio_cb(pcm_sample, pcm_samples, channels)`.
6. Polls `quit_cb()` each frame if non-NULL; any callback may be NULL.
7. On exit (any path) frees frame buffers and calls
   `roq_free_texture()`, `roq_free_audio()`, `free_variables()`
   before returning an `ROQ_*` status code (0 = `ROQ_SUCCESS`).

The default callbacks in `src/dreamroq-player.c` (used by the sample):

- `roq_render_cb`: uploads frames as non-twiddled RGB565 PVR textures
  (double-buffered), paces playback at a hardcoded 25 FPS via
  `frame_delay()` from `src/libdcmc/timer.c`.
- `roq_audio_cb`: lazily allocates a 1 MiB PCM ring buffer, starts the
  AICA driver at a hardcoded 22050 Hz, and spawns `snd_thd`, which
  copies PCM into `snddrv.pcm_buffer` under a mutex as the AICA
  driver requests buffers (`SNDDRV_STATUS_NEEDBUF`/`HAVEBUF`
  handshake in `src/libdcmc/snddrv.h`).

## Coding conventions (observed)

- Plain C99-ish code, K&R brace style, 4-space indent in most files
  (some legacy tabs/spaces mixes — match the surrounding file, do not
  reformat unrelated lines).
- Error handling uses the `ROQ_*` codes from `include/dreamroqlib.h`;
  callbacks return one of these codes and `roq_play` propagates the
  last failure as its own return value.
- Cleanup discipline matters: `roq_play` frees state on every exit
  path. The most recent fix (see git history) repaired heap corruption
  on early exit/OOM: state is zero-initialized before `fopen`, frame
  pointers are NULLed after freeing so the unconditional tail frees
  don't double-free. Preserve this pattern in any new early-return
  path — zero-init, then free-and-NULL.
- Input validation already present — do not weaken it: signature
  check, `MAX_BUF_SIZE` (64 KiB) chunk-size cap, codebook size check,
  VQ stream bounds (`GET_BYTE` macro) and full-consumption check,
  dimension/divisibility checks on `RoQ_INFO`.
- SH-4/Dreamcast constraints are real: the VQ decoder hand-unrolls
  16/32-bit copies for SH-4 alignment (see the FCC comment in
  `roq_unpack_vq`). Keep pixel copies alignment-safe; don't replace
  them with naive byte loops without a reason.
- Keep the public header/API stable: `include/dreamroqlib.h` has
  `extern "C"` guards and is included by C++ consumers. Renaming
  functions, callbacks, or error codes is a breaking change.

## Hard-won lessons — do not regress these

- **Symbol namespace collisions with modern KOS.** Git history shows
  repeated breakage from this vendored code clashing with KOS core
  symbols (e.g. `snd_stream_*`). The fixes prefix these symbols with
  `roq_` (`roq_snd_stream_*` in `src/libdcmc/roq_audio.c`/`snddrv.c`,
  local typedefs like `roq_snd_stream_hnd_t`). Never reintroduce
  generic KOS-sounding global names from `src/libdcmc/`; keep new helpers
  file-local (`static`) or `roq_`-prefixed.
- **Build with modern KOS**: standard `_t` types (`uint32_t`, ...),
  current controller/timer APIs. Don't revert to deprecated KOS APIs
  or implicit-int declarations to silence warnings.
- Objects and artifacts go under `build/`; `.gitignore` already covers
  `*.o`, `*.a`, `*.elf`, `*.img`, `build/`, `romdisk/`, `.vscode/`.
  The `dreamroq_basic.elf`/`romdisk.img` files that may sit in
  `samples/basic/` on disk are untracked build artifacts — never
  commit them.

## Known limitations (documented / visible in code)

- Audio has occasional dropouts (noted in `README.MD`).
- `roq_render_cb` overrides its computed quad geometry with hardcoded
  `512x270` extents, and frame rate (25 FPS) / audio rate (22050 Hz)
  are hardcoded — changing aspect handling or rates is a deliberate
  feature decision, not a cleanup.
- Loop restart relies on `fseek(f, 8, SEEK_SET)` rather than
  close/reopen, working around a KOS 1.2.0 EOF-flag bug (see comment
  in `roq_play`); the commented-out reopen code is intentional.
- Playback state is global/static (`roq_audio` in `src/dreamroqlib.c`,
  texture/PCM globals in `src/dreamroq-player.c`): concurrent or
  reentrant `roq_play` calls are not supported.
- `#ifdef FPSGRAPH` in `roq_play` is an empty stub — ignore it.
- The host/PC build exists now (`Makefile.host`, `samples/unix/roqtest.c`,
  `samples/sdl/`, `src/dreamroq-sdl.c`): it tests the portable core on a PC
  without KOS. The Dreamcast build remains the root `Makefile`.

## Testing / verification

Host tests exist (`make -f Makefile.host test` and `asan`; there is
no CI). Dreamcast verification means:

1. `make` succeeds with a real KOS toolchain (see Prerequisites — if
   unavailable, state that the build was not run).
2. `make samples` builds; run the sample on an emulator or Dreamcast
   hardware and confirm video + audio play at the right rate and quit
   with the START button.
3. For decoder changes, exercise edge cases: empty/truncated file,
   bad signature, oversized chunk, quit requested before the first
   `RoQ_INFO` chunk, and looped playback — these paths are exactly
   where the early-exit heap-corruption bug lived.
4. Use `tests/fixtures/test.roq` or `samples/basic/romdisk/video.roq` as
   smoke-test inputs; generate additional ones with the FFmpeg
   command above.

## Git conventions

- Short, imperative commit subjects (e.g.
  `roq_play: fix heap corruption on early exit and OOM`,
  `Build objects into a build/ directory`).
- Keep commits focused; separate build-system fixes from decoder
  fixes. Mention the KOS version/API issue when a change is a
  modern-KOS compatibility fix.
- Do not commit build output (see `.gitignore` list above).
