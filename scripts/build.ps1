# Zefite OS - Automated Kernel Build Script
$ErrorActionPreference = "Stop"

Write-Host "Configuring build directory with CMake and Ninja..."
cmake -B build -G Ninja

if ($LASTEXITCODE -ne 0) {
    Write-Error "CMake configuration failed with exit code $LASTEXITCODE"
    exit $LASTEXITCODE
}

Write-Host "Compiling Zefite kernel..."
cmake --build build

if ($LASTEXITCODE -ne 0) {
    Write-Error "Kernel build failed with exit code $LASTEXITCODE"
    exit $LASTEXITCODE
}

if ((Test-Path "build/zefite_kernel.exe") -and (Test-Path "build/zefite_kernel.bin")) {
    $exeSize = (Get-Item "build/zefite_kernel.exe").Length
    $binSize = (Get-Item "build/zefite_kernel.bin").Length
    Write-Host "Build complete: build/zefite_kernel.exe ($exeSize bytes), build/zefite_kernel.bin ($binSize bytes)"
    exit 0
} else {
    Write-Error "Build finished but output binaries were not found."
    exit 1
}
