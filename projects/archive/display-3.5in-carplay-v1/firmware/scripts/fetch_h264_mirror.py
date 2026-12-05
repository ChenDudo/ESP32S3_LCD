"""Fetch the pinned Espressif esp-h264 component through codeload (GitHub raw is blocked here).

Same selection rules as scripts/fetch_h264.py, but downloads one tarball instead of
per-file raw.githubusercontent.com requests.
"""
import io
import tarfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REV = 'f1c36c3f7f82f341bd066aa54b9196349cbc3853'
URL = f'https://codeload.github.com/espressif/esp-h264-component/tar.gz/{REV}'


def wanted(rel):
    if rel in ('LICENSE', 'README.md'):
        return True
    if not rel.startswith('esp_h264/'):
        return False
    if '/libs/' in rel and rel.endswith('.a') and '/libs/esp32s3/' not in rel:
        return False
    if rel.startswith('esp_h264/hw/'):
        return False
    if '/test_apps/' in rel:
        return False
    return True


def main():
    data = urllib.request.urlopen(URL, timeout=180).read()
    tf = tarfile.open(fileobj=io.BytesIO(data), mode='r:gz')
    n = 0
    for m in tf.getmembers():
        if not m.isfile():
            continue
        rel = m.name.split('/', 1)[1]
        if not wanted(rel):
            continue
        dest = ROOT / 'external/esp-h264-component' / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(tf.extractfile(m).read())
        n += 1
    print(f'Fetched {n} files at {REV}')


if __name__ == '__main__':
    main()
