$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root '.build/windows'
$dist = Join-Path $root 'dist'
cmake -S $PSScriptRoot -B $build -A x64
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build $build --config Release
if ($LASTEXITCODE) { exit $LASTEXITCODE }
ctest --test-dir $build -C Release --output-on-failure
if ($LASTEXITCODE) { exit $LASTEXITCODE }
New-Item -Path $dist -ItemType Directory -Force | Out-Null
Copy-Item (Join-Path $build 'Release/KeyboardClean.exe') -Destination $dist
Write-Output (Join-Path $dist 'KeyboardClean.exe')
