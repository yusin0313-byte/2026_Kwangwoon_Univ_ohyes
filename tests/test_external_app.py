import importlib.util
import os
from pathlib import Path
import tempfile
import unittest
from unittest import mock


REPO_ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = REPO_ROOT / "src" / "external_app.py"


def load_external_app():
    previous_cwd = os.getcwd()
    try:
        os.chdir(MODULE_PATH.parent)
        spec = importlib.util.spec_from_file_location("external_app", MODULE_PATH)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return module
    finally:
        os.chdir(previous_cwd)


external_app = load_external_app()


class ContextRegistryRefreshTests(unittest.TestCase):
    def test_refresh_discovers_file_created_after_initial_scan(self):
        policies = {}
        with tempfile.TemporaryDirectory() as mount_point:
            registry = external_app.ContextRegistry(mount_point)
            with mock.patch.object(
                external_app.os,
                "getxattr",
                side_effect=lambda path, _key: policies[path],
                create=True,
            ):
                registry.build_initial_registry()
                self.assertEqual({}, registry.registry)

                new_file = os.path.join(mount_point, "created-later.txt")
                Path(new_file).touch()
                policies[new_file] = b"rule-1|X|X|wifi|bt|auto_run"

                registry.refresh_registry()

            registry_key = f"{new_file}#rule-1"
            self.assertIn(registry_key, registry.registry)
            self.assertEqual(
                [(-1, -1)],
                registry.registry[registry_key]["time_ranges"],
            )

    def test_auto_close_is_an_option_on_auto_run_policy(self):
        with tempfile.TemporaryDirectory() as mount_point:
            target_file = os.path.join(mount_point, "report.txt")
            Path(target_file).touch()
            registry = external_app.ContextRegistry(mount_point)

            with mock.patch.object(
                external_app.os,
                "getxattr",
                return_value=b"rule-2|9|18|wifi|bt|X|auto_run|TRUE",
                create=True,
            ):
                registry.refresh_registry()

            registry_key = f"{target_file}#rule-2"
            self.assertTrue(registry.registry[registry_key]["auto_close"])

    def test_latest_policy_format_registers_all_context_dimensions(self):
        with tempfile.TemporaryDirectory() as mount_point:
            target_file = os.path.join(mount_point, "report.txt")
            Path(target_file).touch()
            registry = external_app.ContextRegistry(mount_point)
            raw_policy = (
                b"rule-3|9|18|aa:bb|11:22|/usr/bin/firefox|"
                b"vpn:on|device:usb:disk:123:drive|auto_run|true"
            )

            with mock.patch.object(external_app.os, "getxattr", return_value=raw_policy, create=True):
                registry.refresh_registry()

            policy = registry.registry[f"{target_file}#rule-3"]
            self.assertEqual(["aa:bb"], policy["wifi"])
            self.assertEqual(["11:22"], policy["bt"])
            self.assertEqual(["/usr/bin/firefox"], policy["process"])
            self.assertEqual(["vpn:on"], policy["network"])
            self.assertEqual(["device:usb:disk:123:drive"], policy["device"])
            self.assertTrue(policy["auto_close"])


class ContextMatchingTests(unittest.TestCase):
    def test_all_configured_dimensions_must_match(self):
        policy = {
            "time_ranges": [(9, 18)],
            "wifi": ["aa:bb"],
            "bt": ["11:22"],
            "process": ["/usr/bin/firefox"],
            "network": ["vpn:on"],
            "device": ["device:usb:disk:123:drive"],
        }
        context = {
            "wifi": [{"bssid": "aa:bb"}],
            "bt": [{"mac": "11:22"}],
            "all_processes": [{"path": "/usr/bin/firefox"}],
            "gateway": {"tun0": 1},
            "devices": [{
                "subsystem": "usb",
                "model": "disk",
                "serial": "123",
                "name": "drive",
            }],
        }

        self.assertTrue(external_app.policy_matches_context(policy, context, 12))
        context["bt"] = []
        self.assertFalse(external_app.policy_matches_context(policy, context, 12))

    def test_x_means_no_condition(self):
        policy = {
            "time_ranges": [(-1, -1)],
            "wifi": [],
            "bt": [],
            "process": [],
            "network": [],
            "device": [],
        }
        self.assertTrue(external_app.policy_matches_context(policy, {}, 3))


if __name__ == "__main__":
    unittest.main()
