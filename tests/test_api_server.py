import importlib.util
import os
from pathlib import Path
import sys
import tempfile
import types
import unittest
from unittest import mock


REPO_ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = REPO_ROOT / "src" / "backend" / "api_server.py"


def load_api_server():
    class DummyApp:
        def __init__(self, *_args, **_kwargs):
            pass

        def _decorator(self, *_args, **_kwargs):
            return lambda function: function

        errorhandler = _decorator
        get = _decorator
        post = _decorator
        delete = _decorator

    sys.modules.setdefault(
        "flask",
        types.SimpleNamespace(
            Flask=DummyApp,
            jsonify=lambda value: value,
            request=types.SimpleNamespace(),
        ),
    )
    sys.modules.setdefault("flask_cors", types.SimpleNamespace(CORS=lambda _app: None))
    sys.modules.setdefault("posix_ipc", types.SimpleNamespace())
    spec = importlib.util.spec_from_file_location("api_server", MODULE_PATH)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


api_server = load_api_server()


class AutoClosePolicyTests(unittest.TestCase):
    def test_auto_close_is_not_a_standalone_action(self):
        self.assertNotIn("auto_close", api_server.VALID_ACTIONS)

    def test_auto_run_serializes_auto_close_as_eighth_field(self):
        payload = {
            "rule_id": "rule-1",
            "start": "9",
            "end": "18",
            "wifi": "wifi",
            "bt": "bt",
            "process": "process",
            "network": "network",
            "device": "device",
            "action": "auto_run",
            "auto_close": True,
        }

        policy = api_server.format_policy_string(payload)

        self.assertEqual(
            "rule-1|9|18|wifi|bt|process|network|device|auto_run|true",
            policy,
        )
        self.assertTrue(api_server.parse_policy_string(policy)["auto_close"])

    def test_seven_field_policy_remains_compatible(self):
        parsed = api_server.parse_policy_string(
            "rule-1|X|X|wifi|bt|process|deny"
        )

        self.assertEqual("deny", parsed["action"])
        self.assertFalse(parsed["auto_close"])

    def test_deny_serializes_hide_as_eighth_field(self):
        payload = {
            "rule_id": "rule-1",
            "start": "X",
            "end": "X",
            "wifi": "wifi",
            "bt": "bt",
            "process": "process",
            "network": "network",
            "device": "device",
            "action": "deny",
            "hide": True,
            "auto_close": True,
        }

        policy = api_server.format_policy_string(payload)
        self.assertEqual(
            "rule-1|X|X|wifi|bt|process|network|device|deny|true",
            policy,
        )
        self.assertTrue(api_server.parse_policy_string(policy)["hide"])

    def test_ten_field_policy_reads_network_and_device(self):
        parsed = api_server.parse_policy_string(
            "rule-1|X|X|wifi|bt|process|network|device|deny|true"
        )

        self.assertEqual("network", parsed["network"])
        self.assertEqual("device", parsed["device"])
        self.assertEqual("deny", parsed["action"])
        self.assertTrue(parsed["hide"])

    def test_hide_is_not_a_standalone_action(self):
        self.assertNotIn("hide", api_server.VALID_ACTIONS)

    def test_legacy_hide_reads_as_deny_with_hide(self):
        parsed = api_server.parse_policy_string(
            "rule-1|X|X|wifi|bt|hide"
        )

        self.assertEqual("deny", parsed["action"])
        self.assertTrue(parsed["hide"])


