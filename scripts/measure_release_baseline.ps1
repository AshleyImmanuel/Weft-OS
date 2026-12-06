# ==============================================================================
# Zefite OS - Release Performance, Reliability & Size Baseline Harness (Phase R12)
# Measures source tree, build outputs, debug symbols, disk/USB images, caches,
# and optional test/QEMU runtimes separately without inventing metrics.
# PowerShell 5.1 compatible.
# ==============================================================================
param(
    [string]$BuildDir = "build",
    [string]$DistDir = "dist",
    [int]$Iterations = 3,
    [switch]$RunHostBaselineTests,
    [switch]$IncludeQemu,
    [string]$OutputJson = ""
)

$ErrorActionPreference = "Stop"

$RootDir = Split-Path -Parent $PSScriptRoot
$BuildPath = if ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $RootDir $BuildDir }
$DistPath = if ([System.IO.Path]::IsPathRooted($DistDir)) { $DistDir } else { Join-Path $RootDir $DistDir }
if (-not (Test-Path $DistPath)) {
    New-Item -ItemType Directory -Force -Path $DistPath | Out-Null
}
if ($OutputJson -eq "") {
    $OutputJson = Join-Path $DistPath "BASELINE_REPORT_R12.json"
}

function Get-DirBytesSafe {
    param([string]$Path, [string[]]$ExcludeTopDirs = @())
    if (-not (Test-Path $Path)) {
        return 0
    }
    $sum = [int64]0
    Get-ChildItem -Path $Path -Force -ErrorAction SilentlyContinue | ForEach-Object {
        if ($_.PSIsContainer) {
            if ($ExcludeTopDirs -contains $_.Name) {
                return
            }
            $sub = Get-ChildItem -Path $_.FullName -Recurse -File -Force -ErrorAction SilentlyContinue |
                Measure-Object -Property Length -Sum
            if ($sub.Sum) { $sum += [int64]$sub.Sum }
        }
        else {
            $sum += [int64]$_.Length
        }
    }
    return $sum
}

function Get-FileMetric {
    param([string]$Path)
    if (Test-Path $Path) {
        $item = Get-Item $Path
        $hash = (Get-FileHash -Path $Path -Algorithm SHA256).Hash.ToLower()
        return [ordered]@{
            status = "PRESENT"
            size_bytes = [int64]$item.Length
            sha256 = $hash
        }
    }
    return [ordered]@{
        status = "NOT_BUILT"
        size_bytes = [int64]0
        sha256 = ""
    }
}

Write-Host "[measure_release_baseline] Measuring repository and build footprint separately..."

# 1. Separate size buckets per SIZE_BUDGETS_AND_CODE_HYGIENE / AGENTS.md
$SourceTreeBytes = Get-DirBytesSafe -Path $RootDir -ExcludeTopDirs @("build", "dist", ".git", ".wake")
$BuildOutputBytes = Get-DirBytesSafe -Path $BuildPath
$DebugSymbolsBytes = Get-DirBytesSafe -Path (Join-Path $BuildPath "symbols")
$DistOutputBytes = Get-DirBytesSafe -Path $DistPath

$KernelBinMetric = Get-FileMetric -Path (Join-Path $BuildPath "zefite_kernel.bin")
$KernelExeMetric = Get-FileMetric -Path (Join-Path $BuildPath "zefite_kernel.exe")
$DiskImgMetric = Get-FileMetric -Path (Join-Path $BuildPath "zefite_disk.img")
$LiveUsbPath = Join-Path $BuildPath "zefite_live_usb.img"
if (-not (Test-Path $LiveUsbPath)) {
    $LiveUsbPath = Join-Path $BuildPath "zefite_usb.img"
}
$UsbImgMetric = Get-FileMetric -Path $LiveUsbPath

# 2. Host environment metadata (factual only)
$CpuName = "unknown"
$CpuCores = [Environment]::ProcessorCount
$RamBytes = [int64]0
try {
    $cpuObj = Get-CimInstance -ClassName Win32_Processor -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($cpuObj) { $CpuName = $cpuObj.Name.Trim() }
    $csObj = Get-CimInstance -ClassName Win32_ComputerSystem -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($csObj) { $RamBytes = [int64]$csObj.TotalPhysicalMemory }
}
catch {
}

$GccVersion = "not_found"
try {
    $gccCmd = Get-Command "gcc" -ErrorAction SilentlyContinue
    if (-not $gccCmd -and (Test-Path "C:\Users\USER\mingw64\mingw64\bin\gcc.exe")) {
        $gccCmd = Get-Item "C:\Users\USER\mingw64\mingw64\bin\gcc.exe" -ErrorAction SilentlyContinue
    }
    if ($gccCmd) {
        $gccSource = if ($gccCmd.PSObject.Properties["Source"]) { $gccCmd.Source } else { $gccCmd.FullName }
        $gv = & $gccSource --version 2>$null | Select-Object -First 1
        if ($gv) { $GccVersion = $gv.Trim() }
    }
}
catch {
    $GccVersion = "unavailable_in_sandbox"
}

