# Judges the Smooth mode models on a game you recorded with the app (Ctrl+R):
#     powershell -ExecutionPolicy Bypass -File tools\smooth\recording.ps1 "D:\Videos\my recording.mp4"
# Give it a folder to use the newest recording in it. Everything stays on this PC: the results go in a folder next to
# the recording. Needs Python 3 with torch, numpy and pillow, and ffmpeg. Nothing in the app or its settings changes.
param([Parameter(Mandatory = $true)][string]$Recording, [int]$Count = 24, [string]$Python = 'python')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
if (-not (Test-Path -LiteralPath $Recording)) { throw "There is no file or folder at $Recording" }
$file = Get-Item -LiteralPath $Recording
if ($file.PSIsContainer) {
    $file = Get-ChildItem -LiteralPath $file.FullName -Filter *.mp4 | Sort-Object LastWriteTime | Select-Object -Last 1
    if (-not $file) { throw "There is no MP4 recording in $Recording" }
}
if (-not (Get-Command ffmpeg -ErrorAction SilentlyContinue)) { throw 'This needs ffmpeg. Install it with: winget install Gyan.FFmpeg   Then open a new terminal.' }
if (-not (Get-Command $Python -ErrorAction SilentlyContinue)) { throw 'This needs Python 3: https://www.python.org/downloads/' }
& $Python -c "import importlib.util as u, sys; sys.exit(any(u.find_spec(m) is None for m in ('torch', 'numpy', 'PIL')))"
if ($LASTEXITCODE) { throw "Python is missing a package. Install them with: $Python -m pip install torch numpy pillow" }

$out = Join-Path $file.DirectoryName ($file.BaseName + ' smooth check')
$models = 'c16-fill-start', 'c16-l2-aside-edges', 'c8-fill-start' | ForEach-Object { Join-Path $here "models\$_.txt" }
"Judging $($file.Name)"
New-Item -ItemType Directory -Force $out | Out-Null
foreach ($fast in $false, $true) {
    $name = if ($fast) { 'fastest moments' } else { 'typical moments' }
    "`n=== $name ==="
    $more = @(if ($fast) { '--fast' })
    & $Python (Join-Path $here 'judge.py') --model $models --recording $file.FullName --count $Count --out $out $more | Tee-Object -FilePath (Join-Path $out "$name.txt")
    if ($LASTEXITCODE) { throw "The judging stopped with code $LASTEXITCODE" }
}
"`nDone. The pictures and numbers are in $out"
