#!/usr/bin/env python3
"""Inspect owned APKs offline, using the Ubuntu toolchain and no Python packages.

Keep output under private/ or artifacts/. Static strings are candidates, not a
record of APIs actually called. No APK contents are copied into public docs.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import zipfile


def command(argv):
    result = subprocess.run(argv, capture_output=True, text=True, timeout=90)
    return {"exit_code": result.returncode, "stdout": result.stdout, "stderr": result.stderr}


def sha256_file(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apk", nargs="+", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--aapt2", type=Path)
    parser.add_argument("--readelf", type=Path)
    args = parser.parse_args()
    sdk = Path(os.environ.get("ANDROID_HOME", "/mnt/termux-home/code/toolchains/android-sdk"))
    aapt2 = args.aapt2 or sdk / "build-tools/37.0.0/aapt2"
    llvm = Path(os.environ.get("NDK_LLVM_HOME", str(sdk / "ndk/30.0.16248370/toolchains/llvm/prebuilt/linux-aarch64")))
    readelf = args.readelf or llvm / "bin/llvm-readelf"
    for tool in (aapt2, readelf):
        if not tool.is_file():
            parser.error(f"missing tool: {tool}; run this in the Ubuntu chroot")
    args.output.mkdir(parents=True, exist_ok=True)
    reports = []
    for apk in args.apk:
        report = {"apk": apk.name, "bytes": apk.stat().st_size, "sha256": sha256_file(apk)}
        badging = command([str(aapt2), "dump", "badging", str(apk)])
        manifest = command([str(aapt2), "dump", "xmltree", str(apk), "--file", "AndroidManifest.xml"])
        report["badging"] = badging
        report["manifest_exit_code"] = manifest["exit_code"]
        (args.output / f"{apk.stem}-manifest.txt").write_text(manifest["stdout"] + manifest["stderr"])
        libraries = []
        with zipfile.ZipFile(apk) as archive, tempfile.TemporaryDirectory(prefix="pocketxr-apk-") as temporary:
            report["abis"] = sorted({info.filename.split("/")[1] for info in archive.infolist()
                                     if info.filename.startswith("lib/") and len(info.filename.split("/")) >= 3})
            report["dex_files"] = [info.filename for info in archive.infolist()
                                   if re.fullmatch(r"classes\d*\.dex", info.filename)]
            report["openxr_asset_names"] = [info.filename for info in archive.infolist()
                                           if "openxr" in info.filename.lower()]
            for index, info in enumerate(archive.infolist()):
                if not info.filename.endswith(".so"):
                    continue
                data = archive.read(info)
                library = {"path": info.filename, "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
                library["elf"] = data.startswith(b"\x7fELF")
                library["openxr_extension_string_candidates"] = sorted(
                    {match.decode("ascii") for match in re.findall(rb"XR_[A-Za-z0-9_]{3,100}", data)})
                if library["elf"] and len(data) >= 20:
                    endian = "<" if data[5] == 1 else ">"
                    library["elf_class"] = data[4]
                    library["elf_machine"] = struct.unpack_from(endian + "H", data, 18)[0]
                    # Do not extract archive paths: arbitrary ZIP entries cannot escape this directory.
                    path = Path(temporary) / f"library-{index}.so"
                    path.write_bytes(data)
                    dynamic = command([str(readelf), "--dynamic", "--wide", str(path)])
                    symbols = command([str(readelf), "--dyn-syms", "--wide", str(path)])
                    library["readelf_dynamic_exit_code"] = dynamic["exit_code"]
                    library["readelf_symbols_exit_code"] = symbols["exit_code"]
                    library["needed"] = re.findall(r"\(NEEDED\).*?\[(.*?)\]", dynamic["stdout"])
                    library["xr_platform_imports"] = sorted(
                        {line.split()[-1] for line in symbols["stdout"].splitlines()
                         if re.search(r"\bUND\b", line) and re.search(r"\b(?:xr[A-Z]|vrapi_|ovr_)", line)})
                libraries.append(library)
        report["native_libraries"] = libraries
        reports.append(report)
        print(f"{apk.name}: {report['bytes']} bytes; ABIs={report['abis']}; native libraries={len(libraries)}; SHA-256={report['sha256']}")
        if badging["exit_code"] or manifest["exit_code"]:
            raise RuntimeError(f"Manifest inspection failed for {apk}")
    (args.output / "apk-audit.json").write_text(json.dumps(reports, indent=2, ensure_ascii=False) + "\n")


if __name__ == "__main__":
    main()
