"""Generate the small original local-menu home icon without extra dependencies."""
from pathlib import Path
import struct
import zlib

size = 128
rows = bytearray()
for y in range(size):
    rows.append(0)
    for x in range(size):
        # Cyan tile, white roof/door, rounded transparent corners.
        cx, cy = min(107, max(20, x)), min(107, max(20, y))
        alpha = 255 if (x-cx)**2 + (y-cy)**2 <= 400 else 0
        roof = 27 <= x <= 100 and abs(y - (37 + abs(x-64)*0.76)) <= 4
        wall = 38 <= x <= 89 and 67 <= y <= 99 and (x < 46 or x > 81 or y > 91)
        door = 59 <= x <= 68 and 77 <= y <= 99
        white = roof or wall or door
        rows.extend((255, 255, 255, alpha) if white else (17, 133, 190, alpha))

def chunk(kind, data):
    return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))

png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0))
png += chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b'')
(Path(__file__).resolve().parents[1] / 'assets/oem_menu.png').write_bytes(png)
print(f'OEM home icon: {size}x{size}, {len(png)} bytes')
