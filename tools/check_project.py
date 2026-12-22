#!/usr/bin/env python3
"""Check public checkout contents and bilingual resources from the repository root."""
import ast
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
from urllib.parse import unquote, urlsplit
import xml.etree.ElementTree as ET


def check_files():
    listing = subprocess.check_output(['git', 'ls-files', '-z'], text=True)
    files = {Path(name) for name in listing.split('\0') if name}
    for required in ('tools/build/build_android.sh', 'tools/build/prepare_dependencies.sh',
                     'tools/android/game-live-logger.sh', 'third_party/sources.json'):
        if Path(required) not in files:
            sys.exit(f'Missing tracked source: {required}')
    ignored = subprocess.check_output(['git', 'ls-files', '-ci', '--exclude-per-directory=.gitignore'], text=True)
    if ignored:
        sys.exit(f'Tracked files matched by .gitignore:\n{ignored}')
    for file in sorted(files):
        if file.suffix == '.py':
            ast.parse(file.read_text(), filename=str(file))
        if file.suffix == '.md':
            for link in re.findall(r'\]\(([^)\s]+)\)', file.read_text()):
                url = urlsplit(link)
                if url.scheme or url.netloc or not url.path:
                    continue
                target = Path(os.path.normpath(file.parent / unquote(url.path)))
                if target not in files:
                    sys.exit(f'{file}: link to untracked file: {link}')
    print(f'Checked {len(files)} tracked files')


def strings(path):
    result = {}
    for item in ET.parse(path).findall('string'):
        key = item.attrib['name']
        text = ''.join(item.itertext())
        if key in result or not text.strip():
            sys.exit(f'{path}: empty or duplicate translation: {key}')
        result[key] = sorted(re.findall(r'%(?:%|\d+\$[a-zA-Z])', text))
    return result


def check_translations():
    for module in ('app', 'scene', 'shared', 'receiver'):
        res = Path('android') / module / 'src/main/res'
        english = strings(res / 'values/strings.xml')
        chinese = strings(res / 'values-zh/strings.xml')
        mismatch = [k for k in english.keys() | chinese.keys() if english.get(k) != chinese.get(k)]
        if mismatch:
            sys.exit(f'{module}: check translations or format arguments: {sorted(mismatch)}')
        print(f'{module}: {len(english)} matching English and Chinese strings')


def check_private_inputs():
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        scripts = root / 'tools/build'
        scripts.mkdir(parents=True)
        for name in ('build_android.sh', 'stage_game_adapters.sh', 'prepare_audio_proxy.py'):
            shutil.copyfile(Path('tools/build') / name, scripts / name)
        for command in (['sh', 'tools/build/build_android.sh', '--direct'],
                        ['sh', 'tools/build/build_android.sh', '--release'],
                        [sys.executable, 'tools/build/prepare_audio_proxy.py']):
            run = subprocess.run(command, cwd=root, capture_output=True, text=True)
            if not run.returncode or 'docs/build.md' not in run.stderr or (root / '.cache').exists():
                sys.exit(f'Expected an early failure without private inputs: {command}: {run.stderr}')
        print('Missing private inputs: stopped before staging')


if __name__ == '__main__':
    check_files()
    check_translations()
    check_private_inputs()
