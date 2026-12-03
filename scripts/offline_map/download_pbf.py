#!/usr/bin/env python3
"""Parallel segmented downloader for a large OSM PBF over a slow proxy.

Proxy bandwidth is ~20 KB/s per connection, so segments must stay well under
what a 300 s window can carry (~2 MB). Every segment resumes from its byte
offset after a timeout instead of restarting. Safe to re-run.
"""
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

import os

URL = os.environ.get(
    "PBF_URL", "https://download.openstreetmap.fr/extracts/asia/china/zhejiang-latest.osm.pbf"
)
TOTAL = int(os.environ.get("PBF_SIZE", "99817696"))
SEGMENTS = 48
MAX_ROUNDS = 12
CURL_TIMEOUT = 300
WORKERS = 12

DATA_DIR = Path(__file__).resolve().parent / "data"
OUT = DATA_DIR / "zhejiang-latest.osm.pbf"
SEG_DIR = DATA_DIR / "segments"


def segment_bounds(index):
    size = (TOTAL + SEGMENTS - 1) // SEGMENTS
    start = index * size
    end = min(start + size, TOTAL) - 1
    return start, end


def fetch_segment(index):
    start, end = segment_bounds(index)
    part = SEG_DIR / f"seg-{index:02d}.bin"
    tmp = SEG_DIR / f"seg-{index:02d}.tmp"
    expected = end - start + 1

    for _ in range(MAX_ROUNDS):
        existing = part.stat().st_size if part.exists() else 0
        if existing == expected:
            return index, True
        if existing > expected:
            part.unlink()  # corrupt — restart this segment
            continue
        req_start = start + existing
        try:
            subprocess.run(
                ["curl", "-sS", "--noproxy", "*",
                 "--max-time", str(CURL_TIMEOUT),
                 "-r", f"{req_start}-{end}", "-o", str(tmp), URL],
                check=False, capture_output=True, timeout=CURL_TIMEOUT + 15,
            )
        except subprocess.TimeoutExpired:
            pass
        if tmp.exists():
            data = tmp.read_bytes()
            if data:
                with part.open("ab") as sink:
                    sink.write(data)
            tmp.unlink()
    return index, part.exists() and part.stat().st_size == expected


def main():
    DATA_DIR.mkdir(parents=True, exist_ok=True)
    SEG_DIR.mkdir(parents=True, exist_ok=True)
    print(f"downloading {TOTAL:,} bytes in {SEGMENTS} segments ...", flush=True)

    failed = []
    with ThreadPoolExecutor(max_workers=WORKERS) as pool:
        futures = {pool.submit(fetch_segment, i): i for i in range(SEGMENTS)}
        done = 0
        for future in as_completed(futures):
            index, ok = future.result()
            done += 1
            if done % 8 == 0 or not ok:
                total = sum(p.stat().st_size for p in SEG_DIR.glob("seg-*.bin"))
                print(f"  {done}/{SEGMENTS} segments done, {total:,} bytes", flush=True)
            if not ok:
                failed.append(index)

    if failed:
        print(f"incomplete segments: {failed}", file=sys.stderr)
        sys.exit(1)

    with OUT.open("wb") as merged:
        for i in range(SEGMENTS):
            with (SEG_DIR / f"seg-{i:02d}.bin").open("rb") as src:
                while True:
                    chunk = src.read(1 << 20)
                    if not chunk:
                        break
                    merged.write(chunk)

    actual = OUT.stat().st_size
    print(f"merged -> {OUT} ({actual:,} bytes)", flush=True)
    if actual != TOTAL:
        print(f"size mismatch: expected {TOTAL:,}", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
