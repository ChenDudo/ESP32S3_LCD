"""Fetch the pinned Espressif component, without unrelated chip libraries."""
import concurrent.futures
import hashlib
import json
from pathlib import Path
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
REV = 'f1c36c3f7f82f341bd066aa54b9196349cbc3853'
BASE = f'https://raw.githubusercontent.com/espressif/esp-h264-component/{REV}/'

def main():
    tree = json.loads(urllib.request.urlopen(
        f'https://api.github.com/repos/espressif/esp-h264-component/git/trees/{REV}?recursive=1', timeout=30).read())
    def wanted(item):
        p = item['path']
        if item['type'] != 'blob': return False
        if p in ('LICENSE', 'README.md'): return True
        if not p.startswith('esp_h264/'): return False
        if '/libs/' in p and p.endswith('.a'): return '/libs/esp32s3/' in p
        if p.startswith('esp_h264/hw/'): return False
        if '/test_apps/' in p: return False
        return True
    items = [x for x in tree['tree'] if wanted(x)]
    def get(item):
        p = item['path']
        dest = ROOT / 'external/esp-h264-component' / p
        def correct(data):
            return hashlib.sha1(b'blob '+str(len(data)).encode()+b'\0'+data).hexdigest() == item['sha']
        if dest.exists() and correct(dest.read_bytes()): return
        for attempt in range(3):
            try:
                data = urllib.request.urlopen(BASE+p, timeout=45).read()
                if not correct(data): raise ValueError('Git blob hash mismatch: '+p)
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(data)
                return
            except Exception:
                if attempt == 2: raise
    with concurrent.futures.ThreadPoolExecutor(max_workers=6) as executor:
        list(executor.map(get, items))
    print(f'Verified {len(items)} files at {REV}')

if __name__ == '__main__': main()
