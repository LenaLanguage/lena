# Windows preview of the TextMate output, with the same sample in each palette.
$ErrorActionPreference = 'Stop'
Push-Location "$PSScriptRoot/.."
try {
    Add-Type -AssemblyName System.Drawing
    $folder = (New-Item -ItemType Directory -Force ../build).FullName
    node test/themes.cjs "$folder/palettes.json"
    if ($LASTEXITCODE) {throw 'Theme checks failed'}
    $themes = Get-Content "$folder/palettes.json" -Raw | ConvertFrom-Json
    $img = [Drawing.Bitmap]::new(1292,1052)
    $g = [Drawing.Graphics]::FromImage($img)
    $g.Clear([Drawing.ColorTranslator]::FromHtml('#212431'))
    $g.TextRenderingHint = 'AntiAliasGridFit'
    $g.SmoothingMode = 'AntiAlias'
    function New-LenaBrush($hex) { [Drawing.SolidBrush]::new([Drawing.ColorTranslator]::FromHtml($hex)) }
    function Add-LenaText($t,$font,$color,$x,$y) {
        $brush = New-LenaBrush $color
        $g.DrawString($t,$font,$brush,[float]$x,[float]$y,[Drawing.StringFormat]::GenericTypographic)
        $brush.Dispose()
    }
    function Add-LenaRect($color,$x,$y,$w,$h) {
        $brush = New-LenaBrush $color
        $g.FillRectangle($brush,$x,$y,$w,$h)
        $brush.Dispose()
    }
    $fonts = foreach ($style in 'Regular','Italic','Bold','Bold, Italic') {
        [Drawing.Font]::new('Consolas',24,$style,'Pixel')
    }
    $title=[Drawing.Font]::new('Segoe UI Semibold',25,'Regular','Pixel')
    $small=[Drawing.Font]::new('Consolas',18,'Regular','Pixel')
    $dx=$g.MeasureString('0000000000',$fonts[0],2000,[Drawing.StringFormat]::GenericTypographic).Width/10
    for ($i=0;$i -lt 4;$i++) {
        $theme=$themes[$i+1]
        $c=$theme.colors
        $g.ResetTransform()
        $g.TranslateTransform((12+646*($i%2)),(12+526*[math]::Floor($i/2)))
        Add-LenaRect $c.'editor.background' 0 0 622 502
        Add-LenaRect $c.'sideBar.background' 0 0 622 68
        Add-LenaRect $c.'tab.activeBorderTop' 0 0 622 4
        Add-LenaText $theme.name $title $c.foreground 25 17
        $x=414
        foreach ($color in $theme.swatches) {
            $b=New-LenaBrush $color
            $g.FillEllipse($b,$x,26,21,21)
            $b.Dispose()
            $x+=37
        }
        for ($j=0;$j -lt $theme.lines.Count;$j++) {
            $y=86+30*$j
            if ($j -eq 6) { Add-LenaRect $c.'editor.lineHighlightBackground' 0 ($y-1) 622 30 }
            Add-LenaText ('{0,2}' -f ($j+1)) $small $c.'editorLineNumber.foreground' 19 ($y+4)
            foreach ($r in $theme.lines[$j]) {
                Add-LenaText $r.text $fonts[$r.style -band 3] $r.color (60+$dx*$r.start) $y
            }
        }
    }
    $img.Save("$PWD/preview.png",[Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose()
    $img.Dispose()
    foreach ($f in @($fonts)+@($title,$small)) { $f.Dispose() }
} finally { Pop-Location }
