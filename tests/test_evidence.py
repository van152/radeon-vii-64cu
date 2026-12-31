"""Negative controls for the offline verifier; no device access."""

import subprocess
import sys
import unittest

import verify_evidence as v


class EvidenceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.data = v.read_capture(v.EVIDENCE)
        cls.first = cls.data["first-suite.log"]

    def test_restored_cu_counts(self):
        logs = [v.check_waves(self.data[name], n) for name, n in v.SUITES.items()]
        self.assertEqual([sum(sum(table[s]) for table in logs) for s in range(4)],
                         [18412, 18363, 18421, 18440])

    def test_missing_simd(self):
        # Remove only the last CU in SE0/SIMD0 of the first dispatch.
        lines = self.first.splitlines()
        i = next(i for i, row in enumerate(lines) if row.startswith("simd trial="))
        lines[i] = lines[i].rsplit(" ", 1)[0] + " 0"
        with self.assertRaisesRegex(ValueError, "missing SIMD"):
            v.check_waves("\n".join(lines), 1)

    def test_inconsistent_lane_count(self):
        bad = self.first.replace("SE0 items: 4096", "SE0 items: 4095", 1)
        with self.assertRaisesRegex(ValueError, "wave/item mismatch"):
            v.check_waves(bad, 1)

    def test_mask_and_reset(self):
        control = self.data["control-60cu.log"]
        capture = self.data["rebind-64cu.log"]
        kernel = self.data["kernel64.log"]
        with self.assertRaisesRegex(ValueError, "mask sequence"):
            v.check_rebind(control, capture.replace("USER=80000000", "USER=00000000", 1), kernel)
        with self.assertRaisesRegex(ValueError, "fault"):
            v.check_rebind(control, capture, "GPU reset\n" + kernel)

    def test_arithmetic_failures(self):
        import tempfile
        from pathlib import Path
        parser = v.ROOT / "r7-census" / "audit.py"
        with tempfile.TemporaryDirectory() as d:
            log = Path(d) / "suite.log"
            for field, reason in (("integer_errors", "INT"), ("errors", "FMA"),
                                  ("errors16", "GEMM"), ("replica_errors", "GEMM")):
                with self.subTest(field=field):
                    log.write_text(self.first.replace(f" {field}=0", f" {field}=1", 1), encoding="utf-8")
                    result = subprocess.run([sys.executable, "-I", str(parser), str(log)],
                                            text=True, capture_output=True)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn("ValueError: " + reason, result.stderr)


if __name__ == "__main__":
    unittest.main()
