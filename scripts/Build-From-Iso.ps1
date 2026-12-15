<#
.SYNOPSIS
  Build WWE RAW 2 Recompiled from a disc image or an already-extracted game_files/ folder.

.DESCRIPTION
  1. Unpacks the ISO to game_files/ with xdvdfs. Skipped if game_files/default.xbe
     already exists, or with -SkipExtract.
  2. Runs the xboxrecomp pipeline: xbe_parser, disasm, func_id, abi_analysis, recomp.
  3. Configures and builds the game with CMake.

  Nothing produced here may be committed: game_files/ and src/recomp/gen/ are git-ignored.

.PARAMETER IsoPath
  Disc image to unpack. Only needed when game_files/default.xbe does not exist yet.

.PARAMETER SkipExtract
  Never unpack. Stops with an error if game_files/default.xbe is missing.

.EXAMPLE
  pwsh scripts/Build-From-Iso.ps1 -IsoPath "D:\games\WWE RAW 2.iso"

.EXAMPLE
  pwsh scripts/Build-From-Iso.ps1 -SkipExtract
#>
[CmdletBinding()]
param(
    [string]$IsoPath,
    [string]$Config = "Release",
    [int]$Split = 250,
    [switch]$SkipExtract,
    [switch]$SkipPipeline
)

$ErrorActionPreference = "Stop"

$Root      = Resolve-Path (Join-Path $PSScriptRoot "..")
$Toolkit   = Join-Path $Root "external\xboxrecomp"
$GameFiles = Join-Path $Root "game_files"
$Xbe       = Join-Path $GameFiles "default.xbe"
$GenDir    = Join-Path $Root "src\recomp\gen"
$Python    = if (Get-Command py -ErrorAction SilentlyContinue) { "py", "-3" } else { "python" }

function Invoke-Py([string[]]$PyArgs) {
    Push-Location $Toolkit
    try {
        & $Python[0] @($Python | Select-Object -Skip 1) @PyArgs
        if ($LASTEXITCODE -ne 0) { throw "Python step failed: $($PyArgs -join ' ')" }
    } finally { Pop-Location }
}

$Sdl = Join-Path $Root "external\SDL\CMakeLists.txt"
if (-not (Test-Path (Join-Path $Toolkit "tools")) -or -not (Test-Path $Sdl)) {
    Write-Host "Fetching submodules..."
    git -C $Root submodule update --init --recursive
}

# 1. Unpack
if (Test-Path $Xbe) {
    Write-Host "Using existing $Xbe, skipping extraction"
} elseif ($SkipExtract) {
    throw "-SkipExtract was passed but $Xbe does not exist"
} else {
    if (-not $IsoPath) { throw "$Xbe not found. Pass -IsoPath, or extract the game to $GameFiles first" }
    if (-not (Test-Path $IsoPath)) { throw "ISO not found: $IsoPath" }
    if (-not (Get-Command xdvdfs -ErrorAction SilentlyContinue)) {
        throw "xdvdfs not found on PATH. Install it from https://github.com/antangelo/xdvdfs"
    }
    Write-Host "Unpacking $IsoPath -> $GameFiles"
    xdvdfs unpack $IsoPath $GameFiles
    if ($LASTEXITCODE -ne 0) { throw "xdvdfs failed" }
    if (-not (Test-Path $Xbe)) { throw "default.xbe not found after unpacking" }
}

# 2. Recompiler pipeline
if (-not $SkipPipeline) {
    $Analysis = Join-Path $GameFiles "wweraw2_analysis.json"
    Invoke-Py @("-m", "tools.xbe_parser", $Xbe, "--json", $Analysis)
    Invoke-Py @("-m", "tools.disasm", $Xbe, "--text-only", "--extra-sections", "D3D,D3DX,XGRPH,DSOUND,WMADEC,XMV,XPP", "-v")
    Invoke-Py @("-m", "tools.func_id", $Xbe, "-v")
    Invoke-Py @("-m", "tools.abi_analysis", $Xbe, "-v")
    New-Item -ItemType Directory -Force $GenDir | Out-Null
    Invoke-Py @("-m", "tools.recomp", $Xbe, "--all", "--split", "$Split", "--gen-dir", $GenDir)
}

# 3. Build
$Build = Join-Path $Root "build"
cmake -S $Root -B $Build -A x64
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }
cmake --build $Build --config $Config --parallel
if ($LASTEXITCODE -ne 0) { throw "Build failed" }

Write-Host "Done. Output in $Build\$Config"
