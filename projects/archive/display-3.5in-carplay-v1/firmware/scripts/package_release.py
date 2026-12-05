"""Prepare a complete local Release and an identity-free public source snapshot.

Never publishes, commits, tags, erases Flash, or prints authentication material.
Uses the already-built firmware; refuses an identity-free binary for the full ZIP.
"""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def zip_files(destination, entries):
    with zipfile.ZipFile(destination, 'w', zipfile.ZIP_DEFLATED) as archive:
        for name, data in sorted(entries):
            info = zipfile.ZipInfo(name)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o100644 << 16
            archive.writestr(info, data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--version', default='v0.1.0')
    args = parser.parse_args()
    if not re.fullmatch(r'v\d+\.\d+\.\d+(?:-[a-zA-Z0-9.]+)?', args.version):
        parser.error('Use a version such as v0.1.0')
    build = ROOT / '.pio/build/carplay_s3'
    if args.version != 'v' + (ROOT / 'VERSION').read_text().strip():
        raise SystemExit('Release version must match VERSION')
    image_info = subprocess.check_output(
        [sys.executable, '-m', 'esptool', '--chip', 'esp32s3', 'image-info', str(build / 'firmware.bin')],
        text=True, encoding='utf-8')
    if not re.search(r'^App version:\s*' + re.escape(args.version[1:]) + r'\s*$', image_info, re.MULTILINE):
        raise SystemExit('Firmware app version is stale; rebuild after updating VERSION')
    app = (build / 'firmware.bin').read_bytes()
    identities = [(ROOT / 'secrets/mfi' / name).read_bytes()
                  for name in ('identity.pk8', 'certificate.p7b', 'certificate.der')]
    if not all(value and value in app for value in identities):
        raise SystemExit('Full Release requires all three selected identity inputs in firmware.bin')
    if '#define CARPLAY_DIAGNOSTIC_CAPTURE 0' not in (ROOT / 'src/video_capture.h').read_text():
        raise SystemExit('Disable phone-frame diagnostic capture before packaging')

    names = subprocess.check_output(
        ['git', 'ls-files', '--cached', '--others', '--exclude-standard', '-z'], cwd=ROOT
    ).decode('utf-8').split('\0')
    source = []
    for name in sorted(set(filter(None, names))):
        path = Path(name)
        if path.parts[0] in ('.git', '.pio', 'secrets', 'external', 'artifacts'):
            raise SystemExit('Unexpected private/build path in source candidate: ' + name)
        if path.suffix.lower() in ('.pk8', '.p7b', '.der', '.pem', '.key', '.p12', '.pfx', '.elf'):
            raise SystemExit('Unexpected credential/binary path: ' + name)
        data = (ROOT / name).read_bytes()
        if any(value in data for value in identities):
            raise SystemExit('Selected authentication input found in source candidate: ' + name)
        if re.search(rb'-----BEGIN (?:[A-Z0-9]+ )?PRIVATE KEY-----', data):
            raise SystemExit('PEM private-key marker found in source candidate: ' + name)
        source.append((name, data))

    out = ROOT / 'artifacts' / ('release-' + args.version)
    out.mkdir(parents=True, exist_ok=True)
    source_zip = out / ('Carplay-S3-' + args.version + '-source.zip')
    zip_files(source_zip, source)
    full = out / 'full'
    full.mkdir(exist_ok=True)
    expected = {}
    for original, target in [('firmware.bin', 'Carplay-S3-full.bin'),
                             ('bootloader.bin', 'bootloader.bin'),
                             ('partitions.bin', 'partitions.bin')]:
        shutil.copyfile(build / original, full / target)
        expected[target] = sha(full / target)

    checks = '\n'.join("    '" + name + "' = '" + digest + "'" for name, digest in expected.items())
    preamble = '''param([Parameter(Mandatory=$true)][string]$Port, [string]$Python = 'python', [int]$Baud = 921600)
$ErrorActionPreference = 'Stop'
$expected = @{
''' + checks + '''
}
foreach ($name in $expected.Keys) {
    $path = Join-Path $PSScriptRoot $name
    if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected[$name]) {
        throw "Firmware checksum mismatch: $name"
    }
}
Push-Location $PSScriptRoot
try {
'''
    commands = {
        '升级保留设置.ps1': "    & $Python -m esptool --chip esp32s3 --port $Port --baud $Baud write-flash 0x10000 Carplay-S3-full.bin\n",
        '首次安装.ps1': "    & $Python -m esptool --chip esp32s3 --port $Port --baud $Baud write-flash 0x0 bootloader.bin 0x8000 partitions.bin 0x10000 Carplay-S3-full.bin\n",
    }
    for name, command in commands.items():
        (full / name).write_text(preamble + command +
            "    if ($LASTEXITCODE -ne 0) { throw \"esptool failed: $LASTEXITCODE\" }\n} finally { Pop-Location }\n",
            encoding='utf-8-sig', newline='\n')
    base = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT).decode().strip()
    dirty = bool(subprocess.check_output(['git', 'status', '--porcelain'], cwd=ROOT))
    (full / 'SOURCE.txt').write_text(
        f'Planned version: {args.version}\nLocal Git base: {base}\n'
        f'Working tree changes included: {dirty}\nSource snapshot: {source_zip.name}\n'
        f'Source SHA-256: {sha(source_zip)}\n'
        'Public source snapshot excludes Git history, runtime identity inputs and build output.\n'
        'Full firmware intentionally embeds the experimental identity described in docs/认证材料来源.md.\n'
        'Build and host checks passed; this font replacement has not been flashed or device-tested.\n',
        encoding='utf-8', newline='\n')
    shutil.copyfile(source_zip, full / source_zip.name)
    for name in ['docs/固件安装与升级.md', 'docs/认证材料来源.md', 'docs/验证记录.md',
                 'assets/fonts/OFL-NotoSansSC.txt', 'THIRD_PARTY_NOTICES.md', 'LICENSE']:
        target = full / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / name, target)
    (full / 'README.md').write_text(
        '# Carplay S3 完整固件\n\n'
        '本包已嵌入实验性 iAP2 软件认证身份和开源菜单点阵，无需自行提取认证文件或安装字体。\n\n'
        '请先阅读 [安装与升级](docs/固件安装与升级.md)。相同分区布局升级使用“升级保留设置.ps1”，'
        '仅写应用区；初次安装使用“首次安装.ps1”。不要整片擦除 Flash。\n\n'
        '硬件：ESP32-S3 N16R8、指定 RGB565 800×480 屏及 GT911。音频仍为诊断接收，无 I2S 出声。\n\n'
        '[认证来源](docs/认证材料来源.md) · [验证记录](docs/验证记录.md) · [第三方声明](THIRD_PARTY_NOTICES.md)\n\n'
        '字体替换后的固件完成编译与本机检查，尚未重新烧录进行设备验证。源码快照与构建对应关系见 SOURCE.txt。\n',
        encoding='utf-8', newline='\n')
    members = [(p.relative_to(full).as_posix(), p.read_bytes())
               for p in full.rglob('*') if p.is_file() and p.name != 'SHA256SUMS.txt']
    sums = ''.join(hashlib.sha256(data).hexdigest() + '  ' + name + '\n' for name, data in sorted(members))
    (full / 'SHA256SUMS.txt').write_text(sums, encoding='utf-8', newline='\n')
    members.append(('SHA256SUMS.txt', sums.encode()))
    full_zip = out / ('Carplay-S3-' + args.version + '-full.zip')
    zip_files(full_zip, members)
    (out / 'SHA256SUMS.txt').write_text(
        ''.join(sha(p) + '  ' + p.name + '\n' for p in (source_zip, full_zip)), encoding='utf-8')
    print('PASS: full firmware contains all selected identity inputs; source snapshot excludes them')
    print('Source files:', len(source))
    print('Release prepared locally:', full_zip)
    print('Source snapshot:', source_zip)


if __name__ == '__main__':
    main()
