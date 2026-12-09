import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
EXE = ROOT / "build" / "bin" / "qml_memory_test.exe"


@unittest.skipUnless(EXE.exists(), "build qml_memory_test before running the integration tests")
class PageMeasurementTests(unittest.TestCase):
    def measure(self, work, *args):
        path = work / "run.json"
        subprocess.run([str(EXE), *args, "--json", str(path), "--markdown", str(work / "run.md")],
                       capture_output=True, check=True, timeout=120)
        return json.loads(path.read_text(encoding="utf8"))

    def test_component_matrix_defaults_and_control(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            run = self.measure(work, "--kind", "component")
            meta = run["meta"]
            self.assertEqual([meta[k] for k in ("warmupCycles", "measureCycles", "settleMs")],
                             [1, 3, 200])
            self.assertEqual(meta["baseline"], "natural")
            pids = {p["meta"]["pid"] for p in run["processes"]}
            self.assertEqual(len(pids), 4)
            self.assertNotIn(run["control"]["meta"]["pid"], pids)
            self.assertEqual(len(run["control"]["cycles"]), 3)
            self.assertEqual(len(run["cycles"]), 12)
            for row in run["strategies"]:
                self.assertEqual(row["supported"], not row["key"].startswith("release_resources"))
                self.assertIsInstance(row["snapshots"], dict)
                self.assertIsInstance(row["deltas"], dict)
                if row["supported"]:
                    self.assertIsNone(row["deltas"]["sgCost"])
                    self.assertEqual(row["deltas"]["createCost"]["privateUsage"],
                                     row["snapshots"]["afterCreate"]["privateUsage"]
                                     - row["snapshots"]["base"]["privateUsage"])
                else:
                    self.assertEqual((row["snapshots"], row["deltas"]), ({}, {}))
            subprocess.run([sys.executable, str(ROOT / "scripts/build_report.py"), "--results", tmp,
                            "--out", str(work / "summary.md")], check=True, capture_output=True)
            summary = (work / "summary.md").read_text(encoding="utf8")
            self.assertIn("空操作对照", summary)
            self.assertIn("## 7. 结论与建议", summary)
            chapters = [line for line in summary.splitlines() if line.startswith("## ")]
            self.assertEqual([line.split()[1] for line in chapters], [f"{i}." for i in range(9)])

    def test_view_readback_and_optional_probes(self):
        with tempfile.TemporaryDirectory() as tmp:
            data = self.measure(Path(tmp), "--strategy", "delete_later_deferred", "--cycles", "1",
                                "--settle-ms", "5", "--trim-baseline", "--regions", "--gpu-memory")
            row = data["strategies"][0]
            self.assertEqual(data["meta"]["baseline"], "trimmed")
            self.assertTrue(row["supported"])
            self.assertIsInstance(row["vanishedRegions"], int)
            self.assertGreater(row["snapshots"]["readback"]["workingSet"], 0)
            self.assertGreater(data["processEnd"]["peakPrivateUsage"], 0)
            snap = row["snapshots"]["afterRender"]
            for segment in ("gpuLocal", "gpuNonLocal"):
                count = snap[segment + "Adapters"]
                self.assertLessEqual(count, snap["gpuAdapterCount"])
                self.assertEqual(snap[segment + "Bytes"] is None, count == 0)

    def test_worker_timeout_is_reported(self):
        proc = subprocess.run([str(EXE), "--worker-timeout-sec", "1", "--settle-ms", "5000"],
                              capture_output=True, timeout=20)
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn(b"1000 ms", proc.stderr)


if __name__ == "__main__":
    unittest.main()
