# PRISM - PowerShell build.  Same rules as build.bat, one compiler at a time.
#   .\build.ps1                       auto-detect
#   .\build.ps1 -Compiler msvc|gcc -Static
#   .\build.ps1 -Check                 verify a built prism.exe (same as build.bat check)
param(
    [ValidateSet('auto','msvc','gcc')] [string]$Compiler = 'auto',
    [switch]$Static,
    [switch]$Clean,
    [switch]$Check
)
$ErrorActionPreference = 'Stop'
$src = @('app.c','main.c','util.c','lexer.c','parser.c','mesh.c','optimize.c','render.c',
         'png.c','deflate.c','runtime.c','term.c','win_key.c','color.c','sha256.c','update.c','tui.c')
$out = 'prism.exe'

Push-Location $PSScriptRoot
try {

if ($Clean) {
    Remove-Item -Force -ErrorAction SilentlyContinue $out, *.obj
    Write-Host 'cleaned'
    exit 0
}

# examples live in the repo root, one level up from native\
$ex = Join-Path $PSScriptRoot '..\examples'
if (-not (Test-Path (Join-Path $ex '01_sphere.prism'))) { $ex = Join-Path $PSScriptRoot 'examples' }
$exOk = Test-Path (Join-Path $ex '01_sphere.prism')

if ($Check) {
    if (-not (Test-Path $out)) { throw 'build it first: .\build.ps1' }
    if (-not $exOk) { throw 'cannot find examples\*.prism (run this from the native\ directory)' }

    Write-Host "[prism] parsing every example in $ex"
    Get-ChildItem (Join-Path $ex '*.prism') | ForEach-Object {
        & ".\$out" check $_.FullName
        if ($LASTEXITCODE -ne 0) { throw "check failed: $($_.Name)" }
    }

    Write-Host '[prism] running 04_cleanup.prism'
    $log = & ".\$out" run (Join-Path $ex '04_cleanup.prism') 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) { throw '04_cleanup.prism did not run' }
    $needles = @{
        'flipped 284 tris'                 = 'orient did not flip 284 tris'
        'gem: 90 verts / 176 tris'         = 'final gem numbers wrong'
        'volume 4.047'                     = 'volume wrong'
    }
    foreach ($n in $needles.Keys) {
        if ($log -notmatch [regex]::Escape($n)) { throw $needles[$n] }
    }

    Write-Host '[prism] dumping a UI frame'
    $tmp = if ($env:TEMP) { $env:TEMP } else { [IO.Path]::GetTempPath() }
    $frames = Join-Path $tmp 'prism_frames'
    New-Item -ItemType Directory -Force -Path $frames | Out-Null
    $dump = Join-Path $frames 'check.txt'
    & ".\$out" ui --dump $dump --size 80x24 --file (Join-Path $ex '01_sphere.prism')
    if ($LASTEXITCODE -ne 0) { throw 'ui --dump failed' }
    $firstLine = (Get-Content $dump -TotalCount 1)
    if ($firstLine -ne 'PRISMFRAME 1') { throw "frame dump is not a frame (first line: $firstLine)" }

    Write-Host '[prism] all checks passed'
    exit 0
}

if ($Compiler -eq 'auto') {
    if (Get-Command cl -ErrorAction SilentlyContinue) { $Compiler = 'msvc' }
    elseif (Get-Command gcc -ErrorAction SilentlyContinue) { $Compiler = 'gcc' }
    elseif (Get-Command clang -ErrorAction SilentlyContinue) { $Compiler = 'gcc' }
    else { throw 'no compiler on PATH (try a Developer Command Prompt, or MSYS2/w64devkit)' }
}

if ($Compiler -eq 'msvc') {
    & cl /nologo /O2 /W4 /std:c11 /utf-8 /MT /D_CRT_SECURE_NO_WARNINGS "/Fe:$out" @src
    if ($LASTEXITCODE -ne 0) { throw "cl failed ($LASTEXITCODE)" }
    Remove-Item -Force -ErrorAction SilentlyContinue *.obj
} else {
    $cc = if (Get-Command gcc -ErrorAction SilentlyContinue) { 'gcc' } else { 'clang' }
    # -static belongs with the other flags, NOT between -o and the output name
    # (splicing it after -o makes gcc read "-static" as the output file).
    $cargs = @('-std=c99','-O2','-Wall','-Wextra')
    if ($Static) { $cargs += @('-static','-static-libgcc') }
    $cargs += @('-o', $out)
    $cargs += $src
    & $cc @cargs
    if ($LASTEXITCODE -ne 0) { throw "$cc failed ($LASTEXITCODE)" }
}

Write-Host ''
Write-Host "built $out  -  try:  .\prism.exe ui ..\examples\01_sphere.prism"
Write-Host "             or:  .\build.ps1 -Check"

} finally { Pop-Location }
