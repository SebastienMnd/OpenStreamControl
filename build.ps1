param(
  [ValidateSet('Release','Debug')]
  [string]$Config = 'Release'
)

$ErrorActionPreference = 'Stop'
$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
$cmake  = 'C:\Program Files\CMake\bin\cmake.exe'
$ninja  = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'

$proj = $PSScriptRoot
$cmd  = "call `"$vcvars`" && `"$cmake`" -S `"$proj`" -B `"$proj\build`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninja`" -DCMAKE_BUILD_TYPE=$Config && `"$cmake`" --build `"$proj\build`""
cmd.exe /c $cmd
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
