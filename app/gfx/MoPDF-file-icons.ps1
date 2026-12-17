# Generate Explorer resources from the same format manifest used by MoPDF.
# Run on Windows with PowerShell 7. No tools are required on the reader's PC.
using namespace System.Drawing
using namespace System.Drawing.Drawing2D
using namespace System.Drawing.Imaging
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$out = Join-Path $PSScriptRoot 'formats'
if (-not (Test-Path -LiteralPath $out)) {
    New-Item -ItemType Directory -Path $out | Out-Null
}
function New-MoRoundPath([float]$x,[float]$y,[float]$w,[float]$h,[float]$d) {
    $p = [GraphicsPath]::new()
    $p.AddArc($x,$y,$d,$d,180,90)
    $p.AddArc(($x+$w-$d),$y,$d,$d,270,90)
    $p.AddArc(($x+$w-$d),($y+$h-$d),$d,$d,0,90)
    $p.AddArc($x,($y+$h-$d),$d,$d,90,90)
    $p.CloseFigure()
    return $p
}

function New-MoFormatFrame([string]$tag,[Color]$color,[int]$size) {
    $side = $size * $(if ($size -le 64) {4} else {2})
    $canvas = [Bitmap]::new($side,$side,[PixelFormat]::Format32bppPArgb)
    $g = [Graphics]::FromImage($canvas)
    $g.SmoothingMode = 'AntiAlias'
    $g.PixelOffsetMode = 'HighQuality'
    $g.ScaleTransform(($side/100.0),($side/100.0))
    $page = [GraphicsPath]::new()
    $page.AddArc(10,3,17,17,180,90)
    $page.AddLine(18,3,60,3)
    $page.AddLine(60,3,82,25)
    $page.AddArc(65,78,17,17,0,90)
    $page.AddArc(10,78,17,17,90,90)
    $page.CloseFigure()
    $edge = [Pen]::new([Color]::FromArgb(156,120,112,134),1.7)
    $paper = [LinearGradientBrush]::new([Point]::new(10,5),[Point]::new(68,96),[Color]::White,[Color]::FromArgb(233,231,242))
    $paper.WrapMode = 'TileFlipXY'
    $ink = [SolidBrush]::new($color)
    $g.FillPath($paper,$page)
    $g.DrawPath($edge,$page)
    $g.FillPolygon($ink,[Point[]]@([Point]::new(60,3),[Point]::new(82,25),[Point]::new(60,25)))
    $band = New-MoRoundPath 4 25 71 33 9
    $g.FillPath($ink,$band)
    if ($size -ge 32) {
        $letter = [GraphicsPath]::new()
        $letter.AddString($tag,$type,1,26,[PointF]::new(0,0),[StringFormat]::GenericTypographic)
        $b = $letter.GetBounds()
        $factor = [Math]::Min((60.0/$b.Width),(19.0/$b.Height))
        $m = [Matrix]::new($factor,0,0,$factor,(39.5-$factor*($b.X+$b.Width/2)),(41.5-$factor*($b.Y+$b.Height/2)))
        $letter.Transform($m)
        $g.FillPath([Brushes]::White,$letter)
        $m.Dispose(); $letter.Dispose()
    } else {
        $g.FillRectangle([Brushes]::White,16,36,40,4)
        $g.FillRectangle([Brushes]::White,16,44,26,4)
    }
    $rule = [SolidBrush]::new([Color]::FromArgb(112,$color))
    $g.FillRectangle($rule,19,67,29,4)
    $g.FillRectangle($rule,19,77,21,4)
    # Draw the same folded M as the application icon, with a thin paper rim.
    $g.TranslateTransform(54,55)
    $g.ScaleTransform(0.66,0.66)
    $rim = New-MoRoundPath -3 -3 70 70 37
    $g.FillPath([Brushes]::White,$rim)
    $badge = New-MoRoundPath 0 0 64 64 32
    $fill = [LinearGradientBrush]::new([Point]::new(4,0),[Point]::new(56,64),[Color]::FromArgb(136,114,155),[Color]::FromArgb(95,74,112))
    $fill.WrapMode = 'TileFlipXY'
    $g.FillPath($fill,$badge)
    $marks = [Point[]]@([Point]::new(12,47),[Point]::new(12,16),[Point]::new(21,16),[Point]::new(32,31),[Point]::new(43,16),[Point]::new(52,16),[Point]::new(52,47),[Point]::new(43,47),[Point]::new(43,30),[Point]::new(32,45),[Point]::new(21,30),[Point]::new(21,47))
    $g.FillPolygon([Brushes]::White,$marks)
    $fold = [SolidBrush]::new([Color]::FromArgb(220,214,226))
    $g.FillPolygon($fold,[Point[]]@($marks[10],$marks[3],$marks[4],$marks[9]))
    foreach ($item in @($edge,$page,$paper,$band,$ink,$rule,$rim,$badge,$fill,$fold,$g)) {$item.Dispose()}
    $bitmap = [Bitmap]::new($size,$size)
    $dc = [Graphics]::FromImage($bitmap)
    $dc.InterpolationMode = 'HighQualityBicubic'
    $dc.PixelOffsetMode = 'Half'
    $dc.DrawImage($canvas,0,0,$size,$size)
    $stream = [IO.MemoryStream]::new()
    $bitmap.Save($stream,[ImageFormat]::Png)
    $bytes = $stream.ToArray()
    $dc.Dispose(); $bitmap.Dispose(); $canvas.Dispose(); $stream.Dispose()
    return ,$bytes
}

$type = [FontFamily]::new('Segoe UI')
$sizes = @(16,20,24,32,40,48,64,96,256)
$manifest = Get-Content -LiteralPath (Join-Path $PSScriptRoot '../src/MoFileTypes.inc') -Encoding UTF8
foreach ($entry in $manifest) {
    if (-not ($entry -match '^MO_FORMAT\(\d+, \w+, L"\.([a-z0-9]+)", 0x([0-9A-F]+),')) {continue}
    $name = $Matches[1]
    $accent = [ColorTranslator]::FromHtml('#'+$Matches[2])
    $data = [IO.MemoryStream]::new()
    $writer = [IO.BinaryWriter]::new($data)
    $writer.Write([uint16]0); $writer.Write([uint16]1); $writer.Write([uint16]$sizes.Count)
    $offset = 6+16*$sizes.Count
    $frames = @()
    foreach ($size in $sizes) {
        $bytes = New-MoFormatFrame $name.ToUpperInvariant() $accent $size
        $writer.Write([byte]($size%256)); $writer.Write([byte]($size%256))
        $writer.Write([uint16]0); $writer.Write([uint16]1); $writer.Write([uint16]32)
        $writer.Write([uint32]$bytes.Length); $writer.Write([uint32]$offset)
        $offset += $bytes.Length
        $frames += ,$bytes
    }
    foreach ($frame in $frames) {$writer.Write([byte[]]$frame)}
    [IO.File]::WriteAllBytes((Join-Path $out "$name.ico"),$data.ToArray())
    $writer.Dispose(); $data.Dispose()
}
$type.Dispose()
