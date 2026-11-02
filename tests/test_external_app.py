#
# QA-LEVEL: L0
# QA-WHAT:  auto_run 등록·문맥 매칭·auto_close 판단 (함수 단위)
# QA-NEEDS: python3 만
# QA-RUN:   make test-python
# QA-COVERS: H1 H2 H3 H4 H19 H21 H22 H23 H24 H25 H26
import importlib.util
import builtins
import io
import os
from pathlib import Path
import tempfile
import time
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


class OptionalTkinterTests(unittest.TestCase):
    def test_missing_tkinter_only_blocks_gui_startup(self):
        real_import = builtins.__import__

        def import_without_tkinter(name, *args, **kwargs):
            if name == "tkinter":
                raise ModuleNotFoundError("No module named 'tkinter'")
            return real_import(name, *args, **kwargs)

        with mock.patch.object(builtins, "__import__", side_effect=import_without_tkinter):
            with self.assertRaisesRegex(RuntimeError, "sudo apt install python3-tk"):
                external_app.load_tkinter()


def _fake_getxattr(policies):
    """os.getxattr raises OSError (ENODATA) when a path has no xattr set --
    mirror that instead of letting an unregistered path KeyError."""
    def _get(path, _key):
        if path not in policies:
            raise OSError(61, "No data available")
        return policies[path]

    return _get


