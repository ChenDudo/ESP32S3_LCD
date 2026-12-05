"""Run exact iAP2 firmware C and parameter code with the existing Android NDK.

No new Python environment, compiler or CRT is installed. The core test includes
upstream scenarios plus local failure/reset regressions. Runtime has a bounded
single-allocation arena; this is not a replacement for sanitizers on Linux.
"""
import os
from pathlib import Path
import subprocess
import plistlib

root = Path(__file__).resolve().parents[1]
bin_dir = Path(os.environ['LOCALAPPDATA'])/'Android/Sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/windows-x86_64/bin'
clang, linker = bin_dir/'clang.exe', bin_dir/'ld.lld.exe'
output = root/'artifacts/tests'
output.mkdir(parents=True, exist_ok=True)
fixtures = dict(host_ui=dict(type='requestUI',params=dict(url='car:')),
    host_ui_empty=dict(type='requestUI',params={}),host_ui_no_params=dict(type='requestUI'),
    video_ui=dict(type='requestUI',params=dict(url='videoplayback:')),
    other_command=dict(type='forceKeyFrame'),bad_params=dict(type='requestUI',params=[]),
    bad_url=dict(type='requestUI',params=dict(url=1)),
    long_url=dict(type='requestUI',params=dict(url='x'*128)))
(output/'host_ui_fixtures.h').write_text('\n'.join(
    'static const uint8_t '+name+'[] = {'+','.join(str(b) for b in plistlib.dumps(value,fmt=plistlib.FMT_BINARY))+'};'
    for name,value in fixtures.items()))
common = ['--target=x86_64-pc-windows-msvc', '-ffreestanding', '-fno-builtin',
          '-fno-stack-protector', '-mno-stack-arg-probe', '-Wall', '-Wextra', '-Werror',
          '-I', str(root/'tests/native_runtime'), '-I', str(root/'src'),
          '-I', str(root/'src/vendor'), '-I', str(root/'components/airplay_screen/include'),
          '-I', str(root/'components/airplay_rtsp/include'),
          '-I', str(root/'components/airplay_control/include'), '-I', str(output)]
for name, sources in [
    ('iap2_core', ['tests/iap2_core_test.c', 'src/vendor/iap2_core.c', 'tests/native_runtime/runtime.c']),
    ('iap2_params', ['tests/iap2_params_test.cpp', 'tests/native_runtime/runtime.c']),
    ('ntb16', ['tests/ntb16_test.cpp', 'tests/native_runtime/runtime.c']),
    ('airplay_screen_codec', ['tests/airplay_screen_codec_test.c', 'components/airplay_screen/airplay_screen_codec.c', 'tests/native_runtime/runtime.c']),
    ('airplay_bplist', ['tests/airplay_bplist_test.c', 'components/airplay_rtsp/airplay_bplist.c', 'tests/native_runtime/runtime.c']),
    ('airplay_host_ui', ['tests/airplay_host_ui_test.c', 'components/airplay_control/airplay_host_ui.c', 'components/airplay_rtsp/airplay_bplist.c', 'tests/native_runtime/runtime.c']),
    ('menu_input', ['tests/menu_input_test.cpp', 'tests/native_runtime/runtime.c']),
]:
    objects = []
    for index, source in enumerate(sources):
        obj = output/f'{name}_{index}.obj'
        args = ['-std=c++17', '-fno-exceptions', '-fno-rtti'] if source.endswith('.cpp') else ['-std=c11']
        subprocess.run([str(clang), *common, *args, '-c', str(root/source), '-o', str(obj)], check=True)
        objects.append(str(obj))
    exe = output/f'{name}.exe'
    subprocess.run([str(linker), '-flavor', 'link', '/entry:main', '/subsystem:console', '/out:'+str(exe), *objects], check=True)
    result = subprocess.run([str(exe)], check=False)
    if result.returncode:
        raise SystemExit(f'FAIL {name}: native assertion or bounds check (exit {result.returncode})')
    print(f'PASS {name}')
