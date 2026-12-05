Add-Type -AssemblyName System.Drawing
$labels = 'CarPlay S3主界面副屏地图亮度设置返回等待连接触摸音频未接功放菜单分辨率预设切换会重启流畅均衡清晰实验已自动回退底部中间上滑打开松手保存0123456789% /-+x'
$chars = $labels.ToCharArray() | Sort-Object -Unique
$fontPath = Join-Path $PSScriptRoot '../assets/fonts/CarplayS3Menu.ttf'
$manifestPath = Join-Path $PSScriptRoot '../assets/fonts/menu-font.json'
$manifest = Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
if ((Get-FileHash -LiteralPath $fontPath -Algorithm SHA256).Hash.ToLowerInvariant() -ne $manifest.sha256) {
    throw 'Menu font SHA-256 does not match the checked-in manifest.'
}
foreach ($ch in $chars) {
    if (-not $manifest.characters.Contains([string]$ch)) { throw "Font subset lacks character: $ch" }
}
$fontCollection = New-Object System.Drawing.Text.PrivateFontCollection
$fontCollection.AddFontFile((Resolve-Path -LiteralPath $fontPath).Path)
if ($fontCollection.Families.Count -ne 1) { throw 'Expected one bundled menu font family.' }
$font = New-Object System.Drawing.Font($fontCollection.Families[0], 22, [System.Drawing.FontStyle]::Regular, [System.Drawing.GraphicsUnit]::Pixel)
$lines = [System.Collections.Generic.List[string]]::new()
$lines.Add('// SPDX-License-Identifier: OFL-1.1')
$lines.Add('// Carplay S3 Menu Bitmap, derived from Noto Sans SC (22 px, weight 400).')
$lines.Add('// Copyright 2014-2021 Adobe (http://www.adobe.com/).')
$lines.Add('// Font license and provenance: assets/fonts/OFL-NotoSansSC.txt and menu-font.json.')
$lines.Add('struct MenuGlyph { uint32_t code; uint8_t advance; uint32_t rows[32]; };')
$lines.Add('static const MenuGlyph menu_glyphs[] = {')
foreach ($ch in $chars) {
    $bitmap = New-Object System.Drawing.Bitmap(32,32)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.Clear([System.Drawing.Color]::Black)
    $graphics.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::SingleBitPerPixelGridFit
    $format = [System.Drawing.StringFormat]::GenericTypographic.Clone()
    $format.FormatFlags = $format.FormatFlags -bor [System.Drawing.StringFormatFlags]::MeasureTrailingSpaces
    $advance = [int][Math]::Ceiling($graphics.MeasureString([string]$ch,$font,100,$format).Width)
    $graphics.DrawString([string]$ch,$font,[System.Drawing.Brushes]::White,0,0,$format)
    $rows = for ($y=0;$y -lt 32;$y++) {
        [uint32]$bits=0
        for ($x=0;$x -lt 32;$x++) { if ($bitmap.GetPixel($x,$y).R -gt 127) { $bits=$bits -bor ([uint32]1 -shl $x) } }
        '0x{0:x8}U' -f $bits
    }
    $lines.Add(('{0}' -f ('{'+[int]$ch+', '+$advance+', {'+($rows -join ',')+'}},')))
    $format.Dispose()
    $graphics.Dispose(); $bitmap.Dispose()
}
$lines.Add('};')
[System.IO.File]::WriteAllText((Join-Path $PSScriptRoot '../src/menu_font.h'),(($lines -join "`n") + "`n"),[System.Text.UTF8Encoding]::new($false))
$font.Dispose()
$fontCollection.Dispose()
