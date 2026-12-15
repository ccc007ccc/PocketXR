#!/usr/bin/env python3
"""Preserve the phone AAudio ABI while observing the game's output PCM callbacks."""
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
from zipfile import ZipFile


def main():
    root = Path(__file__).resolve().parents[2]
    original = Path(os.environ.get('POCKETXR_AAUDIO', root / 'private/device/libaaudio.so'))
    if 'POCKETXR_AAUDIO' not in os.environ and not original.is_file():
        original = root / '.cache/audio-api-audit/libaaudio-system.so'
    game = root / 'private/quest/vrchat/base.apk'
    if not original.is_file() or not game.is_file():
        raise SystemExit('Missing device or game input. See docs/build.md (direct launch).')
    data = original.read_bytes()
    if data[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<H', data, 18)[0] != 183:
        raise RuntimeError('Expected the phone AArch64 AAudio library')
    readelf = Path(os.environ['NDK_LLVM_HOME']) / 'bin/llvm-readelf'
    listing = subprocess.check_output([str(readelf), '--dyn-syms', '--wide', str(original)], text=True)
    exports = set()
    for line in listing.splitlines():
        fields = line.split()
        if len(fields) >= 8 and fields[3:6] == ['FUNC', 'GLOBAL', 'DEFAULT'] and fields[6] != 'UND':
            name = fields[7].split('@')[0]
            if re.fullmatch(r'AAudio[A-Za-z0-9_]+', name):
                exports.add(name)
    custom = {'AAudio_createStreamBuilder', 'AAudioStreamBuilder_delete',
              'AAudioStreamBuilder_setDataCallback', 'AAudioStreamBuilder_openStream',
              'AAudioStream_close', 'AAudioStream_write', 'AAudioStreamBuilder_setDirection',
              'AAudioStream_requestStart', 'AAudioStream_requestStop', 'AAudioStream_requestPause',
              'AAudioStream_read', 'AAudioStream_getDirection', 'AAudioStream_getFramesRead'}
    if not custom <= exports:
        raise RuntimeError('The phone AAudio export set does not match the adapter')
    assembly = ['// Generated AArch64 forwarding trampolines.', '.text', '.hidden pocketxr_aaudio_resolve']
    forwarded = sorted(exports - custom)
    for index, name in enumerate(forwarded):
        assembly.append(f'''.p2align 2
.global {name}
.type {name}, %function
{name}:
.cfi_startproc
.inst 0xd503245f
adrp x17, .Lcache_{index}
add x17, x17, :lo12:.Lcache_{index}
ldar x16, [x17]
cbnz x16, .Lready_{index}
sub sp, sp, #208
.cfi_def_cfa_offset 208
stp x0, x1, [sp, #0]
stp x2, x3, [sp, #16]
stp x4, x5, [sp, #32]
stp x6, x7, [sp, #48]
stp x8, x30, [sp, #64]
.cfi_offset x30, -136
stp q0, q1, [sp, #80]
stp q2, q3, [sp, #112]
stp q4, q5, [sp, #144]
stp q6, q7, [sp, #176]
adrp x0, .Lname_{index}
add x0, x0, :lo12:.Lname_{index}
bl pocketxr_aaudio_resolve
mov x16, x0
adrp x17, .Lcache_{index}
add x17, x17, :lo12:.Lcache_{index}
stlr x16, [x17]
ldp q0, q1, [sp, #80]
ldp q2, q3, [sp, #112]
ldp q4, q5, [sp, #144]
ldp q6, q7, [sp, #176]
ldp x0, x1, [sp, #0]
ldp x2, x3, [sp, #16]
ldp x4, x5, [sp, #32]
ldp x6, x7, [sp, #48]
ldp x8, x30, [sp, #64]
.cfi_restore x30
add sp, sp, #208
.cfi_def_cfa_offset 0
.Lready_{index}:
br x16
.cfi_endproc
.size {name}, .-{name}''')
    assembly.append('.section .rodata')
    assembly.extend(f'.Lname_{index}: .asciz "{name}"' for index, name in enumerate(forwarded))
    assembly.extend(['.bss', '.p2align 3'])
    assembly.extend(f'.Lcache_{index}: .zero 8' for index in range(len(forwarded)))
    assembly.append('.section .note.GNU-stack,"",%progbits')
    export_map = ('LIBAAUDIO {\n  global:\n' +
        ''.join(f'    {name};\n' for name in sorted(exports)) +
        '    pocketxr_aaudio_read_pcm16;\n    pocketxr_aaudio_statistics;\n  local: *;\n};\n')
    result = {'architecture': 'aarch64', 'system_library_sha256': hashlib.sha256(data).hexdigest(),
              'system_exports': sorted(exports), 'callback_hooks': sorted(custom),
              'forwarded_exports': forwarded}
    with ZipFile(game) as apk:
        unity = apk.read('lib/arm64-v8a/libunity.so')
    if unity.count(b'libaaudio.so\0') != 1:
        raise RuntimeError('Expected one Unity AAudio library name in the fixed game sample')
    replacement = unity.replace(b'libaaudio.so\0', b'libpxaud0.so\0')
    if len(replacement) != len(unity):
        raise RuntimeError('AAudio name replacement must preserve all ELF offsets')
    result.update({'original_unity_sha256': hashlib.sha256(unity).hexdigest(),
                   'replacement_unity_sha256': hashlib.sha256(replacement).hexdigest(),
                   'game_library_name': 'libpxaud0.so', 'unity_change': 'one equal-length library name'})
    directory = root / '.cache/stage/audio-proxy'
    directory.mkdir(parents=True, exist_ok=True)
    # Validate all inputs before publishing anything. Publish metadata last.
    with tempfile.TemporaryDirectory(dir=directory) as temp:
        stage = Path(temp)
        (stage / 'exports.S').write_text('\n'.join(assembly) + '\n')
        (stage / 'exports.map').write_text(export_map)
        (stage / 'libunity-audio.so').write_bytes(replacement)
        (stage / 'metadata.json').write_text(json.dumps(result, indent=2) + '\n')
        (directory / 'metadata.json').unlink(missing_ok=True)
        for name in ('exports.S', 'exports.map', 'libunity-audio.so', 'metadata.json'):
            (stage / name).replace(directory / name)
    print(f'AAudio proxy: {len(exports)} preserved exports, {len(custom)} audio hooks')


if __name__ == '__main__':
    main()
