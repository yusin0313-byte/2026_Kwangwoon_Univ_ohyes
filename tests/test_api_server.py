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


class _FakePosixIpcBusyError(Exception):
    """posix_ipc.BusyError 대역 — 세마포어 획득 시간 초과."""


def load_api_server():
    # flask/flask_cors are real (installed via pip) so routes run through the
    # actual Flask dispatcher and test_client(). posix_ipc is POSIX-only and
    # unavailable on this platform, so it stays a minimal stub -- any call
    # into it (get_current_context) hits AttributeError, which the route
    # already treats as "shared memory unavailable", matching real behavior
    # when the C daemon isn't running.
    # BusyError 도 넣어 둔다 — get_current_context() 의 `except posix_ipc.BusyError`
    # 절이 평가될 때 스텁에 이름이 없으면 AttributeError 가 새로 난다.
    sys.modules.setdefault(
        "posix_ipc",
        types.SimpleNamespace(
            ExistentialError=_FakePosixIpcExistentialError,
            BusyError=_FakePosixIpcBusyError,
        ),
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

        # 분을 안 적은 옛 값은 00분이다 — 끝이 18 이면 18:00 까지
        self.assertTrue(api_server._time_matches("9", "18", 18 * 60))
        self.assertFalse(api_server._time_matches("9", "18", 18 * 60 + 1))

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


def _authenticated_client(testcase):
    """관리자 인증(서명 토큰 교환 → 세션·CSRF)을 마친 test client 를 돌려준다.

    /api/policy 는 관리자 인증 뒤에만 쓸 수 있다. 저장 경로를 시험하는 테스트는
    이 client 를 써야 401 이 아니라 원래 보려던 응답을 받는다.
    """
    # 기존 CRUD 회귀 테스트도 실제 서명 교환을 거쳐 인증 경계 안에서 실행한다.
    key_directory = tempfile.TemporaryDirectory()
    testcase.addCleanup(key_directory.cleanup)
    private_key = Ed25519PrivateKey.generate()
    public_key_path = Path(key_directory.name) / "public.pem"
    public_key_path.write_bytes(private_key.public_key().public_bytes(
        encoding=serialization.Encoding.PEM,
        format=serialization.PublicFormat.SubjectPublicKeyInfo,
    ))
    app = api_server.create_app({
        "TESTING": True,
        "CAAFS_POLICY_MANAGER_PUBLIC_KEY": str(public_key_path),
        "CAAFS_AUTH_PROCESS_UID": 4242,
    })
    client = app.test_client()
    now = int(time.time())
    payload = {
        "jti": f"route-tests-authorization-{time.time_ns()}",   # 한 프로세스에서 여러 번 불러도 겹치지 않게
        "iat": now,
        "exp": now + 300,
        "aud": "caafs-policy-manager",
        "action": "open",
        "target_uid": 4242,
        "server_instance": app.extensions["caafs_admin_auth"].instance_id,
    }
    payload_bytes = json.dumps(
        payload, sort_keys=True, separators=(",", ":")
    ).encode("utf-8")
    token = ".".join((
        base64.urlsafe_b64encode(payload_bytes).rstrip(b"=").decode("ascii"),
        base64.urlsafe_b64encode(private_key.sign(payload_bytes)).rstrip(b"=").decode("ascii"),
    ))
    exchange = client.post(
        "/api/auth/exchange",
        json={"token": token},
        headers={"Origin": "http://127.0.0.1:5173"},
    )
    testcase.assertEqual(200, exchange.status_code)
    client.environ_base["HTTP_ORIGIN"] = "http://127.0.0.1:5173"
    client.environ_base["HTTP_X_CSRF_TOKEN"] = exchange.get_json()["csrf_token"]
    return client


class RoomApiTests(unittest.TestCase):
    """방 등록 — 지문은 서버 안에만 있고 브라우저에는 이름·상태만 간다."""

    AP1, AP2, AP3 = "00:11:22:33:44:01", "00:11:22:33:44:02", "00:11:22:33:44:03"
    TOKEN = "room:연구실~보통~001122334401=-50;001122334402=-60;001122334403=-70"

    def setUp(self):
        api_server._room_scans.clear()
        api_server._room_scan_stamp = None
        api_server._room_captures.clear()
        self.client = api_server.app.test_client()
        # 테스트 중에는 공유 메모리를 읽는 스레드를 띄우지 않는다
        patcher = mock.patch.object(api_server, "start_room_scan_thread")
        patcher.start()
        self.addCleanup(patcher.stop)

    def _context(self, stamp, s1=-50, s2=-60, s3=-70):
        return {"wifi": [{"bssid": self.AP1, "signal": s1}, {"bssid": self.AP2, "signal": s2},
                         {"bssid": self.AP3, "signal": s3}],
                "updated_at": {"wifi": stamp}}

    def _fill(self, count):
        for stamp in range(1, count + 1):
            api_server.room_scan_observe(self._context(stamp))

    def test_capture_ready_without_exposing_fingerprint(self):
        self._fill(3)
        with mock.patch.object(api_server, "get_current_context", return_value=self._context(3)):
            response = self.client.post("/api/room-capture", json={"name": "연구실", "range": "보통"})
        self.assertEqual(200, response.status_code)
        body = response.get_json()
        self.assertEqual("ready", body["status"])
        self.assertEqual(3, body["ap_count"])
        text = response.get_data(as_text=True).lower()
        self.assertNotIn("001122334401", text)
        self.assertNotIn("00:11:22:33:44:01", text)

    def test_capture_pending_then_completes(self):
        self._fill(1)
        with mock.patch.object(api_server, "get_current_context", return_value=self._context(1)):
            ref = self.client.post("/api/room-capture", json={"name": "연구실"}).get_json()["ref"]
            self.assertEqual("pending", self.client.get(f"/api/room-capture/{ref}").get_json()["status"])
        with mock.patch.object(api_server, "get_current_context", return_value=self._context(3)):
            api_server.room_scan_observe(self._context(2))
            self.assertEqual("ready", self.client.get(f"/api/room-capture/{ref}").get_json()["status"])

    def test_capture_eta_counts_remaining_scans(self):
        # 비슷한 스캔 1회, 마지막 스캔 5초 전 → 남은 2회 = 15초 + (15 − 5)초
        api_server.room_scan_observe(self._context(1000))
        self.assertEqual(25, api_server._room_capture_eta(1, now=1005))
        # 2회 모았고 다음 스캔이 늦어지면(주기 초과) 0 에서 멈춘다
        self.assertEqual(0, api_server._room_capture_eta(2, now=1100))
        # 모은 스캔이 없으면 추정하지 않는다
        self.assertIsNone(api_server._room_capture_eta(0, now=1005))

    def test_capture_rejects_bad_name_and_range(self):
        self.assertEqual(400, self.client.post("/api/room-capture", json={"name": "a:b"}).status_code)
        self.assertEqual(400, self.client.post("/api/room-capture", json={"name": "a", "range": "크게"}).status_code)
        self.assertEqual(404, self.client.get("/api/room-capture/nope").status_code)

    def _save(self, root, network, blob=""):
        target = Path(root) / "file.txt"
        target.touch()
        payload = {"target_file": str(target), "policy_root": root, "rule_id": "r1", "start": "X", "end": "X",
                   "wifi": "X", "bt": "X", "network": network, "action": "deny", "mode": "mismatch"}
        with mock.patch.object(api_server.os, "getxattr", side_effect=_no_xattr, create=True), \
                mock.patch.object(api_server, "read_policy_blob", return_value=blob), \
                mock.patch.object(api_server.os, "setxattr", create=True) as setxattr:
            # 정책 저장은 관리자 인증이 필요하다 — 테스트당 한 번만 교환한다
            if not hasattr(self, "auth_client"):
                self.auth_client = _authenticated_client(self)
            response = self.auth_client.post("/api/policy", json=payload)
        written = setxattr.call_args[0][2].decode() if setxattr.called else None
        return response, written

    def test_save_with_ref_writes_fingerprint_but_returns_name_only(self):
        self._fill(3)
        with mock.patch.object(api_server, "get_current_context", return_value=self._context(3)):
            ref = self.client.post("/api/room-capture", json={"name": "연구실"}).get_json()["ref"]
        with tempfile.TemporaryDirectory() as root:
            response, written = self._save(root, f"room:연구실@{ref}")
        self.assertEqual(200, response.status_code, response.get_json())
        self.assertIn("room:연구실~보통~001122334401=-50", written)     # 저장본에는 지문
        body = response.get_data(as_text=True)
        self.assertNotIn("001122334401", body)                          # 응답에는 없다
        self.assertEqual("room:연구실", response.get_json()["policy"]["network"])

    def test_save_with_name_reuses_existing_fingerprint(self):
        with tempfile.TemporaryDirectory() as root:
            response, written = self._save(root, "room:연구실", blob=f"r0|X|X|X|X|X|{self.TOKEN}|X|deny|false")
        self.assertEqual(200, response.status_code, response.get_json())
        self.assertIn(self.TOKEN, written)

    def test_save_rejects_unknown_room(self):
        with tempfile.TemporaryDirectory() as root:
            unknown_ref, _ = self._save(root, "room:연구실@nope")
            unknown_name, _ = self._save(root, "room:없는방")
            bad_token, _ = self._save(root, "room:a~크게~001122334401=-50")
        for response in (unknown_ref, unknown_name, bad_token):
            self.assertEqual(400, response.status_code)
            self.assertEqual("invalid_room_condition", response.get_json()["error"])

    def test_stored_room_token_must_be_complete(self):
        self.assertIsNotNone(api_server.parse_policy_string(f"r|X|X|X|X|X|{self.TOKEN}|X|deny"))
        self.assertIsNone(api_server.parse_policy_string("r|X|X|X|X|X|room:연구실|X|deny"))
        self.assertIsNone(api_server.parse_policy_string("r|X|X|X|X|X|room:a~크게~001122334401=-50|X|deny"))

    def test_strip_and_preview(self):
        self.assertEqual("room:연구실,gw:aa", api_server.strip_room_fingerprints(f"{self.TOKEN},gw:aa"))
        row = PriorityPreviewTests._policy("/f", "r", "deny", network=self.TOKEN)
        api_server.annotate_priority_preview([row], self._context(1), 12, 0, 1)
        self.assertTrue(row["preview_unavailable"])
        self.assertFalse(row["context_match_now"])
        stripped = api_server.strip_policy_for_response(row)
        self.assertEqual("room:연구실", stripped["network"])
        self.assertTrue(stripped["has_room"])


class NetworkKindAndTests(unittest.TestCase):
    """network 필드 — 종류가 다르면 AND, 같으면 OR (tests/c/test_fuse_policy.c test_network_kinds_are_anded 와 같은 표)."""

    CONTEXT = {"gateway": {"gw_mac": "00:11:22:33:44:55", "subnet": "192.168.0.20/24", "tun0": 1}}

    def _matches(self, network):
        policy = PriorityPreviewTests._policy("/f", "n", "deny", network=network)
        return api_server.policy_matches_now(policy, self.CONTEXT, 12, 0, 1)

    def test_different_kinds_are_anded(self):
        self.assertTrue(self._matches("gw:00:11:22:33:44:55,vpn:on"))
        self.assertFalse(self._matches("gw:00:11:22:33:44:55,vpn:off"))
        self.assertFalse(self._matches("gw:ff:ff:ff:ff:ff:ff,vpn:on"))
        self.assertTrue(self._matches("gw:00:11:22:33:44:55,subnet:192.168.0.20/24,vpn:on"))

    def test_same_kind_is_ored(self):
        self.assertTrue(self._matches("gw:ff:ff:ff:ff:ff:ff,gw:00:11:22:33:44:55"))
        self.assertTrue(self._matches("gw:ff:ff:ff:ff:ff:ff,gw:00:11:22:33:44:55,vpn:on"))
        self.assertFalse(self._matches("gw:ff:ff:ff:ff:ff:ff,gw:ee:ee:ee:ee:ee:ee"))

    def test_value_without_prefix_is_its_own_kind(self):
        self.assertFalse(self._matches("office"))
        self.assertFalse(self._matches("office,vpn:on"))


class WifiKOfNTests(unittest.TestCase):
    """wifi 필드 min<K> 토큰 — tests/c/test_fuse_policy.c 의 test_wifi_* 와 같은 표.

    로컬 관리 비트(첫 바이트 & 0x02)가 꺼진 BSSID 를 쓴다. AA:BB:.. 는 0xAA 라 켜져 있다.
    """

    # 1e:.. 는 로컬 관리 MAC(이동형 기기), 58:86:94:00:00:a1/a2 는 같은 기기 A
    SCAN = ["1e:39:29:21:55:d3", "58:86:94:00:00:a1", "58:86:94:00:00:a2",
            "64:e5:99:30:77:fa", "88:36:6c:45:d3:d8", "00:08:9f:19:be:60"]

    def _matches(self, wifi, scan=None, mode="match"):
        policy = PriorityPreviewTests._policy("/f", "k", "deny", wifi=wifi, mode=mode)
        context = {"wifi": [{"bssid": b} for b in (self.SCAN if scan is None else scan)]}
        return api_server.policy_matches_now(policy, context, 12, 0, 1)

    def test_k_of_n_counts_physical_aps(self):
        self.assertTrue(self._matches("min3,58:86:94:00:00:a1,64:e5:99:30:77:fa,88:36:6c:45:d3:d8"))
        # 같은 기기 A 의 BSSID 둘은 한 대
        self.assertFalse(self._matches("min3,58:86:94:00:00:a1,58:86:94:00:00:a2,64:e5:99:30:77:fa"))
        self.assertTrue(self._matches("min2,58:86:94:00:00:a1,58:86:94:00:00:a2,64:e5:99:30:77:fa"))
        # 등록했지만 안 보이는 AP 는 세지 않는다
        self.assertFalse(self._matches("min2,64:e5:99:30:77:fa,00:00:00:00:00:01"))
        # 대소문자 무시
        self.assertTrue(self._matches("min1,64:E5:99:30:77:FA"))

    def test_locally_administered_is_not_counted(self):
        self.assertFalse(self._matches("min2,1e:39:29:21:55:d3,64:e5:99:30:77:fa"))
        self.assertFalse(self._matches("min1,1e:39:29:21:55:d3"))
        # 토큰 없는 옛 OR 은 그대로 센다
        self.assertTrue(self._matches("1e:39:29:21:55:d3"))

    def test_without_token_keeps_legacy_or(self):
        self.assertTrue(self._matches("00:00:00:00:00:01,64:e5:99:30:77:fa"))
        self.assertFalse(self._matches("64:E5:99:30:77:FA"))

    def test_malformed_min_token_never_matches(self):
        for wifi in ("min0,64:e5:99:30:77:fa", "min17,64:e5:99:30:77:fa", "minX,64:e5:99:30:77:fa",
                     "min,64:e5:99:30:77:fa", "64:e5:99:30:77:fa,min1", "min1"):
            self.assertFalse(self._matches(wifi), wifi)
            # 저장된 줄로 읽으면 잘못된 줄이다
            self.assertIsNone(api_server.parse_policy_string(f"r|X|X|{wifi}|X|X|X|X|deny"), wifi)

    def test_mismatch_mode(self):
        field = "min3,58:86:94:00:00:a1,64:e5:99:30:77:fa,88:36:6c:45:d3:d8"
        self.assertFalse(self._matches(field, mode="mismatch"))
        without_c = [b for b in self.SCAN if b != "88:36:6c:45:d3:d8"]
        self.assertTrue(self._matches(field, scan=without_c, mode="mismatch"))

    def test_connected_ap_is_not_a_wifi_candidate(self):
        # C 판정과 같다 — 연결 AP 는 network 의 connected_wifi: 로만 본다
        policy = PriorityPreviewTests._policy("/f", "k", "deny", wifi="64:e5:99:30:77:fa")
        context = {"wifi": [], "connected_wifi": {"bssid": "64:e5:99:30:77:fa"}}
        self.assertFalse(api_server.policy_matches_now(policy, context, 12, 0, 1))

    def test_save_rejects_k_above_physical_ap_count(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "file.txt"
            target.touch()
            client = _authenticated_client(self)   # 정책 저장은 관리자 인증이 필요하다
            base = {"target_file": str(target), "policy_root": root, "rule_id": "r1",
                    "start": "X", "end": "X", "bt": "X", "action": "deny"}
            # 기기 A 두 BSSID + 로컬 관리 MAC → 물리 AP 1대. min2 는 거부
            bad = client.post("/api/policy", json=dict(
                base, wifi="min2,58:86:94:00:00:a1,58:86:94:00:00:a2,1e:39:29:21:55:d3"))
            malformed = client.post("/api/policy", json=dict(base, wifi="min0,58:86:94:00:00:a1"))
            with mock.patch.object(api_server.os, "getxattr", side_effect=_no_xattr, create=True), \
                    mock.patch.object(api_server.os, "setxattr", create=True) as setxattr:
                good = client.post("/api/policy", json=dict(
                    base, wifi="min2,58:86:94:00:00:a1,64:e5:99:30:77:fa"))
        self.assertEqual(400, bad.status_code)
        self.assertEqual("invalid_policy_condition", bad.get_json()["error"])
        self.assertEqual(400, malformed.status_code)
        self.assertEqual(200, good.status_code)
        written = setxattr.call_args[0][2].decode()
        self.assertIn("|min2,58:86:94:00:00:a1,64:e5:99:30:77:fa|", written)


class PolicyApiRouteTests(unittest.TestCase):
    """Route-level tests via the real Flask test client -- checks the actual
    HTTP status/body, not just the underlying helper functions. os.setxattr/
    getxattr/removexattr don't exist on Windows, so they're mocked per test
    with create=True; everything else (paths, JSON body) is real."""

    def setUp(self):
        self.client = _authenticated_client(self)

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
