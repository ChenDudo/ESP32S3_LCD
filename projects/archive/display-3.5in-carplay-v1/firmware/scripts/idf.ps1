# 本工程专用 ESP-IDF 环境（Gitee 的 IDF v5.5.5 + dl.espressif.com 工具链）
# 用法：
#   .\scripts\idf.ps1 -B build build
#   .\scripts\idf.ps1 -B build -p COM6 -b 460800 flash
#   .\scripts\idf.ps1 -B build monitor
# 说明：GitHub 直连/Release 资源在本机不可用，所以工具链走 dl.espressif.com 镜像；
#       IDF 子模块是用 codeload tarball 补的，没有 .git 元数据，构建时跳过 submodule 检查。

# 注意：不要让 EAP=Stop 把 cmake/idf 写到 stderr 的普通 message 当成终止错误（PS 5.1 的行为）
$ErrorActionPreference = 'Continue'
$env:IDF_PATH           = 'D:\esp\esp-idf-v5.5.5'
$env:IDF_TOOLS_PATH     = 'D:\esp\.espressif'
$env:IDF_PYTHON_ENV_PATH= 'D:\esp\.espressif\python_env\idf5.5_py3.13_env'
$env:IDF_SKIP_CHECK_SUBMODULES = '1'
$env:ESP_ROM_ELF_DIR    = 'D:\esp\.espressif\tools\esp-rom-elfs\20241011'

$env:PATH = (
  "$env:IDF_PYTHON_ENV_PATH\Scripts;" +
  "D:\esp\.espressif\tools\xtensa-esp-elf\esp-14.2.0_20260121\xtensa-esp-elf\bin;" +
  "D:\esp\.espressif\tools\cmake\3.30.2\bin;" +
  "D:\esp\.espressif\tools\ninja\1.12.1;" +
  "D:\esp\.espressif\tools\idf-exe\1.0.3;" +
  "D:\esp\.espressif\tools\ccache\4.12.1;" +
  $env:PATH
)

$py = "$env:IDF_PYTHON_ENV_PATH\Scripts\python.exe"
& $py "$env:IDF_PATH\tools\idf.py" @args
exit $LASTEXITCODE
