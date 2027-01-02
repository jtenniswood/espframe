"""Share EspFrame's pip downloads on a host and prune expired entries safely."""

import argparse
import fcntl
import os
from pathlib import Path
import stat
import subprocess
import time


def cache_directory() -> Path:
    pip_cache = os.environ.get("PIP_CACHE_DIR")
    if not pip_cache:
        cache_home = Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache")
        pip_cache = cache_home / "pip"
    return Path(pip_cache) / "espframe"


def prune(cache: Path) -> None:
    cutoff = time.time() - 30 * 24 * 60 * 60
    removed = 0
    for directory, _, files in os.walk(cache):
        for filename in files:
            entry = Path(directory) / filename
            metadata = entry.lstat()
            if stat.S_ISREG(metadata.st_mode) and metadata.st_mtime < cutoff:
                entry.unlink()
                removed += 1
    print(f"Removed {removed} EspFrame pip cache files older than 30 days.")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("prune")
    install = commands.add_parser("install")
    install.add_argument("python")
    install.add_argument("requirement")
    args = parser.parse_args()

    cache = cache_directory()
    if args.command == "install":
        cache.mkdir(parents=True, exist_ok=True)
    try:
        # Lock the directory itself so pruning never replaces the lock inode.
        directory = os.open(cache, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    except FileNotFoundError:
        if args.command == "prune":
            return
        raise

    try:
        if args.command == "install":
            fcntl.flock(directory, fcntl.LOCK_SH)
            subprocess.run(
                [args.python, "-m", "pip", "--cache-dir", str(cache), "install",
                 "--disable-pip-version-check", args.requirement],
                check=True,
            )
        else:
            try:
                fcntl.flock(directory, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                print("EspFrame pip cache is busy. Skipping this cleanup.")
                return
            prune(cache)
    finally:
        os.close(directory)


if __name__ == "__main__":
    main()
