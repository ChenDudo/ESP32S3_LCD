"""Run firmware parser tests on Windows using the already installed Android NDK.

The small freestanding test executable needs no new compiler, CRT or Python venv.
It exercises the same C++ parser header compiled into the ESP32 firmware.
"""
import argparse
import os
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument('--ndk', type=Path, default=Path(os.environ['LOCALAPPDATA']) /
                    'Android/Sdk/ndk/28.2.13676358')
args = parser.parse_args()
bin_dir = args.ndk / 'toolchains/llvm/prebuilt/windows-x86_64/bin'
clang = bin_dir / 'clang++.exe'
linker = bin_dir / 'ld.lld.exe'
if not clang.is_file() or not linker.is_file():
    parser.error('Existing Android NDK not found; specify its path with --ndk')
output = root / 'artifacts/tests'
output.mkdir(parents=True, exist_ok=True)
obj, exe = output / 'lockdown_reply.obj', output / 'lockdown_reply.exe'
subprocess.run([str(clang), '--target=x86_64-pc-windows-msvc', '-std=c++17',
    '-ffreestanding', '-fno-stack-protector', '-fno-exceptions', '-fno-rtti',
    '-Wall', '-Wextra', '-Werror', '-I', str(root/'src'), '-c',
    str(root/'tests/lockdown_reply_test.cpp'), '-o', str(obj)], check=True)
subprocess.run([str(linker), '-flavor', 'link', '/entry:main', '/subsystem:console',
    '/out:'+str(exe), str(obj)], check=True)
result = subprocess.run([str(exe)], check=False)
if result.returncode:
    raise SystemExit(f'Protocol regression failed: C++ source line {result.returncode}')
print('PASS: Lockdown split headers/bodies, short reads, truncation, length bounds, wrong service and error responses')
