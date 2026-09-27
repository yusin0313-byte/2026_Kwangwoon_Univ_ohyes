#
# QA-LEVEL: L0
# QA-WHAT:  root 서명 capability, 관리자 세션, CSRF/Origin, 정책 API 인증 경계
# QA-NEEDS: python3 + requirements.txt
# QA-RUN:   make test-python
# QA-COVERS: F11 F12 F13 F14 F15 F16
import base64
import json
import os
from pathlib import Path
import sys
import tempfile
import types
import unittest
from unittest import mock

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey


class _FakePosixIpcExistentialError(Exception):
    pass


sys.modules.setdefault(
    "posix_ipc",
    types.SimpleNamespace(ExistentialError=_FakePosixIpcExistentialError),
)

REPO_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO_ROOT))
from src.backend import api_server  # noqa: E402


ALLOWED_ORIGIN = "http://127.0.0.1:5173"
_DEFAULT_TOKEN = object()


class AdminAuthenticationTests(unittest.TestCase):
    def setUp(self):
        self.key_directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.key_directory.cleanup)
        self.private_key = Ed25519PrivateKey.generate()
        self.public_key_path = Path(self.key_directory.name) / "public.pem"
        self.public_key_path.write_bytes(self.private_key.public_key().public_bytes(
            encoding=serialization.Encoding.PEM,
            format=serialization.PublicFormat.SubjectPublicKeyInfo,
        ))
        self.now = 2_000_000_000
        self.app = self._create_app()
        self.client = self.app.test_client()

    def _create_app(self, **overrides):
        config = {
            "TESTING": True,
            "CAAFS_POLICY_MANAGER_PUBLIC_KEY": str(self.public_key_path),
            "CAAFS_AUTH_PROCESS_UID": 4242,
            "CAAFS_AUTH_TIME_PROVIDER": lambda: self.now,
        }
        config.update(overrides)
        return api_server.create_app(config)

    def _token(self, private_key=None, **overrides):
        payload = {
            "jti": "jti-" + "a" * 44,
            "iat": self.now,
            "exp": self.now + 300,
            "aud": "caafs-policy-manager",
            "action": "open",
            "target_uid": 4242,
            "server_instance": self.app.extensions["caafs_admin_auth"].instance_id,
        }
        payload.update(overrides)
        payload_bytes = json.dumps(
            payload, sort_keys=True, separators=(",", ":")
        ).encode("utf-8")
        signing_key = private_key or self.private_key
        signature = signing_key.sign(payload_bytes)
        return ".".join((
            base64.urlsafe_b64encode(payload_bytes).rstrip(b"=").decode("ascii"),
            base64.urlsafe_b64encode(signature).rstrip(b"=").decode("ascii"),
        ))

    def _exchange(self, token=_DEFAULT_TOKEN, client=None, origin=ALLOWED_ORIGIN):
        submitted_token = self._token() if token is _DEFAULT_TOKEN else token
        return (client or self.client).post(
            "/api/auth/exchange",
            json={"token": submitted_token},
            headers={"Origin": origin},
        )

    def _authenticate(self, client=None, jti=None):
        token = self._token(jti=jti or ("jti-" + "b" * 44))
        response = self._exchange(token, client=client)
        self.assertEqual(200, response.status_code)
        return response.get_json()["csrf_token"]

    def test_unconfigured_manager_fails_closed(self):
        missing_app = self._create_app(
            CAAFS_POLICY_MANAGER_PUBLIC_KEY=str(Path(self.key_directory.name) / "missing.pem")
        )
        client = missing_app.test_client()
        status = client.get("/api/auth/status")
        protected = client.get("/api/files")
        exchange = client.post(
            "/api/auth/exchange",
            json={"token": self._token()},
            headers={"Origin": ALLOWED_ORIGIN},
        )
        self.assertFalse(status.get_json()["manager_configured"])
        self.assertEqual(401, protected.status_code)
        self.assertEqual(503, exchange.status_code)

    def test_policy_endpoints_require_authentication(self):
        requests = (
            self.client.get("/api/files"),
            self.client.get("/api/policies?path=/tmp"),
            self.client.post("/api/policy", json={}),
            self.client.delete("/api/policy", json={}),
        )
        for response in requests:
            self.assertEqual(401, response.status_code)
            self.assertEqual("admin_authentication_required", response.get_json()["error"])

    def test_context_remains_unauthenticated(self):
        with mock.patch.object(api_server, "get_current_context", return_value={"wifi": []}):
            response = self.client.get("/api/context")
        self.assertEqual(200, response.status_code)
        self.assertEqual([], response.get_json()["wifi"])

    def test_valid_token_exchange_creates_session(self):
        exchange = self._exchange()
        self.assertEqual(200, exchange.status_code)
        self.assertTrue(exchange.get_json()["csrf_token"])
        status = self.client.get("/api/auth/status").get_json()
        self.assertTrue(status["authenticated"])
        self.assertEqual(self.now + 1800, status["expires_at"])
        cookie = exchange.headers.get("Set-Cookie", "")
        self.assertIn("HttpOnly", cookie)
        self.assertIn("SameSite=Strict", cookie)
        self.assertIn("Path=/api", cookie)

    def test_expired_session_is_rejected(self):
        self._authenticate()
        self.now += 1801
        self.assertEqual(401, self.client.get("/api/files").status_code)

    def test_invalid_signature_is_rejected(self):
        response = self._exchange(self._token(private_key=Ed25519PrivateKey.generate()))
        self.assertEqual(401, response.status_code)
        self.assertEqual("invalid_signature", response.get_json()["error"])

    def test_malformed_tokens_are_rejected_without_exception(self):
        for token in (None, "", "abc", "a.b.c", "%%%.%%%"):
            with self.subTest(token=token):
                response = self._exchange(token)
                self.assertEqual(401, response.status_code)
                self.assertEqual("invalid_token", response.get_json()["error"])

    def test_expired_token_is_rejected(self):
        response = self._exchange(self._token(iat=self.now - 301, exp=self.now - 1))
        self.assertEqual("token_expired", response.get_json()["error"])

    def test_future_token_is_rejected(self):
        response = self._exchange(self._token(iat=self.now + 1, exp=self.now + 301))
        self.assertEqual("token_not_yet_valid", response.get_json()["error"])

    def test_wrong_audience_is_rejected(self):
        response = self._exchange(self._token(aud="another-service"))
        self.assertEqual("invalid_audience", response.get_json()["error"])

    def test_wrong_action_is_rejected(self):
        response = self._exchange(self._token(action="revoke", exp=self.now + 60))
        self.assertEqual("invalid_action", response.get_json()["error"])

    def test_wrong_target_uid_is_rejected(self):
        response = self._exchange(self._token(target_uid=9999))
        self.assertEqual("target_uid_mismatch", response.get_json()["error"])

    def test_token_longer_than_five_minutes_is_rejected(self):
        response = self._exchange(self._token(exp=self.now + 301))
        self.assertEqual("invalid_lifetime", response.get_json()["error"])

    def test_jti_cannot_be_reused(self):
        token = self._token()
        self.assertEqual(200, self._exchange(token).status_code)
        replay = self._exchange(token, client=self.app.test_client())
        self.assertEqual(401, replay.status_code)
        self.assertEqual("token_already_used", replay.get_json()["error"])

    def test_token_from_previous_server_instance_is_rejected(self):
        old_token = self._token(jti="jti-" + "z" * 44)
        restarted_app = self._create_app()
        response = restarted_app.test_client().post(
            "/api/auth/exchange",
            json={"token": old_token},
            headers={"Origin": ALLOWED_ORIGIN},
        )
        self.assertEqual(401, response.status_code)
        self.assertEqual("server_instance_mismatch", response.get_json()["error"])

    def test_authenticated_policy_crud_succeeds(self):
        csrf = self._authenticate()
        headers = {"Origin": ALLOWED_ORIGIN, "X-CSRF-Token": csrf}
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / "report.txt"
            target.touch()
            xattrs = {}

            def getxattr(path, _key):
                key = str(path)
                if key not in xattrs:
                    raise OSError(61, "No data available")
                return xattrs[key]

            def setxattr(path, _key, value, *_args):
                xattrs[str(path)] = value

            def removexattr(path, _key):
                xattrs.pop(str(path), None)

            payload = {
                "target_file": str(target),
                "policy_root": root,
                "rule_id": "admin_rule",
                "start": "X",
                "end": "X",
                "wifi": "X",
                "bt": "X",
                "action": "deny",
            }
            with mock.patch.dict(os.environ, {
                    api_server.FILE_BROWSER_ROOT_ENV: root,
                    api_server.POLICY_BACKING_ROOT_ENV: root,
                }), mock.patch.object(
                    api_server.os, "getxattr", side_effect=getxattr, create=True
                ), mock.patch.object(
                    api_server.os, "setxattr", side_effect=setxattr, create=True
                ), mock.patch.object(
                    api_server.os, "removexattr", side_effect=removexattr, create=True
                ), mock.patch.object(
                    api_server, "get_current_context", return_value={"error": "not running"}
                ):
                files = self.client.get("/api/files")
                created = self.client.post("/api/policy", json=payload, headers=headers)
                policies = self.client.get(f"/api/policies?path={root}")
                deleted = self.client.delete(
                    "/api/policy",
                    json={"target_file": str(target), "rule_id": "admin_rule"},
                    headers=headers,
                )
        self.assertEqual(200, files.status_code)
        self.assertEqual(200, created.status_code)
        self.assertEqual(200, policies.status_code)
        self.assertEqual("admin_rule", policies.get_json()["policies"][0]["rule_id"])
        self.assertEqual(200, deleted.status_code)

    def test_missing_and_wrong_csrf_are_rejected(self):
        csrf = self._authenticate()
        origin_only = {"Origin": ALLOWED_ORIGIN}
        missing = self.client.post("/api/policy", json={}, headers=origin_only)
        logout_missing = self.client.post("/api/auth/logout", json={}, headers=origin_only)
        wrong = self.client.delete(
            "/api/policy",
            json={},
            headers={"Origin": ALLOWED_ORIGIN, "X-CSRF-Token": csrf + "wrong"},
        )
        self.assertEqual(403, missing.status_code)
        self.assertEqual("csrf_validation_failed", missing.get_json()["error"])
        self.assertEqual(403, logout_missing.status_code)
        self.assertEqual(403, wrong.status_code)

    def test_logout_invalidates_session_and_cookie(self):
        csrf = self._authenticate()
        logout = self.client.post(
            "/api/auth/logout",
            json={},
            headers={"Origin": ALLOWED_ORIGIN, "X-CSRF-Token": csrf},
        )
        self.assertEqual(200, logout.status_code)
        self.assertEqual(401, self.client.get("/api/files").status_code)

    def test_revoke_invalidates_all_sessions(self):
        first = self.client
        second = self.app.test_client()
        self._authenticate(first, "jti-" + "c" * 44)
        self._authenticate(second, "jti-" + "d" * 44)
        revoke_token = self._token(
            jti="jti-" + "e" * 44,
            action="revoke",
            exp=self.now + 60,
        )
        response = self.app.test_client().post(
            "/api/auth/revoke", json={"token": revoke_token}
        )
        self.assertEqual(200, response.status_code)
        self.assertEqual(2, response.get_json()["revoked_sessions"])
        self.assertEqual(401, first.get("/api/files").status_code)
        self.assertEqual(401, second.get("/api/files").status_code)

    def test_disallowed_origin_is_rejected(self):
        csrf = self._authenticate()
        response = self.client.post(
            "/api/policy",
            json={},
            headers={"Origin": "http://evil.example", "X-CSRF-Token": csrf},
        )
        self.assertEqual(403, response.status_code)
        self.assertEqual("origin_not_allowed", response.get_json()["error"])


if __name__ == "__main__":
    unittest.main()
