#!/usr/bin/env python3
"""Run an isolated lc1 session or summarize an existing timestamp log (Linux)."""

import argparse
from contextlib import contextmanager
import csv
from datetime import datetime
import math
import os
from pathlib import Path
import re
import shutil
import signal
from statistics import median
import subprocess
import tempfile
import time

import yaml


@contextmanager
def display(work, size):
    if not size:
        yield os.environ
        return
    width, height = size
    socket = work / "wayland-profile"
    command = ["weston", "-B", "headless", "--fake-seat", "--shell=kiosk-shell.so",
               "--renderer=gl", f"--width={width}", f"--height={height}",
               "--no-config", "-S", socket.name, "--idle-time=0"]
    with subprocess.Popen(command, env=dict(os.environ, XDG_RUNTIME_DIR=str(work)),
                          stderr=subprocess.DEVNULL) as weston:
        try:
            for _ in range(100):
                if weston.poll() is not None:
                    raise SystemExit("Headless Weston failed, check --fake-seat and GL support")
                if socket.exists():
                    break
                time.sleep(.1)
            else:
                raise SystemExit("Timed out starting Weston")
            yield dict(os.environ, WAYLAND_DISPLAY=str(socket))
        finally:
            weston.terminate()


def capture(build, output, seconds, size, graphics):
    with tempfile.TemporaryDirectory(prefix="lc1-profile-") as directory:
        work = Path(directory)
        (work / "shaders").symlink_to(build / "shaders")
        runtime = work / "runtime"
        shutil.copytree(build / "runtime", runtime, ignore=shutil.ignore_patterns("assets"))
        client = runtime / "client"
        (client / "assets").symlink_to(build / "runtime/client/assets")
        if graphics:
            shutil.copyfile(graphics, client / "graphics-settings.yaml")
        config = client / "config.yaml"
        settings = yaml.safe_load(config.read_text())
        settings["logging"].update(level="debug", performance=True, file="")
        config.write_text(yaml.safe_dump(settings))
        with display(work, size) as env, output.open("w") as log:
            launcher = Path(__file__).resolve().parents[1] / "tools/run-cs.py"
            command = ["bash", "-c", '. "$1" && shift && exec "$@"', "profile",
                       build / "generators/conanrun.sh", "python3", launcher,
                       os.environ.get("ADDR", "127.0.0.1:24680"),
                       build / "lc1-server", build / "lc1-client", "--", "--character", "1"]
            with subprocess.Popen(command, cwd=work, env=env, stdout=log,
                                  stderr=subprocess.STDOUT) as game:
                try:
                    game.wait(timeout=seconds)
                except (subprocess.TimeoutExpired, KeyboardInterrupt):
                    game.terminate()
                    if game.wait() == 128 + signal.SIGTERM:
                        return
                if game.returncode:
                    raise SystemExit(f"lc1 exited with {game.returncode}, see {output}")


def summarize(log, warmup):
    samples = {}
    reports = 0
    submits = []
    for line in log.read_text(errors="replace").splitlines():
        if "[swapchain] extent=" in line or "[graphics] scale=" in line:
            print(line.partition("] [thread ")[2].partition("] ")[2])
        if reports > warmup and "[frame] submit returned:" in line:
            submits.append(datetime.fromisoformat(line[1:24]))
        if "[gpu] slot=" not in line:
            continue
        if "truncated=true" in line:
            raise SystemExit("Incomplete GPU report (truncated)")
        reports += 1
        if reports <= warmup:
            continue
        for name, value in re.findall(r"\[([^\[\]]+) gpu=([\d.]+) cpu=", line):
            samples.setdefault(name, []).append(float(value))
    if not samples.get("frame"):
        raise SystemExit(f"No GPU frames after warmup, check {log}")
    if len(submits) > 1:
        duration = (submits[-1] - submits[0]).total_seconds()
        if duration > 0:
            print(f"Submission rate: {(len(submits) - 1) / duration:.2f} FPS over {duration:.1f}s")
    csv_path = log.with_suffix(".passes.csv")
    print(f"{'Region':38} {'N':>5} {'P50 ms':>9} {'P95 ms':>9}")
    with csv_path.open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["region", "samples", "gpu_p50_ms", "gpu_p95_ms"])
        for name in sorted(samples, key=lambda k: median(samples[k]), reverse=True):
            values = sorted(samples[name])
            p50 = median(values)
            p95 = values[math.ceil(.95 * len(values)) - 1]
            print(f"{name:38} {len(values):5} {p50:9.3f} {p95:9.3f}")
            writer.writerow([name, len(values), f"{p50:.3f}", f"{p95:.3f}"])
    print(csv_path)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/linux-x86_64/Release"))
    parser.add_argument("--headless", type=int, nargs=2, metavar=("WIDTH", "HEIGHT"))
    parser.add_argument("--graphics", type=Path, help="use a different graphics-settings.yaml")
    parser.add_argument("--seconds", type=int, default=35)
    parser.add_argument("--warmup", type=int, default=5, help="initial reports to discard")
    parser.add_argument("--log", type=Path, help="summarize only, without starting lc1")
    args = parser.parse_args()
    log = args.log
    if log is None:
        build = args.build.resolve()
        with tempfile.NamedTemporaryFile(dir=build, prefix="gpu-", suffix=".log", delete=False) as f:
            log = Path(f.name)
        print(log, flush=True)
        capture(build, log, args.seconds, args.headless, args.graphics)
    summarize(log, args.warmup)
