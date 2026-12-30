"""Run from the Linux Release build directory via make perf[-baseline]."""

import argparse
from datetime import datetime, timezone
import hashlib
import json
import math
import os
from pathlib import Path
import re
from statistics import median
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
RESULTS = ROOT / "test-results/performance"
VIEWS = ("player", "street", "aerial", "pan")
BATTLES = (200, 1000, 2000)
RENDER = {"preset": "High", "width": "1920", "height": "1080", "warmup": "60", "frames": "300"}
ECONOMY_DAYS = "30"
COMMANDS = {
    **{view: ["./lc1_frame_benchmark", "--view", view,
              *(arg for k, v in RENDER.items() for arg in ("--" + k, v))]
       for view in VIEWS},
    **{f"battle-{size}": ["./lc1_population_benchmark", "--battle", str(size)]
       for size in BATTLES},
    "population": ["./lc1_population_benchmark", "--mixed"],
    "water": ["./lc1_swe_benchmark", "--regional"],
    "economy": ["./lc1_economy_benchmark", ECONOMY_DAYS, "--events"],
}

# Each metric must exceed both the relative margin and the noise floor in ms.
FRAME = {
    f"{series}.{stat}": margin
    for series in ("frame", "render cpu", "simulation", "gpu")
    for stat, margin in {"mean": (0.20, 1.5), "p95": (0.30, 2), "p99": (0.50, 4)}.items()
}
TICK = {"p50_ms": (0.20, 0.25), "p95_ms": (0.35, 0.5)}
LIMITS = {
    **dict.fromkeys(VIEWS, FRAME),
    **dict.fromkeys((f"battle-{n}" for n in BATTLES), TICK),
    "population": {"world": (0.20, 1), "snapshot": (0.30, 0.25),
                   "p50": (0.20, 1), "p95": (0.35, 2), "p99": (0.50, 4)},
    "water": {"world_tick_mean_ms": (0.25, 0.05), "median_ms": (0.25, 0.1),
              "p95_ms": (0.35, 0.25)},
    "economy": {"day_mean_ms": (0.20, 5)},
}


def profile():
    cpu = next(line.split(":", 1)[1].strip() for line in Path("/proc/cpuinfo").read_text().splitlines()
               if line.startswith("model name"))
    # The benchmarks also define workloads in C++ (tick counts, formation, seed).
    files = [ROOT / "tests" / f"{name}-benchmark.cpp"
             for name in ("frame", "population", "swe", "economy")]
    for server in (ROOT / "runtime/server", ROOT / "tests/fixtures"):
        files.extend((server / "saves/01").glob("*"))
        files.extend((server / "maps").glob("*"))
    files.extend([ROOT / "runtime/server/simulation.yaml",
                  ROOT / "runtime/client/graphics-presets.yaml"])
    inputs = {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest()
              for path in sorted(files) if path.is_file()}
    return {"cpu": cpu, "commands": COMMANDS, "inputs": inputs}


def validate(case, values):
    if not isinstance(values, dict) or values.keys() != LIMITS[case].keys():
        raise ValueError(f"{case}: missing or incompatible metrics")
    for name, value in values.items():
        if type(value) not in (float, int) or not math.isfinite(value) or value <= 0:
            raise ValueError(f"{case}: invalid {name} = {value}")


def parse(case, text, environment):
    values = {}
    if case in VIEWS:
        device = re.search(r"^device (.+ driver \d+)$", text, re.M)
        if not device or environment.setdefault("device", device[1]) != device[1]:
            raise ValueError(f"{case}: missing or different GPU/driver")
        settings = ("view {} preset '{preset}' {width}x{height} warmup {warmup} "
                    "frames {frames} validation false").format(case, **RENDER)
        if settings not in text:
            raise ValueError(f"{case}: unexpected frame settings or validation enabled")
        for row in re.finditer(r"^(frame|render cpu|simulation|gpu) +mean +(\S+) +median +\S+ "
                               r"+p95 +(\S+) +p99 +(\S+) ms$", text, re.M):
            for stat, value in zip(("mean", "p95", "p99"), row.groups()[1:]):
                values[f"{row[1]}.{stat}"] = float(value)
    else:
        line = text.strip().splitlines()[-1] if text.strip() else ""
        fields = dict(re.findall(r"(\w+)=(\S+)", line))
        if case.startswith("battle-") and fields.get("battle") != COMMANDS[case][-1]:
            raise ValueError(f"{case}: wrong formation size")
        if case == "population" and not line.startswith("100000 mixed "):
            raise ValueError("expected 100000 mixed population")
        if case == "economy" and not line.startswith(f"days={ECONOMY_DAYS} ticks_per_day=24 "):
            raise ValueError(f"expected {ECONOMY_DAYS} days of economy events")
        values = {key: float(fields[key]) for key in LIMITS[case] if key in fields}
    validate(case, values)
    return values


