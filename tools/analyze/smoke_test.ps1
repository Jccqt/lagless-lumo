# Checks LumoAnalyze.exe from file to verdict. Draws a made-up 1280x720 scene,
# lets Windows' own scaler (GDI+) stretch it to 1080p, and expects the tool to
# find 1280x720. Scenes drawn at 1080p must not be reported as stretched.
param([Parameter(Mandatory)][string]$Exe)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$work = Join-Path ([IO.Path]::GetTempPath()) ("lumo-analyze-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $work | Out-Null

function New-Scene([int]$Width, [int]$Height, [int]$Seed = 5) {
    $bitmap = New-Object Drawing.Bitmap $Width, $Height, ([Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g = [Drawing.Graphics]::FromImage($bitmap)
    $g.Clear([Drawing.Color]::FromArgb(90, 110, 130))
    $random = New-Object Random $Seed
    for ($i = 0; $i -lt 900; $i++) {
        $c = [Drawing.Color]::FromArgb($random.Next(20, 235), $random.Next(20, 235), $random.Next(20, 235))
        $x = $random.NextDouble() * $Width; $y = $random.NextDouble() * $Height
        $w = $random.Next(4, 90); $h = $random.Next(4, 90)
        if ($i % 3 -eq 0) {
            $pen = New-Object Drawing.Pen $c, 1
            $g.DrawLine($pen, [single]$x, [single]$y, [single]($x + $w * 2 - 90), [single]($y + $h * 2 - 90))
            $pen.Dispose()
        } else {
            $brush = New-Object Drawing.SolidBrush $c
            $g.FillEllipse($brush, [single]$x, [single]$y, [single]$w, [single]$h)
            $brush.Dispose()
        }
    }
    $g.Dispose()
    return $bitmap
}

try {
    $small = New-Scene 1280 720
    $big = New-Object Drawing.Bitmap 1920, 1080, ([Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g = [Drawing.Graphics]::FromImage($big)
    $g.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::Bilinear
    $g.PixelOffsetMode = [Drawing.Drawing2D.PixelOffsetMode]::Half
    $edges = New-Object Drawing.Imaging.ImageAttributes
    $edges.SetWrapMode([Drawing.Drawing2D.WrapMode]::TileFlipXY)
    $g.DrawImage($small, (New-Object Drawing.Rectangle 0, 0, 1920, 1080), 0, 0, 1280, 720,
        [Drawing.GraphicsUnit]::Pixel, $edges)
    $g.Dispose()
    $big.Save((Join-Path $work 'stretched.png'), [Drawing.Imaging.ImageFormat]::Png)
    # These once looked like two stretches in a row.
    $nativeFiles = foreach ($seed in 5, 1, 2, 10) {
        $native = New-Scene 1920 1080 $seed
        $path = Join-Path $work "native-$seed.png"
        $native.Save($path, [Drawing.Imaging.ImageFormat]::Png)
        $native.Dispose()
        $path
    }

    $out = Join-Path $work 'out'
    $stretchedText = (& $Exe (Join-Path $work 'stretched.png') --out $out) -join "`n"
    if ($LASTEXITCODE -ne 0) { throw "LumoAnalyze exited with $LASTEXITCODE" }
    $nativeText = (& $Exe @nativeFiles) -join "`n"
    if ($LASTEXITCODE -ne 0) { throw "LumoAnalyze exited with $LASTEXITCODE" }
    Write-Output $stretchedText $nativeText

    if ($stretchedText -notmatch 'drawn at 1280x720, bilinear') { throw 'The stretched scene was not found at 1280x720, bilinear.' }
    if ($nativeText -match 'recoverable|size found' -or $nativeText -notmatch 'no plain stretch found') {
        throw 'A native scene was reported as stretched.'
    }

    $recovered = New-Object Drawing.Bitmap (Join-Path $out 'stretched-recovered.png')
    $size = "$($recovered.Width)x$($recovered.Height)"
    $recovered.Dispose()
    if ($size -ne '1280x720') { throw "The recovered picture is $size." }
    if (-not (Test-Path (Join-Path $out 'stretched-leftover.png'))) { throw 'The leftover map is missing.' }
    Write-Output 'LumoAnalyze smoke test passed.'
} finally {
    Remove-Item -Recurse -Force $work
}
