"""Generate a synthetic High/CABAC/8x8-DCT fixture, never iPhone footage."""
import hashlib
import json
from pathlib import Path
import subprocess
import zlib
import imageio_ffmpeg

root = Path(__file__).resolve().parents[1]
exe = imageio_ffmpeg.get_ffmpeg_exe()
dest = root / 'assets/high_fixture.bin'
subprocess.run([exe, '-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi',
    '-i', 'testsrc2=size=160x96:rate=1', '-frames:v', '1', '-an', '-c:v', 'libx264',
    '-preset', 'medium', '-profile:v', 'high', '-pix_fmt', 'yuv420p', '-bf', '0',
    '-refs', '1', '-crf', '25', '-x264-params',
    'cabac=1:8x8dct=1:aud=1:repeat-headers=1', '-f', 'h264', str(dest)], check=True)
raw = subprocess.check_output([exe, '-hide_banner', '-loglevel', 'error', '-f',
    'h264', '-i', str(dest), '-frames:v', '1', '-pix_fmt', 'yuv420p', '-f', 'rawvideo', 'pipe:1'])
assert len(raw) == 160*96*3//2
info = dict(width=160, height=96, bytes=len(dest.read_bytes()),
            sha256=hashlib.sha256(dest.read_bytes()).hexdigest(),
            first_i420_crc32=f'{zlib.crc32(raw):08x}')
(root / 'assets/high_fixture.json').write_text(json.dumps(info, indent=2)+'\n')
print(json.dumps(info))
