# ==============================================================================
# Zefite OS - Release Candidate Packaging Script (Phase R13)
# Produces a reproducible release staging tree, SHA-256 manifest, release notes,
# verification instructions, and archive without autonomous signing keys.
# PowerShell 5.1 compatible.
# ==============================================================================
param(
    [string]$Version = "0.1.0-rc1",
    [string]$Arch = "x86_64",
    [string]$BuildDir = "build",
    [string]$DistDir = "dist",
    [switch]$SkipBuild,
    [switch]$AllowUnsignedArtifacts,
    [string]$MkUsbPath
)

$ErrorActionPreference = "Stop"

$RootDir = Split-Path -Parent $PSScriptRoot
$BuildPath = if ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $RootDir $BuildDir }
$DistPath = if ([System.IO.Path]::IsPathRooted($DistDir)) { $DistDir } else { Join-Path $RootDir $DistDir }
$PackageName = "zefite-os-v$Version-$Arch"
$StagingDir = Join-Path $DistPath "staging/$PackageName"
$ZipFile = Join-Path $DistPath "$PackageName.zip"
$PinnedUtc = [DateTime]::SpecifyKind([DateTime]"2026-12-06T00:00:00", [DateTimeKind]::Utc)

Write-Host "[package_release] Preparing Zefite OS release package: $PackageName"
Write-Host "[package_release] Policy: NO autonomous production signing keys; SHA-256 + offline owner signing only."

if (-not $SkipBuild) {
    $BuildScript = Join-Path $PSScriptRoot "build.ps1"
    if (Test-Path $BuildScript) {
        Write-Host "[package_release] Running build script..."
        & powershell -ExecutionPolicy Bypass -File $BuildScript
        if ($LASTEXITCODE -ne 0) {
            throw "Build failed with exit code $LASTEXITCODE"
        }
    }
    else {
        Write-Host "[package_release] build.ps1 not found; proceeding with existing build outputs."
    }
}

$KernelBin = Join-Path $BuildPath "zefite_kernel.bin"
$KernelExe = Join-Path $BuildPath "zefite_kernel.exe"
$BootEfi = Join-Path $BuildPath "BOOTX64.EFI"
$DiskImg = Join-Path $BuildPath "zefite_disk.img"
$UsbImg = Join-Path $BuildPath "zefite_live_usb.img"
$UsbRelDest = "images/zefite_live_usb.img"
$UsbManifest = Join-Path $BuildPath "live_usb_manifest.json"
if ($MkUsbPath) {
    $MkUsbExe = (Get-Item -LiteralPath $MkUsbPath -ErrorAction Stop).FullName
} else {
    $MkUsbExe = Join-Path $BuildPath "mkzefite_usb.exe"
    if (-not (Test-Path $MkUsbExe)) {
        $MkUsbUnix = Join-Path $BuildPath "mkzefite_usb"
        if (Test-Path $MkUsbUnix) {
            $MkUsbExe = $MkUsbUnix
        }
    }
}

if (-not (Test-Path $KernelBin) -and -not $AllowUnsignedArtifacts) {
    Write-Host "[package_release] WARNING: $KernelBin not found. Staging available source/docs/metadata only."
}

# Rebuild the live USB image from the current kernel and EFI payloads instead of
# staging whatever image file happens to exist. The RC1 archive shipped an image
# containing the 512-byte mkusb stub EFI because packaging consumed a pre-built
# image without inspecting its EFI payload; the preflight below now rejects that
# class of image at packaging time.
if (Test-Path $MkUsbExe) {
    if ((Test-Path $KernelBin) -and (Test-Path $BootEfi)) {
        Write-Host "[package_release] Rebuilding deterministic live USB image from the current kernel and EFI payloads..."
        & $MkUsbExe --kernel $KernelBin --efi $BootEfi --output $UsbImg --manifest $UsbManifest --size-mb 64 --deterministic --confirm-target CONFIRM_DISPOSABLE_TARGET
        if ($LASTEXITCODE -ne 0) {
            throw "Live USB image build failed with exit code $LASTEXITCODE"
        }
    }
    if (Test-Path $UsbImg) {
        & $MkUsbExe --check-boot-inputs $UsbImg
        if ($LASTEXITCODE -ne 0) {
            throw "Boot preflight failed for $UsbImg; refusing to package an image without an executable EFI payload."
        }
        & $MkUsbExe --verify $UsbImg
        if ($LASTEXITCODE -ne 0) {
            throw "Live USB image verification failed for $UsbImg."
        }
    }
}
elseif (Test-Path $UsbImg) {
    Write-Host "[package_release] WARNING: mkzefite_usb not found; staging $UsbImg without boot preflight."
}

if (Test-Path $StagingDir) {
    Remove-Item -Recurse -Force $StagingDir
}
New-Item -ItemType Directory -Force -Path $StagingDir | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $StagingDir "bin") | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $StagingDir "images") | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $StagingDir "include") | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $StagingDir "docs/security") | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $StagingDir "docs/testing") | Out-Null

