param(
    [string]$SourceDir = "third_party/nilusr",
    [string]$VendorDir = "engine_port/nilusr",
    [switch]$Force
)

$ErrorActionPreference = "Stop"

# The vendored tree is no longer a pristine mirror: it carries the WiiU/
# PowerPC port patches (SSE shim wiring in mathlib, __PPC__ arch branches,
# newlib fixes in tier0/tier1 — see git status for the full list). This
# script robocopies /E over the top of it, which silently reverts every
# one of them. Require an explicit -Force so that cannot happen by
# accident, and diff before accepting the result.
if (-not $Force) {
    throw @"
Refusing to run: this would overwrite the WiiU port patches in $VendorDir.

Re-run with -Force only if you intend to re-vendor from upstream, and
re-apply the port patches afterwards (check 'git diff' first).
"@
}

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
