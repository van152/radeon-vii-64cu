"""Read-only replay of the published Radeon VII capture. No Linux or GPU required."""

import hashlib
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
EVIDENCE = ROOT / "evidence"
SUITES = {"first-suite.log": 1, "repeat-31.log": 31}
FILES = {*SUITES, "control-60cu.log", "rebind-64cu.log", "kernel64.log",
         "opcodes.txt", "audit64.txt"}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def read_capture(base):
    data = {}
    for line in (base / "SHA256SUMS").read_text(encoding="ascii").splitlines():
        digest, name = line.split("  ", 1)
        require(name in FILES and name not in data, "unexpected manifest entry")
        raw = (base / name).read_bytes()
        require(hashlib.sha256(raw).hexdigest() == digest, f"{name}: SHA-256 mismatch")
        data[name] = raw.decode("utf-8")
    require(data.keys() == FILES, "incomplete manifest")
    return data


def check_rebind(control, capture, kernel):
    require("readback failed at c200" in control and "active_cu_number 60" in control
            and "bound: True KFD: [240]" in control, "missing 60-CU control")
    expected = []
    for count, label in enumerate(["before", "step", "step", "step", "step", "after"]):
        for se in range(4):
            user = "00000000" if se < count else "80000000"
            expected.append(f"{label} SE{se} CC=00000001 USER={user}")
    rows = [s for s in capture.splitlines() if s.startswith(("before ", "step ", "after "))]
    require(rows == expected, "unexpected per-SE mask sequence")
    for marker in ("old KFD: [240]", "unbound: True enable: 0 D-state: D0 KFD: []",
                   "unbound BIOS_SCRATCH_7=00000200", "bound: True KFD: [256]",
                   "active_cu_number 64", "active=64 bitmap=ffff,ffff,ffff,ffff"):
        require(marker in capture, f"missing rebind marker: {marker}")
    require("active_cu_number 64" in kernel and
            kernel.rstrip().endswith("reset_or_fault_lines=0"), "kernel window")
    require(not re.search(r"BACO|GPU reset|preemption failed|ring .*timeout|GPU fault|page fault",
                          kernel, re.I), "fault in captured kernel events")


def check_waves(text, suites):
    """Cross-check item counts against all four SIMD rows per SE in each dispatch."""
    rounds = re.split(r"^round=", text, flags=re.M)[1:]
    require(len(rounds) == suites * 9, "wrong dispatch count")
    totals = [[0] * 4 for _ in range(4)]
    for index, block in enumerate(rounds):
        trial = index % 3 + 1
        require(block.startswith(f"{trial} "), "trial out of order")
        for se in range(4):
            items = re.findall(rf"^SE{se} items: ([0-9 ]+)$", block, re.M)
            require(len(items) == 1, "missing or duplicate CU item row")
            lanes = list(map(int, items[0].split()))
            counted = [0] * 16
            for unit in range(4):
                key = f"simd trial={trial} se={se} unit={unit} waves: "
                rows = re.findall(rf"^{key}([0-9 ]+)$", block, re.M)
                require(len(rows) == 1, "missing or duplicate SIMD row")
                waves = list(map(int, rows[0].split()))
                require(len(waves) == 16 and min(waves) > 0, "missing SIMD coverage")
                totals[se][unit] += waves[15]
                for cu, n in enumerate(waves):
                    counted[cu] += n * 64
            require(counted == lanes, f"dispatch {index + 1}, SE{se}: wave/item mismatch")
    return totals


def main():
    data = read_capture(EVIDENCE)
    check_rebind(data["control-60cu.log"], data["rebind-64cu.log"], data["kernel64.log"])
    per_log = [check_waves(data[name], n) for name, n in SUITES.items()]
    # Run only the historical offline parser. Never import the live PCI/HSA helpers.
    cmd = [sys.executable, "-I", str(ROOT / "r7-census" / "audit.py")]
    cmd.extend(str(EVIDENCE / name) for name in SUITES)
    result = subprocess.check_output(cmd, text=True, encoding="utf-8")
    require(result.splitlines() == data["audit64.txt"].splitlines(), "audit summary differs")
    print(result, end="")
    total = 0
    for se in range(4):
        counts = [sum(parts) for parts in zip(*(table[se] for table in per_log))]
        print(f"SE{se} CU15: {counts}  total={sum(counts)}")
        total += sum(counts)
    print(f"PASS: 240 -> 256 SIMD, 288 dispatches, {total:,} waves on the four added CUs")


if __name__ == "__main__":
    main()
