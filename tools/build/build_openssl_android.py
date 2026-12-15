#!/usr/bin/env python3
"""Build pinned OpenSSL for Android/ARM64 inside Ubuntu; use no host libraries."""
import os
from pathlib import Path
import shutil
import subprocess

root = Path(__file__).resolve().parents[2]
source = root / '.cache/deps/openssl'
prefix = root / '.cache/deps/openssl-android'
logs = root / '.cache/build/openssl-logs'
logs.mkdir(parents=True, exist_ok=True)
ndk = Path(os.environ['ANDROID_NDK_HOME'])
llvm = Path(os.environ['NDK_LLVM_HOME'])
environment = os.environ.copy()
environment.update({
    'ANDROID_NDK_ROOT': str(ndk),
    'CC': str(llvm / 'bin/aarch64-linux-android29-clang'),
    'AR': str(llvm / 'bin/llvm-ar'),
    'RANLIB': str(llvm / 'bin/llvm-ranlib'),
})
# OpenSSL 3.6's Android discovery checks unqualified clang on PATH even when
# CC is an explicit NDK compiler. Patch a private build copy to honor CC;
# leave the shared Ubuntu PATH and the verified source archive unchanged.
revision = (source / '.pocketxr-revision').read_text()
build_source = root / '.cache/build' / ('build-' + revision.strip())
if not build_source.exists():
    build_source.parent.mkdir(parents=True, exist_ok=True)
    shutil.copytree(source, build_source, symlinks=True)
configuration = build_source / 'Configurations/15-android.conf'
text = configuration.read_text()
original_detection = 'if (which("clang") =~ m|^$ndk/.*/prebuilt/([^/]+)/|) {'
explicit_detection = 'if (which($user{CC} || "clang") =~ m|^$ndk/.*/prebuilt/([^/]+)/|) {'
original_compiler = '$user{CC} = "$tridefault$api-clang";'
explicit_compiler = '$user{CC} = "$tridefault$api-clang" unless ($user{CC} =~ m|^$ndk/|);'
if original_detection in text:
    text = text.replace(original_detection, explicit_detection, 1)
    text = text.replace(original_compiler, explicit_compiler, 1)
    configuration.write_text(text)
elif explicit_detection not in text:
    raise RuntimeError('Unexpected OpenSSL Android discovery source')
commands = [
    ['perl', 'Configure', 'android-arm64', 'no-shared', 'no-tests', 'no-module',
     f'--prefix={prefix}', '--libdir=lib', '-D__ANDROID_API__=29', '-fPIC'],
    ['make', '-j8', 'build_libs'],
    ['make', 'install_dev'],
]
for index, command in enumerate(commands):
    with (logs / f'openssl-{index}.log').open('w') as output:
        print('OpenSSL:', command[:3], flush=True)
        result = subprocess.run(command, cwd=build_source, env=environment, stdout=output, stderr=subprocess.STDOUT)
    if result.returncode:
        print((logs / f'openssl-{index}.log').read_text()[-6000:])
        raise SystemExit(result.returncode)
if not (prefix / 'lib/libcrypto.a').is_file(): raise RuntimeError('Android libcrypto.a was not produced')
(prefix / '.pocketxr-revision').write_text(revision)
print('Android OpenSSL ready:', prefix, flush=True)
