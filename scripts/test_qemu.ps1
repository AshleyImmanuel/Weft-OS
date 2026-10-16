# Zefite OS - Automated QEMU Smoke Test Runner
param (
    [int]$TimeoutSeconds = 10
)

$ErrorActionPreference = "SilentlyContinue"

# Check for QEMU executable
$qemuCmd = Get-Command "qemu-system-x86_64" -ErrorAction SilentlyContinue
$qemuPath = ""

if ($qemuCmd) {
    $qemuPath = $qemuCmd.Source
} elseif (Test-Path "C:\Program Files\qemu\qemu-system-x86_64.exe") {
    $qemuPath = "C:\Program Files\qemu\qemu-system-x86_64.exe"
}

if (-not $qemuPath) {
    Write-Host "[STATUS: BLOCKED] qemu-system-x86_64 is not installed or not found on PATH."
    exit 2
}

# Ensure kernel binary exists
if (-not (Test-Path "build/zefite_kernel.bin")) {
    Write-Host "Kernel binary not found. Running build first..."
    & powershell -ExecutionPolicy Bypass -File scripts/build.ps1
    if ($LASTEXITCODE -ne 0) {
        Write-Error "Build failed before running smoke test."
        exit 1
    }
}

$logFile = "build/qemu_serial.log"
if (Test-Path $logFile) {
    Remove-Item -Force $logFile
}

Write-Host "Launching QEMU headlessly with serial redirection..."

# Launch QEMU headlessly with serial redirected to log file
$qemuArgs = @(
    "-kernel", "build/zefite_kernel.bin",
    "-serial", "file:$logFile",
    "-display", "none",
    "-no-reboot",
    "-m", "128M"
)

if (Test-Path "build/zefite_disk.img") {
    $qemuArgs += @("-drive", "format=raw,file=build/zefite_disk.img,if=ide")
}

$process = Start-Process -FilePath $qemuPath -ArgumentList $qemuArgs -PassThru -NoNewWindow

$elapsed = 0
$targetMarker = "[ZEFITE_KERNEL_BOOT_OK]"
$found = $false

while ($elapsed -lt $TimeoutSeconds) {
    Start-Sleep -Milliseconds 500
    $elapsed += 0.5

    if (Test-Path $logFile) {
        $content = Get-Content $logFile -Raw -ErrorAction SilentlyContinue
        if ($content -and $content.Contains($targetMarker)) {
            $found = $true
            break
        }
    }

    if ($process.HasExited) {
        break
    }
}

# Terminate QEMU process
if (-not $process.HasExited) {
    Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
}

if ($found) {
    Write-Host "[TEST PASSED] Detected boot marker: $targetMarker"
    Write-Host "Serial log contents:"
    Get-Content $logFile
    exit 0
} else {
    Write-Host "[TEST FAILED] Did not detect boot marker within $TimeoutSeconds seconds."
    if (Test-Path $logFile) {
        Write-Host "Captured serial output:"
        Get-Content $logFile
    } else {
        Write-Host "No serial output captured."
    }
    exit 1
}
