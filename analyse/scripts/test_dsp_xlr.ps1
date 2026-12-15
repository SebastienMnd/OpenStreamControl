$ErrorActionPreference = 'Stop'

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$v01Root   = Resolve-Path (Join-Path $scriptDir '..\..')
$exe       = Join-Path $v01Root 'build\hsm_probe.exe'

$hercProc = Get-Process -Name 'Stream-control' -ErrorAction SilentlyContinue
if ($hercProc) {
  Write-Host "[ATTENTION] 'Stream-control.exe' est encore ouvert. Fermez-le avant de continuer." -ForegroundColor Yellow
  Read-Host "Appuyez sur Entree une fois Stream-control.exe ferme"
}

if (-not (Test-Path $exe)) {
  & (Join-Path $v01Root 'build.ps1')
}

& $exe --test-dsp
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