class RuleIdUniquenessTests(unittest.TestCase):
    def test_same_target_update_keeps_existing_id(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "current"
            target.touch()

            self.assertIsNone(
                api_server.find_rule_id_conflict(root, str(target), "same")
            )

    def test_different_target_duplicate_is_rejected_recursively(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "current"
            target.touch()
            nested = Path(root) / "nested"
            nested.mkdir()
            other = nested / "other"
            other.touch()

            def read_policy_blob(path):
                if Path(path) == other:
                    return (
                        "first|X|X|X|X|X|deny\n"
                        "same|X|X|X|X|X|auto_run|false"
                    )
                return ""

            with mock.patch.object(
                api_server,
                "read_policy_blob",
                side_effect=read_policy_blob,
            ):
                self.assertEqual(
                    str(other.resolve()),
                    api_server.find_rule_id_conflict(root, str(target), "same"),
                )

    def test_target_outside_policy_root_is_rejected(self):
        with tempfile.TemporaryDirectory() as parent:
            policy_root = os.path.realpath(os.path.join(parent, "policies"))
            os.mkdir(policy_root)
            outside = os.path.realpath(os.path.join(parent, "outside.txt"))
            Path(outside).touch()

            self.assertFalse(
                api_server.is_path_within_root(policy_root, outside)
            )

    def test_directory_rule_id_conflict_is_detected(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "current"
            target.touch()
            folder = Path(root) / "folder"
            folder.mkdir()

            def read_policy_blob(path):
                if Path(path) == folder:
                    return "same|X|X|X|X|X|X|X|deny"
                return ""

            with mock.patch.object(
                api_server,
                "read_policy_blob",
                side_effect=read_policy_blob,
            ):
                self.assertEqual(
                    str(folder.resolve()),
                    api_server.find_rule_id_conflict(root, str(target), "same"),
                )


class PriorityPreviewTests(unittest.TestCase):
    """Covers the web-UI-only 'what would win right now' preview.

    This mirrors -- but is independent from -- the context matching that
    FUSE/external_app implement, so it is tested purely against the module's
    own helpers rather than against the C/enforcement behavior.
    """

    @staticmethod
    def _policy(target_file, rule_id, action, **overrides):
        base = {
            "target_file": target_file,
            "rule_id": rule_id,
            "start": "X",
            "end": "X",
            "wifi": "X",
            "bt": "X",
            "process": "X",
            "network": "X",
            "device": "X",
            "action": action,
            "hide": False,
            "auto_close": False,
        }
        base.update(overrides)
        return base

    def test_condition_values_treats_x_and_empty_as_wildcard(self):
        self.assertIsNone(api_server._condition_values("X"))
        self.assertIsNone(api_server._condition_values(""))
        self.assertEqual(["a", "b"], api_server._condition_values("a, b"))

    def test_time_matches_handles_overnight_ranges(self):
        self.assertTrue(api_server._time_matches("22", "6", 23))
        self.assertTrue(api_server._time_matches("22", "6", 2))
        self.assertFalse(api_server._time_matches("22", "6", 12))

    def test_policy_matches_now_checks_every_dimension(self):
        policy = self._policy("/f", "r1", "deny", wifi="aa:bb", start="0", end="23")

        self.assertTrue(
            api_server.policy_matches_now(policy, {"wifi": [{"bssid": "aa:bb"}]}, 10)
        )
        self.assertFalse(
            api_server.policy_matches_now(policy, {"wifi": [{"bssid": "cc:dd"}]}, 10)
        )

    def test_deny_outranks_show_on_the_same_target(self):
        rows = [
            self._policy("/f", "deny_rule", "deny"),
            self._policy("/f", "show_rule", "show"),
        ]

        api_server.annotate_priority_preview(rows, {}, 12)

        deny_row, show_row = rows
        self.assertTrue(deny_row["effective_now"])
        self.assertFalse(show_row["effective_now"])
        self.assertEqual("deny_rule", show_row["overridden_by"]["rule_id"])

    def test_different_targets_are_resolved_independently(self):
        # annotate_priority_preview only picks a winner *within* one target_file's
        # own rows -- it does not know about folder inheritance across different
        # targets (the file vs. the folder it lives in are two separate groups
        # here). Cross-node "nearest wins" is the caller's responsibility once
        # FUSE-side inheritance exists; this just guards that one target's
        # rows never leak into another's severity comparison.
        folder_row = self._policy("/scan_root", "office_hide", "deny")
        file_row = self._policy("/scan_root/report.docx", "night_show", "show")

        api_server.annotate_priority_preview([folder_row, file_row], {}, 12)

        self.assertTrue(folder_row["effective_now"])
        self.assertTrue(file_row["effective_now"])

    def test_auto_run_never_competes_for_effective_now(self):
        rows = [
            self._policy("/f", "auto_rule", "auto_run"),
            self._policy("/f", "show_rule", "show"),
        ]

        api_server.annotate_priority_preview(rows, {}, 12)

        auto_row, show_row = rows
        self.assertTrue(auto_row["context_match_now"])
        self.assertFalse(auto_row["effective_now"])
        self.assertIsNone(auto_row["overridden_by"])
        self.assertTrue(show_row["effective_now"])

    def test_non_matching_context_never_becomes_effective(self):
        rows = [self._policy("/f", "r1", "deny", wifi="aa:bb", start="0", end="1")]

        api_server.annotate_priority_preview(rows, {}, 12)

        self.assertFalse(rows[0]["context_match_now"])
        self.assertFalse(rows[0]["effective_now"])

    def test_parse_error_rows_are_excluded_from_the_preview(self):
        rows = [{"target_file": "/f", "raw_policy": "garbage", "parse_error": "bad"}]

        api_server.annotate_priority_preview(rows, {}, 12)

        self.assertFalse(rows[0]["context_match_now"])
        self.assertFalse(rows[0]["effective_now"])


class ServerFileBrowserTests(unittest.TestCase):
    def test_configured_root_is_used(self):
        with tempfile.TemporaryDirectory() as root:
            with mock.patch.dict(
                os.environ,
                {api_server.FILE_BROWSER_ROOT_ENV: root},
            ):
                self.assertEqual(
                    str(Path(root).resolve()),
                    api_server.get_file_browser_root(),
                )

    def test_path_outside_browser_root_is_rejected(self):
        with tempfile.TemporaryDirectory() as parent:
            root = Path(parent) / "root"
            root.mkdir()
            outside = Path(parent) / "outside"
            outside.mkdir()

            with self.assertRaises(ValueError):
                api_server.resolve_safe_browser_path(outside, str(root))

    def test_directory_entry_exposes_absolute_path_for_selection(self):
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root) / "folder"
            folder.mkdir()

            entry = api_server.serialize_file_entry(folder, str(Path(root).resolve()))

            self.assertEqual("directory", entry["type"])
            self.assertEqual(str(folder.resolve()), entry["absolute_path"])


if __name__ == "__main__":
    unittest.main()
