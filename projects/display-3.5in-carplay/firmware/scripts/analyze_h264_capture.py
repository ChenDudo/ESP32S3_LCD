"""Compare local real-stream captures with independent FFmpeg I420 decoding."""
import argparse
import base64
from pathlib import Path
import re
import subprocess
import zlib
import imageio_ffmpeg

def lcd_rgb565(raw,w,h):
    dw,dh=800,h*800//w
    if dh>480: dh=480; dw=w*480//h
    ox,oy=(800-dw)//2,(480-dh)//2
    output=bytearray(800*480*2)
    for sy in range(h):
        row=bytearray()
        for sx in range(w):
            yy=298*(raw[sy*w+sx]-16)
            uu=raw[w*h+(sy//2)*(w//2)+sx//2]-128
            vv=raw[w*h+w*h//4+(sy//2)*(w//2)+sx//2]-128
            r=max(0,min(255,(yy+409*vv+128)>>8))
            g=max(0,min(255,(yy-100*uu-208*vv+128)>>8))
            b=max(0,min(255,(yy+516*uu+128)>>8))
            row.extend((((r>>3)<<11)|((g>>2)<<5)|(b>>3)).to_bytes(2,'little'))
        scaled=b''.join(row[(x*w//dw)*2:(x*w//dw)*2+2] for x in range(dw))
        for y in range(dh):
            if y*h//dh==sy:
                start=((y+oy)*800+ox)*2; output[start:start+dw*2]=scaled
    return output

parser=argparse.ArgumentParser()
parser.add_argument('log')
parser.add_argument('--output',default='artifacts/keyframe-check')
args=parser.parse_args()
text=Path(args.log).read_text(encoding='utf-8',errors='replace')
pattern=r'H264_CAPTURE_BEGIN bytes=(\d+) width=(\d+) height=(\d+) i420_crc32=([0-9a-f]+)(?: rgb565_crc32=([0-9a-f]+))?(.*?)H264_CAPTURE_END'
matches=list(re.finditer(pattern,text,re.S))
if not matches: raise SystemExit('No complete local capture found')
dest=Path(args.output); dest.mkdir(parents=True,exist_ok=True)
units=[]
for match in matches:
    encoded=''.join(re.findall(r'H264_CAPTURE_DATA ([A-Za-z0-9+/=]+)',match.group(6)))
    data=base64.b64decode(encoded,validate=True)
    assert len(data)==int(match.group(1)), 'Truncated UART capture'
    units.append(data)
source=dest/'phone-sequence.h264'; source.write_bytes(b''.join(units))
exe=imageio_ffmpeg.get_ffmpeg_exe()
raw=subprocess.check_output([exe,'-hide_banner','-loglevel','error','-i',str(source),
    '-pix_fmt','yuv420p','-f','rawvideo','pipe:1'])
w,h=int(matches[0].group(2)),int(matches[0].group(3)); frame_size=w*h*3//2
assert len(raw)==len(matches)*frame_size, f'FFmpeg frame count {len(raw)//frame_size}/{len(matches)}'
all_match=True
for index,match in enumerate(matches):
    frame=raw[index*frame_size:(index+1)*frame_size]
    actual=f'{zlib.crc32(frame):08x}'; expected=match.group(4)
    print(f'Frame {index} ({len(units[index])} H264 bytes) I420: S3={expected} FFmpeg={actual} '+('MATCH' if actual==expected else 'MISMATCH'))
    all_match=all_match and actual==expected
    if match.group(5):
        rgb=lcd_rgb565(frame,w,h); rgb_crc=f'{zlib.crc32(rgb):08x}'
        print(f'  LCD RGB565: S3={match.group(5)} reconstructed={rgb_crc} '+('MATCH' if rgb_crc==match.group(5) else 'MISMATCH'))
        all_match=all_match and rgb_crc==match.group(5)
        rgb_path=dest/f'lcd-{index}.rgb565'; rgb_path.write_bytes(rgb)
        subprocess.run([exe,'-hide_banner','-loglevel','error','-y','-f','rawvideo',
            '-pixel_format','rgb565le','-video_size','800x480','-i',str(rgb_path),
            '-frames:v','1',str(dest/f'lcd-{index}.png')],check=True)
subprocess.run([exe,'-hide_banner','-loglevel','error','-y','-i',str(source),
    '-frames:v','1',str(dest/'ffmpeg.png')],check=True)
print(f'{w}x{h}: {len(matches)} real iPhone frames; all checked pixels match={all_match}')
print(f'Local images: {dest.resolve()}')
if not all_match: raise SystemExit(1)