$StagedArtifacts = New-Object System.Collections.Generic.List[object]

function Add-StagedFile {
    param(
        [string]$SourcePath,
        [string]$RelDest
    )
    if (Test-Path $SourcePath) {
        $DestPath = Join-Path $StagingDir $RelDest
        $Parent = Split-Path -Parent $DestPath
        if (-not (Test-Path $Parent)) {
            New-Item -ItemType Directory -Force -Path $Parent | Out-Null
        }
        Copy-Item -Path $SourcePath -Destination $DestPath -Force
        (Get-Item $DestPath).LastWriteTimeUtc = $PinnedUtc
        $StagedArtifacts.Add([PSCustomObject]@{
            path = $RelDest.Replace('\', '/')
            size_bytes = (Get-Item $DestPath).Length
            status = "PRESENT"
        }) | Out-Null
    }
    else {
        $StagedArtifacts.Add([PSCustomObject]@{
            path = $RelDest.Replace('\', '/')
            size_bytes = 0
            status = "NOT_BUILT"
        }) | Out-Null
    }
}

# Stage kernel binaries and linker script
Add-StagedFile -SourcePath $KernelBin -RelDest "bin/zefite_kernel.bin"
Add-StagedFile -SourcePath $BootEfi -RelDest "bin/BOOTX64.EFI"
if (Test-Path $KernelExe) {
    $StagedElf = Join-Path $StagingDir "bin/zefite_kernel.elf"
    Copy-Item -Path $KernelExe -Destination $StagedElf -Force
    try {
        $stripCmd = Get-Command "strip" -ErrorAction SilentlyContinue
        if ($stripCmd) { & $stripCmd.Source --strip-all $StagedElf }
    } catch { }
    try {
        $objcopyCmd = Get-Command "objcopy" -ErrorAction SilentlyContinue
        if ($objcopyCmd) { & $objcopyCmd.Source --remove-section=.comment --remove-section=.note $StagedElf }
    } catch { }
    (Get-Item $StagedElf).LastWriteTimeUtc = $PinnedUtc
    $StagedArtifacts.Add([PSCustomObject]@{
        path = "bin/zefite_kernel.elf"
        size_bytes = (Get-Item $StagedElf).Length
        status = "PRESENT"
    }) | Out-Null
}
else {
    $StagedArtifacts.Add([PSCustomObject]@{
        path = "bin/zefite_kernel.elf"
        size_bytes = 0
        status = "NOT_BUILT"
    }) | Out-Null
}

Add-StagedFile -SourcePath (Join-Path $RootDir "kernel/arch/x86_64/linker.ld") -RelDest "bin/linker.ld"
Add-StagedFile -SourcePath $DiskImg -RelDest "images/zefite_disk.img"
Add-StagedFile -SourcePath $UsbImg -RelDest $UsbRelDest
Add-StagedFile -SourcePath (Join-Path $RootDir "LICENSE") -RelDest "LICENSE"
if (Test-Path (Join-Path $RootDir "NOTICE")) {
    Add-StagedFile -SourcePath (Join-Path $RootDir "NOTICE") -RelDest "NOTICE"
}
Add-StagedFile -SourcePath (Join-Path $RootDir "docs/known-issues.md") -RelDest "docs/known-issues.md"
Add-StagedFile -SourcePath (Join-Path $RootDir "docs/security/SECURITY_AUDIT_R11.md") -RelDest "docs/security/SECURITY_AUDIT_R11.md"
Add-StagedFile -SourcePath (Join-Path $RootDir "docs/testing/RELEASE_CHECKLIST.md") -RelDest "docs/testing/RELEASE_CHECKLIST.md"

# Stage public KDK headers
$HeadersSrc = Join-Path $RootDir "kernel/include/zefite"
if (Test-Path $HeadersSrc) {
    Copy-Item -Recurse -Force $HeadersSrc (Join-Path $StagingDir "include/zefite")
    Get-ChildItem -Path (Join-Path $StagingDir "include/zefite") -Recurse -File | ForEach-Object {
        $_.LastWriteTimeUtc = $PinnedUtc
    }
}

# Capture source revision safely without inventing values
$GitRev = "unknown"
try {
    $gitCmd = Get-Command "git" -ErrorAction SilentlyContinue
    if ($gitCmd) {
        $revOut = & $gitCmd.Source -C $RootDir rev-parse HEAD 2>$null
        if ($LASTEXITCODE -eq 0 -and $revOut) {
            $GitRev = $revOut.Trim()
        }
    }
}
catch {
}

# Release notes & verification guide (ASCII/UTF-8, zero emojis)
$ReleaseNotes = @"
# Zefite OS Release Notes ($Version)

- Package Name: $PackageName
- Architecture: $Arch
- Source Revision: $GitRev
- Reproducible Timestamp (UTC): 2026-12-06T00:00:00Z
- Signing Policy: Checksummed release staging; NO autonomous production signing keys used.

## Highlights
- General Purpose default operating mode (`GP_PROFILE_GENERAL_PURPOSE`) with signed optional packages.
- Dual-boot boot-entry manager (`bootmgr`), clean uninstall (`bootmgr_uninstall`), and update compatibility (`bootmgr_update`).
- Transactional package updates with Ed25519 signature checks and crash-recovery journal.
- See `docs/known-issues.md` and `docs/testing/RELEASE_CHECKLIST.md` for verified/partial/unverified matrix status.
"@
Set-Content -Path (Join-Path $StagingDir "RELEASE_NOTES.md") -Value $ReleaseNotes -Encoding Ascii

$VerifyDoc = @"
# Zefite OS Release Verification Instructions

## 1. Security Notice (No Autonomous Production Signing Keys)
This package was generated by `scripts/package_release.ps1` using deterministic SHA-256 integrity manifests.
No production private signing keys are stored in the repository or accessed autonomously by build scripts.
For official distribution, the release owner verifies `SHA256SUMS.txt` and signs the archive/manifest out-of-band using an offline hardware-backed signing key.

## 2. Verify Extracted Release Files (PowerShell)
```powershell
Get-Content SHA256SUMS.txt | ForEach-Object {
    $parts = $_ -split '\s+', 2
    $expected = $parts[0].ToLower()
    $file = $parts[1]
    $actual = (Get-FileHash -Path $file -Algorithm SHA256).Hash.ToLower()
    if ($expected -ne $actual) {
        throw "Checksum mismatch: $file"
    }
}
Write-Host "All SHA-256 checksums verified."
```

## 3. Verify Extracted Release Files (Linux / POSIX)
```sh
sha256sum -c SHA256SUMS.txt
```

## 4. Verify Detached Owner Signature (If Provided Out-of-Band)
When an official `SHA256SUMS.txt.sig` or `.asc` detached signature is published separately by the owner:
- Verify the detached signature against the pinned public release key before trusting `SHA256SUMS.txt`.
"@
Set-Content -Path (Join-Path $StagingDir "VERIFY_RELEASE.md") -Value $VerifyDoc -Encoding Ascii

# Write reproducible metadata JSON
$MetaObj = [ordered]@{
    package_name = $PackageName
    version = $Version
    architecture = $Arch
    source_revision = $GitRev
    pinned_utc = "2026-12-06T00:00:00Z"
    signing_mode = "CHECKSUM_ONLY_NO_AUTONOMOUS_PRODUCTION_KEYS"
    artifacts = $StagedArtifacts
}
$MetaJsonPath = Join-Path $StagingDir "RELEASE_METADATA.json"
$MetaObj | ConvertTo-Json -Depth 5 | Set-Content -Path $MetaJsonPath -Encoding Ascii

# Normalize timestamps on generated docs before hashing & archiving
@("RELEASE_NOTES.md", "VERIFY_RELEASE.md", "RELEASE_METADATA.json") | ForEach-Object {
    (Get-Item (Join-Path $StagingDir $_)).LastWriteTimeUtc = $PinnedUtc
}

# Generate deterministic sorted SHA256SUMS.txt
$ChecksumFile = Join-Path $StagingDir "SHA256SUMS.txt"
$AllFiles = Get-ChildItem -Path $StagingDir -Recurse -File |
    Where-Object { $_.Name -ne "SHA256SUMS.txt" } |
    Sort-Object { $_.FullName.Substring($StagingDir.Length).TrimStart('\', '/').Replace('\', '/') }

$ChecksumLines = New-Object System.Collections.Generic.List[string]
foreach ($f in $AllFiles) {
    $hash = (Get-FileHash -Path $f.FullName -Algorithm SHA256).Hash.ToLower()
    $relPath = $f.FullName.Substring($StagingDir.Length).TrimStart('\', '/').Replace('\', '/')
    $ChecksumLines.Add("$hash  $relPath")
}
Set-Content -Path $ChecksumFile -Value $ChecksumLines -Encoding Ascii
(Get-Item $ChecksumFile).LastWriteTimeUtc = $PinnedUtc

if (-not (Test-Path $DistPath)) {
    New-Item -ItemType Directory -Force -Path $DistPath | Out-Null
}
if (Test-Path $ZipFile) {
    Remove-Item -Force $ZipFile
}

Compress-Archive -Path (Join-Path $StagingDir "*") -DestinationPath $ZipFile -CompressionLevel Optimal
$ZipSize = (Get-Item $ZipFile).Length
$ZipHash = (Get-FileHash -Path $ZipFile -Algorithm SHA256).Hash.ToLower()

$ArchiveChecksumFile = "$ZipFile.sha256"
Set-Content -Path $ArchiveChecksumFile -Value "$ZipHash  $PackageName.zip" -Encoding Ascii

Write-Host "[package_release] Release archive created:"
Write-Host "  Archive:  $ZipFile ($ZipSize bytes)"
Write-Host "  SHA-256:  $ZipHash"
Write-Host "  Manifest: $ChecksumFile ($($ChecksumLines.Count) entries)"
exit 0
