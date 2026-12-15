$ErrorActionPreference = 'Stop'

$scriptDir  = Split-Path -Parent $MyInvocation.MyCommand.Path
$v01Root    = Resolve-Path (Join-Path $scriptDir '..\..')
$resultsDir = Join-Path $v01Root 'analyse\results'
$exe        = Join-Path $v01Root 'build\hsm_probe.exe'

if (-not (Test-Path $resultsDir)) {
  New-Item -ItemType Directory -Path $resultsDir -Force | Out-Null
}

$hercProc = Get-Process -Name 'Stream-control' -ErrorAction SilentlyContinue
if ($hercProc) {
  Write-Host "[ATTENTION] 'Stream-control.exe' est encore ouvert. Fermez-le avant de continuer." -ForegroundColor Yellow
  Read-Host "Appuyez sur Entree une fois Stream-control.exe ferme"
}

if (-not (Test-Path $exe)) {
  & (Join-Path $v01Root 'build.ps1')
}

& $exe --wizard-buttons $resultsDir
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
