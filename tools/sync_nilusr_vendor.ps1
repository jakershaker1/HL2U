param(
    [string]$SourceDir = "third_party/nilusr",
    [string]$VendorDir = "engine_port/nilusr"
)

$ErrorActionPreference = "Stop"

if (-not (Test-Path $SourceDir)) {
    throw "Source directory not found: $SourceDir"
}

if (-not (Test-Path "$SourceDir/README.md")) {
    throw "Source directory does not look like Nilusr checkout: $SourceDir"
}

New-Item -ItemType Directory -Force -Path $VendorDir | Out-Null

robocopy $SourceDir $VendorDir /E /NFL /NDL /NJH /NJS /NP /XD .git
$robocopyExit = $LASTEXITCODE
if ($robocopyExit -ge 8) {
    throw "robocopy failed with exit code $robocopyExit"
}

if (Test-Path "$VendorDir/.git") {
    Remove-Item -Recurse -Force "$VendorDir/.git"
}

Write-Output "Vendored Nilusr synced from $SourceDir to $VendorDir"
