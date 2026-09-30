#
# QA-LEVEL: L0
# QA-WHAT:  정책 직렬화·파일 탐색·정책 CRUD·문맥 API (함수 단위)
# QA-NEEDS: python3 만
# QA-RUN:   make test-python
# QA-COVERS: F1 F2 F3 F4 F5 F6
import errno
import importlib.util
import base64
import json
import os
from pathlib import Path
import sys
import tempfile
import time
import types
import unittest
from unittest import mock

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey


REPO_ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = REPO_ROOT / "src" / "backend" / "api_server.py"


class _FakePosixIpcExistentialError(Exception):
    """Stand-in for posix_ipc.ExistentialError so `except posix_ipc.ExistentialError`
    resolves to a real exception type instead of raising AttributeError itself."""


def load_api_server():
    # flask/flask_cors are real (installed via pip) so routes run through the
    # actual Flask dispatcher and test_client(). posix_ipc is POSIX-only and
    # unavailable on this platform, so it stays a minimal stub -- any call
    # into it (get_current_context) hits AttributeError, which the route
    # already treats as "shared memory unavailable", matching real behavior
    # when the C daemon isn't running.
    sys.modules.setdefault(
        "posix_ipc",
        types.SimpleNamespace(ExistentialError=_FakePosixIpcExistentialError),
    )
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
            "rule-1|9|18|wifi|bt|process|network|device|auto_run|true|mode:match",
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
            "rule-1|X|X|wifi|bt|process|network|device|deny|true|mode:match",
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

    def test_weekdays_follow_option_without_changing_legacy_ten_fields(self):
        legacy = api_server.parse_policy_string(
            "rule-1|X|X|wifi|bt|process|network|device|deny|true"
        )
        scheduled = api_server.parse_policy_string(
            "rule-1|09:00|09:30|wifi|bt|process|network|device|deny|true|1,3,5"
        )

        self.assertEqual("X", legacy["weekdays"])
        self.assertTrue(legacy["hide"])
        self.assertEqual("1,3,5", scheduled["weekdays"])
        self.assertTrue(scheduled["hide"])

    def test_no_option_action_can_use_weekdays_as_tenth_field(self):
        parsed = api_server.parse_policy_string(
            "rule-1|09:00|09:30|wifi|bt|process|network|device|show|1,2,3"
        )
        self.assertEqual("show", parsed["action"])
        self.assertEqual("1,2,3", parsed["weekdays"])

        policy = api_server.format_policy_string({
            "rule_id": "rule-1", "start": "09:00", "end": "09:30",
            "wifi": "X", "bt": "X", "process": "X", "network": "X", "device": "X",
            "action": "show", "weekdays": [5, 1, 5],
        })
        self.assertEqual("rule-1|09:00|09:30|X|X|X|X|X|show|1,5|mode:match", policy)

    def test_negated_weekdays_are_rejected(self):
        with self.assertRaises(ValueError):
            api_server.normalize_weekdays("!1,2,3,4,5")
        self.assertIsNone(api_server.parse_policy_string(
            "outside|09:00|18:00|X|X|X|X|X|deny|false|!1,2,3,4,5|mode:match"
        ))

    def test_weekday_csv_parser_accepts_only_complete_csv_items(self):
        self.assertEqual("1,2,3", api_server.normalize_weekdays("1,2,3"))
        for value in ("!", "!1", "!1,2,3", "!X", ",", ",,", "1,", ",1", "1,,2", "1, ,2",
                      "!1,", "!,1", "!1,,2", "!X,1", "0", "8", "mon"):
            with self.assertRaises(ValueError, msg=value):
                api_server.normalize_weekdays(value)
            self.assertIsNone(api_server.parse_policy_string(
                f"r|09:00|18:00|X|X|X|X|X|deny|{value}"
            ), value)


    def test_whole_policy_mode_is_final_field_and_legacy_defaults_to_match(self):
        legacy = api_server.parse_policy_string("rule-1|X|X|X|X|X|X|X|deny|false")
        mismatch = api_server.parse_policy_string(
            "rule-1|09:00|18:00|office|X|X|vpn:on|X|deny|false|1,2,3,4,5|mode:mismatch"
        )
        self.assertEqual("match", legacy["mode"])
        self.assertEqual("mismatch", mismatch["mode"])
        self.assertEqual(
            "rule-1|X|X|office|X|X|X|X|deny|false|mode:match",
            api_server.format_policy_string({
                "rule_id": "rule-1", "start": "X", "end": "X", "wifi": "office",
                "bt": "X", "process": "X", "network": "X", "device": "X", "action": "deny",
            }),
        )

    def test_hide_is_not_a_standalone_action(self):
        self.assertNotIn("hide", api_server.VALID_ACTIONS)

    def test_legacy_hide_reads_as_deny_with_hide(self):
        parsed = api_server.parse_policy_string(
            "rule-1|X|X|wifi|bt|hide"
        )

        self.assertEqual("deny", parsed["action"])
        self.assertTrue(parsed["hide"])

    def test_negated_context_fields_are_rejected(self):
        for value in ("!office", "!office,guest"):
            with self.assertRaises(ValueError, msg=value):
                api_server.normalize_context_condition(value)
            self.assertIsNone(api_server.parse_policy_string(f"r|X|X|{value}|X|X|X|X|deny"))

    def test_malformed_context_field_is_rejected_when_parsing_stored_policy(self):
        for value in ("!", ",", ",,", "office,", ",office", "office,,guest",
                      "office, !guest", "!office,!guest", "!X"):
            self.assertIsNone(api_server.parse_policy_string(f"r|X|X|{value}|X|X|X|X|deny"), value)
            self.assertIsNone(api_server.parse_policy_string(
                f"r|X|X|{value}|X|X|X|X|deny|false|mode:mismatch"
            ), value)

    def test_context_condition_normalizes_only_valid_csv_forms(self):
        expected = {
            "X": "X", "office": "office", "office,guest": "office,guest",
        }
        for raw_value, normalized in expected.items():
            self.assertEqual(normalized, api_server.normalize_context_condition(raw_value))

        for raw_value in ("!", "!office", "!office,guest", ",", ",,", "office,", ",office", "office,,guest",
                          "office, !guest", "!office,!guest", "!X", "office, ,guest"):
            with self.assertRaises(ValueError, msg=raw_value):
                api_server.normalize_context_condition(raw_value)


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
        # 인자는 하루 기준 분(0~1439)이다. 시(hour)가 아니다.
        self.assertTrue(api_server._time_matches("22", "6", 23 * 60))
        self.assertTrue(api_server._time_matches("22", "6", 2 * 60))
        self.assertFalse(api_server._time_matches("22", "6", 12 * 60))

    def test_time_matches_reads_minutes(self):
        # 분을 적으면 그 분부터·그 분까지
        self.assertFalse(api_server._time_matches("09:30", "10:30", 9 * 60 + 29))
        self.assertTrue(api_server._time_matches("09:30", "10:30", 9 * 60 + 30))
        self.assertTrue(api_server._time_matches("09:30", "10:30", 10 * 60 + 30))
        self.assertFalse(api_server._time_matches("09:30", "10:30", 10 * 60 + 31))

        # legacy 정수 시각의 끝은 해당 시각의 59분까지다.
        self.assertTrue(api_server._time_matches("9", "18", 18 * 60 + 59))
        self.assertFalse(api_server._time_matches("9", "18", 19 * 60))

        # 밤을 넘기는 구간도 분 단위
        self.assertTrue(api_server._time_matches("22:30", "06:00", 6 * 60))
        self.assertFalse(api_server._time_matches("22:30", "06:00", 22 * 60 + 29))

        # 범위를 벗어난 값은 조건으로 치지 않는다
        self.assertFalse(api_server._time_matches("9:70", "10:00", 9 * 60 + 30))

    def test_minute_schedule_and_weekdays_handle_overnight_start_day(self):
        policy = self._policy(
            "/f", "friday_night", "deny", start="22:30", end="06:00", weekdays="5"
        )
        self.assertTrue(api_server.policy_matches_now(policy, {}, 22, 30, 5))
        self.assertTrue(api_server.policy_matches_now(policy, {}, 1, 0, 6))
        self.assertFalse(api_server.policy_matches_now(policy, {}, 1, 0, 7))
        self.assertTrue(api_server.policy_matches_now(policy, {}, 6, 0, 6))
        self.assertFalse(api_server.policy_matches_now(policy, {}, 6, 1, 6))

    def test_new_time_format_accepts_minute_level_values(self):
        for value in ("09:00", "09:15", "09:30", "23:59", "00:00", "9:30"):
            self.assertIsNotNone(api_server._parse_time_token(value, allow_legacy=False))
        # 분은 두 자리를 요구한다 — "9:5" 같은 오타가 조용히 통과하지 않게
        for value in ("09:60", "24:00", "9:5", "09:", "0915", "09:15:00"):
            self.assertIsNone(api_server._parse_time_token(value, allow_legacy=False))
            with self.assertRaises(ValueError):
                api_server.validate_time_ranges(value, "10:00")

    def test_invalid_stored_time_does_not_match_preview(self):
        policy = self._policy("/f", "invalid", "deny", start="09:60", end="10:00")
        self.assertFalse(api_server.policy_matches_now(policy, {}, 9, 30, 1))
        policy = self._policy("/f", "invalid-x", "deny", start="X", end="09:15")
        self.assertFalse(api_server.policy_matches_now(policy, {}, 9, 30, 1))

    def test_legacy_hour_end_stops_at_the_top_of_the_hour(self):
        # 분을 안 적은 옛 값은 00분이다 — 끝이 18 이면 18:00 까지다
        policy = self._policy("/f", "legacy", "deny", start="9", end="18")
        self.assertTrue(api_server.policy_matches_now(policy, {}, 18, 0, 2))
        self.assertFalse(api_server.policy_matches_now(policy, {}, 18, 1, 2))

    def test_minute_level_policy_matches_its_exact_boundary(self):
        policy = self._policy("/f", "minute", "deny", start="09:15", end="09:45")
        self.assertFalse(api_server.policy_matches_now(policy, {}, 9, 14, 2))
        self.assertTrue(api_server.policy_matches_now(policy, {}, 9, 15, 2))
        self.assertTrue(api_server.policy_matches_now(policy, {}, 9, 45, 2))
        self.assertFalse(api_server.policy_matches_now(policy, {}, 9, 46, 2))

    def test_explicit_end_time_matches_its_exact_boundary(self):
        policy = self._policy("/f", "converted", "deny", start="09:00", end="18:30")
        self.assertTrue(api_server.policy_matches_now(policy, {}, 18, 30, 2))
        self.assertFalse(api_server.policy_matches_now(policy, {}, 18, 31, 2))

    def test_policy_matches_now_checks_every_dimension(self):
        policy = self._policy("/f", "r1", "deny", wifi="aa:bb", start="0", end="23")

        self.assertTrue(
            api_server.policy_matches_now(policy, {"wifi": [{"bssid": "aa:bb"}]}, 10, 0, 1)
        )
        self.assertFalse(
            api_server.policy_matches_now(policy, {"wifi": [{"bssid": "cc:dd"}]}, 10, 0, 1)
        )

    def test_whole_policy_mismatch_inverts_the_complete_and_result(self):
        policy = self._policy(
            "/f", "outside", "deny", start="09:00", end="18:00", weekdays="1,2,3,4,5",
            wifi="office", network="vpn:on", mode="mismatch",
        )
        office_context = {"wifi": [{"bssid": "office"}], "gateway": {"tun0": 1}}
        self.assertFalse(api_server.policy_matches_now(policy, office_context, 10, 0, 1))
        self.assertTrue(api_server.policy_matches_now(policy, office_context, 19, 0, 1))
        self.assertTrue(api_server.policy_matches_now(policy, office_context, 10, 0, 6))
        self.assertTrue(api_server.policy_matches_now(
            policy, {"wifi": [{"bssid": "outside"}], "gateway": {"tun0": 1}}, 10, 0, 1
        ))
        self.assertTrue(api_server.policy_matches_now(
            policy, {"wifi": [{"bssid": "office"}], "gateway": {"tun0": 0}}, 10, 0, 1
        ))
        self.assertFalse(api_server.policy_matches_now(
            self._policy("/f", "empty", "deny", mode="mismatch"), {}, 10, 0, 1
        ))

    def test_malformed_stored_context_condition_is_a_non_match(self):
        for value in (",", "office,", ",office", "office,,guest"):
            policy = self._policy("/f", "bad", "deny", wifi=value)
            self.assertFalse(api_server.policy_matches_now(policy, {"wifi": []}, 10), value)

    def test_malformed_stored_weekday_csv_is_a_preview_non_match(self):
        for weekdays in ("1,", ",1", "1,,2", "!1,", "!,1", "!1,,2", "1, ,2"):
            policy = self._policy("/f", "bad-weekdays", "deny", start="09:00", end="18:00", weekdays=weekdays)
            self.assertFalse(api_server.policy_matches_now(policy, {}, 10, 0, 1), weekdays)

    def test_connected_bt_is_separate_from_scanned_bt(self):
        # 연결된 기기만 있고 주변 스캔은 비어 있는 상태
        context = {"bt": [], "connected_bt": [{"mac": "aa:bb", "name": "buds"}]}

        by_network = self._policy("/f", "r1", "deny", network="connected_bt:aa:bb")
        self.assertTrue(api_server.policy_matches_now(by_network, context, 10, 0, 1))

        # bt 필드(주변 스캔)로는 안 잡혀야 한다 — 데몬과 같은 판정
        by_bt = self._policy("/f", "r2", "deny", bt="aa:bb")
        self.assertFalse(api_server.policy_matches_now(by_bt, context, 10, 0, 1))

        # 연결이 끊기면 조건도 풀린다
        self.assertFalse(api_server.policy_matches_now(by_network, {"connected_bt": []}, 10, 0, 1))

    def test_show_outranks_deny_on_the_same_target(self):
        rows = [
            self._policy("/f", "deny_rule", "deny"),
            self._policy("/f", "show_rule", "show"),
        ]

        api_server.annotate_priority_preview(rows, {}, 12, 0, 1)

        deny_row, show_row = rows
        self.assertFalse(deny_row["effective_now"])
        self.assertTrue(show_row["effective_now"])
        self.assertEqual("show_rule", deny_row["overridden_by"]["rule_id"])

    def test_different_targets_are_resolved_independently(self):
        # annotate_priority_preview only picks a winner *within* one target_file's
        # own rows -- it does not know about folder inheritance across different
        # targets (the file vs. the folder it lives in are two separate groups
        # here). Cross-node "nearest wins" is the caller's responsibility once
        # FUSE-side inheritance exists; this just guards that one target's
        # rows never leak into another's severity comparison.
        folder_row = self._policy("/scan_root", "office_hide", "deny")
        file_row = self._policy("/scan_root/report.docx", "night_show", "show")

        api_server.annotate_priority_preview([folder_row, file_row], {}, 12, 0, 1)

        self.assertTrue(folder_row["effective_now"])
        self.assertTrue(file_row["effective_now"])

    def test_auto_run_never_competes_for_effective_now(self):
        rows = [
            self._policy("/f", "auto_rule", "auto_run"),
            self._policy("/f", "show_rule", "show"),
        ]

        api_server.annotate_priority_preview(rows, {}, 12, 0, 1)

        auto_row, show_row = rows
        self.assertTrue(auto_row["context_match_now"])
        self.assertFalse(auto_row["effective_now"])
        self.assertIsNone(auto_row["overridden_by"])
        self.assertTrue(show_row["effective_now"])

    def test_non_matching_context_never_becomes_effective(self):
        rows = [self._policy("/f", "r1", "deny", wifi="aa:bb", start="0", end="1")]

        api_server.annotate_priority_preview(rows, {}, 12, 0, 1)

        self.assertFalse(rows[0]["context_match_now"])
        self.assertFalse(rows[0]["effective_now"])

    def test_parse_error_rows_are_excluded_from_the_preview(self):
        rows = [{"target_file": "/f", "raw_policy": "garbage", "parse_error": "bad"}]

        api_server.annotate_priority_preview(rows, {}, 12, 0, 1)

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

    def test_browser_path_maps_to_separate_policy_backing_root(self):
        with tempfile.TemporaryDirectory() as parent:
            browser_root = Path(parent) / "mount"
            backing_root = Path(parent) / "backing"
            browser_root.mkdir()
            backing_root.mkdir()
            (backing_root / "hidden" / "nested").mkdir(parents=True)

            with mock.patch.dict(os.environ, {
                api_server.FILE_BROWSER_ROOT_ENV: str(browser_root),
                api_server.POLICY_BACKING_ROOT_ENV: str(backing_root),
            }):
                logical = browser_root / "hidden" / "nested"
                mapped = api_server.browser_to_backing_path(str(logical))

            self.assertEqual(str((backing_root / "hidden" / "nested").resolve()), mapped)


