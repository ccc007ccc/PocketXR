#!/usr/bin/env python3
"""Fetch pinned PocketXR build dependencies inside the Ubuntu chroot."""
import argparse
import concurrent.futures
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument('--only', nargs='+', help='Fetch only these dependency names')
    args = parser.parse_args()
    root = args.root.resolve()
    specs = json.loads((root / 'third_party/sources.json').read_text())
    if args.only:
        unknown = set(args.only) - specs.keys()
        if unknown:
            parser.error('Unknown dependencies: ' + ', '.join(sorted(unknown)))
        specs = {name: specs[name] for name in args.only}
    base = root / '.cache/deps'
    base.mkdir(parents=True, exist_ok=True)

    def fetch(item):
        name, spec = item
        destination = base / name
        marker = destination / '.pocketxr-revision'
        if spec['kind'] == 'git':
            if not (destination / '.git').exists():
                reference = root / spec.get('local_reference', '.missing-reference')
                if (reference / '.git').exists():
                    subprocess.run(['git', 'clone', '--quiet', '--shared', '--no-checkout', str(reference), str(destination)], check=True)
                    subprocess.run(['git', '-C', str(destination), 'remote', 'set-url', 'origin', spec['url']], check=True)
                else:
                    if spec.get('tag'):
                        subprocess.run(['git', '-c', 'advice.detachedHead=false', 'clone', '--quiet', '--depth', '1', '--branch', spec['tag'], spec['url'], str(destination)], check=True)
                    else:
                        subprocess.run(['git','init','--quiet',str(destination)],check=True)
                        subprocess.run(['git','-C',str(destination),'remote','add','origin',spec['url']],check=True)
            available = subprocess.run(['git', '-C', str(destination), 'cat-file', '-e', spec['revision'] + '^{commit}'], capture_output=True)
            if available.returncode:
                subprocess.run(['git', '-C', str(destination), 'fetch', '--quiet', '--depth', '1', 'origin', spec['revision']], check=True)
            subprocess.run(['git', '-C', str(destination), 'checkout', '--quiet', '--detach', spec['revision']], check=True)
            actual = subprocess.check_output(['git', '-C', str(destination), 'rev-parse', 'HEAD'], text=True).strip()
            if actual != spec['revision']: raise RuntimeError(f'{name}: revision mismatch')
        else:
            if marker.is_file() and marker.read_text().strip() == spec['revision']:
                print(f'{name}: cached {spec["revision"]}', flush=True)
                return
            archive = base / f'{name}.tar.gz'
            if not archive.is_file():
                temporary = archive.with_suffix('.download')
                subprocess.run(['curl', '--fail', '--location', '--retry', '2', '--connect-timeout', '20',
                                '--max-time', '240', '--silent', '--show-error', spec['url'], '-o', str(temporary)], check=True)
                temporary.replace(archive)
            if hashlib.sha256(archive.read_bytes()).hexdigest() != spec['sha256']:
                raise RuntimeError(f'{name}: archive SHA-256 mismatch')
            with tempfile.TemporaryDirectory(prefix='pocketxr-source-', dir=base) as temporary:
                extracted = Path(temporary)
                with tarfile.open(archive) as source: source.extractall(extracted, filter='data')
                entries = list(extracted.iterdir())
                if len(entries) != 1 or not entries[0].is_dir(): raise RuntimeError(f'{name}: unexpected archive layout')
                if destination.exists(): raise RuntimeError(f'{name}: unmarked destination already exists')
                shutil.move(str(entries[0]), destination)
            marker.write_text(spec['revision'] + '\n')
        print(f'{name}: ready {spec["revision"]}', flush=True)

    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        list(pool.map(fetch, specs.items()))


if __name__ == '__main__': main()
