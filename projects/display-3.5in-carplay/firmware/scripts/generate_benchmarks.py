"""Generate reproducible synthetic Baseline/CAVLC streams and reference pixel CRCs.
Uses imageio-ffmpeg installed in C:\\pio-sm-s3\\penv; creates no virtual environment.
"""
from pathlib import Path
import hashlib
import json
import re
import struct
import subprocess
import zlib
import imageio_ffmpeg

root=Path(__file__).resolve().parents[1]
(root/'artifacts').mkdir(exist_ok=True)
ffmpeg=imageio_ffmpeg.get_ffmpeg_exe()
records=[]
for w,h,count in [(320,192,60),(800,480,30)]:
    name=f'bench_{w}x{h}'
    raw=root/'artifacts'/f'{name}.h264'
    subprocess.run([ffmpeg,'-hide_banner','-loglevel','error','-y','-f','lavfi','-i',
        f'testsrc2=size={w}x{h}:rate=15','-frames:v',str(count),'-an','-c:v','libx264',
        '-preset','veryfast','-profile:v','baseline','-level:v','3.1','-pix_fmt','yuv420p',
        '-crf','25','-bf','0','-refs','1','-x264-params',
        'aud=1:repeat-headers=1:keyint=15:min-keyint=15:scenecut=0','-f','h264',str(raw)],check=True)
    data=raw.read_bytes()
    starts=[m.start() for m in re.finditer(b'\x00\x00\x00\x01\x09',data)]
    assert len(starts)==count and starts[0]==0
    starts.append(len(data))
    units=[data[a:b] for a,b in zip(starts,starts[1:])]
    packed=b''.join(struct.pack('>I',len(u))+u for u in units)
    (root/'assets'/f'{name}.bin').write_bytes(packed)
    frame=subprocess.check_output([ffmpeg,'-hide_banner','-loglevel','error','-i',str(raw),
        '-frames:v','1','-pix_fmt','yuv420p','-f','rawvideo','pipe:1'])
    assert len(frame)==w*h*3//2
    records.append(dict(name=name,width=w,height=h,frames=count,first_i420_crc32=f'{zlib.crc32(frame):08x}',
        sha256=hashlib.sha256(packed).hexdigest(),bytes=len(packed)))
(root/'assets'/'benchmarks.json').write_text(json.dumps(records,indent=2)+'\n')
print(json.dumps(records,indent=2))