EMPTY_CONTEXT = {
    "wifi": [], "bt": [], "process": [], "all_processes": [],
    "visible_processes": [], "hidden_processes": [], "connected_wifi": None,
    "connected_bt": [], "gateway": None, "devices": [],
}


def _no_xattr(_path, _key):
    raise OSError(61, "No data available")


class PolicyApiRouteTests(unittest.TestCase):
    """Route-level tests via the real Flask test client -- checks the actual
    HTTP status/body, not just the underlying helper functions. os.setxattr/
    getxattr/removexattr don't exist on Windows, so they're mocked per test
    with create=True; everything else (paths, JSON body) is real."""

    def setUp(self):
        # 기존 CRUD 회귀 테스트도 실제 서명 교환을 거쳐 인증 경계 안에서 실행한다.
        self.key_directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.key_directory.cleanup)
        self.private_key = Ed25519PrivateKey.generate()
        public_key_path = Path(self.key_directory.name) / "public.pem"
        public_key_path.write_bytes(self.private_key.public_key().public_bytes(
            encoding=serialization.Encoding.PEM,
            format=serialization.PublicFormat.SubjectPublicKeyInfo,
        ))
        self.app = api_server.create_app({
            "TESTING": True,
            "CAAFS_POLICY_MANAGER_PUBLIC_KEY": str(public_key_path),
            "CAAFS_AUTH_PROCESS_UID": 4242,
        })
        self.client = self.app.test_client()
        now = int(time.time())
        payload = {
            "jti": "existing-route-tests-authorization-0001",
            "iat": now,
            "exp": now + 300,
            "aud": "caafs-policy-manager",
            "action": "open",
            "target_uid": 4242,
            "server_instance": self.app.extensions["caafs_admin_auth"].instance_id,
        }
        payload_bytes = json.dumps(
            payload, sort_keys=True, separators=(",", ":")
        ).encode("utf-8")
        token = ".".join((
            base64.urlsafe_b64encode(payload_bytes).rstrip(b"=").decode("ascii"),
            base64.urlsafe_b64encode(self.private_key.sign(payload_bytes)).rstrip(b"=").decode("ascii"),
        ))
        exchange = self.client.post(
            "/api/auth/exchange",
            json={"token": token},
            headers={"Origin": "http://127.0.0.1:5173"},
        )
        self.assertEqual(200, exchange.status_code)
        self.client.environ_base["HTTP_ORIGIN"] = "http://127.0.0.1:5173"
        self.client.environ_base["HTTP_X_CSRF_TOKEN"] = exchange.get_json()["csrf_token"]

    def _base_payload(self, target_file, policy_root, **overrides):
        payload = {
            "target_file": target_file,
            "policy_root": policy_root,
            "rule_id": "r1",
            "start": "X",
            "end": "X",
            "wifi": "X",
            "bt": "X",
            "action": "deny",
        }
        payload.update(overrides)
        return payload

    # --- POST /api/policy ---------------------------------------------

    def test_post_policy_missing_fields_returns_400(self):
        response = self.client.post("/api/policy", json={"rule_id": "r1"})
        self.assertEqual(400, response.status_code)
        self.assertEqual("missing_fields", response.get_json()["error"])

    def test_post_policy_invalid_action_returns_400(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "file.txt"
            target.touch()
            payload = self._base_payload(str(target), root, action="delete_everything")
            response = self.client.post("/api/policy", json=payload)
        self.assertEqual(400, response.status_code)
        self.assertEqual("invalid_action", response.get_json()["error"])

    def test_post_policy_accepts_minute_level_times(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "file.txt"
            target.touch()
            payload = self._base_payload(str(target), root, start="09:15", end="10:00")
            with mock.patch.object(api_server.os, "getxattr", side_effect=_no_xattr, create=True), \
                    mock.patch.object(api_server.os, "setxattr", create=True):
                response = self.client.post("/api/policy", json=payload)
        self.assertEqual(200, response.status_code)

    def test_post_policy_rejects_malformed_times(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "file.txt"
            target.touch()
            payload = self._base_payload(str(target), root, start="09:60", end="10:00")
            response = self.client.post("/api/policy", json=payload)
        self.assertEqual(400, response.status_code)
        self.assertEqual("invalid_schedule", response.get_json()["error"])

    def test_post_policy_rejects_mixed_or_empty_negative_condition(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "file.txt"
            target.touch()
            for wifi in ("!", ",", ",,", "office,", ",office", "office,,guest",
                         "office, !guest", "!office,!guest", "!X", "office, ,guest"):
                response = self.client.post(
                    "/api/policy", json=self._base_payload(str(target), root, wifi=wifi)
                )
                self.assertEqual(400, response.status_code)
                self.assertEqual("invalid_policy_condition", response.get_json()["error"])

    def test_post_policy_rejects_negated_context_and_weekday_conditions(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "file.txt"
            target.touch()
            context_response = self.client.post(
                "/api/policy", json=self._base_payload(str(target), root, wifi="!office")
            )
            weekday_response = self.client.post(
                "/api/policy", json=self._base_payload(str(target), root, weekdays="!1,2,3")
            )
        self.assertEqual(400, context_response.status_code)
        self.assertEqual("invalid_policy_condition", context_response.get_json()["error"])
        self.assertEqual(400, weekday_response.status_code)
        self.assertEqual("invalid_schedule", weekday_response.get_json()["error"])

    def test_post_policy_rejects_unconditional_whole_policy_mismatch(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "target.txt"
            target.touch()
            response = self.client.post(
                "/api/policy", json=self._base_payload(str(target), root, mode="mismatch")
            )
        self.assertEqual(400, response.status_code)
        self.assertEqual("invalid_policy_condition", response.get_json()["error"])

    def test_post_policy_missing_target_returns_400(self):
        with tempfile.TemporaryDirectory() as root:
            payload = self._base_payload(str(Path(root) / "missing.txt"), root)
            response = self.client.post("/api/policy", json=payload)
        self.assertEqual(400, response.status_code)
        self.assertEqual("invalid_target_file", response.get_json()["error"])

    def test_post_policy_target_outside_root_returns_400(self):
        with tempfile.TemporaryDirectory() as parent:
            policy_root = Path(parent) / "root"
            policy_root.mkdir()
            outside = Path(parent) / "outside.txt"
            outside.touch()
            payload = self._base_payload(str(outside), str(policy_root))
            response = self.client.post("/api/policy", json=payload)
        self.assertEqual(400, response.status_code)
        self.assertEqual("target_outside_policy_root", response.get_json()["error"])

    def test_post_policy_accepts_folder_target(self):
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root) / "sub"
            folder.mkdir()
            payload = self._base_payload(str(folder), root, hide=True)
            written = {}

            def fake_setxattr(path, _key, value, *_a, **_kw):
                written[path] = value

            with mock.patch.object(api_server.os, "getxattr", side_effect=_no_xattr, create=True), \
                    mock.patch.object(api_server.os, "setxattr", side_effect=fake_setxattr, create=True):
                response = self.client.post("/api/policy", json=payload)

        self.assertEqual(200, response.status_code)
        self.assertIn(str(folder), written)
        self.assertIn(b"deny", written[str(folder)])

    # --- 정책 blob 크기 상한 (P2-7) ---------------------------------

    def _long_process_payload(self, target, root, path_count):
        """process 필드에 긴 경로를 여러 개 넣어 blob 을 부풀린다. 경로 하나가 약 70B."""
        processes = ",".join(f"/usr/bin/{'a' * 60}{index}" for index in range(path_count))
        return self._base_payload(target, root, process=processes)

    def test_post_policy_under_size_limit_is_saved(self):
        """한도 아래면 그대로 저장된다 -- 아래 초과 케이스의 대조군."""
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "a.txt"
            target.touch()
            payload = self._long_process_payload(str(target), root, 40)   # 약 2.8KB
            written = {}

            def fake_setxattr(path, _key, value, *_a, **_kw):
                written[path] = value

            with mock.patch.object(api_server.os, "getxattr", side_effect=_no_xattr, create=True), \
                    mock.patch.object(api_server.os, "setxattr", side_effect=fake_setxattr, create=True):
                response = self.client.post("/api/policy", json=payload)

        self.assertEqual(200, response.status_code)
        self.assertLessEqual(len(written[str(target)]), api_server.MAX_POLICY_BLOB_BYTES)

    def test_post_policy_over_size_limit_returns_400_without_writing(self):
        """한도를 넘으면 setxattr 을 부르기 전에 400 으로 막는다."""
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "a.txt"
            target.touch()
            payload = self._long_process_payload(str(target), root, 80)   # 약 5.6KB
            calls = []

            def fake_setxattr(path, _key, _value, *_a, **_kw):
                calls.append(path)

            with mock.patch.object(api_server.os, "getxattr", side_effect=_no_xattr, create=True), \
                    mock.patch.object(api_server.os, "setxattr", side_effect=fake_setxattr, create=True):
                response = self.client.post("/api/policy", json=payload)

        self.assertEqual(400, response.status_code)
        self.assertEqual("policy_too_long", response.get_json()["error"])
        self.assertEqual([], calls)        # 파일에 손대지 않았다

    def test_post_policy_maps_enospc_to_policy_too_long(self):
        """사전 검사를 통과해도 파일시스템이 거부하면 500 이 아니라 400 이다.
        같은 파일에 다른 xattr 이 있으면 블록을 나눠 써 한도가 더 낮아진다."""
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "a.txt"
            target.touch()
            payload = self._base_payload(str(target), root)

            def fake_setxattr(*_a, **_kw):
                raise OSError(errno.ENOSPC, "No space left on device")

            with mock.patch.object(api_server.os, "getxattr", side_effect=_no_xattr, create=True), \
                    mock.patch.object(api_server.os, "setxattr", side_effect=fake_setxattr, create=True):
                response = self.client.post("/api/policy", json=payload)

        self.assertEqual(400, response.status_code)
        self.assertEqual("policy_too_long", response.get_json()["error"])

    def test_post_policy_duplicate_rule_id_returns_409(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "a.txt"
            target.touch()
            other = Path(root) / "b.txt"
            other.touch()
            payload = self._base_payload(str(target), root, rule_id="dup")

            def fake_getxattr(path, key):
                if path == str(other):
                    return b"dup|X|X|X|X|X|X|X|deny"
                raise OSError(61, "No data available")

            with mock.patch.object(api_server.os, "getxattr", side_effect=fake_getxattr, create=True):
                response = self.client.post("/api/policy", json=payload)

        self.assertEqual(409, response.status_code)
        self.assertEqual("duplicate_rule_id", response.get_json()["error"])

    # --- DELETE /api/policy ---------------------------------------------

    def test_delete_policy_missing_target_file_returns_400(self):
        response = self.client.delete("/api/policy", json={})
        self.assertEqual(400, response.status_code)

    def test_delete_policy_nonexistent_target_returns_400(self):
        with tempfile.TemporaryDirectory() as root:
            response = self.client.delete(
                "/api/policy", json={"target_file": str(Path(root) / "nope.txt")}
            )
        self.assertEqual(400, response.status_code)

    def test_delete_policy_removes_matching_rule_only(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "f.txt"
            target.touch()
            written = {}

            def fake_getxattr(_path, _key):
                return b"keep|X|X|X|X|X|X|X|show\ngone|X|X|X|X|X|X|X|deny"

            def fake_setxattr(path, _key, value, *_a, **_kw):
                written["blob"] = value

            with mock.patch.object(api_server.os, "getxattr", side_effect=fake_getxattr, create=True), \
                    mock.patch.object(api_server.os, "setxattr", side_effect=fake_setxattr, create=True):
                response = self.client.delete(
                    "/api/policy", json={"target_file": str(target), "rule_id": "gone"}
                )

        self.assertEqual(200, response.status_code)
        self.assertIn(b"keep|", written["blob"])
        self.assertNotIn(b"gone|", written["blob"])

    # --- GET /api/policies -----------------------------------------------

    def test_get_policies_includes_folders_with_target_type_and_effective_now(self):
        with tempfile.TemporaryDirectory() as root:
            sub = Path(root) / "sub"
            sub.mkdir()
            plain_file = Path(root) / "f.txt"
            plain_file.touch()

            def fake_getxattr(path, _key):
                if path == str(sub):
                    return b"folder_rule|X|X|X|X|X|X|X|deny|true"
                if path == str(plain_file):
                    return b"file_rule|X|X|X|X|X|X|X|show"
                raise OSError(61, "No data available")

            with mock.patch.object(api_server.os, "getxattr", side_effect=fake_getxattr, create=True), \
                    mock.patch.object(api_server, "get_current_context", return_value=dict(EMPTY_CONTEXT)):
                response = self.client.get(f"/api/policies?path={root}")

        self.assertEqual(200, response.status_code)
        data = response.get_json()
        by_rule = {p["rule_id"]: p for p in data["policies"] if p.get("rule_id")}
        self.assertEqual("directory", by_rule["folder_rule"]["target_type"])
        self.assertEqual("file", by_rule["file_rule"]["target_type"])
        self.assertTrue(by_rule["folder_rule"]["effective_now"])
        self.assertTrue(by_rule["file_rule"]["effective_now"])
        # `root` itself carries no xattr in this test, so there's no scan-root banner.
        self.assertIsNone(data["scan_root_effective_policy"])

    def test_get_policies_lists_policyless_child_as_inherited_from_hidden_root(self):
        with tempfile.TemporaryDirectory() as parent:
            browser_root = Path(parent) / "mount"
            backing_root = Path(parent) / "backing"
            logical_folder = browser_root / "private"
            storage_folder = backing_root / "private"
            browser_root.mkdir()
            storage_folder.mkdir(parents=True)
            storage_child = storage_folder / "report.txt"
            storage_child.touch()

            def fake_getxattr(path, _key):
                if Path(path) == storage_folder:
                    return b"folder_hide|X|X|X|X|X|X|X|deny|true"
                raise OSError(61, "No data available")

            with mock.patch.dict(os.environ, {
                    api_server.FILE_BROWSER_ROOT_ENV: str(browser_root),
                    api_server.POLICY_BACKING_ROOT_ENV: str(backing_root),
                }), mock.patch.object(
                    api_server.os, "getxattr", side_effect=fake_getxattr, create=True
                ), mock.patch.object(
                    api_server, "get_current_context", return_value=dict(EMPTY_CONTEXT)
                ):
                response = self.client.get(f"/api/policies?path={logical_folder}")

        self.assertEqual(200, response.status_code)
        data = response.get_json()
        child = next(row for row in data["policies"] if row["file_name"] == "report.txt")
        self.assertEqual("inherited", child["policy_state"])
        self.assertEqual("deny", child["effective_action"])
        self.assertTrue(child["effective_hide"])
        self.assertEqual(str(logical_folder / "report.txt"), child["target_file"])
        self.assertEqual(str(logical_folder), child["applied_policy_source"])
        self.assertEqual(1, child["inheritance_depth"])
        self.assertFalse(child["direct_policy_present"])

    def test_get_policies_skips_mismatched_near_ancestor_for_effective_source(self):
        with tempfile.TemporaryDirectory() as parent:
            browser_root = Path(parent) / "mount"
            backing_root = Path(parent) / "backing"
            logical_folder = browser_root / "upper" / "near"
            storage_upper = backing_root / "upper"
            storage_folder = storage_upper / "near"
            browser_root.mkdir()
            storage_folder.mkdir(parents=True)
            storage_child = storage_folder / "report.txt"
            storage_child.touch()

            def fake_getxattr(path, _key):
                if Path(path) == storage_folder:
                    return b"near|X|X|OTHER-WIFI|X|show"
                if Path(path) == storage_upper:
                    return b"upper|X|X|deny"
                raise OSError(61, "No data available")

            with mock.patch.dict(os.environ, {
                    api_server.FILE_BROWSER_ROOT_ENV: str(browser_root),
                    api_server.POLICY_BACKING_ROOT_ENV: str(backing_root),
                }), mock.patch.object(
                    api_server.os, "getxattr", side_effect=fake_getxattr, create=True
                ), mock.patch.object(
                    api_server, "get_current_context", return_value=dict(EMPTY_CONTEXT)
                ):
                response = self.client.get(f"/api/policies?path={logical_folder}")

        self.assertEqual(200, response.status_code)
        child = next(
            row for row in response.get_json()["policies"]
            if row["file_name"] == "report.txt"
        )
        self.assertEqual(str(browser_root / "upper"), child["applied_policy_source"])
        self.assertEqual(2, child["inheritance_depth"])
        self.assertEqual("deny", child["effective_action"])

    def test_post_policy_writes_xattr_to_backing_path(self):
        with tempfile.TemporaryDirectory() as parent:
            browser_root = Path(parent) / "mount"
            backing_root = Path(parent) / "backing"
            browser_root.mkdir()
            backing_root.mkdir()
            storage_target = backing_root / "report.txt"
            storage_target.touch()
            logical_target = browser_root / "report.txt"
            writes = []

            def fake_setxattr(path, key, value, *_args):
                writes.append((Path(path), key, value))

            with mock.patch.dict(os.environ, {
                    api_server.FILE_BROWSER_ROOT_ENV: str(browser_root),
                    api_server.POLICY_BACKING_ROOT_ENV: str(backing_root),
                }), mock.patch.object(
                    api_server, "find_rule_id_conflict", return_value=None
                ), mock.patch.object(
                    api_server, "read_policy_blob", return_value=""
                ), mock.patch.object(
                    api_server.os, "setxattr", side_effect=fake_setxattr, create=True
                ):
                response = self.client.post(
                    "/api/policy",
                    json=self._base_payload(str(logical_target), str(browser_root)),
                )

        self.assertEqual(200, response.status_code)
        self.assertEqual(storage_target, writes[0][0])
        self.assertEqual(str(logical_target), response.get_json()["target_file"])

    def test_get_files_reads_backing_root_but_returns_logical_paths(self):
        with tempfile.TemporaryDirectory() as parent:
            browser_root = Path(parent) / "mount"
            backing_root = Path(parent) / "backing"
            browser_root.mkdir()
            backing_root.mkdir()
            (backing_root / "hidden.txt").touch()

            with mock.patch.dict(os.environ, {
                api_server.FILE_BROWSER_ROOT_ENV: str(browser_root),
                api_server.POLICY_BACKING_ROOT_ENV: str(backing_root),
            }):
                response = self.client.get("/api/files?path=")

        self.assertEqual(200, response.status_code)
        item = response.get_json()["items"][0]
        self.assertEqual(str(browser_root / "hidden.txt"), item["absolute_path"])

    def test_get_policies_missing_path_returns_400(self):
        response = self.client.get("/api/policies")
        self.assertEqual(400, response.status_code)

    # --- GET /api/files ----------------------------------------------------

    def test_get_files_rejects_path_outside_root(self):
        with tempfile.TemporaryDirectory() as root:
            with mock.patch.dict(os.environ, {api_server.FILE_BROWSER_ROOT_ENV: root}):
                response = self.client.get("/api/files?path=../../etc")
        self.assertEqual(403, response.status_code)

    def test_get_files_nonexistent_path_returns_404(self):
        with tempfile.TemporaryDirectory() as root:
            with mock.patch.dict(os.environ, {api_server.FILE_BROWSER_ROOT_ENV: root}):
                response = self.client.get("/api/files?path=nope")
        self.assertEqual(404, response.status_code)

    # --- GET /api/context ----------------------------------------------------

    def test_get_context_returns_error_when_shared_memory_unavailable(self):
        response = self.client.get("/api/context")
        self.assertEqual(500, response.status_code)
        self.assertIn("error", response.get_json())


if __name__ == "__main__":
    unittest.main()
