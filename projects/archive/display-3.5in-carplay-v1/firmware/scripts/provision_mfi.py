"""Copy an existing local software-auth identity into the Git-ignored directory.

The source directory must contain identity.pk8, certificate.p7b, certificate.der.
No key data is printed. Firmware validates P-256 and the matching key pair.
This tool does not issue certificates or establish that a phone trusts them.
"""
import argparse
from pathlib import Path
import shutil

parser = argparse.ArgumentParser()
parser.add_argument('--source', type=Path, required=True)
args = parser.parse_args()
root = Path(__file__).resolve().parents[1]
names = ['identity.pk8', 'certificate.p7b', 'certificate.der']
for name in names:
    path = args.source/name
    if not path.is_file() or not 0 < path.stat().st_size <= 16384:
        parser.error(f'Missing or oversized identity file: {name}')
dest = root/'secrets/mfi'
dest.mkdir(parents=True, exist_ok=True)
for name in names:
    target = dest/name
    if target.exists() and target.read_bytes() != (args.source/name).read_bytes():
        parser.error(f'Refusing to overwrite a different local identity: {name}')
for name in names:
    shutil.copyfile(args.source/name, dest/name)
# PlatformIO must rerun CMake when credentials are first provisioned after a build.
(root/'main/CMakeLists.txt').touch()
print('Local identity provisioned; key contents omitted. Rebuild firmware to include it.')
