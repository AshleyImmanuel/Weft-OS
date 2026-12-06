# ==============================================================================
# Zefite OS - Deterministic Bootable Live USB Image Build Script (H02 / H12)
# Builds mkzefite_usb, generates a deterministic 64 MiB UEFI GPT+FAT32+Ext2 live
# image, verifies bit-for-bit reproducibility across two builds, and emits SHA-256.
# ==============================================================================
param (
    [int]$SizeMb = 64,
    [string]$Revision = "zefite-0.1.0-live",
    [switch]$VerifyDeterministic = $true,
    [string]$EfiPath,
    [string]$KernelPath,
    [string]$MkUsbPath,
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"

$RootDir = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $RootDir "build"
$ImageFile = Join-Path $BuildDir "zefite_live_usb.img"
$ImageFile2 = Join-Path $BuildDir "zefite_live_usb_recheck.img"
$ManifestFile = Join-Path $BuildDir "live_usb_manifest.json"
$ManifestFile2 = Join-Path $BuildDir "live_usb_recheck_manifest.json"
$KernelBin = if ($KernelPath) { (Get-Item -LiteralPath $KernelPath -ErrorAction Stop).FullName } else { Join-Path $BuildDir "zefite_kernel.bin" }
if ($MkUsbPath) {
    $MkUsbExe = (Get-Item -LiteralPath $MkUsbPath -ErrorAction Stop).FullName
} else {
    $MkUsbExe = Join-Path $BuildDir "mkzefite_usb.exe"
    if (-not (Test-Path $MkUsbExe)) {
        $MkUsbUnix = Join-Path $BuildDir "mkzefite_usb"
        if (Test-Path $MkUsbUnix) {
            $MkUsbExe = $MkUsbUnix
        }
    }
}
if ($EfiPath) {
    $EfiPayload = (Get-Item -LiteralPath $EfiPath -ErrorAction Stop).FullName
} else {
    $EfiPayload = Join-Path $BuildDir "BOOTX64.EFI"
}

if (-not $SkipBuild) {
    Write-Host "Configuring and compiling Zefite live USB builder..."
    cmake -S $RootDir -B $BuildDir -G Ninja
    if ($LASTEXITCODE -ne 0) {
        Write-Error "CMake configuration failed."
        exit $LASTEXITCODE
    }

    $Targets = @("mkzefite_usb")
    if (!$KernelPath) { $Targets += "zefite_kernel" }
    if (!$EfiPath) { $Targets += "zefite_efi" }
    cmake --build $BuildDir --target @Targets
    if ($LASTEXITCODE -ne 0) {
        Write-Error "Failed to build the requested live USB targets."
        exit $LASTEXITCODE
    }

    if (-not $MkUsbPath -and -not (Test-Path $MkUsbExe)) {
        $MkUsbUnix = Join-Path $BuildDir "mkzefite_usb"
        if (Test-Path $MkUsbUnix) {
            $MkUsbExe = $MkUsbUnix
        }
    }
}

if (-not (Test-Path $MkUsbExe)) {
    Write-Error "Live USB builder executable not found: $MkUsbExe"
    exit 1
}

$ConfirmToken = "CONFIRM_DISPOSABLE_TARGET"

Write-Host "Building deterministic $SizeMb MiB live USB image..."
& $MkUsbExe --kernel $KernelBin --efi $EfiPayload --output $ImageFile --manifest $ManifestFile --size-mb $SizeMb --revision $Revision --deterministic --confirm-target $ConfirmToken
if ($LASTEXITCODE -ne 0) {
    Write-Error "mkzefite_usb failed with exit code $LASTEXITCODE"
    exit $LASTEXITCODE
}

$ExpectedBytes = [int64]$SizeMb * 1024 * 1024
$ActualBytes = (Get-Item $ImageFile).Length
if ($ActualBytes -ne $ExpectedBytes) {
    Write-Error "Live USB image size mismatch: expected $ExpectedBytes bytes, got $ActualBytes bytes."
    exit 1
}

& $MkUsbExe --check-boot-inputs $ImageFile
if ($LASTEXITCODE -ne 0) {
    Write-Error "Live USB image verification failed."
    exit $LASTEXITCODE
}

if ($VerifyDeterministic) {
    Write-Host "Running second deterministic build for bit-for-bit SHA-256 comparison..."
    & $MkUsbExe --kernel $KernelBin --efi $EfiPayload --output $ImageFile2 --manifest $ManifestFile2 --size-mb $SizeMb --revision $Revision --deterministic --confirm-target $ConfirmToken
    if ($LASTEXITCODE -ne 0) {
        Write-Error "Second deterministic build failed."
        exit $LASTEXITCODE
    }
    $Hash1 = (Get-FileHash -Path $ImageFile -Algorithm SHA256).Hash
    $Hash2 = (Get-FileHash -Path $ImageFile2 -Algorithm SHA256).Hash
    Remove-Item -Force $ImageFile2 -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $ManifestFile2 -Force
    if ($Hash1 -ne $Hash2) {
        Write-Error "Determinism check FAILED: $Hash1 != $Hash2"
        exit 1
    }
    Write-Host "Determinism check PASSED: SHA-256 = $Hash1"
}

Write-Host "Live USB image build and verification completed successfully."
exit 0
