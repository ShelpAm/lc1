"""Install initial records once; rebuilds must preserve every editable save file."""

import argparse
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cmake", required=True)
    parser.add_argument("--script", required=True)
    args = parser.parse_args()
    names = ("factions", "equipments", "weapons", "parties", "characters", "session", "continent")
    with tempfile.TemporaryDirectory(prefix="lc1-seed-test-") as scratch:
        source = Path(scratch) / "source"
        destination = Path(scratch) / "destination"
        (source / "01").mkdir(parents=True)
        for name in names:
            (source / "01" / f"{name}.yaml").write_text(f"initial {name}", encoding="utf-8")

        def install():
            subprocess.run(
                [args.cmake, f"-DSOURCE_DIR={source}", f"-DDESTINATION_DIR={destination}",
                 "-P", args.script], check=True,
            )

        install()
        for name in names:
            saved = destination / "01" / f"{name}.yaml"
            assert saved.read_text(encoding="utf-8") == f"initial {name}"
            saved.write_text(f"saved {name}", encoding="utf-8")
            (source / "01" / f"{name}.yaml").write_text(f"changed {name}", encoding="utf-8")
        install()
        for name in names:
            assert (destination / "01" / f"{name}.yaml").read_text(encoding="utf-8") == f"saved {name}"
        (source / "02").mkdir()
        for name in names:
            (source / "02" / f"{name}.yaml").write_text(f"new {name}", encoding="utf-8")
        install()
        for name in names:
            assert (destination / "02" / f"{name}.yaml").read_text(encoding="utf-8") == f"new {name}"
        # A damaged player slot still belongs to the player.
        (destination / "01" / "characters.yaml").unlink()
        install()
        assert not (destination / "01" / "characters.yaml").exists()
        assert (destination / "01" / "session.yaml").read_text(encoding="utf-8") == "saved session"
        assert sorted(p.stem for p in (destination / "02").iterdir()) == sorted(names)


if __name__ == "__main__":
    main()
