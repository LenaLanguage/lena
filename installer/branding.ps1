param([string]$Logo)
Add-Type -AssemblyName System.Drawing
$img = [Drawing.Image]::FromFile($Logo)
try {
    # PNG frames in an ICO container, all from the release logo.
    $sizes = @(16,20,24,32,40,48,64,128,256)
    $out = [IO.BinaryWriter]::new([IO.File]::Create("$PWD/Lena.ico"))
    try {
        $out.Write([uint16]0)
        $out.Write([uint16]1)
        $out.Write([uint16]$sizes.Count)
        $offset = 6 + 16 * $sizes.Count
        foreach ($size in $sizes) {
            $frame = [Drawing.Bitmap]::new($size,$size)
            $ctx = [Drawing.Graphics]::FromImage($frame)
            $stream = [IO.MemoryStream]::new()
            try {
                $ctx.InterpolationMode = 'HighQualityBicubic'
                $ctx.PixelOffsetMode = 'HighQuality'
                $ctx.DrawImage($img,0,0,$size,$size)
                $frame.Save($stream,[Drawing.Imaging.ImageFormat]::Png)
                $out.Write([byte]($size % 256))
                $out.Write([byte]($size % 256))
                $out.Write([uint16]0)
                $out.Write([uint16]1)
                $out.Write([uint16]32)
                $out.Write([uint32]$stream.Length)
                $out.Write([uint32]$offset)
                $next = $out.BaseStream.Position
                $out.BaseStream.Position = $offset
                $out.Write($stream.ToArray())
                $offset += $stream.Length
                $out.BaseStream.Position = $next
            } finally { $ctx.Dispose(); $frame.Dispose(); $stream.Dispose() }
        }
    } finally { $out.Dispose() }
    foreach ($banner in $false,$true) {
        $h = if ($banner) { 58 } else { 312 }
        $bmp = [Drawing.Bitmap]::new(493,$h,[Drawing.Imaging.PixelFormat]::Format24bppRgb)
        $g = [Drawing.Graphics]::FromImage($bmp)
        try {
            $g.Clear([Drawing.Color]::White)
            $g.InterpolationMode = 'HighQualityBicubic'
            if ($banner) {
                $g.DrawImage($img,435,0,58,58)
                $g.FillRectangle([Drawing.Brushes]::Crimson,0,56,493,2)
                $bmp.Save("$PWD/banner.bmp",[Drawing.Imaging.ImageFormat]::Bmp)
            } else {
                $brush = [Drawing.SolidBrush]::new($img.GetPixel(10,10))
                $g.FillRectangle($brush,0,0,164,312)
                $brush.Dispose()
                $g.SetClip([Drawing.Rectangle]::new(0,0,164,312))
                $g.DrawImage($img,0,74,164,164)
                $g.FillRectangle([Drawing.Brushes]::Crimson,0,308,164,4)
                $bmp.Save("$PWD/dialog.bmp",[Drawing.Imaging.ImageFormat]::Bmp)
            }
        } finally { $g.Dispose(); $bmp.Dispose() }
    }
} finally { $img.Dispose() }
