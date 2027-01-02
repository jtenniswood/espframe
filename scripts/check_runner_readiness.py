#!/usr/bin/env python3
"""Check the current trusted RUNNER contract, without Docker mutations.

This checks the visible workspace, runner hooks and Docker connectivity.
"""
import argparse
import os
from pathlib import Path
import platform
import stat
import subprocess
import tempfile


RUNNER_EXTRA_LABELS = {
    "github-runner-espframe-1": set(),
    "github-runner-espframe-2": set(),
    "github-runner-espframe-3": set(),
    "espframe-runner02-a": {"runner02", "espframe-runner02-a"},
    "espframe-runner02-b": {"runner02", "espframe-runner02-b"},
}


class ReadinessError(RuntimeError):
    pass


def require(condition, message):
    if not condition:
        raise ReadinessError(message)


def command(args):
    # Do not relay arbitrary command output/errors: jobs must not expose secrets.
    result = subprocess.run(args, capture_output=True, text=True, timeout=30, check=False)
    require(result.returncode == 0, "Required read-only command failed: " + args[0])
    return result.stdout.strip()


def is_socket(path):
    try:
        return stat.S_ISSOCK(Path(path).stat().st_mode)
    except OSError:
        return False


def verify_runner01(runner, work, temp):
    directory = Path("/runner-work") / runner.removeprefix("github-runner-")
    require(work.is_relative_to(directory) and temp.is_relative_to(directory),
            "Work and temp must be inside this runner01 instance's workspace")
    for key, value in [("RUNNER_CLEANUP_WORKSPACE", "true"), ("RUNNER_CLEANUP_TMP", "true"),
                       ("RUNNER_CLEANUP_DOCKER", "false")]:
        require(os.environ.get(key) == value, "Unexpected cleanup configuration: " + key)


def verify_runner02(work, temp):
    hook_path = os.environ.get("ACTIONS_RUNNER_HOOK_JOB_STARTED")
    require(hook_path == "/opt/runner-hooks/trusted-job.sh", "Expected runner02 trusted-job hook")
    hook = Path(hook_path)
    require(hook.is_file() and os.access(hook, os.X_OK), "Trusted-job hook must be executable")
    volume = Path("/runner-work")
    require(work.is_relative_to(volume) and temp.is_relative_to(volume),
            "Work and temp must be on the runner02 work volume")
    command(["findmnt", "--mountpoint", str(volume)])


def verify(repository):
    env = os.environ
    require(env.get("GITHUB_REPOSITORY") == repository, "Wrong repository")
    runner = env.get("ACTUAL_RUNNER_NAME")
    require(runner in RUNNER_EXTRA_LABELS, "Unknown runner instance")
    require(env.get("ACTUAL_RUNNER_OS") == platform.system() == "Linux", "Expected Linux")
    require(env.get("ACTUAL_RUNNER_ARCH") == "X64" and platform.machine() == "x86_64", "Expected X64")
    labels = set(env.get("RUNNER_LABELS", "").split(","))
    expected_labels = {repository.split("/")[1], "runner"} | RUNNER_EXTRA_LABELS[runner]
    require(labels in (expected_labels, expected_labels | {runner}), "Unexpected runner labels")
    require("ACCESS_TOKEN" not in env, "Registration bootstrap token must be absent from jobs")
    work = Path(env["GITHUB_WORKSPACE"]).resolve(strict=True)
    temp = Path(env["RUNNER_TEMP"]).resolve(strict=True)
    require(Path(command(["git", "-C", str(work), "rev-parse", "--show-toplevel"])).resolve() == work,
            "Checkout root mismatch")
    require(command(["git", "-C", str(work), "rev-parse", "HEAD"]) == env["GITHUB_SHA"],
            "Checkout revision mismatch")
    if "runner02" in expected_labels:
        verify_runner02(work, temp)
        docker_socket = "/runner-docker/docker.sock"
    else:
        verify_runner01(runner, work, temp)
        docker_socket = "/var/run/docker.sock"
    # Only write small uniquely named files, and remove only those same files.
    for directory in [work, temp]:
        with tempfile.NamedTemporaryFile(prefix=".runner-readiness-", dir=directory) as probe:
            probe.write(b"runner-readiness\n")
            probe.flush()
            probe.seek(0)
            require(probe.read() == b"runner-readiness\n", "Probe read-back failed")
    docker_endpoint = "unix://" + docker_socket
    require(env.get("DOCKER_HOST") == docker_endpoint, "Unexpected Docker endpoint for this runner")
    require(is_socket(docker_socket), "Expected Docker socket is unavailable")
    require(bool(command(["docker", "--host", docker_endpoint, "version",
                          "--format", "{{.Server.Version}}"])), "Docker server is unavailable")
    print("PASS: known runner, checkout, workspace, runner configuration, bootstrap absence and Docker connectivity")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repository", required=True)
    args = parser.parse_args()
    try:
        verify(args.repository)
    except ReadinessError as exc:
        # Readiness errors contain only messages defined by this checker.
        raise SystemExit(f"FAIL: {exc}") from None
    except (KeyError, ValueError, OSError, subprocess.TimeoutExpired):
        raise SystemExit("FAIL: could not read runner environment, workspace, or command output") from None
