"""Local contract tests; no real runner, mount, credential or Docker access."""
import importlib.util
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

SPEC = importlib.util.spec_from_file_location(
    "runner_readiness", Path(__file__).resolve().parents[1] / "scripts/check_runner_readiness.py")
assert SPEC is not None and SPEC.loader is not None
readiness = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(readiness)


class ReadinessTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.directory = Path(self.tmp.name).resolve() / "espframe-1"
        self.directory.mkdir()
        self.work = self.directory / "work"
        self.temp = self.directory / "temp"
        self.work.mkdir()
        self.temp.mkdir()
        self.hook = Path(self.tmp.name) / "trusted-job.sh"
        self.hook.write_text("#!/bin/sh\nexit 0\n")
        self.hook.chmod(0o755)
        self.env = {
            "GITHUB_REPOSITORY": "jtenniswood/espframe", "GITHUB_WORKSPACE": str(self.work),
            "GITHUB_SHA": "a" * 40, "RUNNER_TEMP": str(self.temp),
            "ACTUAL_RUNNER_NAME": "github-runner-espframe-1", "ACTUAL_RUNNER_OS": "Linux",
            "ACTUAL_RUNNER_ARCH": "X64", "RUNNER_LABELS": "espframe,runner",
            "RUNNER_CLEANUP_WORKSPACE": "true", "RUNNER_CLEANUP_TMP": "true",
            "RUNNER_CLEANUP_DOCKER": "false",
            "DOCKER_HOST": "unix:///var/run/docker.sock",
        }
        self.commands = []

    def command(self, args):
        self.commands.append(args)
        if args[0] == "git":
            return str(self.work) if args[-1] == "--show-toplevel" else "a" * 40
        if args == ["findmnt", "--mountpoint", str(self.directory)]:
            return "mounted"
        if args[0] == "docker":
            return "29.0.0"
        raise AssertionError(args)

    def check(self, work_root=None, socket_present=True):
        paths = {"/runner-work": work_root or self.directory.parent,
                 "/opt/runner-hooks/trusted-job.sh": self.hook}

        def runner_path(path):
            return paths.get(path, Path(path))

        with patch.object(readiness, "Path", side_effect=runner_path), \
             patch.dict(os.environ, self.env, clear=True), \
             patch.object(readiness, "command", side_effect=self.command), \
             patch.object(readiness, "is_socket", return_value=socket_present), \
             patch.object(readiness.platform, "system", return_value="Linux"), \
             patch.object(readiness.platform, "machine", return_value="x86_64"):
            readiness.verify("jtenniswood/espframe")

    def test_current_contract_passes_and_only_own_probes_removed(self):
        unrelated = self.temp / "unrelated"
        unrelated.write_text("keep")
        self.check()
        self.assertEqual(list(self.work.iterdir()), [])
        self.assertEqual(list(self.temp.iterdir()), [unrelated])
        docker = [cmd for cmd in self.commands if cmd[0] == "docker"]
        self.assertEqual(len(docker), 1)
        self.assertIn("version", docker[0])
        self.assertNotIn("run", docker[0])

    def test_known_runner_identities_pass(self):
        for runner, labels in [
            ("github-runner-espframe-1", "espframe,runner,github-runner-espframe-1"),
            ("github-runner-espframe-2", "espframe,runner"),
            ("github-runner-espframe-3", "espframe,runner"),
        ]:
            with self.subTest(runner=runner):
                self.env.update(ACTUAL_RUNNER_NAME=runner, RUNNER_LABELS=labels)
                actual_directory = self.directory.with_name(runner.removeprefix("github-runner-"))
                self.directory.rename(actual_directory)
                self.directory = actual_directory
                self.work = actual_directory / "work"
                self.temp = actual_directory / "temp"
                self.env.update(GITHUB_WORKSPACE=str(self.work), RUNNER_TEMP=str(self.temp))
                self.check()

    def check_runner02(self, runner="espframe-runner02-a", **overrides):
        self.env.update(
            ACTUAL_RUNNER_NAME=runner,
            RUNNER_LABELS=f"espframe,runner,runner02,{runner}",
            ACTIONS_RUNNER_HOOK_JOB_STARTED="/opt/runner-hooks/trusted-job.sh",
            DOCKER_HOST="unix:///runner-docker/docker.sock",
        )
        for key in list(self.env):
            if key.startswith("RUNNER_CLEANUP_"):
                del self.env[key]
        self.env.update(overrides)
        self.check(work_root=self.directory)

    def test_runner02_checks_its_trusted_hook_volume_and_docker_endpoint(self):
        self.check_runner02()
        self.check_runner02("espframe-runner02-b")
        self.assertIn(["findmnt", "--mountpoint", str(self.directory)], self.commands)
        self.assertIn(["docker", "--host", "unix:///runner-docker/docker.sock", "version",
                       "--format", "{{.Server.Version}}"], self.commands)
        with self.assertRaisesRegex(RuntimeError, "trusted-job hook"):
            self.check_runner02(ACTIONS_RUNNER_HOOK_JOB_STARTED="/unexpected/hook")
        with self.assertRaisesRegex(RuntimeError, "Docker endpoint"):
            self.check_runner02(DOCKER_HOST="unix:///var/run/docker.sock")

    def test_runner_labels_must_match_the_actual_runner(self):
        self.env["RUNNER_LABELS"] = "espframe,runner,github-runner-espframe-2"
        with self.assertRaisesRegex(RuntimeError, "Unexpected runner labels"):
            self.check()

    def test_wrong_repository_or_runner_refused(self):
        for key in ["GITHUB_REPOSITORY", "ACTUAL_RUNNER_NAME", "ACTUAL_RUNNER_OS", "ACTUAL_RUNNER_ARCH"]:
            with self.subTest(key=key):
                old = self.env[key]
                self.env[key] = "wrong"
                with self.assertRaises(RuntimeError): self.check()
                self.env[key] = old

    def test_old_labels_and_dind_refused(self):
        for key, value in [("RUNNER_LABELS", "project,server,dev"),
                           ("DOCKER_HOST", "tcp://github-runner-docker:2375"),
                           ("RUNNER_CLEANUP_DOCKER", "true")]:
            with self.subTest(key=key):
                old = self.env[key]
                self.env[key] = value
                with self.assertRaises(RuntimeError): self.check()
                self.env[key] = old

    def test_bootstrap_token_presence_refused_without_printing_value(self):
        for value in ["", "test-value-not-a-credential"]:
            self.env["ACCESS_TOKEN"] = value
            with self.assertRaisesRegex(RuntimeError, "bootstrap") as raised: self.check()
            self.assertNotIn("test-value-not-a-credential", str(raised.exception))

    def test_non_executable_hook_refused(self):
        self.hook.chmod(0o644)
        with self.assertRaisesRegex(RuntimeError, "Trusted-job hook must be executable"):
            self.check_runner02()

    def test_runner01_rejects_workspace_for_another_runner(self):
        self.env["ACTUAL_RUNNER_NAME"] = "github-runner-espframe-2"
        with self.assertRaisesRegex(RuntimeError, "inside this runner01 instance"):
            self.check()

    def test_checkout_mismatch_refused(self):
        self.env["GITHUB_SHA"] = "b" * 40
        with self.assertRaises(RuntimeError): self.check()

    def test_missing_socket_refused(self):
        with self.assertRaisesRegex(RuntimeError, "Docker socket is unavailable"):
            self.check(socket_present=False)


if __name__ == "__main__":
    unittest.main()
