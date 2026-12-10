"""Check a disposable EFI image linked with the heap-exhaustion fixture."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
from threading import Timer
import time


def check(qemu, code, variables, image, output):
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as run:
        shutil.copyfile(variables, Path(run, "vars.fd"))
        serial = Path(run, "serial.log")
        command = [
            str(qemu.resolve()), "-nodefaults", "-no-reboot", "-nic", "none",
            "-display", "none", "-m", "256M", "-qmp", "stdio", "-serial", "file:serial.log",
            "-drive", f"if=pflash,unit=0,format=raw,readonly=on,file={str(code.resolve()).replace(',', ',,')}",
            "-drive", "if=pflash,unit=1,format=raw,file=vars.fd",
            "-device", "qemu-xhci,id=xhci",
            "-drive", f"if=none,id=live,format=raw,readonly=on,file={str(image.resolve()).replace(',', ',,')}",
            "-device", "usb-storage,bus=xhci.0,drive=live,bootindex=1",
        ]
        with subprocess.Popen(command, cwd=run, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, text=True,
                              creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)) as guest:
            try:
                deadline = time.monotonic() + 40
                while time.monotonic() < deadline and guest.poll() is None:
                    if serial.exists() and "[ZEFITE_KERNEL_BOOT_FAILED] memory" in serial.read_text(errors="replace"):
                        break
                    time.sleep(0.1)
                else:
                    raise RuntimeError("Guest did not report a memory-stage failure")
                time.sleep(0.2)
                watchdog = Timer(5, guest.kill)
                watchdog.start()
                try:
                    for request in ({"execute": "qmp_capabilities"},
                                    {"execute": "human-monitor-command",
                                     "arguments": {"command-line": "info registers"}}):
                        guest.stdin.write(json.dumps(request) + "\n")
                        guest.stdin.flush()
                        for line in guest.stdout:
                            reply = json.loads(line)
                            if "error" in reply:
                                raise RuntimeError(reply["error"])
                            if "return" in reply:
                                break
                        else:
                            raise RuntimeError("QEMU monitor closed before responding")
                    registers = reply["return"]
                finally:
                    watchdog.cancel()
                (output / "registers.log").write_text(registers)
                if not re.search(r"\bHLT=1\b", registers):
                    raise RuntimeError("Guest did not reach the boot halt")
            finally:
                if guest.poll() is None:
                    guest.kill()
                guest.wait()
                if serial.exists():
                    shutil.copyfile(serial, output / "serial.log")
    trace = (output / "serial.log").read_text(errors="replace")
    if "[HEAP] Initial frame allocation failed" not in trace:
        raise RuntimeError("Failure occurred before the heap fixture")
    if any(marker in trace for marker in ("[THREAD]", "[VFS]", "[ZEFITE_KERNEL_BOOT_OK]")):
        raise RuntimeError("Kernel continued after mandatory memory initialization failed")
    print("PASS: heap allocation failure stopped boot before tasks and readiness; guest halted.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("qemu", "code", "variables", "image", "output"):
        parser.add_argument(arg, type=Path)
    check(**vars(parser.parse_args()))
