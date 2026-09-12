# Wii U CMake builds must run inside the devkitPro MSYS2 environment (path
# translation + make are only correct there — see docs/BUILD.md). This
# script just shells out to the MSYS2 bash so you can still kick it off
# from PowerShell.
$msysBash = "C:\devkitPro\msys2\usr\bin\bash.exe"

if (-not (Test-Path $msysBash)) {
    Write-Error "devkitPro MSYS2 not found at $msysBash. Install devkitPro first."
    exit 1
}

$repoRoot = (Resolve-Path "$PSScriptRoot\..").Path -replace '\\', '/' -replace '^([A-Za-z]):', '/$1'
& $msysBash -lc "cd '$repoRoot' && ./tools/build_wiiu.sh"
exit $LASTEXITCODE
