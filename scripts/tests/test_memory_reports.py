import contextlib
import importlib.util
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[2]


def load_script(name):
    path = ROOT / "scripts" / "tools" / (name + ".py")
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class MemoryReportTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)

    def test_report_uses_each_inputs_sampling_method(self):
        script = ROOT / "scripts/build_report.py"
        old = ROOT / "results/view_offscreen_software_basic.json"
        out = self.work / "report.md"
        args = [sys.executable, str(script), "--results", str(self.work), "--out", str(out), "--files"]
        subprocess.run([*args, str(old)], check=True, capture_output=True)
        report = out.read_text(encoding="utf8")
        self.assertIn("历史测量口径", report)
        self.assertIn("本策略释放后", report)
        self.assertNotIn("进程末次自然采样后的诊断裁剪", report)
        modern = json.loads(old.read_text(encoding="utf8"))
        modern["meta"]["baseline"] = "natural"
        new = self.work / "new.json"
        new.write_text(json.dumps(modern), encoding="utf8")
        subprocess.run([*args, str(old), str(new)], check=True, capture_output=True)
        mixed = out.read_text(encoding="utf8")
        self.assertIn("本策略释放后", mixed)
        self.assertIn("进程末次自然采样后的诊断裁剪", mixed)
        subprocess.run([*args, str(new)], check=True, capture_output=True)
        self.assertNotIn("历史测量口径", out.read_text(encoding="utf8"))

    def test_empty_batch_preserves_previous_report(self):
        out = self.work / "report.md"
        previous = b"previous report\r\n"
        out.write_bytes(previous)
        for selection in ([], ["--files"]):
            result = subprocess.run([sys.executable, str(ROOT / "scripts/build_report.py"),
                                     "--results", str(self.work), "--out", str(out), *selection],
                                    capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(out.read_bytes(), previous)

    def test_grading_error_counts_against_requested_seeds(self):
        blind = load_script("10_blind_leak_test")
        baseline = ROOT / "results" / "blind"
        for folder in ("control", "seed000", "seed001"):
            shutil.copytree(baseline / folder, self.work / folder,
                            ignore=shutil.ignore_patterns("trace.json"))
        for seed in ("seed000", "seed001"):
            (self.work / seed / "tool" / "trace.json").touch()
        original_run = blind.run

        def grade(cmd):
            if "seed001" in cmd[-1]:
                return 2, "", "grading failed"
            return original_run(cmd)

        args = ["blind", "--reuse", "--seeds", "2", "--out", str(self.work)]
        with patch.object(sys, "argv", args), patch.object(blind, "EXE", __file__), \
                patch.object(blind, "run", grade), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(blind.main(), 1)
        report = json.loads((self.work / "report.json").read_text(encoding="utf8"))
        self.assertEqual(report["passRate"], 0.5)
        self.assertEqual(report["gradingErrors"], [{"seed": 1, "error": "grading failed"}])

    def test_diagonal_mismatch_returns_failure(self):
        compare = load_script("11_compare_blind_runs")
        base, replica = self.work / "base", self.work / "replica"
        for folder in (base, replica):
            (folder / "seed000").mkdir(parents=True)
            for name in ("report.json", "seed000/score.json"):
                shutil.copy(ROOT / "results" / "blind" / name, folder / name)
        path = replica / "report.json"
        data = json.loads(path.read_text(encoding="utf8"))
        data["confusionMatrix"]["image"]["image"]["hit"] += 1
        path.write_text(json.dumps(data), encoding="utf8")
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(compare.main(["--baseline", str(base), "--replica",
                                           str(replica), "--seeds", "1"]), 2)

    def test_negative_controls_require_valid_trace(self):
        regression = load_script("12_late_load_regression")
        for exe in ("late_load_host.exe", "late_load.dll", "memtrack_inject.exe", "MemTrack.dll"):
            (self.work / exe).touch()

        def scenario(bin_dir, outdir, watch, size, delay, via, hook):
            trace = self.work / "missing.json"
            if watch and hook:
                trace = self.work / "positive.json"
                trace.write_text(json.dumps({"unloadedModules": 1, "allocations": [
                    {"size": size, "stack": [{"module": "late_load.dll"}]}]}), encoding="utf8")
            elif via == "gpa":
                trace = self.work / "invalid.json"
                trace.write_text("{}", encoding="utf8")
            return dict(tag=via, watchDlls=watch, freeAfterMs=delay, via=via, hookGpa=hook,
                        tracePath=str(trace), exitCode=0, error=None)

        with patch.object(regression, "run_scenario", scenario), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(regression.main(["--bin", str(self.work), "--outdir", str(self.work)]), 1)
        result = json.loads((self.work / "regression.json").read_text(encoding="utf8"))
        self.assertEqual(len(result["problems"]), 2)
        self.assertIn("allocations", result["scenarios"][-1]["error"])


if __name__ == "__main__":
    unittest.main()
