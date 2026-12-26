"""Run the dedicated server and client together in one runtime directory."""

import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time


def stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def main():
    address, *args = sys.argv[1:]
    split = args.index("--")
    *prefix, server_binary, client_binary = args[:split]
    client_args = args[split + 1 :]

    # A relative path works for both a native binary and one running under Wine.
    # Only this child can signal readiness, even when the requested port is busy.
    with tempfile.TemporaryDirectory(dir=".") as directory:
        ready = Path(directory).name + "/ready"
        server = subprocess.Popen(
            [*prefix, server_binary, "--listen", address],
            env={**os.environ, "LC1_READY_FILE": ready},
            stdin=subprocess.DEVNULL,
        )
        try:
            while not Path(ready).exists():
                if server.poll() is not None:
                    return server.returncode or 1
                time.sleep(0.05)

            client = subprocess.Popen([*prefix, client_binary, "--connect", address, *client_args])
            try:
                while client.poll() is None:
                    if server.poll() is not None:
                        return server.returncode or 1
                    time.sleep(0.1)
                return client.returncode
            finally:
                stop(client)
        finally:
            stop(server)


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, lambda signum, frame: sys.exit(128 + signum))
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(130)
