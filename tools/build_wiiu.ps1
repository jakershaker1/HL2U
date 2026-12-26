# One-command Wii U build from Windows PowerShell.
# Shells into devkitPro's MSYS2 environment (where POSIX path translation and
# make are configured) and forwards options to tools/build_wiiu.sh.
#
# Examples:
#   .\tools\build_wiiu.ps1                      # Cemu build (build/)
#   .\tools\build_wiiu.ps1 -Hardware            # Real Wii U hardware release (build_hw/)
#   .\tools\build_wiiu.ps1 -Both -Package       # Build both + stage dist/HL2U-<version>-wiiu.zip
param(
    [switch]$Hardware,
    [switch]$Cemu,
    [switch]$Both,
    [switch]$Package,
    [int]$Jobs = 0,
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$ExtraArgs
)

$msysBash = if ($env:DEVKITPRO -and (Test-Path "$env:DEVKITPRO\msys2\usr\bin\bash.exe")) {
    "$env:DEVKITPRO\msys2\usr\bin\bash.exe"
} else {
    "C:\devkitPro\msys2\usr\bin\bash.exe"
}

if (-not (Test-Path $msysBash)) {
    Write-Error "devkitPro MSYS2 not found at $msysBash. Install devkitPro first."
    exit 1
}

$shArgs = @()
if ($Both) {
    $shArgs += "--both"
} elseif ($Hardware) {
    $shArgs += "--hw"
} elseif ($Cemu) {
    $shArgs += "--cemu"
}
if ($Package) {
    $shArgs += "--package"
}
if ($Jobs -gt 0) {
    $shArgs += "-j"
    $shArgs += "$Jobs"
}
if ($ExtraArgs) {
    $shArgs += $ExtraArgs
}

$argStr = ($shArgs | ForEach-Object { "'" + ($_ -replace "'", "'\\''") + "'" }) -join " "
$repoRoot = (Resolve-Path "$PSScriptRoot\..").Path -replace '\\', '/' -replace '^([A-Za-z]):', '/$1'
& $msysBash -lc "cd '$repoRoot' && ./tools/build_wiiu.sh $argStr"
exit $LASTEXITCODE
