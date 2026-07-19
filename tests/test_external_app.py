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


if __name__ == "__main__":
    unittest.main()
