#!/usr/bin/env python3
"""Diagnose and repair corrupted blobs in the downloaded OSM PBF.

Reads the PBF blob-by-blob (4-byte length prefix + protobuf BlobHeader +
zlib Blob), finds the first unreadable blob, re-fetches a small window
around it from the server, patches the local file in place, and repeats
until every blob decompresses cleanly.
"""
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path

URL = "https://download.openstreetmap.fr/extracts/asia/china/zhejiang-latest.osm.pbf"
TOTAL = 99_817_696
WINDOW = 2 * 1024 * 1024
MAX_ROUNDS = 20

PBF = Path(__file__).resolve().parent / "data" / "zhejiang-latest.osm.pbf"


def _varint(buf, i):
    v = 0
    shift = 0
    while True:
        b = buf[i]
        i += 1
        v |= (b & 0x7F) << shift
        shift += 7
        if not b & 0x80:
            return v, i


def first_bad_blob(data):
    """Scan blobs; return (blob_file_offset, expected_datalen) of first failure."""
    pos = 0
    while pos + 4 <= len(data):
        n = struct.unpack(">I", data[pos:pos + 4])[0]
        if not 1 <= n <= 64 * 1024:
            return pos, None
        header = data[pos + 4:pos + 4 + n]
        datasize = None
        i = 0
        while i < len(header):
            key = header[i]
            i += 1
            fnum, wtype = key >> 3, key & 7
            if wtype == 0:
                _, i = _varint(header, i)
                if fnum == 3:
                    datasize = _  # placeholder, replaced below
            elif wtype == 2:
                l, i = _varint(header, i)
                i += l
            else:
                return pos, None
        if datasize is None:
            return pos, None
        blob_start = pos + 4 + n
        blob = data[blob_start:blob_start + datasize]
        if len(blob) != datasize:
            return blob_start, None
        try:
            i = 0
            zlib_data = None
            while i < len(blob):
                key = blob[i]
                i += 1
                fnum, wtype = key >> 3, key & 7
                if wtype == 0:
                    _, i = _varint(blob, i)
                elif wtype == 2:
                    l, i = _varint(blob, i)
                    if fnum == 3:
                        zlib_data = blob[i:i + l]
                    i += l
                else:
                    break
            if zlib_data is not None:
                zlib.decompress(zlib_data)
        except Exception:
            return blob_start, datasize
        pos = blob_start + datasize
    return None, None


def fetch_range(start, end):
    for _ in range(3):
        r = subprocess.run(
            ["curl", "-sS", "--noproxy", "*", "--max-time", "120",
             "-r", f"{start}-{end}", URL],
            capture_output=True, timeout=140,
        )
        if len(r.stdout) == end - start + 1:
            return r.stdout
        time.sleep(2)
    return None


def main():
    for round_num in range(1, MAX_ROUNDS + 1):
        data = PBF.read_bytes()
        bad_at, datalen = first_bad_blob(data)
        if bad_at is None:
            print(f"round {round_num}: all blobs OK")
            return 0
        # Patch a window around the bad blob so neighbouring damage is covered too.
        fix_start = max(0, bad_at - 65536)
        fix_end = min(TOTAL, bad_at + WINDOW) - 1
        remote = fetch_range(fix_start, fix_end)
        if remote is None:
            print(f"round {round_num}: fetch failed for {fix_start}-{fix_end}")
            return 1
        with PBF.open("r+b") as f:
            f.seek(fix_start)
            f.write(remote)
        print(f"round {round_num}: patched blob @ {bad_at:,} (window {fix_start:,}-{fix_end:,})")
    print("gave up after max rounds")
    return 1


if __name__ == "__main__":
    sys.exit(main())
