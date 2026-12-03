#!/usr/bin/env python3
"""Reproducibly package deploy-scf/ into the SCF deployment zip.

SCF expects package.json, scf_bootstrap, src/, data/, node_modules/ at the
archive root (no enclosing folder). The bundled light dataset lives at
data/lights-zhejiang.json and is loaded by src/route-lights.js.
"""
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "backend" / "deploy-scf"
OUTPUT = ROOT / "backend" / "moto-gps-gateway-scf.zip"

# Files/dirs to include at archive root.
INCLUDE = ["package.json", "scf_bootstrap", "src", "fixtures", "node_modules", "data"]


def main():
    if not (SOURCE / "data" / "lights-zhejiang.json").is_file():
        raise SystemExit("missing data/lights-zhejiang.json — run extract script first")

    added = 0
    with zipfile.ZipFile(OUTPUT, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for name in INCLUDE:
            path = SOURCE / name
            if not path.exists():
                print(f"skip missing: {name}")
                continue
            if path.is_file():
                zf.write(path, arcname=name)
                added += 1
            else:
                for file in sorted(path.rglob("*")):
                    if file.is_file():
                        arcname = file.relative_to(SOURCE).as_posix()
                        zf.write(file, arcname=arcname)
                        added += 1

    print(f"wrote {OUTPUT} ({OUTPUT.stat().st_size:,} bytes, {added} files)")


if __name__ == "__main__":
    main()
