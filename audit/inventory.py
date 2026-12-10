"""Inventory a pinned checkout and identify which CMake targets consume each file."""
import csv
import json
from pathlib import Path
import re
import subprocess


def main():
    root = Path(__file__).resolve().parents[1]
    database = json.loads((root / "build/compile_commands.json").read_text())
    targets = {}
    for unit in database:
        path = Path(unit["file"]).resolve().relative_to(root).as_posix()
        command = unit["command"].replace("\\", "/")
        match = re.search(r"CMakeFiles/([^/]+)\.dir/", command)
        if match:
            targets.setdefault(path, set()).add(match[1])
    revision = "a92b987b353db6fc8e9c8b90f7a4bbc8b4d0b27e"
    tree = subprocess.check_output(["git", "ls-tree", "-rlz", "--full-tree", revision], cwd=root)
    with (root / "build/source-inventory.tsv").open("w", newline="", encoding="utf-8") as output:
        table = csv.writer(output, delimiter="\t")
        table.writerow(["tracked_path", "git_blob", "blob_bytes", "compiled_targets", "host_conditional_lines"])
        for record in tree.decode().split("\0"):
            if not record:
                continue
            header, path = record.split("\t", 1)
            _, _, blob, size = header.split()
            lines = []
            if Path(path).suffix in {".c", ".h", ".asm"}:
                source = (root / path).read_text(encoding="utf-8-sig", errors="replace")
                lines = [str(i) for i, line in enumerate(source.splitlines(), 1)
                         if re.match(r"\s*#\s*(?:if|elif)", line) and "ZEFITE_HOST_TEST" in line]
            table.writerow([path, blob, size, ",".join(sorted(targets.get(path, ()))), ",".join(lines)])


if __name__ == "__main__":
    main()