class ContextRegistryRefreshTests(unittest.TestCase):
    def test_refresh_discovers_file_created_after_initial_scan(self):
        policies = {}
        with tempfile.TemporaryDirectory() as mount_point:
            registry = external_app.ContextRegistry(mount_point)
            with mock.patch.object(
                external_app.os,
                "getxattr",
                side_effect=_fake_getxattr(policies),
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

    def test_refresh_discovers_folder_level_auto_run_policy(self):
        # A folder can carry its own auto_run policy (e.g. "open a file
        # manager here on context entry") separately from any file inside it.
        policies = {}
        with tempfile.TemporaryDirectory() as mount_point:
            restricted_folder = os.path.join(mount_point, "restricted")
            os.mkdir(restricted_folder)
            policies[restricted_folder] = b"folder-rule|X|X|wifi|bt|auto_run"

            registry = external_app.ContextRegistry(mount_point)
            with mock.patch.object(
                external_app.os,
                "getxattr",
                side_effect=_fake_getxattr(policies),
                create=True,
            ):
                registry.build_initial_registry()

            registry_key = f"{restricted_folder}#folder-rule"
            self.assertIn(registry_key, registry.registry)
            self.assertEqual(
                restricted_folder,
                registry.registry[registry_key]["file_path"],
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

    def test_negated_context_conditions_do_not_register_auto_run(self):
        with tempfile.TemporaryDirectory() as mount_point:
            target_file = os.path.join(mount_point, "report.txt")
            Path(target_file).touch()
            registry = external_app.ContextRegistry(mount_point)
            raw_policy = b"rule-4|X|X|!office-wifi|!approved-bt|!/usr/bin/remote|!vpn:on|!device:usb:disk:approved:drive|auto_run"

            with mock.patch.object(external_app.os, "getxattr", return_value=raw_policy, create=True):
                registry.refresh_registry()

            self.assertEqual({}, registry.registry)

    def test_malformed_context_condition_does_not_register_auto_run_policy(self):
        with tempfile.TemporaryDirectory() as mount_point:
            target_file = os.path.join(mount_point, "report.txt")
            Path(target_file).touch()
            registry = external_app.ContextRegistry(mount_point)
            for wifi in (",", "office,", ",office", "office,,guest"):
                with mock.patch.object(external_app.os, "getxattr", return_value=f"bad|X|X|{wifi}|X|auto_run".encode(), create=True):
                    registry.refresh_registry()
                self.assertEqual({}, registry.registry, wifi)
                with mock.patch.object(external_app.os, "getxattr", return_value=f"bad|X|X|{wifi}|X|X|X|X|auto_run|false|mode:mismatch".encode(), create=True):
                    registry.refresh_registry()
                self.assertEqual({}, registry.registry, f"mismatch:{wifi}")

    def test_malformed_weekday_csv_does_not_register_auto_run_policy(self):
        parser = external_app.ContextRegistry._parse_weekdays
        self.assertEqual([1, 2, 3], parser("1,2,3"))
        invalid_values = ("!", "!1", "!1,2,3", "!X", ",", ",,", "1,", ",1", "1,,2", "1, ,2",
                          "!1,", "!,1", "!1,,2", "!X,1", "0", "8", "mon")
        with tempfile.TemporaryDirectory() as mount_point:
            target_file = os.path.join(mount_point, "report.txt")
            Path(target_file).touch()
            registry = external_app.ContextRegistry(mount_point)
            for weekdays in invalid_values:
                self.assertIsNone(parser(weekdays), weekdays)
                raw_policy = f"bad|09:00|18:00|X|X|X|X|X|auto_run|false|{weekdays}".encode()
                with mock.patch.object(external_app.os, "getxattr", return_value=raw_policy, create=True):
                    registry.refresh_registry()
                self.assertEqual({}, registry.registry, weekdays)

    def test_context_condition_parser_rejects_empty_or_mixed_csv_items(self):
        parser = external_app.ContextRegistry._parse_context_condition
        self.assertEqual(["office", "guest"], parser("office , guest "))
        for value in ("!", "!office", "!office,guest", ",", ",,", "office,", ",office", "office,,guest",
                      "office, !guest", "!office,!guest", "!X", "office, ,guest"):
            self.assertIsNone(parser(value), value)


class NetworkKindAndTests(unittest.TestCase):
    """network 필드 — 종류가 다르면 AND, 같으면 OR (C·api_server 와 같은 표)."""

    CONTEXT = {"gateway": {"gw_mac": "00:11:22:33:44:55", "subnet": "192.168.0.20/24", "tun0": 1}}

    def _matches(self, network):
        policy = {
            "time_ranges": [(-1, -1)], "weekdays": [], "wifi": [], "bt": [], "process": [],
            "network": external_app.ContextRegistry._parse_context_condition(network), "device": [],
        }
        return external_app.policy_matches_context(policy, self.CONTEXT, 12)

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


class RoomConditionTests(unittest.TestCase):
    """network 의 room: 토큰 — auto_run 도 데몬과 같은 3상태로 판정한다."""

    TOKEN = "room:연구실~보통~001122334401=-50;001122334402=-60;001122334403=-70"
    IN = [("00:11:22:33:44:01", -50), ("00:11:22:33:44:02", -60), ("00:11:22:33:44:03", -70)]
    OUT = [("00:11:22:33:44:01", -75), ("00:11:22:33:44:02", -80), ("00:11:22:33:44:03", -80)]

    def _context(self, stamp, signals):
        return {"wifi": [{"bssid": b, "signal": s} for b, s in signals],
                "updated_at": {"wifi": stamp}, "gateway": {"gw_mac": "00:11:22:33:44:55", "tun0": 1}}

    def _policy(self, network, mode="match"):
        return {"time_ranges": [(-1, -1)], "weekdays": [], "wifi": [], "bt": [], "process": [],
                "network": network, "device": [], "mode": mode}

    def test_inside_and_outside(self):
        with mock.patch.object(external_app, "ROOM_JUDGE", external_app.room_match.RoomJudge()):
            policy = self._policy([self.TOKEN])
            self.assertTrue(external_app.policy_matches_context(policy, self._context(1, self.IN), 12))
            # 밖 1회는 중앙값(밖, 안)이 아직 가운데라 직전(안) 유지, 2회째에 밖
            external_app.policy_matches_context(policy, self._context(2, self.OUT), 12)
            self.assertFalse(external_app.policy_matches_context(policy, self._context(3, self.OUT), 12))

    def test_room_and_gateway_are_anded(self):
        with mock.patch.object(external_app, "ROOM_JUDGE", external_app.room_match.RoomJudge()):
            context = self._context(1, self.IN)
            self.assertTrue(external_app.policy_matches_context(
                self._policy([self.TOKEN, "gw:00:11:22:33:44:55"]), context, 12))
            self.assertFalse(external_app.policy_matches_context(
                self._policy([self.TOKEN, "gw:ff:ff:ff:ff:ff:ff"]), context, 12))

    def test_room_uses_wifi_freshness(self):
        self.assertEqual(["wifi"], external_app.referenced_context_axes(self._policy([self.TOKEN])))

    def test_malformed_room_token_does_not_register(self):
        with tempfile.TemporaryDirectory() as mount_point:
            Path(os.path.join(mount_point, "report.txt")).touch()
            registry = external_app.ContextRegistry(mount_point)
            raw_policy = "bad|X|X|X|X|X|room:a~크게~001122334401=-50|X|auto_run|false".encode()
            with mock.patch.object(external_app.os, "getxattr", return_value=raw_policy, create=True):
                registry.refresh_registry()
            self.assertEqual({}, registry.registry)


class WifiKOfNTests(unittest.TestCase):
    """wifi 필드 min<K> 토큰 — tests/c/test_fuse_policy.c 의 test_wifi_* 와 같은 표."""

    # 1e:.. 는 로컬 관리 MAC(이동형 기기), 58:86:94:00:00:a1/a2 는 같은 기기 A
    SCAN = ["1e:39:29:21:55:d3", "58:86:94:00:00:a1", "58:86:94:00:00:a2",
            "64:e5:99:30:77:fa", "88:36:6c:45:d3:d8", "00:08:9f:19:be:60"]

    def _matches(self, wifi, scan=None, mode="match"):
        policy = {
            "time_ranges": [(-1, -1)], "weekdays": [],
            "wifi": external_app.ContextRegistry._parse_context_condition(wifi),
            "bt": [], "process": [], "network": [], "device": [], "mode": mode,
        }
        context = {"wifi": [{"bssid": b} for b in (self.SCAN if scan is None else scan)]}
        return external_app.policy_matches_context(policy, context, 12)

    def test_k_of_n_counts_physical_aps(self):
        self.assertTrue(self._matches("min3,58:86:94:00:00:a1,64:e5:99:30:77:fa,88:36:6c:45:d3:d8"))
        self.assertFalse(self._matches("min3,58:86:94:00:00:a1,58:86:94:00:00:a2,64:e5:99:30:77:fa"))
        self.assertTrue(self._matches("min2,58:86:94:00:00:a1,58:86:94:00:00:a2,64:e5:99:30:77:fa"))
        self.assertFalse(self._matches("min2,64:e5:99:30:77:fa,00:00:00:00:00:01"))
        self.assertTrue(self._matches("min1,64:E5:99:30:77:FA"))

    def test_locally_administered_is_not_counted(self):
        self.assertFalse(self._matches("min2,1e:39:29:21:55:d3,64:e5:99:30:77:fa"))
        self.assertFalse(self._matches("min1,1e:39:29:21:55:d3"))
        self.assertTrue(self._matches("1e:39:29:21:55:d3"))

    def test_without_token_keeps_legacy_or(self):
        self.assertTrue(self._matches("00:00:00:00:00:01,64:e5:99:30:77:fa"))
        self.assertFalse(self._matches("64:E5:99:30:77:FA"))

    def test_mismatch_mode(self):
        field = "min3,58:86:94:00:00:a1,64:e5:99:30:77:fa,88:36:6c:45:d3:d8"
        self.assertFalse(self._matches(field, mode="mismatch"))
        without_c = [b for b in self.SCAN if b != "88:36:6c:45:d3:d8"]
        self.assertTrue(self._matches(field, scan=without_c, mode="mismatch"))

    def test_connected_ap_is_not_a_wifi_candidate(self):
        policy = {
            "time_ranges": [(-1, -1)], "weekdays": [], "wifi": ["64:e5:99:30:77:fa"],
            "bt": [], "process": [], "network": [], "device": [],
        }
        context = {"wifi": [], "connected_wifi": {"bssid": "64:e5:99:30:77:fa"}}
        self.assertFalse(external_app.policy_matches_context(policy, context, 12))

    def test_malformed_min_token_does_not_register_auto_run(self):
        with tempfile.TemporaryDirectory() as mount_point:
            Path(os.path.join(mount_point, "report.txt")).touch()
            registry = external_app.ContextRegistry(mount_point)
            for wifi in ("min0,64:e5:99:30:77:fa", "min17,64:e5:99:30:77:fa", "minX,64:e5:99:30:77:fa",
                         "64:e5:99:30:77:fa,min1", "min1"):
                raw_policy = f"bad|X|X|{wifi}|X|X|X|X|auto_run|false".encode()
                with mock.patch.object(external_app.os, "getxattr", return_value=raw_policy, create=True):
                    registry.refresh_registry()
                self.assertEqual({}, registry.registry, wifi)


class ContextMatchingTests(unittest.TestCase):
    def test_all_configured_dimensions_must_match(self):
        policy = {
            "time_ranges": [(9 * 60, 18 * 60 + 59)],
            "weekdays": [],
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
            "weekdays": [],
            "wifi": [],
            "bt": [],
            "process": [],
            "network": [],
            "device": [],
        }
        self.assertTrue(external_app.policy_matches_context(policy, {}, 3))

    def test_whole_policy_mismatch_inverts_all_configured_dimensions(self):
        policy = {
            "time_ranges": [(9 * 60, 18 * 60)], "weekdays": [1, 2, 3, 4, 5],
            "wifi": ["office"], "bt": [], "process": [], "network": ["vpn:on"], "device": [],
            "mode": "mismatch",
        }
        office_context = {"wifi": [{"bssid": "office"}], "gateway": {"tun0": 1}}
        self.assertFalse(external_app.policy_matches_context(policy, office_context, 10, 0, 1))
        self.assertTrue(external_app.policy_matches_context(policy, office_context, 19, 0, 1))
        self.assertTrue(external_app.policy_matches_context(
            policy, {"wifi": [{"bssid": "outside"}], "gateway": {"tun0": 1}}, 10, 0, 1
        ))
        self.assertFalse(external_app.policy_matches_context({
            "time_ranges": [(-1, -1)], "weekdays": [],
            "wifi": [], "bt": [], "process": [], "network": [], "device": [], "mode": "mismatch",
        }, {}, 10, 0, 1))

    def test_minute_and_weekday_schedule_matches_fuse_semantics(self):
        policy = {
            "time_ranges": [(22 * 60 + 30, 6 * 60)],
            "weekdays": [5],  # Friday start day
            "wifi": [], "bt": [], "process": [], "network": [], "device": [],
        }

        self.assertTrue(external_app.policy_matches_context(policy, {}, 22, 30, 5))
        self.assertTrue(external_app.policy_matches_context(policy, {}, 1, 0, 6))
        self.assertFalse(external_app.policy_matches_context(policy, {}, 1, 0, 7))
        self.assertTrue(external_app.policy_matches_context(policy, {}, 6, 0, 6))
        self.assertFalse(external_app.policy_matches_context(policy, {}, 6, 1, 6))

    def test_invalid_stored_times_never_become_unrestricted_auto_run(self):
        registry = external_app.ContextRegistry("/tmp/not-used")
        for start in ("09:60", "24:00", "9:5", "09:", "0915"):
            policy = {
                "time_ranges": registry._parse_time_ranges(start, "10:00"),
                "weekdays": [], "wifi": [], "bt": [], "process": [], "network": [], "device": [],
            }
            self.assertEqual([], policy["time_ranges"])
            self.assertFalse(external_app.policy_matches_context(policy, {}, 9, 30, 1))
        self.assertEqual([], registry._parse_time_ranges("X", "09:15"))

    def test_minute_level_times_are_parsed_as_ranges(self):
        registry = external_app.ContextRegistry("/tmp/not-used")
        self.assertEqual([(9 * 60 + 15, 9 * 60 + 45)],
                         registry._parse_time_ranges("09:15", "09:45"))
        # 분을 안 적은 옛 값은 00분이다 — 시작·끝이 같은 규칙이다
        self.assertEqual([(9 * 60, 18 * 60)], registry._parse_time_ranges("9", "18"))

    def test_parser_preserves_option_and_reads_weekdays(self):
        policy = external_app.ContextRegistry._parse_policy(
            "r|09:00|09:30|X|X|X|X|X|auto_run|true|1,3,5"
        )
        self.assertEqual("1,3,5", policy["weekdays"])
        self.assertTrue(policy["auto_close"])

    def test_parser_reads_whole_policy_mode_and_rejects_empty_mismatch_registry(self):
        policy = external_app.ContextRegistry._parse_policy(
            "r|09:00|18:00|office|X|X|X|X|auto_run|false|mode:mismatch"
        )
        self.assertEqual("mismatch", policy["mode"])
        with tempfile.TemporaryDirectory() as mount_point:
            target = os.path.join(mount_point, "report.txt")
            Path(target).touch()
            registry = external_app.ContextRegistry(mount_point)
            with mock.patch.object(external_app.os, "getxattr", return_value=b"r|X|X|X|X|X|X|X|auto_run|false|mode:mismatch", create=True):
                registry.refresh_registry()
            self.assertEqual({}, registry.registry)


class AutoCloseWindowTests(unittest.TestCase):
    @mock.patch.object(external_app.shutil, "which", return_value="/usr/bin/wmctrl")
    def test_open_session_does_not_track_windows(self, _which):
        # 열 때 잡은 창은 LibreOffice 로고 창이라 못 쓴다. 닫을 때 다시 찾는다.
        launcher = mock.Mock(pid=1234)

        with mock.patch.object(external_app, "list_open_windows") as list_windows, \
                mock.patch.object(external_app.subprocess, "Popen", return_value=launcher):
            session = external_app.open_auto_run_session("/tmp/report.pdf", track_window=True)

        list_windows.assert_not_called()
        self.assertIsNone(session["window_id"])

    def test_find_windows_for_file_skips_splash(self):
        windows = {
            "0x01": {"window_id": "0x01", "title": "probe.pptx - LibreOffice Impress"},
            "0x02": {"window_id": "0x02", "title": "LibreOffice"},   # 로고 창
        }

        with mock.patch.object(external_app.shutil, "which", return_value="/usr/bin/wmctrl"), \
                mock.patch.object(external_app, "list_open_windows", return_value=windows):
            found = external_app.find_windows_for_file("/tmp/probe.pptx")

        self.assertEqual(["0x01"], [window["window_id"] for window in found])

    @mock.patch.object(external_app.shutil, "which", return_value="/usr/bin/wmctrl")
    def test_close_researches_window_by_file_name(self, _which):
        # 기억해 둔 0x02 가 아니라 지금 떠 있는 0x77 을 닫아야 한다.
        launcher = mock.Mock()
        launcher.poll.return_value = 0
        registry_key = "/tmp/report.pdf#rule"
        registry = mock.Mock()
        registry.registry = {registry_key: {"file_path": "/tmp/report.pdf"}}
        registry.processes = {
            registry_key: {"launcher_process": launcher, "window_id": "0x02"}
        }

        found = [{"window_id": "0x77", "title": "report.pdf"}]
        with mock.patch.object(external_app, "find_windows_for_file",
                               side_effect=[found, []]), \
                mock.patch.object(external_app, "close_gedit_tab", return_value=False), \
                mock.patch.object(external_app.subprocess, "run") as run:
            external_app.close_auto_run_process(registry, registry_key)

        run.assert_called_once_with(
            ["wmctrl", "-ic", "0x77"],
            stdout=external_app.subprocess.DEVNULL,
            stderr=external_app.subprocess.DEVNULL,
            check=False,
        )

    @mock.patch.object(external_app.shutil, "which", return_value="/usr/bin/wmctrl")
    def test_close_reports_failure_when_window_survives(self, _which):
        # 저장 대화상자에 막힌 경우 — wmctrl 은 성공을 반환하지만 창은 남는다.
        registry_key = "/tmp/report.pdf#rule"
        registry = mock.Mock()
        registry.registry = {registry_key: {"file_path": "/tmp/report.pdf"}}
        registry.processes = {registry_key: {"launcher_process": None, "window_id": None}}

        found = [{"window_id": "0x77", "title": "report.pdf"}]
        with mock.patch.object(external_app, "find_windows_for_file", return_value=found), \
                mock.patch.object(external_app.time, "sleep"), \
                mock.patch.object(external_app.subprocess, "run"), \
                mock.patch("builtins.print") as printed:
            external_app.close_auto_run_process(registry, registry_key)

        printed_text = " ".join(str(call) for call in printed.call_args_list)
        self.assertIn("닫히지 않았다", printed_text)

    def test_open_session_skips_window_lookup_when_not_tracking(self):
        launcher = mock.Mock(pid=999)
        with mock.patch.object(external_app.subprocess, "Popen", return_value=launcher) as popen, \
                mock.patch.object(external_app, "list_open_windows") as list_windows, \
                mock.patch.object(external_app, "find_opened_window") as find_window:
            session = external_app.open_auto_run_session("/tmp/report.pdf", track_window=False)

        popen.assert_called_once_with(["xdg-open", "/tmp/report.pdf"])
        list_windows.assert_not_called()
        find_window.assert_not_called()
        self.assertIsNone(session["window_id"])
        self.assertIsNone(session["window_class"])
        self.assertIsNone(session["window_title"])

    @mock.patch.object(external_app.shutil, "which", return_value=None)
    def test_close_never_uses_pkill(self, _which):
        # pkill -f 폴백은 지웠다 — 경로 문자열이 든 남의 프로세스까지 죽는다.
        launcher = mock.Mock()
        launcher.poll.return_value = 0
        registry_key = "/tmp/report.pdf#rule"
        registry = mock.Mock()
        registry.registry = {registry_key: {"file_path": "/tmp/report.pdf"}}
        registry.processes = {
            registry_key: {"launcher_process": launcher, "window_id": None}
        }

        with mock.patch.object(external_app.subprocess, "run") as run:
            external_app.close_auto_run_process(registry, registry_key)

        run.assert_not_called()

    @mock.patch.object(external_app.shutil, "which", return_value=None)
    def test_close_kills_process_if_terminate_times_out(self, _which):
        launcher = mock.Mock()
        launcher.poll.return_value = None  # still running
        launcher.wait.side_effect = external_app.subprocess.TimeoutExpired(cmd="x", timeout=3)
        registry_key = "/tmp/report.pdf#rule"
        registry = mock.Mock()
        registry.registry = {registry_key: {"file_path": "/tmp/report.pdf"}}
        registry.processes = {
            registry_key: {"launcher_process": launcher, "window_id": None}
        }

        with mock.patch.object(external_app.subprocess, "run"):
            external_app.close_auto_run_process(registry, registry_key)

        launcher.terminate.assert_called_once()
        launcher.kill.assert_called_once()


class GeditTabCloseTests(unittest.TestCase):
    """gedit 탭 하나만 저장 후 닫기 (#5·H13) — D-Bus 호출 순서와 폴백."""

    MODIFIED = {"window_id": "0x1", "window_class": "gedit.Gedit",
                "title": "*a.txt (/tmp/fuse_mount) - gedit"}
    SAVED = {"window_id": "0x1", "window_class": "gedit.Gedit",
             "title": "a.txt (/tmp/fuse_mount) - gedit"}
    OBJECT_PATH = "/org/gnome/gedit/window/1"

    def _run(self, window, saved_windows=None, object_path=OBJECT_PATH,
             opens_with_gedit=True, after_close=None, previous_active=None):
        """close_gedit_tab 을 외부 명령 없이 돌리고 (결과, D-Bus 호출 목록) 을 돌려준다.

        after_close — close 를 보낸 뒤의 창 목록. 기본은 {} (창째 사라짐).
        wmctrl 호출(빈 창 닫기·포커스 복귀)은 self.wm_calls 에 남는다.
        """
        state = {"first": True, "closed": False}
        after_save = saved_windows or {"0x1": self.SAVED}
        after_close = {} if after_close is None else after_close

        def listing():
            # 첫 호출은 "gedit 가 떠 있나", 그다음은 저장 확인, close 뒤에는 after_close
            if state["first"]:
                state["first"] = False
                return {"0x1": window}
            return after_close if state["closed"] else after_save

        def find(_path):
            if not state["closed"]:
                return [window]
            return [w for w in after_close.values() if "a.txt" in w["title"]]

        def gedit_call(*args):
            if "close" in args:
                state["closed"] = True
            return True

        # 대기 루프가 실제로 2초를 기다리지 않게 시계를 0.5초씩 흘린다
        clock = iter(i * 0.5 for i in range(1000))
        with mock.patch.object(external_app.shutil, "which", return_value="/usr/bin/x"), \
                mock.patch.object(external_app, "list_open_windows", side_effect=listing), \
                mock.patch.object(external_app.time, "monotonic",
                                  side_effect=lambda: next(clock)), \
                mock.patch.object(external_app, "_opens_with_gedit",
                                  return_value=opens_with_gedit), \
                mock.patch.object(external_app, "_active_window_id",
                                  return_value=previous_active), \
                mock.patch.object(external_app, "to_view_path",
                                  return_value="/tmp/fuse_mount/a.txt"), \
                mock.patch.object(external_app, "find_windows_for_file", side_effect=find), \
                mock.patch.object(external_app, "_gedit_object_path",
                                  return_value=object_path), \
                mock.patch.object(external_app, "_gedit_call",
                                  side_effect=gedit_call) as call, \
                mock.patch.object(external_app.subprocess, "run") as run, \
                mock.patch.object(external_app.time, "sleep"), \
                mock.patch("builtins.print"):
            result = external_app.close_gedit_tab("/tmp/fuse_root/a.txt")
        self.wm_calls = [c.args[0] for c in run.call_args_list]
        return result, [c.args for c in call.call_args_list]

    def test_empty_window_left_by_last_tab_is_closed(self):
        # 마지막 탭을 닫으면 gedit 는 제목 "gedit" 인 빈 창을 남긴다 (2026-10-18 우분투 실측)
        result, _ = self._run(self.MODIFIED,
                              after_close={"0x1": {"window_id": "0x1", "title": "gedit"}})

        self.assertTrue(result)
        self.assertIn(["wmctrl", "-ic", "0x1"], self.wm_calls)

    def test_window_with_other_tab_is_kept_and_focus_returns(self):
        # 같은 창에 b.txt 가 남으면 창을 닫지 않고, 쓰던 창(터미널 등)으로 포커스를 돌려준다
        result, _ = self._run(
            self.MODIFIED,
            after_close={"0x1": {"window_id": "0x1", "title": "b.txt (/tmp) - gedit"}},
            previous_active="0x2c0000a",
        )

        self.assertTrue(result)
        self.assertEqual([["wmctrl", "-ia", "0x2c0000a"]], self.wm_calls)

    def test_focus_is_not_moved_when_gedit_was_already_active(self):
        # xprop 은 0x1, wmctrl 은 0x01 처럼 자릿수가 달라도 같은 창이다
        result, _ = self._run(self.MODIFIED, previous_active="0x01")

        self.assertTrue(result)
        self.assertEqual([], self.wm_calls)

    def test_tab_left_by_save_dialog_is_not_touched(self):
        # 저장이 막혀 대화상자가 뜨면 탭이 남는다 — 창을 닫지도, 포커스를 옮기지도 않는다
        result, _ = self._run(self.MODIFIED,
                              saved_windows={"0x1": self.MODIFIED},
                              after_close={"0x1": self.MODIFIED},
                              previous_active="0x2c0000a")

        self.assertTrue(result)
        self.assertEqual([], self.wm_calls)

    def test_modified_tab_is_opened_saved_then_closed(self):
        result, calls = self._run(self.MODIFIED)

        self.assertTrue(result)
        # 열 때와 같은 마운트 경로로 탭을 앞으로 → 저장 → 그 탭만 닫기
        self.assertEqual(
            [
                ("/org/gnome/gedit", "org.gtk.Application.Open",
                 "['file:///tmp/fuse_mount/a.txt']", "", "{}"),
                (self.OBJECT_PATH, "org.gtk.Actions.Activate", "save", "[]", "{}"),
                (self.OBJECT_PATH, "org.gtk.Actions.Activate", "close", "[]", "{}"),
            ],
            calls,
        )

    def test_unmodified_tab_skips_save(self):
        result, calls = self._run(self.SAVED)

        self.assertTrue(result)
        self.assertEqual(["org.gtk.Application.Open", "close"],
                         [c[1] if c[1] != "org.gtk.Actions.Activate" else c[2]
                          for c in calls])

    def test_close_is_still_sent_when_save_is_not_confirmed(self):
        # 데몬이 쓰기를 막아 "*" 가 안 사라져도 닫기는 보낸다(대화상자 = 예전과 같음)
        result, calls = self._run(self.MODIFIED, saved_windows={"0x1": self.MODIFIED})

        self.assertTrue(result)
        self.assertEqual("close", calls[-1][2])

    def test_missing_object_path_falls_back(self):
        result, calls = self._run(self.MODIFIED, object_path=None)

        self.assertFalse(result)
        self.assertNotIn("close", [c[2] for c in calls if len(c) > 2])

    def test_file_not_opened_by_gedit_is_left_alone(self):
        # 기본 앱이 gedit 가 아니면 Open 을 부르지 않는다 — 부르면 gedit 가 새로 연다
        result, calls = self._run(self.MODIFIED, opens_with_gedit=False)

        self.assertFalse(result)
        self.assertEqual([], calls)

    def test_close_process_skips_wmctrl_when_gedit_handled_it(self):
        registry_key = "/tmp/fuse_root/a.txt#rule"
        registry = mock.Mock()
        registry.registry = {registry_key: {"file_path": "/tmp/fuse_root/a.txt"}}
        registry.processes = {registry_key: {"launcher_process": None}}

        with mock.patch.object(external_app, "close_gedit_tab", return_value=True), \
                mock.patch.object(external_app, "find_windows_for_file", return_value=[]), \
                mock.patch.object(external_app.subprocess, "run") as run, \
                mock.patch("builtins.print"):
            external_app.close_auto_run_process(registry, registry_key)

        run.assert_not_called()                  # 창을 통째로 닫는 wmctrl 을 안 쓴다
        self.assertNotIn(registry_key, registry.processes)


class MountPathOpenTests(unittest.TestCase):
    """auto_run 을 마운트 경로로 열기 (N2) — 열기·저장·타임아웃·잠금 파일."""

    BACKING = "/mnt/caafs_backing"
    VIEW = "/mnt/caafs_view"

    def _paths(self, view_root=VIEW):
        return mock.patch.multiple(external_app, MOUNT_POINT=self.BACKING, VIEW_ROOT=view_root)

    # --- 경로 변환 -------------------------------------------------------
    def test_to_view_path_maps_backing_to_mount(self):
        with self._paths():
            self.assertEqual(f"{self.VIEW}/sub/a.pptx",
                             external_app.to_view_path(f"{self.BACKING}/sub/a.pptx"))
            self.assertEqual(self.VIEW, external_app.to_view_path(self.BACKING))  # 폴더 auto_run

    def test_to_view_path_without_mount_keeps_backing(self):
        # CAAFS_MOUNT_DIR 이 없으면(QA/autorun) 예전처럼 백킹으로 연다
        with self._paths(view_root=None):
            self.assertEqual(f"{self.BACKING}/a.pptx",
                             external_app.to_view_path(f"{self.BACKING}/a.pptx"))

    def test_to_view_path_outside_root_is_unchanged(self):
        # 접두어만 같은 이웃 경로(/mnt/caafs_backing2)를 루트 안으로 오인하면 안 된다
        with self._paths():
            self.assertEqual("/etc/passwd", external_app.to_view_path("/etc/passwd"))
            self.assertEqual(f"{self.BACKING}2/a", external_app.to_view_path(f"{self.BACKING}2/a"))

    def test_open_session_uses_mount_path(self):
        with self._paths(), \
                mock.patch.object(external_app.subprocess, "Popen") as popen:
            session = external_app.open_auto_run_session(f"{self.BACKING}/a.pptx")

        popen.assert_called_once_with(["xdg-open", f"{self.VIEW}/a.pptx"])
        self.assertEqual(f"{self.BACKING}/a.pptx", session["file_path"])  # 레지스트리 키는 백킹 그대로

    # --- 재스캔이 잠금 파일을 건너뛰는가 ---------------------------------
    def test_refresh_skips_libreoffice_lock_file(self):
        # copy_hint 가 잠금 파일에 auto_run 정책을 붙여도 따로 열리면 안 된다
        policies = {}
        with tempfile.TemporaryDirectory() as backing:
            doc = os.path.join(backing, "a.pptx")
            lock = os.path.join(backing, ".~lock.a.pptx#")
            Path(doc).touch()
            Path(lock).touch()
            policies[doc] = b"r1|X|X|wifi|bt|auto_run"
            policies[lock] = b"r1|X|X|wifi|bt|auto_run"

            registry = external_app.ContextRegistry(backing)
            with mock.patch.object(external_app.os, "getxattr",
                                   side_effect=_fake_getxattr(policies), create=True):
                registry.refresh_registry()

        self.assertEqual([f"{doc}#r1"], list(registry.registry))

    # --- storeToURL ------------------------------------------------------
    @staticmethod
    def _fake_uno():
        fake = mock.MagicMock()
        fake.createUnoStruct.side_effect = lambda _name: mock.Mock(spec=["Name", "Value"])
        fake.systemPathToFileUrl.side_effect = lambda path: "file://" + path
        fake.fileUrlToSystemPath.side_effect = lambda url: url[len("file://"):]
        return fake

    @staticmethod
    def _props(call):
        return {prop.Name: prop.Value for prop in call.args[1]}

    def test_store_uses_original_filter_and_backing_url(self):
        doc = mock.Mock()
        doc.getArgs.return_value = (mock.Mock(Name="FilterName", Value="원래필터"),)

        external_app.store_document_to_backing(self._fake_uno(), doc, f"{self.BACKING}/a.pptx")

        call = doc.storeToURL.call_args
        self.assertEqual(f"file://{self.BACKING}/a.pptx", call.args[0])
        self.assertEqual({"Overwrite": True, "FilterName": "원래필터"}, self._props(call))
        doc.setModified.assert_called_once_with(False)   # 안 지우면 close 때 대화상자
        doc.store.assert_not_called()

    def test_store_falls_back_to_extension_filter(self):
        doc = mock.Mock()
        doc.getArgs.return_value = ()                     # 열 때 필터를 모름

        external_app.store_document_to_backing(self._fake_uno(), doc, f"{self.BACKING}/b.docx")

        self.assertEqual("MS Word 2007 XML", self._props(doc.storeToURL.call_args)["FilterName"])

    def test_save_and_close_writes_backing_and_restores_policy(self):
        # 문서는 마운트 경로로 열려 있고, 저장·정책 복구·잠금 정리는 백킹 경로로 한다
        fake_uno = self._fake_uno()
        doc = mock.MagicMock()
        doc.getURL.return_value = f"file://{self.VIEW}/a.pptx"
        doc.isModified.return_value = True
        doc.getArgs.return_value = ()
        enumeration = mock.Mock()
        enumeration.hasMoreElements.side_effect = [True, False]
        enumeration.nextElement.return_value = doc
        desktop = (fake_uno.getComponentContext.return_value.ServiceManager
                   .createInstanceWithContext.return_value.resolve.return_value
                   .ServiceManager.createInstanceWithContext.return_value)
        desktop.getComponents.return_value.createEnumeration.return_value = enumeration
        backing_file = f"{self.BACKING}/a.pptx"

        with self._paths(), \
                mock.patch.dict("sys.modules", {"uno": fake_uno}), \
                mock.patch.object(external_app, "ensure_uno_listener"), \
                mock.patch.object(external_app.os, "getxattr", return_value=b"policy", create=True), \
                mock.patch.object(external_app.os.path, "realpath", side_effect=lambda p: p), \
                mock.patch.object(external_app, "restore_policy_xattr") as restore, \
                mock.patch.object(external_app, "remove_stale_lock_file") as remove_lock:
            ok = external_app.save_and_close_libreoffice_document(backing_file)

        self.assertTrue(ok)
        self.assertEqual(f"file://{backing_file}", doc.storeToURL.call_args.args[0])
        doc.store.assert_not_called()                     # 마운트에 쓰면 이탈 후 데몬에 막힌다
        restore.assert_called_once_with(backing_file, b"policy")
        doc.close.assert_called_once_with(True)
        remove_lock.assert_called_once_with(backing_file)

    # --- UNO 타임아웃 ----------------------------------------------------
    def test_uno_timeout_does_not_block_and_skips_while_stuck(self):
        release = external_app.threading.Event()
        calls = []

        def stuck(path):
            calls.append(path)
            release.wait(5)                               # 대화상자에 막힌 UNO 흉내
            return True

        try:
            with mock.patch.object(external_app, "UNO_CLOSE_TIMEOUT_SEC", 0.05), \
                    mock.patch.object(external_app, "save_and_close_libreoffice_document",
                                      side_effect=stuck):
                self.assertFalse(external_app._save_and_close_with_timeout("/a.pptx"))
                # 막힌 작업자가 살아 있는 동안은 UNO 를 다시 부르지 않는다
                self.assertFalse(external_app._save_and_close_with_timeout("/b.pptx"))
                self.assertEqual(["/a.pptx"], calls)

                release.set()
                external_app._stuck_uno_worker.join(1)
                # 풀리면 다시 UNO 를 쓴다
                self.assertTrue(external_app._save_and_close_with_timeout("/c.pptx"))
                self.assertEqual(["/a.pptx", "/c.pptx"], calls)
        finally:
            release.set()
            external_app._stuck_uno_worker = None

    # --- 잠금 파일 정리 --------------------------------------------------
    def test_remove_stale_lock_file(self):
        with tempfile.TemporaryDirectory() as backing:
            doc = os.path.join(backing, "a.pptx")
            lock = os.path.join(backing, ".~lock.a.pptx#")
            Path(lock).touch()

            external_app.remove_stale_lock_file(doc)
            self.assertFalse(os.path.exists(lock))

            external_app.remove_stale_lock_file(doc)       # 없으면 조용히 넘어간다


def _policy(**conditions):
    """조건 없는 auto_run 정책에 필요한 축만 덮어쓴다."""
    policy = {
        "file_path": "/tmp/report.pdf",
        "time_ranges": [(-1, -1)], "weekdays": [],
        "wifi": [], "bt": [], "process": [], "network": [], "device": [],
        "mode": "match", "auto_close": False,
    }
    policy.update(conditions)
    return policy


class ContextFreshnessTests(unittest.TestCase):
    NOW = 1_000_000

    def test_fresh_referenced_axes_are_not_stale(self):
        policy = _policy(process=["/usr/bin/firefox"], wifi=["aa:bb"])
        updated_at = {"process": self.NOW - 1, "wifi": self.NOW - 60}
        self.assertEqual([], external_app.policy_stale_axes(policy, updated_at, self.NOW))

    def test_process_threshold_is_five_seconds(self):
        policy = _policy(process=["/usr/bin/firefox"])
        self.assertEqual(["process"], external_app.policy_stale_axes(
            policy, {"process": self.NOW - 6}, self.NOW))
        self.assertEqual([], external_app.policy_stale_axes(
            policy, {"process": self.NOW - 4}, self.NOW))

    def test_unconstrained_axes_are_ignored(self):
        # 조건이 X 인 축은 아무리 낡아도 보지 않는다.
        policy = _policy(process=["/usr/bin/firefox"])
        updated_at = {"process": self.NOW, "wifi": 0, "bt": 0, "device": 0, "gateway": 0}
        self.assertEqual([], external_app.policy_stale_axes(policy, updated_at, self.NOW))
        self.assertEqual([], external_app.policy_stale_axes(_policy(), {}, self.NOW))

    def test_network_tokens_pick_their_own_timestamp(self):
        policy = _policy(network=["connected_bt:11:22"])
        updated_at = {"connected_bt": self.NOW - 1, "gateway": 0, "connected_wifi": 0}
        self.assertEqual([], external_app.policy_stale_axes(policy, updated_at, self.NOW))

        policy = _policy(network=["vpn:on", "connected_wifi:aa:bb"])
        self.assertEqual(["gateway", "connected_wifi"],
                         external_app.policy_stale_axes(policy, {}, self.NOW))

    def test_zero_future_or_missing_timestamp_is_stale(self):
        policy = _policy(device=["device:usb:disk:1:drive"])
        for value in (0, -5, self.NOW + 10, None, "x"):
            self.assertEqual(["device"], external_app.policy_stale_axes(
                policy, {"device": value}, self.NOW), value)
        self.assertEqual(["device"], external_app.policy_stale_axes(policy, None, self.NOW))


class MonitorTickTests(unittest.TestCase):
    NOW = 1_000_000
    KEY = "/tmp/report.pdf#r"

    def _registry(self, policy, triggered=True):
        registry = external_app.ContextRegistry("/tmp/not-used")
        registry.registry = {self.KEY: policy}
        if triggered:
            registry.triggered.add(self.KEY)
        return registry

    def _tick(self, registry, context, fail_count=0):
        with mock.patch.object(external_app, "close_auto_run_process") as close, \
                mock.patch.object(external_app, "open_auto_run_session") as open_session, \
                mock.patch("builtins.print"):
            fail_count = external_app._monitor_tick(
                registry, context, fail_count,
                now=external_app.datetime(2026, 9, 30, 12, 0), now_epoch=self.NOW)
        return fail_count, close, open_session

    def _context(self, process_age):
        return {
            "all_processes": [{"path": "/usr/bin/firefox"}],
            "updated_at": {"process": self.NOW - process_age},
        }

    def test_stale_context_closes_auto_close_window(self):
        registry = self._registry(_policy(process=["/usr/bin/firefox"], auto_close=True))
        _count, close, open_session = self._tick(registry, self._context(process_age=10))
        close.assert_called_once_with(registry, self.KEY)
        open_session.assert_not_called()
        self.assertNotIn(self.KEY, registry.triggered)

    def test_stale_context_keeps_trigger_without_auto_close(self):
        # 낡음은 이탈이 아니다 — triggered 를 풀면 신선해지는 순간 또 열린다.
        registry = self._registry(_policy(process=["/usr/bin/firefox"]))
        _count, close, _open = self._tick(registry, self._context(process_age=10))
        close.assert_not_called()
        self.assertIn(self.KEY, registry.triggered)

    def test_stale_context_never_opens(self):
        for mode in ("match", "mismatch"):
            registry = self._registry(_policy(process=["/usr/bin/firefox"], mode=mode),
                                      triggered=False)
            _count, _close, open_session = self._tick(registry, self._context(process_age=10))
            open_session.assert_not_called()

    def test_fresh_context_still_opens(self):
        registry = self._registry(_policy(process=["/usr/bin/firefox"]), triggered=False)
        _count, _close, open_session = self._tick(registry, self._context(process_age=1))
        open_session.assert_called_once()
        self.assertIn(self.KEY, registry.triggered)

    def test_api_failure_closes_only_after_two_in_a_row(self):
        registry = self._registry(_policy(process=["/usr/bin/firefox"], auto_close=True))

        count, close, _open = self._tick(registry, None, fail_count=0)
        self.assertEqual(1, count)
        close.assert_not_called()                      # 1회: 견딘다

        count, close, _open = self._tick(registry, {"error": "busy"}, fail_count=count)
        self.assertEqual(2, count)
        close.assert_called_once_with(registry, self.KEY)   # 2회 연속: 닫는다

    def test_success_resets_failure_count(self):
        registry = self._registry(_policy(process=["/usr/bin/firefox"], auto_close=True))
        count, close, _open = self._tick(registry, self._context(process_age=1), fail_count=1)
        self.assertEqual(0, count)
        count, close, _open = self._tick(registry, None, fail_count=count)
        close.assert_not_called()

    def test_api_failure_still_runs_time_only_policy(self):
        # 문맥 축이 없는 정책은 데몬처럼 문맥 없이도 판정한다.
        registry = self._registry(_policy(), triggered=False)
        _count, _close, open_session = self._tick(registry, None, fail_count=1)
        open_session.assert_called_once()

    def test_wait_reason_printed_once_per_change(self):
        # 안 맞은 조건 이름을 찍고, 같은 이유가 이어지면 다시 찍지 않는다. 이유가 바뀌면(낡음) 또 찍는다
        registry = self._registry(_policy(process=["/usr/bin/vim"]), triggered=False)
        lines = []
        for age in (1, 1, 10):
            with mock.patch.object(external_app, "open_auto_run_session"), \
                    mock.patch("builtins.print", side_effect=lambda *a, **k: lines.append(" ".join(map(str, a)))):
                external_app._monitor_tick(registry, self._context(process_age=age), 0,
                                           now=external_app.datetime(2026, 9, 30, 12, 0), now_epoch=self.NOW)
        waits = [line for line in lines if "[auto_run wait]" in line]
        self.assertEqual(2, len(waits))
        self.assertIn("불일치: process", waits[0])
        self.assertIn("context stale (process)", waits[1])


class FetchContextTests(unittest.TestCase):
    @staticmethod
    def _fake_response(body_bytes):
        response = mock.MagicMock()
        response.read.return_value = body_bytes
        response.__enter__.return_value = response
        response.__exit__.return_value = False
        return response

    def test_returns_parsed_json_on_success(self):
        with mock.patch.object(
            external_app.urllib_request, "urlopen",
            return_value=self._fake_response(b'{"wifi": []}'),
        ):
            self.assertEqual({"wifi": []}, external_app.fetch_current_context())

    def test_returns_none_on_url_error(self):
        with mock.patch.object(
            external_app.urllib_request, "urlopen",
            side_effect=external_app.URLError("api unreachable"),
        ):
            self.assertIsNone(external_app.fetch_current_context())

    def test_returns_none_on_timeout(self):
        with mock.patch.object(
            external_app.urllib_request, "urlopen", side_effect=TimeoutError()
        ):
            self.assertIsNone(external_app.fetch_current_context())

    def test_returns_none_on_invalid_json(self):
        with mock.patch.object(
            external_app.urllib_request, "urlopen",
            return_value=self._fake_response(b"not json"),
        ):
            self.assertIsNone(external_app.fetch_current_context())


class PolicyGenerationTests(unittest.TestCase):
    def test_restore_policy_xattr_commits_generation_after_write(self):
        with mock.patch.object(
            external_app, "begin_policy_cache_update", return_value="token"
        ) as begin, mock.patch.object(
            external_app.os, "setxattr", create=True
        ) as setxattr, mock.patch.object(
            external_app, "finish_policy_cache_update"
        ) as finish:
            external_app.restore_policy_xattr("/tmp/report.pdf", b"policy")

        begin.assert_called_once_with()
        setxattr.assert_called_once_with(
            "/tmp/report.pdf", "user.cafs.policy", b"policy"
        )
        finish.assert_called_once_with("token", committed=True)

    def test_restore_policy_xattr_aborts_generation_after_write_failure(self):
        with mock.patch.object(
            external_app, "begin_policy_cache_update", return_value="token"
        ), mock.patch.object(
            external_app.os, "setxattr", side_effect=OSError("failed"), create=True
        ), mock.patch.object(
            external_app, "finish_policy_cache_update"
        ) as finish:
            with self.assertRaises(OSError):
                external_app.restore_policy_xattr("/tmp/report.pdf", b"policy")

        finish.assert_called_once_with("token", committed=False)


class DenyCloseTickTests(unittest.TestCase):
    """deny 닫기 — 2회 연속 확인 (H24·H25)."""

    def test_first_deny_warns_second_closes(self):
        state = {}
        self.assertEqual((["a"], [], []), external_app._deny_close_tick(state, {"a": "deny"}))
        self.assertEqual(([], ["a"], []), external_app._deny_close_tick(state, {"a": "deny"}))
        self.assertEqual({}, state)                       # 닫으면 다시 0 부터

    def test_allow_between_resets_and_cancels(self):
        state = {}
        external_app._deny_close_tick(state, {"a": "deny"})
        self.assertEqual(([], [], ["a"]), external_app._deny_close_tick(state, {"a": "allow"}))
        # 다시 deny 가 와도 1회차 — 바로 닫지 않는다
        self.assertEqual((["a"], [], []), external_app._deny_close_tick(state, {"a": "deny"}))

    def test_unknown_keeps_count(self):
        # 판단 못 한 주기(탐침 시간 초과)는 닫지도 풀지도 않는다
        state = {}
        external_app._deny_close_tick(state, {"a": "deny"})
        self.assertEqual(([], [], []), external_app._deny_close_tick(state, {"a": "unknown"}))
        self.assertEqual(([], ["a"], []), external_app._deny_close_tick(state, {"a": "deny"}))

    def test_gone_and_vanished_documents_are_forgotten(self):
        state = {}
        external_app._deny_close_tick(state, {"a": "deny", "b": "deny"})
        external_app._deny_close_tick(state, {"a": "gone"})   # b 는 사용자가 그새 닫았다
        self.assertEqual({}, state)


class DenyCloseProbeTests(unittest.TestCase):
    """deny 닫기 — 탐침 open 의 결과 분기."""

    def setUp(self):
        external_app._stuck_probe_worker = None

    def _probe(self, code, backing_exists=True):
        with mock.patch.object(external_app, "_open_errno", return_value=code), \
                mock.patch.object(external_app.os.path, "exists", return_value=backing_exists):
            return external_app.probe_mount_access("/view/a.txt", "/backing/a.txt")

    def test_verdicts(self):
        errno = external_app.errno
        self.assertEqual("allow", self._probe(0))                      # read_only 포함
        self.assertEqual("deny", self._probe(errno.EACCES))            # deny·CONTEXT_TIMEOUT
        self.assertEqual("deny", self._probe(errno.ENOENT))            # deny+hide
        self.assertEqual("gone", self._probe(errno.ENOENT, backing_exists=False))
        self.assertEqual("unknown", self._probe(errno.EIO))

    def test_real_open_on_plain_file(self):
        with tempfile.TemporaryDirectory() as root:
            path = os.path.join(root, "a.txt")
            Path(path).write_text("x")
            self.assertEqual("allow", external_app.probe_mount_access(path, path))
            self.assertEqual("gone", external_app.probe_mount_access(
                os.path.join(root, "없음.txt"), os.path.join(root, "없음.txt")))

    def test_timeout_is_unknown_and_skips_while_stuck(self):
        release = external_app.threading.Event()
        calls = []

        def stuck(path):
            calls.append(path)
            release.wait(5)                               # 데몬이 멈춘 흉내
            return 0

        try:
            with mock.patch.object(external_app, "PROBE_TIMEOUT_SEC", 0.05), \
                    mock.patch.object(external_app, "_open_errno", side_effect=stuck), \
                    mock.patch("builtins.print"):
                self.assertEqual("unknown", external_app.probe_mount_access("/v/a", "/b/a"))
                # 막힌 탐침이 살아 있는 동안은 또 열지 않는다(스레드가 쌓인다)
                self.assertEqual("unknown", external_app.probe_mount_access("/v/b", "/b/b"))
                self.assertEqual(["/v/a"], calls)
        finally:
            release.set()
            external_app._stuck_probe_worker.join(1)
            external_app._stuck_probe_worker = None


class GeditTitleTests(unittest.TestCase):
    """deny 닫기 — gedit 41 set_title() 형식에서 경로 찾기."""

    def test_parse_title_variants(self):
        parse = external_app._parse_gedit_title
        self.assertEqual(("a.txt", "/tmp/fuse_mount", False),
                         parse("a.txt (/tmp/fuse_mount) - gedit"))
        self.assertEqual(("a.txt", "/tmp/fuse_mount", True),
                         parse("*a.txt (/tmp/fuse_mount) - gedit"))
        # 읽기 전용 표시는 번역된다
        self.assertEqual(("a.txt", "/tmp", False), parse("a.txt [읽기 전용] (/tmp) - gedit"))
        self.assertEqual(("a.txt", None, False), parse("a.txt - gedit"))
        # 이름의 괄호가 디렉터리로 오인되면 안 된다
        self.assertEqual(("a (1).txt", "/tmp", False), parse("a (1).txt (/tmp) - gedit"))
        self.assertIsNone(parse("gedit"))                 # 탭 없는 빈 창
        self.assertIsNone(parse("문서.docx - LibreOffice Writer"))

    def _with_tree(self, files):
        """백킹 임시 디렉터리에 파일을 만들고 (백킹, 마운트) 경로를 돌려준다."""
        backing = tempfile.mkdtemp()
        self.addCleanup(__import__("shutil").rmtree, backing)
        for relative in files:
            path = Path(backing, relative)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
        view = "/tmp/caafs_view_test"
        patcher = mock.patch.multiple(external_app, MOUNT_POINT=backing, VIEW_ROOT=view)
        patcher.start()
        self.addCleanup(patcher.stop)
        return backing, view

    def test_full_directory_is_used_as_is(self):
        _backing, view = self._with_tree([])
        resolve = external_app._resolve_gedit_view_path
        self.assertEqual(f"{view}/sub/a.txt", resolve("a.txt", f"{view}/sub"))
        self.assertIsNone(resolve("a.txt", "/home/user"))     # 마운트 밖 파일은 대상 아님

    def test_missing_directory_needs_unique_name(self):
        _backing, view = self._with_tree(["x/only.txt", "x/dup.txt", "y/dup.txt"])
        resolve = external_app._resolve_gedit_view_path
        self.assertEqual(f"{view}/x/only.txt", resolve("only.txt", None))
        self.assertIsNone(resolve("dup.txt", None))           # 둘 — 어느 것인지 모른다
        self.assertIsNone(resolve("none.txt", None))

    def test_truncated_directory_narrows_candidates(self):
        _backing, view = self._with_tree(["long_folder_a/dup.txt", "other/dup.txt"])
        ell = external_app.GEDIT_ELLIPSIS
        resolve = external_app._resolve_gedit_view_path
        # 가운데가 잘린 디렉터리: 앞·뒤 조각이 맞는 것 하나만 남는다
        self.assertEqual(f"{view}/long_folder_a/dup.txt",
                         resolve("dup.txt", f"{view[:8]}{ell}folder_a"))

    def test_truncated_name_is_skipped(self):
        self._with_tree([])
        self.assertIsNone(external_app._resolve_gedit_view_path(
            "abc" + external_app.GEDIT_ELLIPSIS + "xyz.txt", None))


class GeditDenyCloseTests(unittest.TestCase):
    """deny 닫기 — gedit 는 저장 없이 탭만 닫고, 수정된 탭이면 gedit 를 끈다."""

    DOC = {"app": "gedit", "view_path": "/tmp/fuse_mount/a.txt",
           "backing_path": "/tmp/fuse_root/a.txt", "window_id": "0x1",
           "pid": 4242, "name": "a.txt", "modified": False}
    CLEAN = {"window_id": "0x1", "window_class": "gedit.Gedit",
             "title": "a.txt (/tmp/fuse_mount) - gedit"}
    DIRTY = {"window_id": "0x1", "window_class": "gedit.Gedit",
             "title": "*a.txt (/tmp/fuse_mount) - gedit"}

    def _run(self, before, after_close=None, gedit_call_ok=True):
        state = {"closed": False}
        after_close = {} if after_close is None else after_close

        def listing():
            return after_close if state["closed"] else {"0x1": before}

        def gedit_call(*args):
            state["closed"] = True
            return gedit_call_ok

        clock = iter(i * 0.5 for i in range(1000))
        with mock.patch.object(external_app, "list_open_windows", side_effect=listing), \
                mock.patch.object(external_app, "_gedit_object_path",
                                  return_value="/org/gnome/gedit/window/1"), \
                mock.patch.object(external_app, "_gedit_call",
                                  side_effect=gedit_call) as call, \
                mock.patch.object(external_app, "_terminate_gedit",
                                  return_value=True) as terminate, \
                mock.patch.object(external_app.time, "monotonic",
                                  side_effect=lambda: next(clock)), \
                mock.patch.object(external_app.time, "sleep"), \
                mock.patch.object(external_app.subprocess, "run") as run, \
                mock.patch("builtins.print"):
            result = external_app.close_gedit_denied(dict(self.DOC))
        return result, call, terminate, run

    def test_clean_tab_is_closed_without_save(self):
        result, call, terminate, _run = self._run(
            self.CLEAN, after_close={"0x1": {"window_id": "0x1", "title": "b.txt (/tmp) - gedit"}})

        self.assertTrue(result)
        # Open(탭 전환)·save 없이 close 하나만 — 앞 탭으로 찾았으므로
        self.assertEqual([("/org/gnome/gedit/window/1", "org.gtk.Actions.Activate",
                           "close", "[]", "{}")], [c.args for c in call.call_args_list])
        terminate.assert_not_called()

    def test_empty_window_after_last_tab_is_closed(self):
        result, _call, _terminate, run = self._run(
            self.CLEAN, after_close={"0x1": {"window_id": "0x1", "title": "gedit"}})

        self.assertTrue(result)
        self.assertEqual(["wmctrl", "-ic", "0x1"], run.call_args.args[0])

    def test_modified_tab_kills_gedit_without_dbus(self):
        result, call, terminate, _run = self._run(self.DIRTY)

        self.assertTrue(result)
        call.assert_not_called()                          # 저장 시도 없음
        terminate.assert_called_once_with(4242, "/tmp/fuse_mount/a.txt")

    def test_tab_that_stays_kills_gedit(self):
        result, _call, terminate, _run = self._run(self.CLEAN, after_close={"0x1": self.CLEAN})

        self.assertTrue(result)
        terminate.assert_called_once()

    def test_switched_tab_is_skipped(self):
        # 찾은 뒤 사용자가 다른 탭으로 바꿨다 — 엉뚱한 탭을 닫으면 안 된다
        other = {"window_id": "0x1", "window_class": "gedit.Gedit",
                 "title": "b.txt (/tmp/fuse_mount) - gedit"}
        result, call, terminate, _run = self._run(other)

        self.assertFalse(result)
        call.assert_not_called()
        terminate.assert_not_called()

    def test_terminate_refuses_non_gedit_pid(self):
        # 창 pid 가 재사용돼 gedit 가 아니면 죽이지 않는다
        with mock.patch.object(external_app, "_pid_is_gedit", return_value=False), \
                mock.patch.object(external_app.os, "kill") as kill, \
                mock.patch("builtins.print"):
            self.assertFalse(external_app._terminate_gedit(4242, "a.txt"))
        kill.assert_not_called()


class DenyCloseOnceTests(unittest.TestCase):
    """deny 닫기 — 한 주기 (찾기 → 탐침 → 경고·닫기, auto_close 문서 제외, 팝업 거르기)."""

    LO_DOC = {"app": "lo", "view_path": "/tmp/fuse_mount/a.docx",
              "backing_path": "/tmp/fuse_root/a.docx"}
    MANAGED = {"app": "lo", "view_path": "/tmp/fuse_mount/m.docx",
               "backing_path": "/tmp/fuse_root/m.docx"}

    def setUp(self):
        external_app._deny_close_paths.clear()
        self.addCleanup(external_app._deny_close_paths.clear)
        while not external_app.msg_queue.empty():
            external_app.msg_queue.get_nowait()

    def _tick(self, state, verdict="deny"):
        registry = mock.Mock()
        registry.registry = {"k": {"file_path": "/tmp/fuse_root/m.docx"}}
        registry.processes = {"k": {}}                    # m.docx 는 auto_close 가 맡는다
        with mock.patch.multiple(external_app, VIEW_ROOT="/tmp/fuse_mount",
                                 MOUNT_POINT="/tmp/fuse_root"), \
                mock.patch.object(external_app, "keep_uno_listener_alive"), \
                mock.patch.object(external_app, "list_libreoffice_mount_documents",
                                  return_value=[self.LO_DOC, self.MANAGED]), \
                mock.patch.object(external_app, "list_gedit_mount_documents", return_value=[]), \
                mock.patch.object(external_app, "probe_mount_access",
                                  return_value=verdict) as probe, \
                mock.patch.object(external_app, "close_denied_document") as close, \
                mock.patch("builtins.print"):
            external_app.deny_close_once(registry, state)
        return probe, close

    def test_two_ticks_warn_then_close_and_skip_auto_close_document(self):
        state = {}
        probe, close = self._tick(state)

        probe.assert_called_once_with("/tmp/fuse_mount/a.docx", "/tmp/fuse_root/a.docx")
        close.assert_not_called()
        self.assertEqual((external_app.DENY_CLOSE_WARNING_OP, "/tmp/fuse_mount/a.docx"),
                         external_app.msg_queue.get_nowait())
        # 탐침이 만든 ACCESS DENIED 팝업은 FUSE 경로로 걸러진다
        self.assertTrue(external_app._popup_suppressed("/a.docx"))
        self.assertFalse(external_app._popup_suppressed("/other.docx"))

        _probe, close = self._tick(state)
        close.assert_called_once_with(self.LO_DOC)

    def test_popup_is_suppressed_before_first_probe(self):
        # 첫 deny 탐침의 팝업이 목록 갱신보다 먼저 처리돼도 걸러져야 한다
        seen = []
        def probe(view_path, backing_path):
            seen.append(external_app._popup_suppressed("/a.docx"))
            return "deny"
        state = {}
        registry = mock.Mock()
        registry.registry, registry.processes = {}, {}
        with mock.patch.multiple(external_app, VIEW_ROOT="/tmp/fuse_mount",
                                 MOUNT_POINT="/tmp/fuse_root"), \
                mock.patch.object(external_app, "keep_uno_listener_alive"), \
                mock.patch.object(external_app, "list_libreoffice_mount_documents",
                                  return_value=[self.LO_DOC]), \
                mock.patch.object(external_app, "list_gedit_mount_documents", return_value=[]), \
                mock.patch.object(external_app, "probe_mount_access", side_effect=probe), \
                mock.patch.object(external_app, "close_denied_document"), \
                mock.patch("builtins.print"):
            external_app.deny_close_once(registry, state)
        self.assertEqual([True], seen)

    def test_allow_clears_popup_suppression(self):
        state = {}
        self._tick(state)
        self._tick(state, verdict="allow")
        self.assertFalse(external_app._popup_suppressed("/a.docx"))


class PidDenyCloseTests(unittest.TestCase):
    """deny 닫기 — 아무 앱이나(H26). 데몬의 OPENED 알림으로 연 프로세스를 적어 두고 그 창을 닫는다."""

    VIEW = "/tmp/fuse_mount"

    def setUp(self):
        external_app._opened.clear()                      # 표는 모듈 전역이라 테스트마다 비운다
        self.addCleanup(external_app._opened.clear)

    # --- 스레드 id → 프로세스 id ---------------------------------------------
    def test_process_of_maps_thread_to_process_name(self):
        # eog 는 작업 스레드(EogJobScheduler)로 연다 — 창은 프로세스(Tgid)에 붙는다
        files = {"/proc/1234/status": "Name:\tEogJobScheduler\nTgid:\t1200\nPid:\t1234\n",
                 "/proc/1200/comm": "eog\n"}

        def fake_open(path, *args, **kwargs):
            if path not in files:
                raise FileNotFoundError(path)
            return io.StringIO(files[path])

        with mock.patch("builtins.open", side_effect=fake_open):
            self.assertEqual((1200, "eog"), external_app._process_of(1234))

    def test_process_of_returns_none_when_thread_is_gone(self):
        with mock.patch("builtins.open", side_effect=FileNotFoundError("/proc/1234/status")):
            self.assertEqual((None, None), external_app._process_of(1234))

    # --- 표에 적기 -------------------------------------------------------------
    def _record(self, pid_text, fuse_path, process):
        with mock.patch.object(external_app, "VIEW_ROOT", self.VIEW), \
                mock.patch.object(external_app, "_process_of", return_value=process):
            external_app.record_open(pid_text, fuse_path)

    def test_record_open_stores_process_id_under_mount_path(self):
        self._record("1234", "/a/b.png", (1200, "eog"))
        self.assertEqual({"/tmp/fuse_mount/a/b.png": {1200: "eog"}}, dict(external_app._opened))

    def test_record_open_ignores_self_skipped_apps_and_bad_pid(self):
        self._record("1234", "/a.png", (os.getpid(), "python3"))   # 우리 탐침이 연 것
        self._record("1234", "/b.png", (1300, "nautilus"))         # 파일 관리자 썸네일
        self._record("1234", "/c.docx", (1400, "soffice.bin"))     # LO 경로가 따로 닫는다
        self._record("1234", "/d.txt", (1500, "gedit"))            # gedit 경로가 따로 닫는다
        self._record("12x4", "/e.png", (1600, "eog"))              # pid 형식 오류
        self._record("1234", "/f.png", (None, None))               # 이미 끝난 스레드
        self.assertEqual({}, dict(external_app._opened))

    def test_record_open_drops_oldest_path_over_limit(self):
        with mock.patch.object(external_app, "OPENED_TABLE_MAX", 2):
            self._record("1", "/a.png", (1, "eog"))
            self._record("2", "/b.png", (2, "eog"))
            self._record("1", "/a.png", (1, "eog"))       # 다시 열면 최근으로 올라간다
            self._record("3", "/c.png", (3, "eog"))       # 넘쳐서 가장 오래된 b 가 밀려난다
        self.assertEqual(["/tmp/fuse_mount/a.png", "/tmp/fuse_mount/c.png"],
                         list(external_app._opened))

    # --- 후보 문서 -------------------------------------------------------------
    def test_list_pid_documents_forgets_dead_processes(self):
        external_app._opened["/tmp/fuse_mount/a.png"] = {1: "eog", 2: "eog"}
        external_app._opened["/tmp/fuse_mount/b.pdf"] = {3: "evince"}
        with mock.patch.object(external_app, "_pid_alive_as",
                               side_effect=lambda pid, comm: pid == 1), \
                mock.patch.object(external_app, "to_backing_path",
                                  side_effect=lambda p: p.replace("fuse_mount", "fuse_root")):
            documents = external_app.list_pid_documents()

        self.assertEqual([{"app": "pid", "view_path": "/tmp/fuse_mount/a.png",
                           "backing_path": "/tmp/fuse_root/a.png", "pids": {1: "eog"}}], documents)
        self.assertNotIn("/tmp/fuse_mount/b.pdf", external_app._opened)   # 다 죽은 경로는 잊는다

    # --- 닫기 ------------------------------------------------------------------
    DOC = {"app": "pid", "view_path": "/tmp/fuse_mount/a.png",
           "backing_path": "/tmp/fuse_root/a.png", "pids": {1200: "eog"}}
    WINDOWS = {"0x1": {"window_id": "0x1", "pid": 1200},
               "0x2": {"window_id": "0x2", "pid": 1200},
               "0x9": {"window_id": "0x9", "pid": 999}}   # 다른 프로세스 창 — 건드리면 안 된다

    def _close(self, document, listings, alive=lambda pid, comm: True):
        """listings: list_open_windows() 가 부를 때마다 돌려줄 값(마지막 값은 계속 반복)."""
        calls = {"n": 0}

        def listing():
            value = listings[min(calls["n"], len(listings) - 1)]
            calls["n"] += 1
            return value

        clock = iter(i * 0.5 for i in range(1000))
        with mock.patch.object(external_app, "list_open_windows", side_effect=listing), \
                mock.patch.object(external_app, "_pid_alive_as", side_effect=alive), \
                mock.patch.object(external_app, "_terminate_pid", return_value=True) as terminate, \
                mock.patch.object(external_app.time, "monotonic", side_effect=lambda: next(clock)), \
                mock.patch.object(external_app.time, "sleep"), \
                mock.patch.object(external_app.subprocess, "run") as run, \
                mock.patch("builtins.print"):
            result = external_app.close_pid_windows(dict(document))
        return result, run, terminate

    def test_close_pid_windows_closes_every_window_of_that_process(self):
        external_app._opened[self.DOC["view_path"]] = {1200: "eog"}
        result, run, terminate = self._close(
            self.DOC, [self.WINDOWS, {"0x9": self.WINDOWS["0x9"]}])

        self.assertTrue(result)
        self.assertEqual([["wmctrl", "-ic", "0x1"], ["wmctrl", "-ic", "0x2"]],
                         [c.args[0] for c in run.call_args_list])
        terminate.assert_not_called()
        self.assertNotIn(self.DOC["view_path"], external_app._opened)   # 닫았으니 잊는다

    def test_close_pid_windows_terminates_when_windows_stay(self):
        # 저장 대화상자 등으로 2초 안에 안 닫히면 프로세스를 끈다
        _result, _run, terminate = self._close(self.DOC, [self.WINDOWS])
        terminate.assert_called_once_with(1200, "eog", "/tmp/fuse_mount/a.png")

    def test_close_pid_windows_skips_windowless_and_reused_pids(self):
        document = dict(self.DOC, pids={1200: "cat", 1300: "eog"})
        # 1200 은 창이 없는 프로세스(cat), 1300 은 pid 가 재사용돼 이름이 달라졌다
        _result, run, terminate = self._close(
            document, [{"0x9": self.WINDOWS["0x9"]}], alive=lambda pid, comm: pid == 1200)
        run.assert_not_called()
        terminate.assert_not_called()

    def test_terminate_pid_refuses_reused_pid(self):
        with mock.patch.object(external_app, "_pid_alive_as", return_value=False), \
                mock.patch.object(external_app.os, "kill") as kill:
            self.assertFalse(external_app._terminate_pid(1200, "eog", "a.png"))
        kill.assert_not_called()

    def test_close_denied_document_routes_pid_documents(self):
        with mock.patch.object(external_app, "close_pid_windows", return_value=True) as close:
            self.assertTrue(external_app.close_denied_document(self.DOC))
        close.assert_called_once_with(self.DOC)

    # --- 한 주기에 합류 --------------------------------------------------------
    def test_deny_close_once_adds_only_documents_unknown_to_lo_and_gedit(self):
        lo_doc = {"app": "lo", "view_path": "/tmp/fuse_mount/a.docx",
                  "backing_path": "/tmp/fuse_root/a.docx"}
        same_as_lo = {"app": "pid", "view_path": "/tmp/fuse_mount/a.docx",
                      "backing_path": "/tmp/fuse_root/a.docx", "pids": {1: "x"}}
        image = {"app": "pid", "view_path": "/tmp/fuse_mount/b.png",
                 "backing_path": "/tmp/fuse_root/b.png", "pids": {2: "eog"}}
        registry = mock.Mock()
        registry.registry, registry.processes = {}, {}
        external_app._deny_close_paths.clear()
        self.addCleanup(external_app._deny_close_paths.clear)

        with mock.patch.multiple(external_app, VIEW_ROOT=self.VIEW, MOUNT_POINT="/tmp/fuse_root"), \
                mock.patch.object(external_app, "keep_uno_listener_alive"), \
                mock.patch.object(external_app, "list_libreoffice_mount_documents",
                                  return_value=[lo_doc]), \
                mock.patch.object(external_app, "list_gedit_mount_documents", return_value=[]), \
                mock.patch.object(external_app, "list_pid_documents",
                                  return_value=[same_as_lo, image]), \
                mock.patch.object(external_app, "probe_mount_access", return_value="deny") as probe, \
                mock.patch.object(external_app, "close_denied_document") as close, \
                mock.patch("builtins.print"):
            state = {}
            external_app.deny_close_once(registry, state)     # 1회차 — 경고만
            external_app.deny_close_once(registry, state)     # 2회차 — 닫기
        while not external_app.msg_queue.empty():
            external_app.msg_queue.get_nowait()

        # 같은 경로는 LO 쪽 하나만 탐침한다(주기당 2개 × 2주기)
        self.assertEqual(4, probe.call_count)
        self.assertCountEqual([lo_doc, image], [c.args[0] for c in close.call_args_list])


class LibreOfficeNoSaveCloseTests(unittest.TestCase):
    """deny 닫기 — pptx·docx 밖의 LO 형식(xlsx·odt 등)은 저장 없이 닫는다(H24)."""

    def test_listing_marks_unverified_formats_as_nosave(self):
        paths = ["/tmp/fuse_mount/a.docx", "/tmp/fuse_mount/b.xlsx", "/tmp/fuse_mount/c.odt"]
        with mock.patch.object(external_app, "VIEW_ROOT", "/tmp/fuse_mount"), \
                mock.patch.object(external_app, "_uno_port_open", return_value=True), \
                mock.patch.object(external_app, "_run_uno_job", return_value=(True, paths)), \
                mock.patch.object(external_app, "to_backing_path",
                                  side_effect=lambda p: p.replace("fuse_mount", "fuse_root")):
            documents = external_app.list_libreoffice_mount_documents()

        self.assertEqual([("lo", "/tmp/fuse_mount/a.docx"),
                          ("lo_nosave", "/tmp/fuse_mount/b.xlsx"),
                          ("lo_nosave", "/tmp/fuse_mount/c.odt")],
                         [(d["app"], d["view_path"]) for d in documents])

    def _fake_uno(self, docs):
        """docs 를 차례로 내놓는 가짜 uno 모듈 — 연결 사슬은 MagicMock 이 알아서 만든다."""
        fake = mock.MagicMock()
        local_ctx = fake.getComponentContext.return_value
        resolver = local_ctx.ServiceManager.createInstanceWithContext.return_value
        desktop = resolver.resolve.return_value.ServiceManager.createInstanceWithContext.return_value
        enum = desktop.getComponents.return_value.createEnumeration.return_value
        enum.hasMoreElements.side_effect = [True] * len(docs) + [False]
        enum.nextElement.side_effect = docs
        fake.fileUrlToSystemPath.side_effect = lambda url: url[len("file://"):]
        return fake

    def _doc(self, path):
        doc = mock.MagicMock()
        doc.getURL.return_value = f"file://{path}"
        return doc

    def test_closes_only_that_document_without_saving(self):
        start_center = mock.MagicMock()
        start_center.getURL.side_effect = Exception("no URL")    # 시작 센터는 URL 이 없다
        other = self._doc("/tmp/fuse_mount/x.xlsx")
        target = self._doc("/tmp/fuse_mount/b.xlsx")
        fake = self._fake_uno([start_center, other, target])

        with mock.patch.dict("sys.modules", {"uno": fake}), \
                mock.patch.object(external_app, "remove_stale_lock_file") as remove_lock:
            result = external_app.close_libreoffice_without_save(
                "/tmp/fuse_mount/b.xlsx", "/tmp/fuse_root/b.xlsx")

        self.assertTrue(result)
        target.setModified.assert_called_once_with(False)       # 저장 대화상자가 안 뜨게
        target.close.assert_called_once_with(True)
        target.store.assert_not_called()                         # 저장하지 않는다
        other.close.assert_not_called()                          # 다른 문서는 그대로
        remove_lock.assert_called_once_with("/tmp/fuse_root/b.xlsx")

    def test_missing_document_returns_false(self):
        fake = self._fake_uno([self._doc("/tmp/fuse_mount/x.xlsx")])
        with mock.patch.dict("sys.modules", {"uno": fake}), \
                mock.patch.object(external_app, "remove_stale_lock_file") as remove_lock:
            self.assertFalse(external_app.close_libreoffice_without_save(
                "/tmp/fuse_mount/b.xlsx", "/tmp/fuse_root/b.xlsx"))
        remove_lock.assert_not_called()

    DOC = {"app": "lo_nosave", "view_path": "/tmp/fuse_mount/b.xlsx",
           "backing_path": "/tmp/fuse_root/b.xlsx"}

    def test_close_denied_document_routes_nosave_through_uno_timeout(self):
        with mock.patch.object(external_app, "_run_uno_job",
                               side_effect=lambda job, *args: (True, job())) as run_job, \
                mock.patch.object(external_app, "close_libreoffice_without_save",
                                  return_value=True) as close, \
                mock.patch("builtins.print"):
            self.assertTrue(external_app.close_denied_document(dict(self.DOC)))
        close.assert_called_once_with("/tmp/fuse_mount/b.xlsx", "/tmp/fuse_root/b.xlsx")
        self.assertEqual(external_app.UNO_CLOSE_TIMEOUT_SEC, run_job.call_args.args[1])

    def test_close_denied_document_reports_failure_when_uno_is_stuck(self):
        with mock.patch.object(external_app, "_run_uno_job", return_value=(False, None)), \
                mock.patch("builtins.print"):
            self.assertFalse(external_app.close_denied_document(dict(self.DOC)))


class UnoListenerKeepAliveTests(unittest.TestCase):
    """deny 닫기 — LO 리스너 유지. soffice 가 리스너 없이 떠 있으면 손대지 않는다."""

    def _run(self, port_open, soffice_running, started_at=None):
        # started_at: 우리가 리스너를 마지막으로 띄운 시각(monotonic). None 이면 띄운 적 없음
        with mock.patch.object(external_app, "_uno_port_open", return_value=port_open), \
                mock.patch.object(external_app, "_soffice_running", return_value=soffice_running), \
                mock.patch.object(external_app.shutil, "which", return_value="/usr/bin/soffice"), \
                mock.patch.object(external_app, "_uno_listener_started_at", started_at), \
                mock.patch.object(external_app, "_listener_note", None), \
                mock.patch.object(external_app, "start_uno_listener") as start, \
                mock.patch("builtins.print") as printed:
            external_app.keep_uno_listener_alive()
        return start, printed

    def test_listener_alive_does_nothing(self):
        self._run(True, True)[0].assert_not_called()

    def test_no_soffice_restarts_listener(self):
        self._run(False, False)[0].assert_called_once()

    def test_soffice_without_listener_is_left_alone(self):
        start, printed = self._run(False, True)
        start.assert_not_called()
        printed.assert_called_once()                     # "리스너 없이 떠 있다" 경고

    def test_listener_still_booting_is_not_reported(self):
        # 방금 띄운 soffice 가 아직 포트를 못 열었다 — 경고도 재기동도 하지 않는다
        start, printed = self._run(False, True, started_at=time.monotonic())
        start.assert_not_called()
        printed.assert_not_called()

    def test_grace_expires(self):
        # 유예가 지나도 포트가 안 열리면 그때는 경고한다
        old = time.monotonic() - external_app.UNO_LISTENER_START_GRACE_SEC - 1
        start, printed = self._run(False, True, started_at=old)
        start.assert_not_called()
        printed.assert_called_once()


class UnoLockTests(unittest.TestCase):
    def test_busy_lock_skips_instead_of_waiting_forever(self):
        # 다른 스레드가 UNO 를 쓰는 중이면 시간 안에 못 얻고 건너뛴다
        external_app.UNO_LOCK.acquire()
        try:
            with mock.patch("builtins.print"):
                done, value = external_app._run_uno_job(lambda: 1, 0.05, "test")
        finally:
            external_app.UNO_LOCK.release()
        self.assertEqual((False, None), (done, value))

    def test_job_exception_returns_none(self):
        def boom():
            raise RuntimeError("uno 없음")

        with mock.patch("builtins.print"):
            self.assertEqual((True, None), external_app._run_uno_job(boom, 1, "test"))


if __name__ == "__main__":
    unittest.main()
