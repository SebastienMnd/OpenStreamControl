param(
    [string]$Version = "0.3.0"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$issPath = Join-Path $PSScriptRoot "OpenStreamControl.iss"
$distDir = Join-Path $root "dist"

$isccCandidates = @(
    "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
    "${env:ProgramFiles}\Inno Setup 6\ISCC.exe",
    "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
)
$iscc = $isccCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) {
    $cmd = Get-Command iscc -ErrorAction SilentlyContinue
    if ($cmd) { $iscc = $cmd.Source }
}
if (-not $iscc) {
    throw "Inno Setup 6 (ISCC.exe) introuvable. Installez-le avec: winget install JRSoftware.InnoSetup"
}

New-Item -ItemType Directory -Force -Path $distDir | Out-Null
Write-Host "[1/2] Compilation de l'installeur Windows v$Version avec Inno Setup..."
& $iscc "/DAppVersion=$Version" $issPath
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$setupExe = Join-Path $distDir "OpenStreamControl-Setup-$Version.exe"
$shaFile  = Join-Path $distDir "SHA256SUMS.txt"

Write-Host "[2/2] Generation de SHA256SUMS.txt..."
$hash = (Get-FileHash -Path $setupExe -Algorithm SHA256).Hash.ToLowerInvariant()
$name = Split-Path -Leaf $setupExe
"$hash  $name" | Set-Content -Path $shaFile -Encoding ascii

Write-Host "[OK] Installeur pret : $setupExe"
Write-Host "[OK] SHA-256         : $hash"
