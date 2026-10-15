# ==============================================================================
# Zefite OS - Standalone Kernel Release Packaging Script
# Packages the freestanding kernel binary, KDK headers, linker script, and specs
# ==============================================================================
$ErrorActionPreference = "Stop"

$KernelVersion = "0.1.0"
$Arch = "x86_64"
$PackageName = "zefite-kernel-v$KernelVersion-$Arch"
$RootDir = Get-Location
$DistDir = Join-Path $RootDir "dist"
$StagingDir = Join-Path $RootDir "build\staging\$PackageName"
$ZipFile = Join-Path $DistDir "$PackageName.zip"

Write-Host "Building and verifying Zefite Kernel for standalone release..."

# Step 1: Clean build with Ninja
cmake -B build -G Ninja
if ($LASTEXITCODE -ne 0) {
    Write-Error "CMake configuration failed."
    exit $LASTEXITCODE
}

cmake --build build
if ($LASTEXITCODE -ne 0) {
    Write-Error "Kernel compilation failed."
    exit $LASTEXITCODE
}

# Step 2: Run CTest test gate to ensure 100% passing tests
Write-Host "Executing regression tests prior to packaging..."
ctest --test-dir build --output-on-failure
if ($LASTEXITCODE -ne 0) {
    Write-Error "Tests failed! Aborting release packaging."
    exit $LASTEXITCODE
}

# Step 3: Setup staging directory
if (Test-Path $StagingDir) {
    Remove-Item -Recurse -Force $StagingDir
}
New-Item -ItemType Directory -Path $StagingDir -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $StagingDir "bin") -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $StagingDir "include") -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $StagingDir "docs") -Force | Out-Null

# Step 4: Extract private debug symbols and harden release binaries (ADR-0003)
$SymbolsDir = Join-Path $RootDir "build\symbols"
if (-not (Test-Path $SymbolsDir)) {
    New-Item -ItemType Directory -Path $SymbolsDir -Force | Out-Null
}
$InternalSymFile = Join-Path $SymbolsDir "zefite_kernel.sym"
Write-Host "Extracting internal debug symbols to $InternalSymFile (private symbol store)..."
objcopy --only-keep-debug "build/zefite_kernel.exe" $InternalSymFile

$StagedElf = Join-Path $StagingDir "bin\zefite_kernel.elf"
Copy-Item "build/zefite_kernel.bin" (Join-Path $StagingDir "bin\zefite_kernel.bin")
Copy-Item "build/zefite_kernel.exe" $StagedElf
Copy-Item "kernel/arch/x86_64/linker.ld" (Join-Path $StagingDir "bin\linker.ld")

Write-Host "Stripping symbols and scrubbing compiler metadata from release binary (ADR-0003)..."
strip --strip-all $StagedElf
objcopy --remove-section=.comment --remove-section=.note $StagedElf

# Step 5: Copy KDK public headers and license
Copy-Item -Recurse "kernel/include/zefite" (Join-Path $StagingDir "include\zefite")
Copy-Item "LICENSE" (Join-Path $StagingDir "LICENSE")

# Step 6: Create Release README
$ReadmeContent = @"
# Zefite Kernel (Standalone Distribution)
Version: $KernelVersion
Architecture: $Arch
Release Date: 2026-10-15
License: Proprietary and Confidential (see LICENSE)

## Overview
This package contains the standalone, freestanding Zefite OS kernel binary, 
linker script, and Kernel Development Kit (KDK) public headers. It is intended 
for system developers, embedded engineers, and researchers who wish to boot 
or build custom userland environments on top of the Zefite kernel.

All distributed release binaries are stripped and hardened per ADR-0003.

## Directory Structure
- LICENSE             : Proprietary software license terms and conditions
- bin/
  - zefite_kernel.bin : Raw flat 64-bit kernel image (for direct loading)
  - zefite_kernel.elf : Stripped kernel executable without symbols or debug tables
  - linker.ld         : x86-64 bare-metal kernel linker script
- include/zefite/     : Public C headers for boot protocol, memory map, threads, and sync
- docs/               : Architecture decision records and boot contracts

## Boot Contract
The kernel entry point expects to be invoked in 64-bit long mode.
The entry signature adheres to:
void kernel_main(const ZefiteBootInfo *boot_info);

Detailed boot specifications are documented in docs/ADR-0001-BOOT-AND-TOOLCHAIN.md.
"@
Set-Content -Path (Join-Path $StagingDir "README.md") -Value $ReadmeContent

# Step 7: Copy Architecture Specs
Copy-Item "docs/adr/ADR-0001-BOOT-AND-TOOLCHAIN.md" (Join-Path $StagingDir "docs\ADR-0001-BOOT-AND-TOOLCHAIN.md")
Copy-Item "docs/adr/ADR-0002-STANDALONE-KERNEL-DISTRIBUTION.md" (Join-Path $StagingDir "docs\ADR-0002-STANDALONE-KERNEL-DISTRIBUTION.md")
Copy-Item "docs/adr/ADR-0003-PRIVATE-PROPRIETARY-LICENSING-AND-BINARY-HARDENING.md" (Join-Path $StagingDir "docs\ADR-0003-PRIVATE-PROPRIETARY-LICENSING-AND-BINARY-HARDENING.md")

# Step 8: Generate SHA-256 Checksums
Write-Host "Calculating SHA-256 checksums..."
$ChecksumFile = Join-Path $StagingDir "SHA256SUMS.txt"
$ChecksumLines = @()
Get-ChildItem -Path $StagingDir -Recurse -File | ForEach-Object {
    if ($_.Name -ne "SHA256SUMS.txt") {
        $hash = (Get-FileHash -Path $_.FullName -Algorithm SHA256).Hash.ToLower()
        $relPath = $_.FullName.Substring($StagingDir.Length).TrimStart('\', '/').Replace('\', '/')
        $ChecksumLines += "$hash  $relPath"
    }
}
$ChecksumLines | Out-File -FilePath $ChecksumFile -Encoding utf8

# Step 9: Package into ZIP archive in dist/
if (-not (Test-Path $DistDir)) {
    New-Item -ItemType Directory -Path $DistDir -Force | Out-Null
}
if (Test-Path $ZipFile) {
    Remove-Item -Force $ZipFile
}

Write-Host "Compressing release archive: $ZipFile..."
Compress-Archive -Path "$StagingDir\*" -DestinationPath $ZipFile

$ZipSize = (Get-Item $ZipFile).Length
Write-Host "Standalone kernel package created successfully:"
Write-Host "  Archive: $ZipFile ($ZipSize bytes)"
Write-Host "  SHA-256: $((Get-FileHash -Path $ZipFile -Algorithm SHA256).Hash.ToLower())"
exit 0
