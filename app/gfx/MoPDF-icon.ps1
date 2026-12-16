# Original layered MoPDF monogram. Run with PowerShell 7 on Windows.
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
$stream=[IO.MemoryStream]::new()
$writer=[IO.BinaryWriter]::new($stream)
$sizes=@(16,20,24,32,40,48,64,96,128,256)
$writer.Write([uint16]0)
$writer.Write([uint16]1)
$writer.Write([uint16]$sizes.Count)
$imgs=@()
$offset=6+16*$sizes.Count
foreach($n in $sizes){
 $bmp=[Drawing.Bitmap]::new($n,$n)
 $g=[Drawing.Graphics]::FromImage($bmp)
 $g.SmoothingMode='AntiAlias'
 $g.PixelOffsetMode='HighQuality'
 $g.ScaleTransform(($n/64.0),($n/64.0))
 $path=[Drawing.Drawing2D.GraphicsPath]::new()
 $path.AddArc(0,0,32,32,180,90);$path.AddArc(32,0,32,32,270,90)
 $path.AddArc(32,32,32,32,0,90);$path.AddArc(0,32,32,32,90,90);$path.CloseFigure()
 # Match Mo::monogram for Wisteria Light (#755C8B), including its paper fold.
 $fill=[Drawing.Drawing2D.LinearGradientBrush]::new([Drawing.Point]::new(4,0),[Drawing.Point]::new(56,64),[Drawing.Color]::FromArgb(136,114,155),[Drawing.Color]::FromArgb(95,74,112))
 $fill.WrapMode='TileFlipXY'
 $g.FillPath($fill,$path)
 $points=[Drawing.Point[]]@([Drawing.Point]::new(12,47),[Drawing.Point]::new(12,16),[Drawing.Point]::new(21,16),[Drawing.Point]::new(32,31),[Drawing.Point]::new(43,16),[Drawing.Point]::new(52,16),[Drawing.Point]::new(52,47),[Drawing.Point]::new(43,47),[Drawing.Point]::new(43,30),[Drawing.Point]::new(32,45),[Drawing.Point]::new(21,30),[Drawing.Point]::new(21,47))
 $g.FillPolygon([Drawing.Brushes]::White,$points)
 $fold=[Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(220,214,226))
 $g.FillPolygon($fold,[Drawing.Point[]]@($points[10],$points[3],$points[4],$points[9]))
 $g.Dispose();$path.Dispose();$fill.Dispose();$fold.Dispose()
 $data=[IO.MemoryStream]::new()
 $bmp.Save($data,[Drawing.Imaging.ImageFormat]::Png)
 $bmp.Dispose()
 $writer.Write([byte]($n%256));$writer.Write([byte]($n%256))
 $writer.Write([uint16]0);$writer.Write([uint16]1);$writer.Write([uint16]32)
 $writer.Write([uint32]$data.Length);$writer.Write([uint32]$offset)
 $offset+=$data.Length
 $imgs+=,$data.ToArray();$data.Dispose()
}
foreach($i in $imgs){$writer.Write([byte[]]$i)}
[IO.File]::WriteAllBytes((Join-Path $PSScriptRoot 'MoPDF.ico'),$stream.ToArray())
$writer.Dispose();$stream.Dispose()
