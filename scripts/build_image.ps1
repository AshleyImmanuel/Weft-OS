# ==============================================================================
# Zefite OS - Automated VM Disk Image Build Script (Phase S13)
# Builds freestanding kernel binary, compiles image builder CLI, formats raw
# MBR-partitioned disk image with Ext2 slice, and populates boot/system files.
# ==============================================================================
$ErrorActionPreference = "Stop"

$RootDir = Get-Location
$BuildDir = Join-Path $RootDir "build"
$ImageFile = Join-Path $BuildDir "zefite_disk.img"
$ManifestFile = Join-Path $BuildDir "image_manifest.json"
$KernelBin = Join-Path $BuildDir "zefite_kernel.bin"
$MkImageExe = Join-Path $BuildDir "mkzefite_image.exe"

Write-Host "Configuring and compiling Zefite build targets..."
cmake -B build -G Ninja
if ($LASTEXITCODE -ne 0) {
    Write-Error "CMake configuration failed."
    exit $LASTEXITCODE
}

cmake --build build
if ($LASTEXITCODE -ne 0) {
    Write-Error "Build compilation failed."
    exit $LASTEXITCODE
}

if (-not (Test-Path $MkImageExe)) {
    Write-Error "Image builder executable not found: $MkImageExe"
    exit 1
}

$KernelArg = @()
if (Test-Path $KernelBin) {
    Write-Host "Found kernel binary: $KernelBin"
    $KernelArg = @("--kernel", $KernelBin)
} else {
    Write-Host "Kernel binary not found; generating image without embedded kernel payload."
}

Write-Host "Executing image builder to create deterministic 32 MiB raw disk image..."
& $MkImageExe @KernelArg --output $ImageFile --manifest $ManifestFile --size-mb 32 --deterministic

if ($LASTEXITCODE -ne 0) {
    Write-Error "Image builder failed with exit code $LASTEXITCODE"
    exit $LASTEXITCODE
}

# Verify output disk image exists and conforms to size budget
if (-not (Test-Path $ImageFile)) {
    Write-Error "Output disk image was not generated: $ImageFile"
    exit 1
}

$ImageSize = (Get-Item $ImageFile).Length
$ExpectedSize = 32 * 1024 * 1024

if ($ImageSize -ne $ExpectedSize) {
    Write-Error "Disk image size verification failed! Expected $ExpectedSize bytes, got $ImageSize bytes."
    exit 1
}

Write-Host "Disk image size verified: $ImageSize bytes (exact 32 MiB)."

if (Test-Path $ManifestFile) {
    $ManifestContent = Get-Content $ManifestFile -Raw | ConvertFrom-Json
    Write-Host "Image Manifest generated: $ManifestFile"
    Write-Host "  Partition Start LBA: $($ManifestContent.partition_start_lba)"
    Write-Host "  Partition Sectors:   $($ManifestContent.partition_sectors)"
    Write-Host "  Ext2 Block Size:     $($ManifestContent.ext2_block_size) bytes"
    Write-Host "  Deterministic:       $($ManifestContent.deterministic)"
    Write-Host "  Image SHA-256:       $($ManifestContent.image_sha256)"
    if ($ManifestContent.kernel_sha256) {
        Write-Host "  Kernel SHA-256:      $($ManifestContent.kernel_sha256)"
    }
}

Write-Host "Image build completed successfully."
exit 0
