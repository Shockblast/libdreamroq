#!/usr/bin/env python3
"""Generate malformed .roq regression inputs for roqtest.

Usage: make_repro_files.py <output-dir>

Files written:
  trunc.roq     signature only (EOF before any INFO chunk)
  bigchunk.roq  valid INFO, then a chunk header claiming 70000 bytes
  badfcc.roq    valid INFO+codebook, VQ whose first FCC motion vector
                points far outside the previous frame
  bigaudio.roq  valid INFO, then a 40000-byte stereo sound chunk
                (decoded output would exceed the fixed PCM buffer)

Expected roqtest results (see `make -f Makefile.host test`):
  trunc.roq     rc=ROQ_FILE_READ_FAILURE(2)
  bigchunk.roq  rc=ROQ_CHUNK_TOO_LARGE(3), no leaked allocations
  badfcc.roq    rc=ROQ_BAD_VQ_STREAM(7), no out-of-bounds read
  bigaudio.roq  rc=ROQ_CHUNK_TOO_LARGE(3), no buffer overflow
"""

import os
import struct
import sys


def chunk(chunk_id, payload, arg=0):
    return struct.pack("<H", chunk_id) + struct.pack("<I", len(payload)) + \
        struct.pack("<H", arg) + payload


def main():
    outdir = sys.argv[1] if len(sys.argv) > 1 else "build-host/repro"
    os.makedirs(outdir, exist_ok=True)

    signature = struct.pack("<H", 0x1084) + struct.pack("<I", 0xFFFFFFFF) + \
        struct.pack("<H", 0)
    info = chunk(0x1001, struct.pack("<HHI", 32, 32, 0) + b"\0\0")

    # Signature only: playback ends before INFO ever allocates frames.
    open(os.path.join(outdir, "trunc.roq"), "wb").write(signature)

    # INFO (allocates frames), then an oversized chunk header.
    big = signature + info + struct.pack("<H", 0x1011) + \
        struct.pack("<I", 70000) + struct.pack("<H", 0) + b"\0" * 64
    open(os.path.join(outdir, "bigchunk.roq"), "wb").write(big)

    # One-entry 2x2 codebook (6 bytes, no 4x4 vectors), then a VQ chunk
    # whose first 8x8 block is FCC with motion byte 0xFF: vector
    # (-7,-7) from the very first block, outside the 32x32 frame.
    codebook = chunk(0x1002, bytes([128] * 6), arg=(1 << 8) | 0)
    vq = chunk(0x1011, bytes([0x00, 0x40, 0xFF]), arg=0)
    open(os.path.join(outdir, "badfcc.roq"), "wb").write(signature + info + codebook + vq)

    # Sound chunk larger than half the PCM buffer.
    audio = chunk(0x1021, bytes([128] * 40000), arg=0)
    open(os.path.join(outdir, "bigaudio.roq"), "wb").write(signature + info + audio)

    print("wrote repro files to", outdir)


if __name__ == "__main__":
    main()
