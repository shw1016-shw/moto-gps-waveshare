#!/usr/bin/env python3
"""Extract traffic-light nodes from an OSM PBF into a compact WGS84 JSON file.

The gateway keeps this file inside its deployment bundle and converts every
point to GCJ-02 at load time (reusing coordinates.js), so no live Overpass
lookup is needed. Output is a flat, deduplicated array of [lon, lat] pairs.

Usage:
  python extract_zhejiang_lights.py <input.osm.pbf> <output.json>
"""
import json
import sys
from pathlib import Path

import osmium


LIGHT_HIGHWAY_VALUES = {"traffic_light", "traffic_signals"}


class TrafficLightHandler(osmium.SimpleHandler):
    def __init__(self):
        super().__init__()
        self.lights = []

    def node(self, node):
        highway_value = node.tags.get("highway")
        if highway_value not in LIGHT_HIGHWAY_VALUES:
            return
        location = node.location
        if location.valid():
            self.lights.append((round(location.lon, 6), round(location.lat, 6)))


def main():
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        sys.exit(2)

    source = Path(sys.argv[1])
    destination = Path(sys.argv[2])
    if not source.is_file():
        print(f"input PBF not found: {source}", file=sys.stderr)
        sys.exit(2)

    handler = TrafficLightHandler()
    handler.apply_file(str(source), locations=True)

    # Deduplicate identical coordinates, then sort for deterministic output.
    unique = sorted(set(handler.lights))
    payload = {
        "version": 1,
        "region": "zhejiang",
        "count": len(unique),
        "lights_wgs84": [[lon, lat] for lon, lat in unique],
    }
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(
        json.dumps(payload, separators=(",", ":"), ensure_ascii=False),
        encoding="utf-8",
    )
    print(
        f"wrote {len(unique)} traffic-light nodes to {destination} "
        f"({destination.stat().st_size:,} bytes)"
    )


if __name__ == "__main__":
    main()
