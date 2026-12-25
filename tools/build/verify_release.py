#!/usr/bin/env python3
"""Validate the two APKs produced for a PocketXR release without starting a device."""
import argparse
import hashlib
from pathlib import Path
import re
import subprocess
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[2]
PROJECT = dict(line.split('=', 1) for line in (ROOT / 'android/gradle.properties').read_text().splitlines()
               if line.startswith('pocketxr.'))
VERSION = PROJECT['pocketxr.versionName']
CODE = PROJECT['pocketxr.versionCode']
CERT = '45423ccc6e7abf8698aa98f9141ebe538716d82fadb2fb3bcad42ee593f87703'
APKS = (
    ('app', 'PocketXR.apk', 'org.pocketxr', {'libpocketxr_openxr.so', 'libpocketxr_platform_core.so',
        'libvrapi.so', 'libvrintegrationloader.so', 'libovrplatform.so',
        'libOculusXRPlugin.so', 'libovrplatformloader.so', 'libpxaud0.so',
        'libpocketxr_v4l2_helper.so', 'libpocketxr_setup.so', 'libpocketxr_hotspot.so',
        'libpocketxr_probe.so', 'libopenxr_loader.so'}),
    ('receiver', 'PocketXR-Receiver.apk', 'org.pocketxr.receiver',
        {'libwivrn.so', 'libktx.so', 'libopenxr_loader.so'}),
)


def check(condition, error):
    if not condition:
        raise SystemExit(error)


def verify(directory):
    sums = ''
    glass_license = (ROOT / 'android/shared/src/main/assets/licenses/blur-lab.txt').read_bytes()
    for module, name, package, required in APKS:
        apk = directory / name if directory else (
            ROOT / f'android/{module}/build/outputs/apk/release/{module}-release-unsigned.apk')
        info = subprocess.check_output(['aapt2', 'dump', 'badging', apk], text=True)
        expected = f"package: name='{package}' versionCode='{CODE}' versionName='{VERSION}'"
        check(expected in info and 'application-debuggable' not in info, f'Wrong release identity in {name}')
        with ZipFile(apk) as archive:
            paths = set(archive.namelist())
            check('assets/licenses/blur-lab.txt' in paths and
                  archive.read('assets/licenses/blur-lab.txt') == glass_license, f'Invalid Blur Lab notice in {name}')
            missing = {f'lib/arm64-v8a/{lib}' for lib in required} - paths
            check(not missing, f'{name} missing {missing}')
            check(not any(p.endswith(('.apk', '.obb', '.jks', '.key', '.p12', '.keystore',
                                      'libpocketxr_original_oculusxr.so')) for p in paths),
                  f'Review unexpected payload in {name}')
            if module == 'receiver':
                check('assets/ground.glb' in paths and 'assets/licenses/WiVRn' in paths and
                      'assets/locale/zh_CN/LC_MESSAGES/wivrn.mo' in paths and
                      'android.permission.REQUEST_INSTALL_PACKAGES' not in info and
                      'org.meumeu.wivrn.MainActivity' in info, 'Invalid receiver assets or manifest')
            else:
                check('assets/licenses/adblib.txt' in paths, 'Missing adblib notice')
        if directory:
            certs = subprocess.check_output(['apksigner', 'verify', '--print-certs', apk], text=True)
            # Build Tools 37 may prefix the signer with its signature scheme.
            signers = re.findall(r'^(?:Signer #\d+|V\d+(?:\.\d+)? Signer:) certificate SHA-256 digest: ([0-9a-f]{64})$',
                                 certs, re.M)
            check(signers == [CERT],
                  f'Unexpected release signer for {name}')
            with apk.open('rb') as stream:
                sums += hashlib.file_digest(stream, 'sha256').hexdigest() + '  ' + name + '\n'
        print(f'{package} {VERSION} ({CODE}) verified')
    if directory:
        extras = directory / 'Source-extras.zip'
        if extras.exists():
            with ZipFile(extras) as archive:
                paths = set(archive.namelist())
                required = {'LICENSE', 'Cargo.lock', 'third_party/README.md', 'third_party/BSL-1.0.txt',
                            'third_party/sources.json', 'generated/audio-proxy/exports.S',
                            'generated/audio-proxy/exports.map', 'generated/unity-proxy/exports.S',
                            'generated/unity-proxy/exports.map', 'generated/unity-proxy/device_flag.h'}
                check(required <= paths and len(paths) == len(archive.namelist()), 'Invalid source archive')
                check({'licenses/adblib.txt', 'licenses/receiver/WiVRn'} <= paths, 'Missing third-party notices')
                check('licenses/blur-lab.txt' in paths and archive.read('licenses/blur-lab.txt') == glass_license,
                      'Missing or outdated Blur Lab notice in source archive')
                for path in paths - required:
                    check(path.startswith('licenses/') and '..' not in Path(path).parts and
                          not path.endswith(('.so', '.apk', '.obb', '.p12', '.key', '.jks', '.keystore')) and
                          b'\0' not in archive.read(path), f'Unexpected notice: {path}')
                check(archive.testzip() is None, 'Corrupt source archive')
            with extras.open('rb') as stream:
                sums += hashlib.file_digest(stream, 'sha256').hexdigest() + '  Source-extras.zip\n'
        check((directory / 'SHA256SUMS').read_text() == sums, 'Missing or incorrect release checksums')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--signed', type=Path, help='Check the signed release directory and all checksums')
    verify(parser.parse_args().signed)
