# Zefite OS - Opaque-Box E2E Test Runner (PowerShell 5.1 compatible)
param(
    [ValidateSet("Isolated", "Integrated")]
    [string]$Mode = "Isolated",
    [string]$BuildDir = "",
    [switch]$IncludeQemu,
    [int]$QemuTimeoutSeconds = 15
)

$ErrorActionPreference = "Stop"

$mingwBin = "C:\Users\USER\mingw64\mingw64\bin"
if (Test-Path $mingwBin) {
    $env:PATH = "$mingwBin;$env:PATH"
}

$RepoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$RepoRootCMake = $RepoRoot.Replace('\', '/')

if ($Mode -eq "Isolated") {
    $ScratchRoot = Join-Path $env:TEMP ("zefite_e2e_" + [Guid]::NewGuid().ToString("N").Substring(0, 8))
    $WrapperSrc = Join-Path $ScratchRoot "src"
    $OutBuildDir = if ($BuildDir -ne "") { $BuildDir } else { Join-Path $ScratchRoot "build" }

    try {
        New-Item -ItemType Directory -Force -Path $WrapperSrc | Out-Null
        New-Item -ItemType Directory -Force -Path $OutBuildDir | Out-Null

        # Mirror ZEFITE_*_SOURCES and ZEFITE_KERNEL_FULL_CORE from root CMakeLists.txt without modifying repo files
        $rootLines = Get-Content (Join-Path $RepoRoot "CMakeLists.txt")
        $filtered = New-Object System.Collections.Generic.List[string]
        foreach ($line in $rootLines) {
            if ($line -match '^\s*add_subdirectory\s*\(') {
                continue
            }
            if ($line -match '^\s*project\s*\(') {
                $filtered.Add("project(ZefiteE2EIsolated LANGUAGES C)")
                continue
            }
            $rewritten = $line.Replace('${CMAKE_SOURCE_DIR}', '${ZEFITE_ROOT_DIR}')
            $filtered.Add($rewritten)
        }

        $wrapperLines = New-Object System.Collections.Generic.List[string]
        $wrapperLines.Add("set(ZEFITE_ROOT_DIR `"$RepoRootCMake`")")
        foreach ($l in $filtered) {
            $wrapperLines.Add($l)
        }
        $wrapperLines.Add("add_subdirectory(`"$RepoRootCMake/tests/e2e`" e2e_sub)")

        Set-Content -Path (Join-Path $WrapperSrc "CMakeLists.txt") -Value $wrapperLines -Encoding Ascii

        Write-Host "[e2e] Configuring isolated E2E build in $OutBuildDir ..."
        & cmake -S $WrapperSrc -B $OutBuildDir -G Ninja -DCMAKE_C_COMPILER=gcc
        if ($LASTEXITCODE -ne 0) {
            throw "CMake configure failed with exit code $LASTEXITCODE"
        }

        Write-Host "[e2e] Building isolated E2E targets..."
        & cmake --build $OutBuildDir
        if ($LASTEXITCODE -ne 0) {
            throw "CMake build failed with exit code $LASTEXITCODE"
        }

        Write-Host "[e2e] Running ctest in $OutBuildDir ..."
        & ctest --test-dir $OutBuildDir --output-on-failure
        if ($LASTEXITCODE -ne 0) {
            throw "ctest failed with exit code $LASTEXITCODE"
        }
    }
    finally {
        if (Test-Path $ScratchRoot) {
            Remove-Item -Recurse -Force $ScratchRoot -ErrorAction SilentlyContinue
        }
    }
}
else {
    $TargetBuildDir = if ($BuildDir -ne "") { $BuildDir } else { Join-Path $RepoRoot "build" }
    if (-not (Test-Path $TargetBuildDir)) {
        throw "Integrated build directory not found: $TargetBuildDir"
    }
    Write-Host "[e2e] Running integrated E2E ctest in $TargetBuildDir ..."
    & ctest --test-dir $TargetBuildDir --output-on-failure -R "^e2e_"
    if ($LASTEXITCODE -ne 0) {
        throw "Integrated E2E ctest failed with exit code $LASTEXITCODE"
    }
}

if ($IncludeQemu) {
    $qemuScript = Join-Path $RepoRoot "scripts\test_qemu.ps1"
    if (-not (Test-Path $qemuScript)) {
        Write-Host "[STATUS: BLOCKED] QEMU smoke script not found: $qemuScript"
    }
    else {
        Write-Host "[e2e] Running QEMU smoke check..."
        & powershell -ExecutionPolicy Bypass -File $qemuScript -TimeoutSeconds $QemuTimeoutSeconds
        $qExit = $LASTEXITCODE
        if ($qExit -eq 0) {
            Write-Host "[STATUS: PASS] QEMU smoke check passed."
        }
        elseif ($qExit -eq 2) {
            Write-Host "[STATUS: BLOCKED] QEMU smoke check blocked (qemu-system-x86_64 unavailable)."
        }
        else {
            throw "QEMU smoke check failed with exit code $qExit"
        }
    }
}

Write-Host "[e2e] All requested E2E checks completed cleanly."
exit 0
