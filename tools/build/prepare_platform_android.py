#!/usr/bin/env python3
"""Select host-independent Platform SDK helpers from the pinned Venture source."""
from pathlib import Path
import argparse
import hashlib
import json
import re
import shutil
import struct
import zipfile


def function(source, declaration):
    matches = list(re.finditer(r'^' + re.escape(declaration) + r'\([\s\S]*?^\}\n', source, re.M))
    if len(matches) != 1:
        raise RuntimeError(f'Pinned Venture helper changed: {declaration}')
    return matches[0].group()


def stage_store_header(root, output):
    # Use the pinned Quest pagination code independently for the UI. Keep
    # Store::library and all ownership/download checks unchanged.
    header = Path('common/meta/store.h')
    source = (root / '.cache/deps/venture/src' / header).read_text()
    declaration = '  Snapshot library() const;'
    if source.count(declaration) != 1 or 'Snapshot headset_library(' not in source:
        raise RuntimeError('Pinned Venture library API changed')
    staged = source.replace(declaration, declaration +
                            '\n  Snapshot paged_library() const { return headset_library(); }')
    path = output / header
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists() or path.read_text() != staged:
        path.write_text(staged)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('apk', nargs='?', type=Path, help='Own APK, for the reversible phone test hash check')
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    source = root / '.cache/deps/venture/src/runtime/hle/ovrplatform'
    output = root / '.cache/stage/platform-src'
    output.mkdir(parents=True, exist_ok=True)
    java = root / '.cache/stage/platform-java/org/venture_emu/venture'
    java.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(root / '.cache/deps/venture/src/android_app/java/org/venture_emu/venture/Keys.java', java / 'Keys.java')
    stage_store_header(root, output)
    # Our Session can exist before Android hands the loader a Context. Let the
    # registered worker read the installed game's actual version at request time.
    session = (source / 'session.cpp').read_text()
    version = 'name == "ovr_Application_GetVersion" || '
    if session.count(version) != 1:
        raise RuntimeError('Pinned Venture local version dispatch changed')
    session = session.replace(version, '')
    path = output / 'session.cpp'
    if not path.exists() or path.read_text() != session:
        path.write_text(session)
    provider = (source / 'provider.cpp').read_text()
    http = (source / 'http.cpp').read_text(encoding='utf-8-sig')
    text = ('// Generated from the pinned Venture source; no HTTP transport is instantiated.\n'
            '#include <algorithm>\n#include <charconv>\n#include <nlohmann/json.hpp>\n'
            '#include "hle/ovrplatform/provider.h"\nnamespace venture::ovrplatform {\n')
    for name in ('Error failure', 'Error unsupported_operation', 'bool valid_id'):
        text += function(provider, name)
    text += 'namespace {\nusing Json = nlohmann::json;\n'
    for name in ('bool clean', 'bool graph_permission', 'bool graph_190'):
        text += function(http, name)
    text += '}\n'
    for name in ('bool valid_next_page_url', 'Error http_response_error'):
        text += function(http, name)
    text += '}\n'
    path = output / 'helpers.cpp'
    if not path.exists() or path.read_text() != text:
        path.write_text(text)
    if args.apk:
        with zipfile.ZipFile(args.apk) as apk:
            data = apk.read('lib/arm64-v8a/libovrplatformloader.so')
        if data[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<H', data, 18)[0] != 183:
            raise RuntimeError('The supplied Platform loader is not an AArch64 ELF library')
        with args.apk.open('rb') as source_apk:
            apk_hash = hashlib.file_digest(source_apk, 'sha256').hexdigest()
        (output / 'metadata.json').write_text(json.dumps({
            'original_library_sha256': hashlib.sha256(data).hexdigest(),
            'apk_sha256': apk_hash,
            'architecture': 'aarch64', 'account_provider': 'unavailable',
        }, indent=2) + '\n')


if __name__ == '__main__':
    main()
