#
# QA-LEVEL: L0
# QA-WHAT:  관리자 승인 CLI 키 설치·권한 검사·Ed25519 capability 생성
# QA-NEEDS: python3 + requirements.txt
# QA-RUN:   make test-python
# QA-COVERS: J2 F9
import argparse
import base64
import importlib.machinery
import importlib.util
import json
import os
from pathlib import Path
import stat
import sys
import tempfile
import types
import unittest
from unittest import mock

from cryptography.hazmat.primitives import serialization


REPO_ROOT = Path(__file__).resolve().parents[1]
CLI_PATH = REPO_ROOT / "policy-manager" / "caafs-policy-manager"
LEGACY_CLI_PATH = REPO_ROOT / "policy-manager" / "Policy_CLI" / "cli_configurator.py"


def load_manager_cli():
    loader = importlib.machinery.SourceFileLoader("caafs_policy_manager", str(CLI_PATH))
    spec = importlib.util.spec_from_loader(loader.name, loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


manager_cli = load_manager_cli()


def load_legacy_cli():
    sys.modules.setdefault("posix_ipc", types.SimpleNamespace())
    spec = importlib.util.spec_from_file_location("legacy_policy_cli", LEGACY_CLI_PATH)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


legacy_cli = load_legacy_cli()


class PolicyManagerCliTests(unittest.TestCase):
    def test_root_is_required(self):
        with mock.patch.object(manager_cli.os, "geteuid", return_value=1000, create=True):
            with self.assertRaises(SystemExit):
                manager_cli.require_root()

    def test_setup_uses_temporary_directory_and_wont_overwrite(self):
        with tempfile.TemporaryDirectory() as directory, mock.patch.dict(
                os.environ, {"CAAFS_POLICY_MANAGER_CONFIG_DIR": directory}
            ), mock.patch.object(
                manager_cli, "require_root", return_value=None
            ), mock.patch.object(
                manager_cli.os, "chown", return_value=None, create=True
            ):
            manager_cli.setup_keys(argparse.Namespace())
            private_path = Path(directory) / "policy-manager-private.pem"
            public_path = Path(directory) / "policy-manager-public.pem"
            self.assertTrue(private_path.exists())
            self.assertTrue(public_path.exists())
            # Windows는 POSIX mode bit를 보존하지 않으므로 Linux 동작만 조건부 확인한다.
            if os.name == "posix":
                self.assertEqual(0o600, stat.S_IMODE(private_path.stat().st_mode))
                self.assertEqual(0o644, stat.S_IMODE(public_path.stat().st_mode))
            with self.assertRaises(SystemExit):
                manager_cli.setup_keys(argparse.Namespace())

    def test_signed_capability_contains_required_claims_and_verifies(self):
        with tempfile.TemporaryDirectory() as directory, mock.patch.dict(
                os.environ, {"CAAFS_POLICY_MANAGER_CONFIG_DIR": directory}
            ), mock.patch.object(
                manager_cli, "require_root", return_value=None
            ), mock.patch.object(
                manager_cli.os, "chown", return_value=None, create=True
            ):
            manager_cli.setup_keys(argparse.Namespace())
            token = manager_cli.encode_capability("open", 4242, 300, "instance-" + "x" * 40)
            payload_part, signature_part = token.split(".")
            payload_bytes = base64.urlsafe_b64decode(payload_part + "=" * (-len(payload_part) % 4))
            signature = base64.urlsafe_b64decode(signature_part + "=" * (-len(signature_part) % 4))
            public_key = serialization.load_pem_public_key(
                (Path(directory) / "policy-manager-public.pem").read_bytes()
            )
            public_key.verify(signature, payload_bytes)
            payload = json.loads(payload_bytes)
            self.assertEqual("caafs-policy-manager", payload["aud"])
            self.assertEqual("open", payload["action"])
            self.assertEqual(4242, payload["target_uid"])
            self.assertEqual(300, payload["exp"] - payload["iat"])
            self.assertTrue(payload["jti"])
            self.assertTrue(payload["server_instance"])

    def test_legacy_cli_linux_root_check_is_mockable(self):
        self.assertFalse(legacy_cli.has_policy_admin_privileges("linux", lambda: 1000))
        self.assertTrue(legacy_cli.has_policy_admin_privileges("linux", lambda: 0))
        self.assertTrue(legacy_cli.has_policy_admin_privileges("win32", lambda: 1000))

    def test_legacy_cli_maps_mount_path_to_backing_file(self):
        with tempfile.TemporaryDirectory() as directory:
            mount_root = Path(directory) / "mount"
            backing_root = Path(directory) / "backing"
            mount_target = mount_root / "folder" / "report.txt"
            backing_target = backing_root / "folder" / "report.txt"
            mount_target.parent.mkdir(parents=True)
            backing_target.parent.mkdir(parents=True)
            mount_target.touch()
            backing_target.touch()
            with mock.patch.dict(os.environ, {
                "CAAFS_FILE_ROOT": str(mount_root),
                "CAAFS_POLICY_BACKING_ROOT": str(backing_root),
            }):
                resolved = legacy_cli.resolve_policy_storage_target(str(mount_target))
            self.assertEqual(os.path.realpath(backing_target), resolved)


if __name__ == "__main__":
    unittest.main()
