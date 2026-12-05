"""Check committed video data against frame counts, hashes and FFmpeg pixels."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib
import imageio_ffmpeg

root = Path(__file__).resolve().parents[1]
records = json.loads((root/'assets/benchmarks.json').read_text())
records.insert(0, dict(name='test_stream', width=320, height=240, frames=40,
    first_i420_crc32='012307b1',
    sha256='7247ba1b1ed338e06a52794bf481834e2f5b877ebe2eeefca3c3432da420e73b',
    bytes=80086))
records.append(dict(name='high_ltr',**json.loads((root/'assets/high_ltr.json').read_text())))
ffmpeg = imageio_ffmpeg.get_ffmpeg_exe()
for record in records:
    data = (root/'assets'/f"{record['name']}.bin").read_bytes()
    assert len(data) == record['bytes'], f"Size mismatch: {record['name']}"
    assert hashlib.sha256(data).hexdigest() == record['sha256'], f"Hash mismatch: {record['name']}"
    offset, units = 0, []
    while offset < len(data):
        assert len(data)-offset >= 4, 'Truncated access-unit prefix'
        length = struct.unpack_from('>I', data, offset)[0]
        offset += 4
        assert length and length <= len(data)-offset, 'Invalid access-unit length'
        unit = data[offset:offset+length]
        assert unit.startswith((b'\0\0\0\1', b'\0\0\1')), 'Missing Annex-B prefix'
        units.append(unit)
        offset += length
    assert len(units) == record['frames'], 'Access-unit count mismatch'
    # Windows must close the writer before FFmpeg reopens the temporary stream.
    with tempfile.TemporaryDirectory() as directory:
        elementary = Path(directory)/'stream.h264'
        elementary.write_bytes(b''.join(units))
        expected_crcs=record.get('i420_crc32',[record['first_i420_crc32']])
        frame = subprocess.check_output([ffmpeg, '-hide_banner', '-loglevel', 'error',
            '-i', str(elementary), '-frames:v', str(len(expected_crcs)), '-pix_fmt', 'yuv420p', '-f', 'rawvideo', 'pipe:1'])
    frame_size=record['width']*record['height']*3//2
    assert len(frame) == frame_size*len(expected_crcs), 'Resolution/frame count mismatch'
    crcs=[f'{zlib.crc32(frame[i*frame_size:(i+1)*frame_size]):08x}' for i in range(len(expected_crcs))]
    assert crcs == expected_crcs, f'FFmpeg pixel CRC mismatch: {crcs}'
    crc=','.join(crcs)
    print(f"PASS {record['name']}: {len(units)} access units, SHA-256 and I420 CRC32 {crc}")

high=json.loads((root/'assets/high_fixture.json').read_text())
data=(root/'assets/high_fixture.bin').read_bytes()
assert len(data)==high['bytes'] and hashlib.sha256(data).hexdigest()==high['sha256']
with tempfile.TemporaryDirectory() as directory:
    path=Path(directory)/'high.h264'; path.write_bytes(data)
    frame=subprocess.check_output([ffmpeg,'-hide_banner','-loglevel','error','-i',str(path),
        '-frames:v','1','-pix_fmt','yuv420p','-f','rawvideo','pipe:1'])
assert len(frame)==high['width']*high['height']*3//2
assert f'{zlib.crc32(frame):08x}'==high['first_i420_crc32']
print(f"PASS high_fixture: SHA-256 and I420 CRC32 {high['first_i420_crc32']}")
