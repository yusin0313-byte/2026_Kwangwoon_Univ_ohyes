import importlib.util
from pathlib import Path
import sys
import types
import unittest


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
            "action": "auto_run",
            "auto_close": True,
        }

        policy = api_server.format_policy_string(payload)

        self.assertEqual(
            "rule-1|9|18|wifi|bt|process|auto_run|true",
            policy,
        )
        self.assertTrue(api_server.parse_policy_string(policy)["auto_close"])

    def test_seven_field_policy_remains_compatible(self):
        parsed = api_server.parse_policy_string(
            "rule-1|X|X|wifi|bt|process|deny"
        )

        self.assertEqual("deny", parsed["action"])
        self.assertFalse(parsed["auto_close"])

    def test_non_auto_run_does_not_serialize_auto_close(self):
        payload = {
            "rule_id": "rule-1",
            "start": "X",
            "end": "X",
            "wifi": "wifi",
            "bt": "bt",
            "process": "process",
            "action": "deny",
            "auto_close": True,
        }

        self.assertEqual(
            "rule-1|X|X|wifi|bt|process|deny",
            api_server.format_policy_string(payload),
        )


if __name__ == "__main__":
    unittest.main()
