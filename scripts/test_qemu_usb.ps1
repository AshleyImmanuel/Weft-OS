param (
    [ValidateRange(1, 600)][int]$TimeoutSeconds = 15,
    [string]$OvmfCode,
    [string]$OvmfVars,
    [switch]$Graphics,
    [switch]$ExpectRing3Selftest,
    [switch]$ExpectSspSelftest,
    [switch]$ExpectDiskSelftest,
    [ValidateSet("", "virtio", "virtio-modern", "ahci", "nvme")][string]$ScratchBus = "",
    [switch]$ExpectNetSelftest,
    [ValidateSet("", "virtio-net-pci", "virtio-net-modern", "e1000")][string]$NicModel = "",
    [switch]$ExpectE1000Probe,
    [switch]$ExpectAutoDhcp,
    [ValidateRange(0, 600)][int]$TimerDriftSeconds = 0,
    [string]$MkUsbPath,
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build"
$image = Join-Path $build "zefite_live_usb.img"
if (!(Test-Path -LiteralPath $image -PathType Leaf)) {
    $psExe = if ($PSVersionTable.PSVersion.Major -lt 6) { "powershell" } else { "pwsh" }
    & $psExe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "build_usb_image.ps1")
    if ($LASTEXITCODE -ne 0) { exit 1 }
}

if ($MkUsbPath) {
    $mkusb = (Get-Item -LiteralPath $MkUsbPath -ErrorAction Stop).FullName
} else {
    $mkusb = Join-Path $build "mkzefite_usb.exe"
    if (!(Test-Path -LiteralPath $mkusb -PathType Leaf)) {
        $mkusb = Join-Path $build "mkzefite_usb"
    }
    if (!$SkipBuild) {
        & cmake --build $build --target mkzefite_usb
        if ($LASTEXITCODE -ne 0) { exit 1 }
    }
}
& $mkusb --check-boot-inputs $image
if ($LASTEXITCODE -ne 0) { exit 1 }

$qemu = Get-Command qemu-system-x86_64.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
if (!$qemu) {
    $qemu = Get-Command qemu-system-x86_64 -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
}
$qemuPath = if ($qemu) { $qemu.Source } else { Join-Path $env:ProgramFiles "qemu\qemu-system-x86_64.exe" }
if (!(Test-Path -LiteralPath $qemuPath -PathType Leaf)) {
    Write-Host "[STATUS: BLOCKED] qemu-system-x86_64 is missing."
    exit 2
}
$share = Join-Path (Split-Path -Parent $qemuPath) "share"
if (!$OvmfCode) {
    foreach ($candidate in @(
        (Join-Path $share "edk2-x86_64-code.fd"),
        "/usr/share/OVMF/OVMF_CODE_4M.fd",
        "/usr/share/OVMF/OVMF_CODE.fd",
        "/usr/share/edk2/ovmf/OVMF_CODE.fd"
    )) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) { $OvmfCode = $candidate; break }
    }
}
if (!$OvmfVars) {
    foreach ($candidate in @(
        (Join-Path $share "edk2-i386-vars.fd"),
        "/usr/share/OVMF/OVMF_VARS_4M.fd",
        "/usr/share/OVMF/OVMF_VARS.fd",
        "/usr/share/edk2/ovmf/OVMF_VARS.fd"
    )) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) { $OvmfVars = $candidate; break }
    }
}
if (!(Test-Path -LiteralPath $OvmfCode -PathType Leaf) -or !(Test-Path -LiteralPath $OvmfVars -PathType Leaf)) {
    Write-Host "[STATUS: BLOCKED] Supply a matching OVMF firmware pair with -OvmfCode and -OvmfVars."
    exit 2
}

