"""Check that advertised geometry, touch axes and generated presets agree."""
from pathlib import Path
import json
import plistlib
import re

root = Path(__file__).resolve().parents[1]
profiles = json.loads((root / 'assets/video_profiles.json').read_text())
assert [(p['width'], p['height']) for p in profiles] == [(320, 192), (400, 240), (480, 288), (640, 384)]
header = (root / 'components/airplay_control/video_profiles_generated.h').read_text()
cmake = (root / 'components/airplay_software_provider/CMakeLists.txt').read_text()
embedded = re.search(r'foreach\(height ([\d ]+)\)', cmake).group(1).split()
assert embedded == [str(p['height']) for p in profiles]
for p in profiles:
    w, h = p['width'], p['height']
    assert p['label'] == f'{w}x{h}' and w * 3 == h * 5
    assert f'{{{w},{h},{p["fps"]},"{p["label"]}",' in header
    blob = (root / f'components/airplay_software_provider/assets/info_{h}.plist').read_bytes()
    assert len(blob) <= 3500
    info = plistlib.loads(blob)
    assert info['oemIconVisible'] and info['oemIconLabel'] == 'S3 设置'
    icon, = info['oemIcons']
    assert icon['widthPixels'] == icon['heightPixels'] == 128 and icon['prerendered']
    assert icon['imageData'] == (root / 'assets/oem_menu.png').read_bytes()
    assert [d['type'] for d in info['displays']] == [110, 111]
    for d in info['displays']:
        assert (d['widthPixels'], d['heightPixels'], d['maxFPS']) == (w, h, p['fps'])
        for v in d['viewAreas']:
            s = v['safeArea']
            assert 0 <= s['originXPixels'] <= w - s['widthPixels']
            assert 0 <= s['originYPixels'] <= h - s['heightPixels']
    touch = next(d for d in info['hidDevices'] if d['uuid'] == '2a2a2a2a')['hidDescriptor']
    assert touch.count(b'\x05\x01\x26' + w.to_bytes(2, 'little') + b'\x09\x30') == 2
    assert touch.count(b'\x26' + h.to_bytes(2, 'little') + b'\x09\x31') == 2
    print(f'PASS {w}x{h}: both displays, FPS, safe areas, two touch slots, embedded asset')
default = plistlib.loads((root / 'components/airplay_software_provider/assets/info.plist').read_bytes())
assert default['displays'][0]['heightPixels'] == 288
