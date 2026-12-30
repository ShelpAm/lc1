"""Exercise the regression policy without a GPU or a runtime directory."""

from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
import json
from pathlib import Path
from subprocess import CompletedProcess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import performance as perf


class PerformanceTests(unittest.TestCase):
    def test_margins(self):
        base = {"p50_ms": 0.1, "p95_ms": 10}
        # Large percentage on a short tick, large absolute delta on a long one.
        self.assertFalse(perf.regressions("battle-200", base, {"p50_ms": 0.3, "p95_ms": 12}))
        self.assertEqual(set(perf.regressions("battle-200", base, {"p50_ms": 1, "p95_ms": 14})),
                         set(base))

    def test_frame(self):
        text = ("device Test GPU driver 42\n"
                "view pan preset 'High' 1920x1080 warmup 60 frames 300 validation false\n")
        for series in ("frame", "simulation", "render cpu", "gpu"):
            text += f"{series:14} mean  1.25  median  1.1  p95  2  p99  3 ms\n"
        self.assertEqual(perf.parse("pan", text, {})["render cpu.p95"], 2)
        for invalid in (text.replace("gpu ", "unknown "), text.replace("1.25", "nan"),
                        text.replace("false", "true"), text.replace("frames 300", "frames 1")):
            with self.assertRaises(ValueError):
                perf.parse("pan", invalid, {})
        with self.assertRaises(ValueError):
            perf.parse("pan", text, {"device": "Other GPU driver 42"})

    def test_reports(self):
        with TemporaryDirectory() as folder:
            output = Path(folder)
            baseline = output / "baseline.json"
            proposal = output / "proposed.json"
            commands = {key: perf.COMMANDS[key] for key in ("battle-200", "battle-1000")}

            def check(expected, samples, *args, cpu="test"):
                def execute(command, **kwargs):
                    size, p50, p95 = next(samples)
                    self.assertEqual(int(command[-1]), size)
                    line = f"battle={size} p50_ms={p50} p95_ms={p95} attacks=20 hits=10"
                    return CompletedProcess(command, 0, line, "")

                with (patch.object(perf, "RESULTS", output), patch.object(perf, "COMMANDS", commands),
                      patch.object(perf, "profile", return_value={"cpu": cpu, "device": "GPU"}),
                      patch.object(perf, "other_cpu_seconds", return_value=0),
                      patch.object(sys, "argv", ["performance.py", *args]),
                      patch.object(perf.subprocess, "run", execute),
                      patch.dict(perf.os.environ, {}, clear=True),
                      redirect_stdout(StringIO()), redirect_stderr(StringIO())):
                    self.assertEqual(perf.main(), expected)
                self.assertIsNone(next(samples, None))
                return json.loads((output / "latest.json").read_text())

            self.assertEqual(check(2, iter([]))["status"], "ERROR")
            samples = [(200, 1, 2), (200, 3, 4), (200, 2, 3)] + [(1000, 10, 12)] * 3
            check(0, iter(samples), "--baseline")
            self.assertFalse(baseline.exists())
            accepted = proposal.read_bytes()
            self.assertEqual(json.loads(accepted)["cases"]["battle-200"]["p50_ms"], 2)
            baseline.write_bytes(accepted)

            # Only the suspect case repeats. A single spike cannot fail the check.
            noise = [(200, 8, 9), (200, 2, 3), (200, 2, 3), (1000, 10, 12)]
            self.assertEqual(check(0, iter(noise))["status"], "PASS")
            slow = [(200, 2, 3), (1000, 14, 20), (1000, 10, 12), (1000, 11, 21)]
            report = check(1, iter(slow))
            self.assertEqual(report["status"], "FAIL")
            self.assertEqual(set(report["regressions"]["battle-1000"]), {"p95_ms"})
            self.assertEqual(report["regressions"]["battle-1000"]["p95_ms"]["actual"], 20)
            check(2, iter([]), cpu="other")
            check(0, iter(slow[0:1] * 3 + slow[1:]), "--baseline")
            self.assertEqual(accepted, baseline.read_bytes())


if __name__ == "__main__":
    unittest.main()
