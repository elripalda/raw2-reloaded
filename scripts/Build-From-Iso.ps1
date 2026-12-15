<#
.SYNOPSIS
  Build WWE RAW 2 Recompiled from your own disc image.

.DESCRIPTION
  1. Unpacks the ISO to game_files/ with xdvdfs (skipped if already unpacked).
  2. Checks the SHA-256 of default.xbe against the supported build.
  3. Runs the xboxrecomp pipeline: xbe_parser, disasm, func_id, abi_analysis, recomp.
  4. Configures and builds the game with CMake.

  Nothing produced here may be committed: game_files/ and src/recomp/gen/ are git-ignored.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$IsoPath,
    [string]$Config = "Release",
    [int]$Split = 250,
    [switch]$SkipHashCheck,
    [switch]$SkipPipeline
)

$ErrorActionPreference = "Stop"

# Supported build: North American retail default.xbe (title ID 0x5451000D).
$ExpectedXbeSha256 = "c0c2dafef57b43e5e832cf6279a482b59aa6fe1fb76199d10d5ccb3188a197f9"  # WWE RAW 2, USA retail v1, 2003-08-06

$Root      = Resolve-Path (Join-Path $PSScriptRoot "..")
$Toolkit   = Join-Path $Root "external\xboxrecomp"
$GameFiles = Join-Path $Root "game_files"
$Xbe       = Join-Path $GameFiles "default.xbe"
$Unpacked  = Join-Path $GameFiles ".unpacked"   # written only after a full, successful unpack
$GenDir    = Join-Path $Root "src\recomp\gen"
$Python    = if (Get-Command py -ErrorAction SilentlyContinue) { "py", "-3" } else { "python" }

function Invoke-Py([string[]]$PyArgs) {
    Push-Location $Toolkit
    try {
        & $Python[0] @($Python | Select-Object -Skip 1) @PyArgs
        if ($LASTEXITCODE -ne 0) { throw "Python step failed: $($PyArgs -join ' ')" }
    } finally { Pop-Location }
}

if (-not (Test-Path (Join-Path $Toolkit "tools"))) {
    Write-Host "Fetching xboxrecomp submodule..."
    git -C $Root submodule update --init --recursive
}

# 1. Unpack (a lone default.xbe is not enough: the game data must be there too)
if (-not (Test-Path $Unpacked)) {
    if (-not (Test-Path $IsoPath)) { throw "ISO not found: $IsoPath" }
    if (-not (Get-Command xdvdfs -ErrorAction SilentlyContinue)) {
        throw "xdvdfs not found on PATH. Install it from https://github.com/antangelo/xdvdfs"
    }
    Write-Host "Unpacking $IsoPath -> $GameFiles"
    xdvdfs unpack $IsoPath $GameFiles
    if ($LASTEXITCODE -ne 0) { throw "xdvdfs failed" }
    if (-not (Test-Path $Xbe)) { throw "default.xbe not found after unpacking" }
    Set-Content -Path $Unpacked -Value (Get-Date -Format o)
}

# 2. Hash check
$Hash = (Get-FileHash -Algorithm SHA256 $Xbe).Hash.ToLowerInvariant()
Write-Host "default.xbe SHA-256: $Hash"
if ($ExpectedXbeSha256 -and -not $SkipHashCheck -and $Hash -ne $ExpectedXbeSha256) {
    throw "Unsupported default.xbe (expected $ExpectedXbeSha256). Use a USA retail dump, or pass -SkipHashCheck at your own risk."
}

# 3. Recompiler pipeline
if (-not $SkipPipeline) {
    $Analysis = Join-Path $GameFiles "wweraw2_analysis.json"
    Invoke-Py @("-m", "tools.xbe_parser", $Xbe, "--json", $Analysis)
    Invoke-Py @("-m", "tools.disasm", $Xbe, "--text-only", "--extra-sections", "D3D,D3DX,XGRPH,DSOUND,WMADEC,XMV,XPP", "-v")
    Invoke-Py @("-m", "tools.func_id", $Xbe, "-v")
    Invoke-Py @("-m", "tools.abi_analysis", $Xbe, "-v")
    New-Item -ItemType Directory -Force $GenDir | Out-Null
    Invoke-Py @("-m", "tools.recomp", $Xbe, "--all", "--split", "$Split", "--gen-dir", $GenDir)
}

# 4. Build
$Build = Join-Path $Root "build"
cmake -S $Root -B $Build -G "Visual Studio 17 2022" -A x64
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }
cmake --build $Build --config $Config --parallel
if ($LASTEXITCODE -ne 0) { throw "Build failed" }

Write-Host "Done. Output in $Build\$Config"
