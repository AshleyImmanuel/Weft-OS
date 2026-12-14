"""Observe the normal single-CPU UEFI boot using a disposable firmware copy."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time


def observe(qemu, firmware, variables, image, output):
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as temporary:
        run = Path(temporary)
        shutil.copyfile(variables, run / "vars.fd")
        command = [
            str(qemu.resolve()), "-nodefaults", "-no-reboot", "-display", "none",
            "-m", "256M", "-nic", "none", "-device", "VGA",
            "-drive", f"if=pflash,unit=0,format=raw,readonly=on,file={str(firmware.resolve()).replace(',', ',,')}",
            "-drive", "if=pflash,unit=1,format=raw,file=vars.fd",
            "-device", "qemu-xhci,id=xhci",
            "-drive", f"if=none,id=live,format=raw,readonly=on,file={str(image.resolve()).replace(',', ',,')}",
            "-device", "usb-storage,bus=xhci.0,drive=live,bootindex=1",
            "-serial", "file:serial.log", "-qmp", "stdio",
        ]
        with (output / "qemu.stderr").open("w") as err, subprocess.Popen(
            command, cwd=run, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=err, text=True, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)
        ) as guest:
            try:
                def response():
                    while True:
                        line = guest.stdout.readline()
                        if not line:
                            raise RuntimeError("Guest monitor closed")
                        packet = json.loads(line)
                        if "error" in packet:
                            raise RuntimeError(packet["error"])
                        if "return" in packet:
                            return packet["return"]

                def request(name, arguments=None):
                    guest.stdin.write(json.dumps({"execute": name, "arguments": arguments or {}}) + "\n")
                    guest.stdin.flush()
                    return response()

                greeting = json.loads(guest.stdout.readline())
                request("qmp_capabilities")
                serial_log = run / "serial.log"
                deadline = time.monotonic() + 45
                while time.monotonic() < deadline:
                    if serial_log.exists() and "[HW] Matrix initialized" in serial_log.read_text(errors="replace"):
                        break
                    if guest.poll() is not None:
                        raise RuntimeError("Guest exited before hardware initialization")
                    time.sleep(0.2)
                else:
                    raise RuntimeError("Hardware initialization marker timed out")
                samples = []
                for _ in range(2):
                    time.sleep(1)
                    samples.append(request("human-monitor-command", {"command-line": "info registers"}))
                (output / "registers.txt").write_text("\n".join(samples))
                serial = serial_log.read_text(errors="replace")
                root = re.search(r"Kernel (?:PML4|root active):\s*(?:0x)?([0-9a-fA-F]+)", serial)
                if root is None:
                    raise RuntimeError("Kernel root diagnostic missing")
                expected = int(root[1], 16)
                observations = []
                for sample in samples:
                    flags = int(re.search(r"\bRFL=([0-9a-fA-F]+)", sample)[1], 16)
                    cr3 = int(re.search(r"\bCR3=([0-9a-fA-F]+)", sample)[1], 16)
                    halted = int(re.search(r"\bHLT=(\d+)", sample)[1])
                    observations.append({"cr3": hex(cr3), "if_enabled": bool(flags & 0x200), "halted": halted})
                print(json.dumps({"qemu": greeting["QMP"]["version"], "serial_kernel_root": hex(expected),
                                  "samples": observations}, indent=2))
                # Phase B acceptance: hardware CR3 must equal the advertised
                # kernel root. Interrupt enablement at the halt loop is BT02,
                # deferred to the Phase C IRQ/scheduler contract (ADR-0135),
                # so it is reported but does not fail this check.
                return int(any(int(s["cr3"], 16) != expected for s in observations))
            finally:
                guest.kill()
                guest.wait()
                if (run / "serial.log").exists():
                    shutil.copyfile(run / "serial.log", output / "serial.log")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for argument in ("qemu", "firmware", "variables", "image", "output"):
        parser.add_argument(argument, type=Path)
    args = parser.parse_args()
    raise SystemExit(observe(args.qemu, args.firmware, args.variables, args.image, args.output))
