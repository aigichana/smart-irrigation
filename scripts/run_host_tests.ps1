# Build and run the PC unit tests (needs CMake, Ninja and GCC on PATH).
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root 'build/host'

cmake -S (Join-Path $root 'host_tests') -B $build -G Ninja -DCMAKE_C_COMPILER=gcc
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
cmake --build $build
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
ctest --test-dir $build --output-on-failure
exit $LASTEXITCODE
