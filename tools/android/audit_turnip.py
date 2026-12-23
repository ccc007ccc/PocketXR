#!/usr/bin/env python3
"""Audit a Turnip ZIP before importing it into PocketXR."""
from __future__ import annotations

import argparse
import json
import struct
import sys
import zipfile


def audit(path: str) -> dict:
    with zipfile.ZipFile(path) as archive:
        names = set(archive.namelist())
        required = {"meta.json", "libvulkan_freedreno.so"}
        missing = sorted(required - names)
        if missing:
            raise ValueError(f"missing required entries: {', '.join(missing)}")
        meta = json.loads(archive.read("meta.json"))
        library = archive.read("libvulkan_freedreno.so")
    if len(library) < 20 or library[:4] != b"\x7fELF":
        raise ValueError("driver is not an ELF library")
    if library[4] != 2 or library[5] != 1:
        raise ValueError("driver is not a little-endian 64-bit ELF")
    machine = struct.unpack_from("<H", library, 18)[0]
    if machine != 0xB7:
        raise ValueError(f"driver ELF machine is 0x{machine:x}, expected AArch64")
    if meta.get("schemaVersion") != 1:
        raise ValueError("unsupported metadata schema")
    if meta.get("libraryName") != "libvulkan_freedreno.so":
        raise ValueError("metadata names a different library")
    return {
        "name": meta.get("name", ""),
        "driverVersion": meta.get("driverVersion", ""),
        "minApi": meta.get("minApi", 0),
        "libraryBytes": len(library),
        "entries": sorted(names),
        "elfMachine": "AArch64",
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("archive")
    args = parser.parse_args()
    try:
        print(json.dumps(audit(args.archive), ensure_ascii=False, indent=2))
    except (OSError, ValueError, zipfile.BadZipFile, json.JSONDecodeError) as error:
        print(f"audit failed: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
