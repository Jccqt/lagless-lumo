# Times the Smooth mode models on this PC's graphics card. Run it from anywhere:
#     powershell -ExecutionPolicy Bypass -File tools\smooth\time.ps1
# Needs the .NET 10 SDK. Close games and the viewer first. Nothing in the app or its settings changes.
param([int]$Runs = 300)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
if (-not (Get-Command dotnet -ErrorAction SilentlyContinue) -or -not (dotnet --list-sdks | Select-String '^10\.')) {
    throw 'This needs the .NET 10 SDK: https://dotnet.microsoft.com/download/dotnet/10.0'
}

# Two pictures: the scene slides one way while a piece of another screenshot moves the other way.
Add-Type -AssemblyName System.Drawing
$shots = Get-ChildItem (Join-Path $here '..\..\training\screenshots\final-fantasy-resonance') -Filter *.png | Sort-Object Name
$scene = [Drawing.Image]::FromFile($shots[0].FullName)
$mover = [Drawing.Image]::FromFile($shots[-1].FullName)
$work = Join-Path ([IO.Path]::GetTempPath()) ("lumo-time-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $work | Out-Null
try {
    foreach ($t in 0, 1) {
        $picture = New-Object Drawing.Bitmap 1920, 1080, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $g = [Drawing.Graphics]::FromImage($picture)
        $g.DrawImage($scene, (New-Object Drawing.Rectangle (-60 + 24 * $t), (-40 + 10 * $t), 2112, 1188))
        $g.DrawImage($mover, (New-Object Drawing.Rectangle (900 - 80 * $t), 300, 500, 500), (New-Object Drawing.Rectangle 600, 300, 500, 500), [Drawing.GraphicsUnit]::Pixel)
        $g.Dispose()
        $data = $picture.LockBits((New-Object Drawing.Rectangle 0, 0, 1920, 1080), [Drawing.Imaging.ImageLockMode]::ReadOnly, $picture.PixelFormat)
        $bytes = New-Object byte[] (1920 * 1080 * 4)
        [Runtime.InteropServices.Marshal]::Copy($data.Scan0, $bytes, 0, $bytes.Length)
        $picture.UnlockBits($data)
        $picture.Dispose()
        [IO.File]::WriteAllBytes((Join-Path $work "$t.rgba"), $bytes)
    }
    'Graphics: ' + ((Get-CimInstance Win32_VideoController | ForEach-Object { "$($_.Name) ($($_.DriverVersion))" }) -join ', ')
    $models = 'c8-l2-mix-3-edges', 'c16-l2-mix-2', 'c8-l2-aside-edges', 'c16-l2-aside-edges' | ForEach-Object { Join-Path $here "models\$_.txt" }
    dotnet run (Join-Path $here 'shaders.cs') -- (Join-Path $here '..\..\src\shaders') "$work\0.rgba" "$work\1.rgba" "$work\unused.rgba" 1920 1080 $models --time --runs $Runs
    if ($LASTEXITCODE) { throw "The timing stopped with code $LASTEXITCODE" }
} finally {
    $scene.Dispose(); $mover.Dispose()
    foreach ($t in 0, 1) { Remove-Item (Join-Path $work "$t.rgba") -ErrorAction SilentlyContinue }
    Remove-Item $work -ErrorAction SilentlyContinue
}
