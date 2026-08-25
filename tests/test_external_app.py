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

    def test_negative_context_conditions_are_preserved_for_auto_run(self):
        with tempfile.TemporaryDirectory() as mount_point:
            target_file = os.path.join(mount_point, "report.txt")
            Path(target_file).touch()
            registry = external_app.ContextRegistry(mount_point)
            raw_policy = b"rule-4|X|X|!office-wifi|!approved-bt|!/usr/bin/remote|!vpn:on|!device:usb:disk:approved:drive|auto_run"

            with mock.patch.object(external_app.os, "getxattr", return_value=raw_policy, create=True):
                registry.refresh_registry()

            policy = registry.registry[f"{target_file}#rule-4"]
            self.assertTrue(policy["wifi_negated"])
            self.assertEqual(["office-wifi"], policy["wifi"])
            self.assertTrue(policy["network_negated"])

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
        self.assertEqual((False, [1, 2, 3]), parser("1,2,3"))
        self.assertEqual((True, [1, 2, 3]), parser("!1,2,3"))
        self.assertEqual((True, []), parser("!X"))
        invalid_values = ("!", ",", ",,", "1,", ",1", "1,,2", "1, ,2",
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
        self.assertEqual((True, ["office", "guest"]), parser("! office , guest "))
        for value in ("!", ",", ",,", "office,", ",office", "office,,guest",
                      "office, !guest", "!office,!guest", "!X", "office, ,guest"):
            self.assertIsNone(parser(value), value)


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

    def test_negative_conditions_cover_wifi_bt_process_network_device_and_and(self):
        policy = {
            "time_ranges": [(-1, -1)], "weekdays": [],
            "wifi": ["office-wifi", "guest-wifi"], "wifi_negated": True,
            "bt": ["approved-bt"], "bt_negated": True,
            "process": ["/usr/bin/remote"], "process_negated": True,
            "network": ["vpn:on"], "network_negated": True,
            "device": ["device:usb:disk:approved:drive"], "device_negated": True,
        }
        empty_context = {"wifi": [], "bt": [], "all_processes": [], "gateway": {"tun0": 0}, "devices": []}
        self.assertTrue(external_app.policy_matches_context(policy, empty_context, 3))
        self.assertFalse(external_app.policy_matches_context(policy, {**empty_context, "wifi": [{"bssid": "guest-wifi"}]}, 3))
        self.assertFalse(external_app.policy_matches_context(policy, {**empty_context, "bt": [{"mac": "approved-bt"}]}, 3))
        self.assertFalse(external_app.policy_matches_context(policy, {**empty_context, "all_processes": [{"path": "/usr/bin/remote"}]}, 3))
        self.assertFalse(external_app.policy_matches_context(policy, {**empty_context, "gateway": {"tun0": 1}}, 3))
        self.assertFalse(external_app.policy_matches_context(policy, {**empty_context, "devices": [{
            "subsystem": "usb", "model": "disk", "serial": "approved", "name": "drive"
        }]}, 3))

    def test_negative_csv_is_not_or_across_its_values(self):
        policy = {
            "time_ranges": [(-1, -1)], "weekdays": [],
            "wifi": ["office", "guest"], "wifi_negated": True,
            "bt": [], "process": [], "network": [], "device": [],
        }
        self.assertTrue(external_app.policy_matches_context(policy, {"wifi": []}, 3))
        self.assertFalse(external_app.policy_matches_context(policy, {"wifi": [{"bssid": "office"}]}, 3))
        self.assertFalse(external_app.policy_matches_context(policy, {"wifi": [{"bssid": "guest"}]}, 3))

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

    def test_schedule_mismatch_inverts_the_complete_weekday_and_time_result(self):
        policy = {
            "time_ranges": [(9 * 60, 18 * 60)], "weekdays": [1, 2, 3, 4, 5],
            "schedule_negated": True,
            "wifi": [], "bt": [], "process": [], "network": [], "device": [],
        }
        self.assertFalse(external_app.policy_matches_context(policy, {}, 10, 0, 1))
        self.assertTrue(external_app.policy_matches_context(policy, {}, 19, 0, 1))
        self.assertTrue(external_app.policy_matches_context(policy, {}, 10, 0, 6))

        overnight = {
            "time_ranges": [(22 * 60 + 30, 6 * 60)], "weekdays": [5],
            "schedule_negated": True,
            "wifi": [], "bt": [], "process": [], "network": [], "device": [],
        }
        self.assertFalse(external_app.policy_matches_context(overnight, {}, 22, 30, 5))
        self.assertFalse(external_app.policy_matches_context(overnight, {}, 1, 0, 6))
        self.assertTrue(external_app.policy_matches_context(overnight, {}, 12, 0, 6))

    def test_invalid_stored_times_never_become_unrestricted_auto_run(self):
        registry = external_app.ContextRegistry("/tmp/not-used")
        for start in ("09:15", "09:45", "9:00", "18:59"):
            policy = {
                "time_ranges": registry._parse_time_ranges(start, "10:00"),
                "weekdays": [], "wifi": [], "bt": [], "process": [], "network": [], "device": [],
            }
            self.assertEqual([], policy["time_ranges"])
            self.assertFalse(external_app.policy_matches_context(policy, {}, 9, 30, 1))
        self.assertEqual([], registry._parse_time_ranges("X", "09:15"))

    def test_parser_preserves_option_and_reads_weekdays(self):
        policy = external_app.ContextRegistry._parse_policy(
            "r|09:00|09:30|X|X|X|X|X|auto_run|true|1,3,5"
        )
        self.assertEqual("1,3,5", policy["weekdays"])
        self.assertTrue(policy["auto_close"])

    def test_parser_reads_schedule_mismatch_weekdays(self):
        policy = external_app.ContextRegistry._parse_policy(
            "r|09:00|18:00|X|X|X|X|X|auto_run|!1,2,3,4,5"
        )
        self.assertEqual("!1,2,3,4,5", policy["weekdays"])
        self.assertEqual((True, [1, 2, 3, 4, 5]), external_app.ContextRegistry._parse_weekdays(policy["weekdays"]))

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
    def test_open_session_tracks_new_window(self, _which):
        launcher = mock.Mock(pid=1234)
        before = {"0x01": {"window_id": "0x01"}}
        after = {
            **before,
            "0x02": {
                "window_id": "0x02",
                "pid": 4321,
                "window_class": "evince.Evince",
                "title": "report.pdf — Document Viewer",
            },
        }

        with mock.patch.object(external_app, "list_open_windows", side_effect=[before, after]), \
                mock.patch.object(external_app.subprocess, "Popen", return_value=launcher):
            session = external_app.open_auto_run_session("/tmp/report.pdf", track_window=True)

        self.assertEqual("0x02", session["window_id"])
        self.assertEqual("evince.Evince", session["window_class"])

    @mock.patch.object(external_app.shutil, "which", return_value="/usr/bin/wmctrl")
    def test_close_prefers_tracked_window_without_pkill(self, _which):
        launcher = mock.Mock()
        launcher.poll.return_value = 0
        registry_key = "/tmp/report.pdf#rule"
        registry = mock.Mock()
        registry.registry = {registry_key: {"file_path": "/tmp/report.pdf"}}
        registry.processes = {
            registry_key: {
                "launcher_process": launcher,
                "window_id": "0x02",
            }
        }

        wmctrl_result = mock.Mock(returncode=0)
        with mock.patch.object(external_app.subprocess, "run", return_value=wmctrl_result) as run:
            external_app.close_auto_run_process(registry, registry_key)

        run.assert_called_once_with(
            ["wmctrl", "-ic", "0x02"],
            stdout=external_app.subprocess.DEVNULL,
            stderr=external_app.subprocess.DEVNULL,
            check=False,
        )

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
    def test_close_falls_back_to_pkill_without_wmctrl(self, _which):
        # No wmctrl and/or no tracked window (Wayland, reused window, etc.)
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

        run.assert_called_once_with(
            ["pkill", "-f", "/tmp/report.pdf"],
            stdout=external_app.subprocess.DEVNULL,
            stderr=external_app.subprocess.DEVNULL,
            check=False,
        )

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


if __name__ == "__main__":
    unittest.main()