def regressions(case, base, actual):
    failures = {}
    for key, (ratio, delta) in LIMITS[case].items():
        limit = max(base[key] * (1 + ratio), base[key] + delta)
        if actual[key] > limit:
            failures[key] = {"baseline": base[key], "limit": limit, "actual": actual[key]}
    return failures


def measure(case, sample, base, attempts):
    attempts.append(sample())
    if base is None or regressions(case, base, attempts[0]):
        if base is not None:
            print(f"{case}: above limit, retrying twice", flush=True)
        for _ in range(2):
            attempts.append(sample())
    return {key: median(row[key] for row in attempts) for key in LIMITS[case]}


def other_cpu_seconds():
    # Linux /proc/stat gives host-wide CPU time in clock ticks. Subtract the
    # benchmarks' own work so busy calibration runs are visible in the report.
    with open("/proc/stat") as stats:
        user, nice, system = map(int, stats.readline().split()[1:4])
    times = os.times()
    return ((user + nice + system) / os.sysconf("SC_CLK_TCK")
            - times.children_user - times.children_system)


def run(calibrate, report):
    environment = profile()
    report["profile"] = environment
    reference = None
    if not calibrate:
        path = RESULTS / "baseline.json"
        if not path.exists():
            raise ValueError("No baseline. Run make perf-baseline and review proposed.json first.")
        baseline = json.loads(path.read_text())
        reference = baseline["cases"]
        expected = baseline["profile"]
        environment["device"] = expected["device"]
        for key, value in environment.items():
            if value != expected[key]:
                if key == "inputs" and isinstance(expected[key], dict):
                    changed = [p for p in value.keys() | expected[key].keys()
                               if value.get(p) != expected[key].get(p)]
                    raise ValueError(f"Baseline mismatch: {', '.join(sorted(changed))}")
                raise ValueError(f"Baseline mismatch: {key}")
        if not isinstance(reference, dict) or reference.keys() != COMMANDS.keys():
            raise ValueError("Missing or incompatible baseline cases")
        for name, metrics in reference.items():
            validate(name, metrics)
        report["baseline"] = baseline["timestamp"]
        report["reference"] = reference

    for case, command in COMMANDS.items():
        attempts = report["attempts"][case] = []
        background = report["other_cpu_cores"][case] = []

        def sample():
            print(f"{case} #{len(attempts) + 1}", flush=True)
            start = time.perf_counter()
            other = other_cpu_seconds()
            process = subprocess.run(command, capture_output=True, text=True, timeout=300)
            busy = (other_cpu_seconds() - other) / (time.perf_counter() - start)
            background.append(round(max(0, busy), 2))
            print(f"  Other CPU use: {background[-1]} cores", flush=True)
            if process.returncode:
                raise ValueError(f"{case}: exit {process.returncode}\n"
                                 f"{process.stdout[-500:]}\n{process.stderr[-1500:]}")
            return parse(case, process.stdout, environment)

        base = reference[case] if reference else None
        actual = measure(case, sample, base, attempts)
        report["cases"][case] = actual
        if base:
            failures = regressions(case, base, actual)
            if failures:
                report["regressions"][case] = failures
        for key, value in actual.items():
            delta = f" (base {base[key]:.3f}, {value / base[key] - 1:+.1%})" if base else ""
            status = "FAIL" if key in report["regressions"].get(case, {}) else "    "
            print(f"  {status} {key:20} {value:8.3f} ms{delta}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", action="store_true")
    calibrate = parser.parse_args().baseline
    RESULTS.mkdir(parents=True, exist_ok=True)
    timestamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
    report = {"timestamp": timestamp, "mode": "baseline" if calibrate else "check",
              "cases": {}, "attempts": {}, "other_cpu_cores": {}, "regressions": {}}
    try:
        if "LC1_VALIDATION" in os.environ:
            raise ValueError("Unset LC1_VALIDATION for timings")
        run(calibrate, report)
        report["status"] = "FAIL" if report["regressions"] else "PASS"
        if calibrate:
            proposal = RESULTS / "proposed.json"
            data = {k: report[k] for k in ("timestamp", "profile", "cases")}
            proposal.write_text(json.dumps(data, indent=2) + "\n")
            print(f"Review {proposal} before copying it to baseline.json")
    except (OSError, ValueError, KeyError, TypeError, subprocess.TimeoutExpired) as error:
        report.update(status="ERROR", error=str(error))
        print(error, file=sys.stderr)
    output = json.dumps(report, indent=2) + "\n"
    (RESULTS / f"{timestamp}.json").write_text(output)
    latest = RESULTS / "latest.json"
    latest.write_text(output)
    print(report["status"], latest)
    return {"PASS": 0, "FAIL": 1, "ERROR": 2}[report["status"]]


if __name__ == "__main__":
    sys.exit(main())