$run = New-Item -ItemType Directory -Path (Join-Path $build ("qemu-usb-" + [Guid]::NewGuid()))
$log = Join-Path $run.FullName "serial.log"
$dummy = Join-Path $run.FullName "internal.img"
$vars = Join-Path $run.FullName "vars.fd"
$proc = $null
$echoListener = $null
$echoClient = $null
$echoStream = $null
$echoBuf = New-Object byte[] 256
$echoAccepted = $false
$echoBytes = 0
$httpListener = $null
$httpClient = $null
$httpStream = $null
$httpBuf = New-Object byte[] 512
$httpReqText = ""
$httpAccepted = $false
$httpResponded = $false
$pcapPath = Join-Path $run.FullName "net.pcap"
try {
    Copy-Item -LiteralPath $OvmfVars -Destination $vars
    (Get-Item -LiteralPath $vars).IsReadOnly = $false
    $stream = [IO.File]::Open($dummy, [IO.FileMode]::CreateNew)
    try { $stream.SetLength(4MB) } finally { $stream.Dispose() }
    $before = (Get-FileHash -LiteralPath $dummy).Hash
    $codePath = (Resolve-Path -LiteralPath $OvmfCode).Path.Replace(',', ',,')
    $pflash0 = if ($codePath -match '\s') { '"if=pflash,unit=0,format=raw,readonly=on,file=' + $codePath + '"' } else { "if=pflash,unit=0,format=raw,readonly=on,file=$codePath" }
    $qemuArgs = @(
        "-nodefaults", "-nic", "none", "-no-reboot", "-display", "none", "-m", "256M",
        "-drive", $pflash0,
        "-drive", "if=pflash,unit=1,format=raw,file=vars.fd",
        "-device", "qemu-xhci,id=xhci",
        "-drive", "if=none,id=live,format=raw,readonly=on,file=../zefite_live_usb.img",
        "-device", "usb-storage,bus=xhci.0,drive=live,bootindex=1",
        "-drive", "if=none,id=internal,format=raw,readonly=on,file=internal.img",
        "-serial", "file:serial.log"
    )
    $virtioScratch = $ExpectDiskSelftest -and ($ScratchBus -eq "" -or $ScratchBus -eq "virtio" -or $ScratchBus -eq "virtio-modern")
    if (!$virtioScratch) {
        $qemuArgs += @("-device", "virtio-blk-pci,drive=internal")
    }
    if ($ExpectDiskSelftest) {
        # Disposable writable scratch disk for the boot disk write+flush
        # self-test. The virtio variant attaches the scratch as the ONLY
        # virtio-blk device (vda) and drops the read-only internal frontend;
        # its backing file stays attached for the unchanged-digest check.
        # AHCI and NVMe variants run on q35, matching the H15/H16
        # verification configurations, and keep the internal virtio disk.
        $scratchStream = [IO.File]::Open((Join-Path $run.FullName "scratch.img"), [IO.FileMode]::CreateNew)
        try { $scratchStream.SetLength(16MB) } finally { $scratchStream.Dispose() }
        $qemuArgs += @("-drive", "if=none,id=scratch,format=raw,file=scratch.img")
        if ($ScratchBus -eq "ahci") {
            $qemuArgs = @("-machine", "q35") + $qemuArgs
            $qemuArgs += @("-device", "ide-hd,drive=scratch")
        } elseif ($ScratchBus -eq "nvme") {
            $qemuArgs = @("-machine", "q35") + $qemuArgs
            $qemuArgs += @("-device", "nvme,drive=scratch,serial=ZFSELFTEST")
        } elseif ($ScratchBus -eq "virtio-modern") {
            $qemuArgs += @("-device", "virtio-blk-pci,drive=scratch,disable-legacy=on,disable-modern=off")
        } else {
            $qemuArgs += @("-device", "virtio-blk-pci,drive=scratch")
        }
    }
    if ($Graphics) { $qemuArgs += @("-device", "VGA") }
    $effectiveNic = $NicModel
    if (!$effectiveNic) {
        if ($ExpectNetSelftest -or $ExpectAutoDhcp) {
            $effectiveNic = "virtio-net-pci"
        } elseif ($ExpectE1000Probe) {
            $effectiveNic = "e1000"
        }
    }
    if ($effectiveNic) {
        $nicDevice = if ($effectiveNic -eq "virtio-net-modern") {
            "virtio-net-pci,disable-legacy=on,disable-modern=off"
        } else {
            $effectiveNic
        }
        if ($ExpectNetSelftest) {
            # Ephemeral loopback TCP echo (10.0.2.100:7777) and HTTP/1.1 chunked
            # health (10.0.2.100:8080) servers exposed via QEMU slirp guestfwd
            # so both legs run without external network dependencies.
            $echoListener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
            $echoListener.Start()
            $echoPort = ([System.Net.IPEndPoint]$echoListener.LocalEndpoint).Port
            $httpListener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
            $httpListener.Start()
            $httpPort = ([System.Net.IPEndPoint]$httpListener.LocalEndpoint).Port
            $qemuArgs += @(
                "-chardev", "socket,id=zfecho,host=127.0.0.1,port=$echoPort,server=off",
                "-chardev", "socket,id=zfhttp,host=127.0.0.1,port=$httpPort,server=off",
                "-netdev", "user,id=zfnet,guestfwd=tcp:10.0.2.100:7777-chardev:zfecho,guestfwd=tcp:10.0.2.100:8080-chardev:zfhttp",
                "-device", "$nicDevice,netdev=zfnet",
                "-object", "filter-dump,id=zfdump,netdev=zfnet,file=net.pcap"
            )
        } elseif ($effectiveNic -eq "virtio-net-modern") {
            $qemuArgs += @(
                "-netdev", "user,id=zfnet",
                "-device", "$nicDevice,netdev=zfnet"
            )
        } else {
            # User-mode networking (slirp) behind the selected PCI NIC model:
            # gateway 10.0.2.2 answers DHCP (leasing 10.0.2.15) and ICMP echo.
            $qemuArgs += @("-nic", "user,model=$effectiveNic")
        }
    }
    Write-Host "QEMU logs: $($run.FullName)"
    $startParams = @{
        FilePath = $qemuPath
        WorkingDirectory = $run.FullName
        ArgumentList = $qemuArgs
        PassThru = $true
        RedirectStandardError = (Join-Path $run.FullName "qemu.stderr")
    }
    if ($PSVersionTable.PSVersion.Major -lt 6 -or $IsWindows) {
        $startParams.WindowStyle = "Hidden"
    }
    $proc = Start-Process @startParams
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        if ($echoListener) {
            if (!$echoClient -and $echoListener.Pending()) {
                $echoClient = $echoListener.AcceptTcpClient()
                $echoStream = $echoClient.GetStream()
                $echoAccepted = $true
            }
            if ($echoStream -and $echoStream.DataAvailable) {
                $n = $echoStream.Read($echoBuf, 0, $echoBuf.Length)
                if ($n -gt 0) {
                    $echoBytes += $n
                    $echoStream.Write($echoBuf, 0, $n)
                    $echoStream.Flush()
                }
            }
        }
        if ($httpListener) {
            if (!$httpClient -and $httpListener.Pending()) {
                $httpClient = $httpListener.AcceptTcpClient()
                $httpStream = $httpClient.GetStream()
                $httpAccepted = $true
            }
            if ($httpStream -and !$httpResponded -and $httpStream.DataAvailable) {
                $hn = $httpStream.Read($httpBuf, 0, $httpBuf.Length)
                if ($hn -gt 0) {
                    $httpReqText += [System.Text.Encoding]::ASCII.GetString($httpBuf, 0, $hn)
                    if ($httpReqText.Contains("`r`n`r`n")) {
                        if ($httpReqText.StartsWith("GET /health HTTP/1.0`r`n")) {
                            $httpResp = "HTTP/1.1 200 OK`r`nTransfer-Encoding: chunked`r`nContent-Type: text/plain`r`n`r`n7`r`nzefite-`r`n7`r`nhttp-ok`r`n0`r`n`r`n"
                        } else {
                            $httpResp = "HTTP/1.1 400 Bad Request`r`nContent-Length: 0`r`n`r`n"
                        }
                        $respBytes = [System.Text.Encoding]::ASCII.GetBytes($httpResp)
                        $httpStream.Write($respBytes, 0, $respBytes.Length)
                        $httpStream.Flush()
                        $httpResponded = $true
                        $httpStream.Dispose(); $httpStream = $null
                        $httpClient.Dispose(); $httpClient = $null
                    }
                }
            }
        }
        $serial = Get-Content -LiteralPath $log -Raw -ErrorAction SilentlyContinue
        $booted = $serial -and $serial.Contains("[ZEFITE_KERNEL_BOOT_OK]") -and
            $serial.Contains("Boot Info Validated.")
        $rootReady = $serial -cmatch '(?m)^\[VFS\] Mounted live root read-only\r?\n\[VFS\] /etc/version: 0\.1\.0-live\r?$'
        $framebufferReady = $serial -cmatch '\[FB\] Framebuffer device fb0 initialized \([1-9][0-9]*x[1-9][0-9]*, 32 bpp\)'
        $selftestReady = $serial -cmatch '\[RING3_SELFTEST_(OK|FAIL)\]'
        $sspReady = $serial -cmatch '\[SSP_SELFTEST_TRIGGERED\]'
        $diskReady = $serial -cmatch '\[DISK_SELFTEST_(OK|FAIL)\]'
        $netReady = $serial -cmatch '\[NET_SELFTEST_(OK|FAIL)\]'
        $e1000Ready = $serial -cmatch '\[E1000\] PCI NIC initialized'
        $autoDhcpReady = $serial -cmatch '\[NET\] DHCP lease acquired: 10\.0\.2\.15 gw=10\.0\.2\.2'
        $autoDhcpFailed = $serial -cmatch '\[NET\] DHCP auto-configuration failed'
        if (($booted -and $rootReady -and (!$Graphics -or $framebufferReady) -and
                (!$ExpectRing3Selftest -or $selftestReady) -and
                (!$ExpectSspSelftest -or $sspReady) -and
                (!$ExpectDiskSelftest -or $diskReady) -and
                (!$ExpectNetSelftest -or $netReady) -and
                (!$ExpectE1000Probe -or $e1000Ready) -and
                (!$ExpectAutoDhcp -or $autoDhcpReady -or $autoDhcpFailed)) -or $proc.HasExited) { break }
        Start-Sleep -Milliseconds ($(if ($echoListener) { 50 } else { 200 }))
    } while ($timer.Elapsed.TotalSeconds -lt $TimeoutSeconds)

    if ($TimerDriftSeconds -gt 0 -and !$proc.HasExited) {
        # Sustained-run reference window (IR04): compare the guest uptime
        # advance over this wall-clock window against the wall clock itself.
        $driftWallStartMs = $timer.Elapsed.TotalMilliseconds
        $serialText = if ($serial) { $serial } else { "" }
        $armed = [regex]::Match($serialText, 'probe armed at uptime_ms=(\d+)')
        $driftGuestStartMs = if ($armed.Success) { [int64]$armed.Groups[1].Value } else { 0 }
        while ($timer.Elapsed.TotalMilliseconds - $driftWallStartMs -lt $TimerDriftSeconds * 1000) {
            if ($proc.HasExited) { break }
            Start-Sleep -Milliseconds 200
            $serial = Get-Content -LiteralPath $log -Raw -ErrorAction SilentlyContinue
        }
        $driftWallMs = $timer.Elapsed.TotalMilliseconds - $driftWallStartMs
    }
} finally {
    if ($echoStream) { $echoStream.Dispose() }
    if ($echoClient) { $echoClient.Dispose() }
    if ($echoListener) { $echoListener.Stop() }
    if ($httpStream) { $httpStream.Dispose() }
    if ($httpClient) { $httpClient.Dispose() }
    if ($httpListener) { $httpListener.Stop() }
    if ($proc) {
        if (!$proc.HasExited) { $proc.Kill() }
        $proc.WaitForExit()
        $proc.Dispose()
    }
    if (Test-Path -LiteralPath $vars) { Remove-Item -LiteralPath $vars -Force }
    if (Test-Path -LiteralPath $dummy) {
        try { $after = (Get-FileHash -LiteralPath $dummy).Hash }
        finally { Remove-Item -LiteralPath $dummy }
    }
}
if ($before -ne $after) { throw "Disposable internal disk digest changed." }
function Show-SerialTail {
    param([string]$Path)
    if (Test-Path -LiteralPath $Path) {
        Write-Host "--- serial.log tail ---"
        Get-Content -LiteralPath $Path -Tail 40 | ForEach-Object { Write-Host $_ }
    }
    $stderrLog = Join-Path (Split-Path -Parent $Path) "qemu.stderr"
    if (Test-Path -LiteralPath $stderrLog) {
        $errText = Get-Content -LiteralPath $stderrLog -Raw -ErrorAction SilentlyContinue
        if ($errText) {
            Write-Host "--- qemu.stderr ---"
            Write-Host $errText.TrimEnd()
        }
    }
    if ($ExpectNetSelftest) {
        Write-Host "echo_accepted=$echoAccepted echo_bytes=$echoBytes http_accepted=$httpAccepted http_responded=$httpResponded"
        if (Test-Path -LiteralPath $pcapPath) {
            $raw = [IO.File]::ReadAllBytes($pcapPath)
            Write-Host "--- net.pcap ($($raw.Length) bytes) ---"
            $off = 24
            $idx = 0
            while ($off + 16 -le $raw.Length -and $idx -lt 24) {
                $incl = [BitConverter]::ToUInt32($raw, $off + 8)
                $off += 16
                if ($off + $incl -gt $raw.Length) { break }
                $sliceLen = [Math]::Min([int]$incl, 64)
                $hex = ($raw[$off..($off + $sliceLen - 1)] | ForEach-Object { $_.ToString("x2") }) -join " "
                Write-Host "pkt[$idx] len=$incl : $hex"
                $off += $incl
                $idx++
            }
        }
    }
}
if (!$booted) { Show-SerialTail $log; throw "Kernel entry or boot-info validation missing from $log." }
if ($serial -notmatch '\[MMAP\] Kernel image \[0x([0-9a-f]+), 0x([0-9a-f]+)\)') {
    throw "Kernel image bounds missing from $log."
}
$imageStart = [Convert]::ToUInt64($Matches[1], 16)
$imageEnd = [Convert]::ToUInt64($Matches[2], 16)
if ($serial -notmatch 'Boot Info Address: 0x([0-9a-f]+)') { throw "Boot info address missing from $log." }
$handoff = [Convert]::ToUInt64($Matches[1], 16)
if ($handoff -lt $imageStart -or $handoff -ge $imageEnd) { throw "Boot info falls outside the kernel image in $log." }
if (!$rootReady) { Show-SerialTail $log; throw "Guest read of /etc/version from the read-only live root missing from $log." }
if ($Graphics -and !$framebufferReady) { throw "The kernel did not initialize a 32-bpp framebuffer. See $log." }
if ($ExpectRing3Selftest) {
    if ($serial -cmatch '\[RING3_SELFTEST_FAIL\]') { throw "The Ring 3 round-trip self-test reported failure. See $log." }
    if (!$serial.Contains("[RING3_SELFTEST_OK]")) { throw "The Ring 3 round-trip self-test completion marker is missing from $log." }
    if (!$serial.Contains("[RING3_SELFTEST_DONE]")) { throw "The Ring 3 round-trip self-test did not resume the boot thread. See $log." }
    Write-Host "[PASS] The kernel completed a full Ring 3 syscall/sysretq round trip through the production entry stub."
}
if ($ExpectSspSelftest) {
    if (!$serial.Contains("[SSP_SELFTEST_TRIGGERED]")) { throw "The stack-canary self-test trigger marker is missing from $log." }
    if ($serial.Contains("[SSP_SELFTEST] ERROR")) { throw "A frame with a corrupted canary returned without tripping the guard. See $log." }
    if (!$serial.Contains("Stack canary corrupted")) { throw "The canary mismatch did not reach the panic handler. See $log." }
    Write-Host "[PASS] The corrupted canary tripped __stack_chk_fail and entered the panic handler halt."
}
if ($ExpectDiskSelftest) {
    if (!$serial.Contains("[DISK_SELFTEST_TRIGGERED]")) { Show-SerialTail $log; throw "The disk write self-test did not select a writable scratch device. See $log." }
    if ($serial.Contains("[DISK_SELFTEST_FAIL]")) { Show-SerialTail $log; throw "The disk write self-test reported failure. See $log." }
    if (!$serial.Contains("[DISK_SELFTEST_OK]")) { Show-SerialTail $log; throw "The disk write self-test completion marker is missing from $log." }
    Write-Host "[PASS] The kernel wrote, flushed, verified, and restored the scratch disk last sector."
}
if ($ExpectNetSelftest) {
    if (!$serial.Contains("[NET_SELFTEST_TRIGGERED]")) { Show-SerialTail $log; throw "The DHCP wire self-test did not start a discover over $effectiveNic. See $log." }
    if ($serial.Contains("[NET_SELFTEST_FAIL]")) { Show-SerialTail $log; throw "The DHCP wire self-test reported failure. See $log." }
    if (!$serial.Contains("[NET_SELFTEST_OK]")) { Show-SerialTail $log; throw "The DHCP wire self-test completion marker is missing from $log." }
    if ($serial -notmatch '\[NET_SELFTEST_OK\] lease=10\.0\.2\.15 icmp=ok dns=ok tcp=ok http=ok') { Show-SerialTail $log; throw "The network wire self-test did not record the expected slirp lease, ICMP echo, DNS A query, TCP echo, and HTTP chunked GET results. See $log." }
    Write-Host "[PASS] The kernel completed DHCP DISCOVER..BOUND (10.0.2.15), ARP/ICMP echo, DNS A query, TCP echo, and HTTP chunked GET over the emulated $effectiveNic NIC."
}
if ($ExpectE1000Probe) {
    if ($serial -cnotmatch '\[E1000\] PCI NIC initialized') { Show-SerialTail $log; throw "The Intel e1000 PCI NIC did not initialize. See $log." }
    Write-Host "[PASS] The kernel mapped BAR0 and initialized the emulated Intel e1000 PCI NIC."
}
if ($ExpectAutoDhcp) {
    if ($serial -cnotmatch '\[NET\] Automatic DHCP discovery started on net0') { Show-SerialTail $log; throw "Production automatic DHCP discovery did not start on net0. See $log." }
    if ($serial -cmatch '\[NET\] DHCP auto-configuration failed') { Show-SerialTail $log; throw "Production automatic DHCP failed after retries. See $log." }
    if ($serial -cnotmatch '\[NET\] DHCP lease acquired: 10\.0\.2\.15 gw=10\.0\.2\.2') { Show-SerialTail $log; throw "Production automatic DHCP did not acquire the expected slirp lease (10.0.2.15 gw=10.0.2.2). See $log." }
    Write-Host "[PASS] Production boot acquired DHCP lease 10.0.2.15 gw=10.0.2.2 over $effectiveNic."
}
if ($TimerDriftSeconds -gt 0) {
    if (!$driftWallMs) { throw "The timer drift reference window did not run; QEMU exited early. See $log." }
    $serialText = if ($serial) { $serial } else { "" }
    $driftSamples = [regex]::Matches($serialText, '\[TIMER_DRIFT\] uptime_ms=(\d+)')
    if ($driftSamples.Count -lt 3) { throw "The timer drift probe produced fewer than 3 samples in $log." }
    $driftGuestMs = [int64]$driftSamples[$driftSamples.Count - 1].Groups[1].Value - $driftGuestStartMs
    $ratio = $driftGuestMs / [double]$driftWallMs
    if ($ratio -lt 0.5 -or $ratio -gt 1.5) {
        throw ("Guest uptime advanced {0} ms against a {1:0} ms wall-clock window (ratio {2:0.00}). See $log." -f $driftGuestMs, $driftWallMs, $ratio)
    }
    Write-Host ("[PASS] Guest uptime advanced {0} ms against a {1:0} ms wall-clock window over a sustained run (ratio {2:0.00})." -f $driftGuestMs, $driftWallMs, $ratio)
}
if ($Graphics) { Write-Host "[PASS] The kernel initialized the 32-bpp framebuffer on emulated VGA." }
Write-Host "[PASS] The live USB kernel accepted the firmware handoff and read /etc/version from the read-only live root. The disposable read-only disk digest matched."
exit 0
