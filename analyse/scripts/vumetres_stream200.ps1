$ErrorActionPreference = 'Stop'

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$v01Root   = Resolve-Path (Join-Path $scriptDir '..\..')
$exe       = Join-Path $v01Root 'build\hsm_meters.exe'

if (-not (Test-Path $exe)) {
  & (Join-Path $v01Root 'build.ps1')
}

& $exe @args
