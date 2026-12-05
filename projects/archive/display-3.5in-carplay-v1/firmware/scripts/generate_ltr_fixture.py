"""Synthetic High/CABAC IPPP with nonzero long-term reference indices.

Rewrite only SPS/slice headers of a one-reference x264 stream. FFmpeg verifies
that reference-list changes preserve all decoded pixels before saving fixtures.
No real phone footage is used. Uses only the existing shared Python environment.
"""
from pathlib import Path
import hashlib
import json
import re
import struct
import subprocess
import zlib
import imageio_ffmpeg

ROOT=Path(__file__).resolve().parents[1]
exe=imageio_ffmpeg.get_ffmpeg_exe()
work=ROOT/'artifacts/ltr-fixture'; work.mkdir(parents=True,exist_ok=True)
original=work/'original.h264'
subprocess.run([exe,'-hide_banner','-loglevel','error','-y','-f','lavfi','-i',
    'testsrc2=size=160x96:rate=5','-frames:v','4','-an','-c:v','libx264',
    '-profile:v','high','-preset','medium','-bf','0','-refs','1','-crf','25',
    '-x264-params','cabac=1:8x8dct=1:weightp=0:aud=1:repeat-headers=1:keyint=60:scenecut=0',
    '-f','h264',str(original)],check=True)
traced=subprocess.run([exe,'-hide_banner','-i',str(original),'-c','copy',
    '-bsf:v','trace_headers','-f','null','-'],capture_output=True,check=True).stderr.decode()
sections=[]
for line in traced.splitlines():
    kind=re.search(r'\] (Sequence Parameter Set|Picture Parameter Set|Slice Header)$',line)
    if kind: sections.append((kind.group(1),[])); continue
    field=re.search(r'\]\s+(\d+)\s+(\w+)\s+([01]+) =',line)
    if field and sections:
        sections[-1][1].append((field.group(2),int(field.group(1)),field.group(3)))
sps=next(v for k,v in sections if k=='Sequence Parameter Set')
pps=next(v for k,v in sections if k=='Picture Parameter Set')
slices=[v for k,v in sections if k=='Slice Header']
assert len(slices)==4
assert next(bits for name,_,bits in sps if name=='frame_mbs_only_flag')=='1'
assert next(bits for name,_,bits in pps if name=='weighted_pred_flag')=='0'

def ue(n):
    bits=f'{n+1:b}'; return '0'*(len(bits)-1)+bits

def unescape(data): return data.replace(b'\x00\x00\x03',b'\x00\x00')

def escape(data):
    out=bytearray(); zeroes=0
    for value in data:
        if zeroes==2 and value<=3: out.append(3); zeroes=0
        out.append(value); zeroes=zeroes+1 if value==0 else 0
    return bytes(out)

def change(nal,fields,edits,cabac=False):
    rbsp=unescape(nal); bits=''.join(f'{b:08b}' for b in rbsp)
    payload=b''
    if cabac:
        end=max(offset+len(value) for _,offset,value in fields)
        boundary=(end+7)//8
        payload=rbsp[boundary:]
        # CABAC alignment is regenerated after changing the slice-header length.
        end=max(offset+len(value) for name,offset,value in fields if name!='cabac_alignment_one_bit')
        bits=bits[:end]
    for name,offset,value in sorted(fields,key=lambda x:x[1],reverse=True):
        if name in edits: bits=bits[:offset]+edits[name]+bits[offset+len(value):]
    if cabac: bits+='1'*((-len(bits))%8)
    else:
        bits=bits.rstrip('0'); bits+='0'*((-len(bits))%8)
    encoded=bytes(int(bits[i:i+8],2) for i in range(0,len(bits),8))+payload
    return escape(encoded)

data=original.read_bytes()
starts=list(re.finditer(b'\x00\x00\x00?\x01',data))
units=[]; au=bytearray(); slice_index=0
for index,start in enumerate(starts):
    end=starts[index+1].start() if index+1<len(starts) else len(data)
    nal=data[start.end():end]; kind=nal[0]&31
    if kind==9 and au: units.append(bytes(au)); au.clear()
    if kind==7:
        nal=change(nal,sps,{'max_num_ref_frames':ue(4),'max_dec_frame_buffering':ue(4)})
    elif kind in (1,5):
        fields=slices[slice_index]
        if kind==5: edits={'long_term_reference_flag':'1'}
        else:
            # Select the preceding decoded picture by its long-term index,
            # then mark this picture as the next nonzero long-term reference.
            edits={'ref_pic_list_modification_flag_l0':'1'+ue(2)+ue(slice_index-1)+ue(3),
                   'adaptive_ref_pic_marking_mode_flag':'1'+ue(4)+ue(slice_index+1)+ue(6)+ue(slice_index)+ue(0)}
        nal=change(nal,fields,edits,cabac=True); slice_index+=1
    au.extend(b'\x00\x00\x00\x01'+nal)
if au: units.append(bytes(au))
assert len(units)==4 and slice_index==4
rewritten=work/'long-term.h264'; rewritten.write_bytes(b''.join(units))
def decode(path):
    return subprocess.check_output([exe,'-hide_banner','-loglevel','error','-i',str(path),
        '-pix_fmt','yuv420p','-f','rawvideo','pipe:1'])
raw=decode(rewritten)
assert raw==decode(original), 'Reference rewrite changed decoded pixels'
frame_size=160*96*3//2
assert len(raw)==4*frame_size
crcs=[f'{zlib.crc32(raw[i*frame_size:(i+1)*frame_size]):08x}' for i in range(4)]
packed=b''.join(struct.pack('>I',len(unit))+unit for unit in units)
(ROOT/'assets/high_ltr.bin').write_bytes(packed)
metadata=dict(width=160,height=96,frames=4,first_i420_crc32=crcs[0],i420_crc32=crcs,
              bytes=len(packed),sha256=hashlib.sha256(packed).hexdigest())
(ROOT/'assets/high_ltr.json').write_text(json.dumps(metadata,indent=2)+'\n')
(ROOT/'assets/high_ltr_crc.h').write_text('// Generated synthetic fixture references; see generate_ltr_fixture.py.\n'
    '#pragma once\n#include <stdint.h>\nstatic constexpr uint32_t high_ltr_crc[] = {'+
    ','.join('0x'+crc+'U' for crc in crcs)+'};\n')
print(json.dumps(metadata))
