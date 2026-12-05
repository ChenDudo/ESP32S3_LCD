param([Parameter(ValueFromRemainingArguments=$true)][string[]]$PioArgs)
$ErrorActionPreference = 'Stop'
$env:PLATFORMIO_CORE_DIR = 'C:\pio-sm-s3'
$env:PLATFORMIO_OFFLINE = '1'
$env:PYTHONIOENCODING = 'utf-8'
$runner = 'C:\pio-sm-s3\penv\Scripts\python.exe'
if (-not (Test-Path -LiteralPath $runner)) { throw "Shared environment not found: $runner" }
Push-Location (Split-Path $PSScriptRoot -Parent)
try {
    & $runner -m platformio @PioArgs
    if ($LASTEXITCODE -ne 0) { throw "PlatformIO failed: $LASTEXITCODE" }
} finally { Pop-Location }
