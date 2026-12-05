"""Bounded UART capture using the existing shared Python environment."""
import argparse
import time
import sys
from pathlib import Path
import serial

# UART reset can produce undecodable bytes. Windows GBK stdout must not abort
# capture when the UTF-8 decoder emits a replacement character.
sys.stdout.reconfigure(encoding='utf-8', errors='replace')

p=argparse.ArgumentParser()
p.add_argument('--port',default='COM17')
p.add_argument('--seconds',type=float,default=30)
p.add_argument('--output',default='artifacts/serial.log')
p.add_argument('--reset',action='store_true')
a=p.parse_args()
dest=Path(a.output); dest.parent.mkdir(parents=True,exist_ok=True)
s=serial.Serial(port=None,baudrate=115200,timeout=0.25)
s.dtr=False; s.rts=False; s.port=a.port; s.open()
try:
    if a.reset:
        # usbser.sys needs a DTR update to propagate changed RTS on this WCH bridge.
        s.rts=True; s.dtr=s.dtr; time.sleep(0.15); s.rts=False; s.dtr=s.dtr
    end=time.monotonic()+a.seconds
    with dest.open('wb') as log:
        while time.monotonic()<end:
            b=s.read(max(1,s.in_waiting))
            if b:
                log.write(b); log.flush()
                print(b.decode('utf-8',errors='replace'),end='',flush=True)
finally:
    s.close()
