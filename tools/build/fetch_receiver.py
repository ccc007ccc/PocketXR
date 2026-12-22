#!/usr/bin/env python3
"""Cache the upstream Quest build's pinned archives, including their SHA-256 checks."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import hashlib, platform, re, subprocess

root = Path(__file__).resolve().parents[2]
cache = root / '.cache/receiver'
upstream = root / '.cache/deps/wivrn'
archives = cache / 'archives'
archives.mkdir(exist_ok=True,parents=True)

def fetch(item):
    url, digest, path = item
    def valid(path):
        if not path.is_file():
            return False
        with path.open('rb') as f:
            return hashlib.file_digest(f,'sha256').hexdigest() == digest
    if valid(path):
        return
    temp = path.with_suffix(path.suffix+'.part')
    urls = [url]
    if 'freetype-' in path.name:
        urls += ['https://download.savannah.gnu.org/releases/freetype/'+path.name,
                 'https://mirrors.kernel.org/savannah/freetype/'+path.name]
    for link in urls:
        result = subprocess.run(['curl','-fLsS','--connect-timeout','20','--max-time','420','--retry','2',link,'-o',temp])
        if result.returncode==0 and valid(temp):
            temp.replace(path)
            print('Verified',path.name,flush=True)
            return
    raise RuntimeError(f'Cannot verify {path.name} from {url}')

cmake = (upstream/'CMakeLists.txt').read_text()
jobs = []
for name,url,digest in re.findall(r'FetchContent_Declare\((\S+)\s+EXCLUDE_FROM_ALL SYSTEM URL (https://\S+)\s+URL_HASH SHA256=([a-f0-9]{64})',cmake):
    if name!='libktx':
        jobs.append((url,digest,archives/(name+'-'+url.split('/')[-1])))
if len(jobs)!=13:
    raise RuntimeError('Review dependency list for this WiVRn revision')
for url,digest in [
 ('https://github.com/KhronosGroup/KTX-Software/releases/download/v4.4.2/KTX-Software-4.4.2-Android.zip','9f84a395f37a185e2e21e77cfd3893e67271b616edf5feb39125f09ab4c06b29'),
 ('https://github.com/KhronosGroup/Vulkan-Headers/archive/vulkan-sdk-1.3.268.0.tar.gz','94993cbe2b1a604c0d5d9ea37a767e1aba4d771d2bfd4ddceefd66243095164f'),
 ('https://downloads.sourceforge.net/project/freetype/freetype2/2.14.1/freetype-2.14.1.tar.xz','32427e8c471ac095853212a37aef816c60b42052d4d9e48230bab3bdf2936ccc'),
 ('https://github.com/harfbuzz/harfbuzz/releases/download/12.2.0/harfbuzz-12.2.0.tar.xz','ecb603aa426a8b24665718667bda64a84c1504db7454ee4cadbd362eea64e545'),
 ('https://registry.npmjs.com/@webxr-input-profiles/assets/-/assets-1.0.20.tgz','30df2a2268220fc0d0e034bed1550aabdd7a2500573c5216f64fc70d59c3d91e')]:
    jobs.append((url,digest,archives/('@webxr-input-profiles-1.0.20.tgz' if 'npmjs' in url else url.split('/')[-1])))
arch,digest={'aarch64':('arm64','60382e7b842177b8048bd58ccdc770383f8ef65b94452a25d3afdb55f2405c5a'),
             'x86_64':('x86_64','a8781bad05f9624edbf910b7f258cd0a4ba7d3e63b49ecc0a0ab440bf6a0a245')}[platform.machine()]
filename=f'KTX-Software-4.4.2-Linux-{arch}.tar.bz2'
jobs.append(('https://github.com/KhronosGroup/KTX-Software/releases/download/v4.4.2/'+filename,digest,archives/filename))
with ThreadPoolExecutor(max_workers=8) as pool:
    list(pool.map(fetch,jobs))
(cache/'host').mkdir(exist_ok=True)
subprocess.run(['tar','-xjf',archives/filename,'-C',cache/'host','--strip-components=1','--no-same-owner'],check=True)
