#
# QA-LEVEL: L0
# QA-WHAT:  auto_run 등록·문맥 매칭·auto_close 판단 (함수 단위)
# QA-NEEDS: python3 만
# QA-RUN:   make test-python
# QA-COVERS: H1 H2 H3 H4 H19
import importlib.util
import builtins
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


if __name__ == "__main__":
    unittest.main()
