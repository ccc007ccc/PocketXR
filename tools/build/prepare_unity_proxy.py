#!/usr/bin/env python3
"""Generate an AArch64 ABI-preserving Unity XR proxy from the user's own APK."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import zipfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('apk', type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    directory = root / '.cache/stage/unity-proxy'
    directory.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(args.apk) as apk:
        data = apk.read('lib/arm64-v8a/libOculusXRPlugin.so')
    if data[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<H', data, 18)[0] != 183:
        raise RuntimeError('The Unity XR plugin is not an AArch64 ELF library')
    original = directory / 'libpocketxr_original_oculusxr.so'
    original.write_bytes(data)
    readelf = Path(os.environ['NDK_LLVM_HOME']) / 'bin/llvm-readelf'
    symbols = subprocess.check_output([str(readelf), '--dyn-syms', '--wide', str(original)], text=True)
    exports = set()
    addresses = {}
    for line in symbols.splitlines():
        fields = line.split()
        if (len(fields) >= 8 and fields[3:6] == ['FUNC', 'GLOBAL', 'DEFAULT'] and fields[6] != 'UND'
                and re.fullmatch(r'[A-Za-z][A-Za-z0-9_]*', fields[7])):
            exports.add(fields[7])
            addresses[fields[7]] = int(fields[1], 16)
    required = {'GetIsSupportedDevice', 'UnityPluginLoad', 'UnityPluginUnload', 'JNI_OnLoad', 'LoadOVRPlugin'}
    if not required <= exports:
        raise RuntimeError(f'Unexpected Unity XR plugin: missing {sorted(required - exports)}')
    exports = sorted(exports)
    phoff = struct.unpack_from('<Q', data, 32)[0]
    phsize, phcount = struct.unpack_from('<HH', data, 54)
    segments = [struct.unpack_from('<IIQQQQQQ', data, phoff + i * phsize) for i in range(phcount)]
    def word(address):
        for kind, flags, offset, virtual, physical, size, memory, alignment in segments:
            if kind == 1 and virtual <= address and address + 4 <= virtual + size:
                return struct.unpack_from('<I', data, offset + address - virtual)[0]
        raise RuntimeError('The device predicate is outside the plugin image')
    def signed(value, bits):
        return value - (1 << bits) if value & (1 << (bits - 1)) else value
    entry = addresses['GetIsSupportedDevice']
    branch = word(entry)
    if branch & 0xfc000000 != 0x14000000:
        raise RuntimeError('Unsupported Unity device predicate: expected an AArch64 branch')
    getter = entry + (signed(branch & 0x03ffffff, 26) << 2)
    page, load, ret = word(getter), word(getter + 4), word(getter + 8)
    if (page & 0x9f000000 != 0x90000000 or load & 0xffc00000 != 0x39400000
            or load & 31 or ((load >> 5) & 31) != (page & 31) or ret != 0xd65f03c0):
        raise RuntimeError('Unsupported Unity device predicate: expected a cached boolean')
    immediate = (((page >> 5) & 0x7ffff) << 2) | ((page >> 29) & 3)
    flag = (getter & ~0xfff) + (signed(immediate, 21) << 12) + ((load >> 10) & 0xfff)
    if not any(kind == 1 and flags & 2 and virtual <= flag < virtual + memory
               for kind, flags, offset, virtual, physical, size, memory, alignment in segments):
        raise RuntimeError('The Unity device flag is not writable data')
    (directory / 'device_flag.h').write_text(
        '#pragma once\n#include <cstddef>\n'
        f'inline constexpr std::size_t pocketxr_unity_device_flag = 0x{flag:x};\n'
        f'inline constexpr unsigned int pocketxr_unity_device_entry = 0x{branch:08x};\n')
    custom = {'GetIsSupportedDevice', 'JNI_OnLoad', 'UnityPluginLoad'}
    assembly = ['// Generated from exported C function names; no game implementation is included.',
                '.text', '.hidden pocketxr_unity_resolve']
    for number, name in enumerate(exports):
        if name in custom:
            continue
        assembly += [f'.p2align 2\n.global {name}\n.type {name}, %function\n{name}:',
                     '.cfi_startproc', '.inst 0xd503245f',
                     f'adrp x17, .Lcache_{number}', f'add x17, x17, :lo12:.Lcache_{number}',
                     'ldar x16, [x17]', f'cbz x16, .Lresolve_{number}', 'br x16',
                     f'.Lresolve_{number}:', 'sub sp, sp, #208', '.cfi_def_cfa_offset 208',
                     'stp x0, x1, [sp, #0]', 'stp x2, x3, [sp, #16]',
                     'stp x4, x5, [sp, #32]', 'stp x6, x7, [sp, #48]',
                     'stp x8, x30, [sp, #64]', '.cfi_offset x30, -136',
                     'stp q0, q1, [sp, #80]', 'stp q2, q3, [sp, #112]',
                     'stp q4, q5, [sp, #144]', 'stp q6, q7, [sp, #176]',
                     f'adrp x0, .Lname_{number}', f'add x0, x0, :lo12:.Lname_{number}',
                     'bl pocketxr_unity_resolve', 'mov x16, x0',
                     f'adrp x17, .Lcache_{number}', f'add x17, x17, :lo12:.Lcache_{number}',
                     'stlr x16, [x17]',
                     'ldp q0, q1, [sp, #80]', 'ldp q2, q3, [sp, #112]',
                     'ldp q4, q5, [sp, #144]', 'ldp q6, q7, [sp, #176]',
                     'ldp x0, x1, [sp, #0]', 'ldp x2, x3, [sp, #16]',
                     'ldp x4, x5, [sp, #32]', 'ldp x6, x7, [sp, #48]',
                     'ldp x8, x30, [sp, #64]', '.cfi_restore x30',
                     'add sp, sp, #208', '.cfi_def_cfa_offset 0', 'br x16',
                     '.cfi_endproc', f'.size {name}, .-{name}']
    assembly += ['.section .rodata', '.p2align 3']
    for number, name in enumerate(exports):
        if name not in custom:
            assembly += [f'.Lname_{number}: .asciz "{name}"']
    assembly += ['.bss', '.p2align 3']
    for number, name in enumerate(exports):
        if name not in custom:
            assembly += [f'.Lcache_{number}: .zero 8']
    assembly += ['.section .note.GNU-stack,"",%progbits']
    (directory / 'exports.S').write_text('\n'.join(assembly) + '\n')
    (directory / 'exports.map').write_text('{\n  global:\n' + ''.join(f'    {name};\n' for name in exports)
                                          + '  local: *;\n};\n')
    result = {'original_library_sha256': hashlib.sha256(data).hexdigest(), 'public_c_exports': exports,
              'backend_selection_hooks': sorted(custom), 'cached_device_flag_offset': flag,
              'forwarded_functions': [name for name in exports if name not in custom],
              'architecture': 'aarch64', 'original_library': str(original.relative_to(root))}
    (directory / 'metadata.json').write_text(json.dumps(result, indent=2) + '\n')
    print(f'Unity XR proxy: {len(exports)} C exports, original SHA-256 {result["original_library_sha256"]}')


if __name__ == '__main__':
    main()