# 3. Repeated host baseline test runs (only if requested and binary exists)
$HostRuns = New-Object System.Collections.Generic.List[object]
$HostBaselineExe = Join-Path $BuildPath "integration_tests_gp_baseline_metrics.exe"
$HostBaselineStatus = "NOT_RUN"

if ($RunHostBaselineTests) {
    if (Test-Path $HostBaselineExe) {
        $HostBaselineStatus = "PASS"
        for ($i = 1; $i -le $Iterations; $i++) {
            $sw = [System.Diagnostics.Stopwatch]::StartNew()
            $outText = & $HostBaselineExe 2>&1 | Out-String
            $rc = $LASTEXITCODE
            $sw.Stop()
            if ($rc -ne 0) {
                $HostBaselineStatus = "FAIL"
            }
            $HostRuns.Add([ordered]@{
                iteration = $i
                exit_code = $rc
                elapsed_ms = [math]::Round($sw.Elapsed.TotalMilliseconds, 2)
                output_excerpt = ($outText.Trim())
            })
        }
    }
    else {
        $HostBaselineStatus = "BLOCKED_BINARY_NOT_BUILT"
    }
}

# 4. QEMU boot timing check (only if requested)
$QemuStatus = "NOT_RUN"
$QemuElapsedMs = $null
if ($IncludeQemu) {
    $QemuScript = Join-Path $PSScriptRoot "test_qemu.ps1"
    if (Test-Path $QemuScript) {
        $swQ = [System.Diagnostics.Stopwatch]::StartNew()
        & powershell -ExecutionPolicy Bypass -File $QemuScript -TimeoutSeconds 15
        $qRc = $LASTEXITCODE
        $swQ.Stop()
        if ($qRc -eq 0) {
            $QemuStatus = "PASS"
            $QemuElapsedMs = [math]::Round($swQ.Elapsed.TotalMilliseconds, 2)
        }
        elseif ($qRc -eq 2) {
            $QemuStatus = "BLOCKED_QEMU_MISSING"
        }
        else {
            $QemuStatus = "FAIL"
        }
    }
    else {
        $QemuStatus = "BLOCKED_SCRIPT_MISSING"
    }
}

$Report = [ordered]@{
    generated_utc = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
    methodology = "Direct filesystem byte accounting + Stopwatch timing over uncached invocations; unbuilt targets labeled NOT_BUILT/NOT_RUN."
    host_environment = [ordered]@{
        os = [Environment]::OSVersion.VersionString
        cpu = $CpuName
        logical_processors = $CpuCores
        total_ram_bytes = $RamBytes
        compiler = $GccVersion
    }
    size_measurements_bytes = [ordered]@{
        source_tree_excl_build_dist_git = $SourceTreeBytes
        build_output_dir = $BuildOutputBytes
        debug_symbols_dir = $DebugSymbolsBytes
        dist_artifacts_dir = $DistOutputBytes
        kernel_raw_bin = $KernelBinMetric
        kernel_elf_exe = $KernelExeMetric
        disk_image_raw = $DiskImgMetric
        usb_image_raw = $UsbImgMetric
    }
    reliability_and_timing = [ordered]@{
        host_baseline_status = $HostBaselineStatus
        host_baseline_iterations = $HostRuns
        qemu_boot_status = $QemuStatus
        qemu_boot_elapsed_ms = $QemuElapsedMs
    }
}

$Report | ConvertTo-Json -Depth 6 | Set-Content -Path $OutputJson -Encoding Ascii

Write-Host "[measure_release_baseline] Report saved to: $OutputJson"
Write-Host "  Source tree (excl build/dist/.git): $SourceTreeBytes bytes"
Write-Host "  Build output dir:                   $BuildOutputBytes bytes"
Write-Host "  Debug symbols dir:                  $DebugSymbolsBytes bytes"
Write-Host "  Kernel raw bin:                     $($KernelBinMetric.size_bytes) bytes ($($KernelBinMetric.status))"
Write-Host "  Disk image raw:                     $($DiskImgMetric.size_bytes) bytes ($($DiskImgMetric.status))"
Write-Host "  USB image raw:                      $($UsbImgMetric.size_bytes) bytes ($($UsbImgMetric.status))"
Write-Host "  Host baseline test status:          $HostBaselineStatus"
Write-Host "  QEMU boot check status:             $QemuStatus"
exit 0
