#!/usr/bin/env python3
"""Fetch and verify the original Quest clients matching the pinned wire crates (Ubuntu)."""
import concurrent.futures
import hashlib
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]
CLIENTS = (
    ('alvr-v20.14.1.apk', 'https://github.com/alvr-org/ALVR/releases/download/v20.14.1/alvr_client_android.apk',
     'be68feeb02665e3d69f1cdbcabf38ea4d15c42868a7ec6b5e698dbefee4e4e36'),
    ('alxr-v0.85.0-nightly.2026.12.13.apk', 'https://github.com/korejan/ALXR-nightly/releases/download/v0.85.0%2Bnightly.2026.12.13/alxr-client.apk',
     'e4fd26474171d2939301234569493992bf964b0901291903ceda40e2b98c1202'),
)


def fetch(spec):
    name, url, checksum = spec
    destination = ROOT / '.cache/quest-clients' / name
    destination.parent.mkdir(parents=True, exist_ok=True)
    if not destination.is_file():
        temporary = destination.with_suffix('.download')
        subprocess.run(['curl', '--fail', '--location', '--retry', '2', '--connect-timeout', '20',
                        '--max-time', '240', '--silent', '--show-error', url, '-o', str(temporary)], check=True)
        temporary.replace(destination)
    if hashlib.sha256(destination.read_bytes()).hexdigest() != checksum:
        raise RuntimeError(f'{name}: SHA-256 mismatch')
    print(f'{name}: verified {checksum}', flush=True)


if __name__ == '__main__':
    with concurrent.futures.ThreadPoolExecutor(max_workers=2) as executor:
        list(executor.map(fetch, CLIENTS))
