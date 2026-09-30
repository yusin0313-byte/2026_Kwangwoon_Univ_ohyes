"""CAAFS 정책 설정기의 root 승인 토큰과 서버 측 세션 관리.

개인키는 이 프로세스가 읽지 않는다. 이 모듈은 root가 설치한 공개키로 capability를
검증하고, 일회용 JTI와 관리자 세션을 메모리에만 보관한다.
"""

import base64
import binascii
import hmac
import json
import os
import secrets
import threading
import time
from dataclasses import dataclass
from functools import wraps

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.backends import default_backend
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey
from flask import g, jsonify, request


AUDIENCE = "caafs-policy-manager"
DEFAULT_PUBLIC_KEY_PATH = "/etc/caafs/policy-manager-public.pem"
SESSION_COOKIE_NAME = "caafs_admin_session"
OPEN_TOKEN_MAX_LIFETIME_SECONDS = 5 * 60
REVOKE_TOKEN_MAX_LIFETIME_SECONDS = 60
SESSION_LIFETIME_SECONDS = 30 * 60
MAX_TOKEN_LENGTH = 8192
ALLOWED_ORIGINS = {
    "http://127.0.0.1:5173",
    "http://localhost:5173",
}


class AuthError(ValueError):
    """외부에 내부 예외를 노출하지 않는 인증 실패."""

    def __init__(self, error, message, status=401):
        super().__init__(message)
        self.error = error
        self.message = message
        self.status = status


@dataclass
class AdminSession:
    csrf_token: str
    expires_at: int


def _urlsafe_b64decode(value):
    if not isinstance(value, str) or not value:
        raise AuthError("invalid_token", "관리자 승인 토큰 형식이 올바르지 않습니다.")
    try:
        padding = "=" * (-len(value) % 4)
        return base64.b64decode(value + padding, altchars=b"-_", validate=True)
    except (ValueError, binascii.Error) as exc:
        raise AuthError("invalid_token", "관리자 승인 토큰 형식이 올바르지 않습니다.") from exc


def current_process_uid(config):
    """Windows 테스트에서는 설정으로 UID를 주입하고 Linux에서는 실제 EUID를 쓴다."""
    configured_uid = config.get("CAAFS_AUTH_PROCESS_UID")
    if configured_uid is not None:
        return int(configured_uid)
    if hasattr(os, "geteuid"):
        return os.geteuid()
    # 실제 배포 대상은 Linux다. Windows에서는 테스트가 명시적으로 UID를 주입한다.
    return int(os.environ.get("CAAFS_AUTH_PROCESS_UID", "0"))


class AdminAuthManager:
    """서명 검증, replay 차단, 세션 수명 관리를 하나의 잠금으로 직렬화한다."""

    def __init__(self, config):
        self.config = config
        self._lock = threading.RLock()
        self._sessions = {}
        self._used_jtis = {}
        # 재시작하면 값이 바뀌어 이전 프로세스용 미교환 토큰도 즉시 무효가 된다.
        self.instance_id = secrets.token_urlsafe(32)

    @property
    def public_key_path(self):
        return self.config.get("CAAFS_POLICY_MANAGER_PUBLIC_KEY", DEFAULT_PUBLIC_KEY_PATH)

    @property
    def allowed_origins(self):
        configured = self.config.get("CAAFS_ADMIN_ALLOWED_ORIGINS")
        if configured:
            if isinstance(configured, str):
                return {item.strip() for item in configured.split(",") if item.strip()}
            return set(configured)
        return set(ALLOWED_ORIGINS)

    def _now(self):
        clock = self.config.get("CAAFS_AUTH_TIME_PROVIDER", time.time)
        return int(clock())

    def _cleanup_locked(self, now):
        self._sessions = {
            session_id: session
            for session_id, session in self._sessions.items()
            if session.expires_at > now
        }
        self._used_jtis = {
            jti: expires_at
            for jti, expires_at in self._used_jtis.items()
            if expires_at > now
        }

    def _load_public_key(self):
        try:
            with open(self.public_key_path, "rb") as key_file:
                # Ubuntu 배포판의 구버전 cryptography는 backend 인자가 필수다.
                # 최신 버전에서도 허용되므로 두 실행 환경을 함께 지원한다.
                key = serialization.load_pem_public_key(
                    key_file.read(), backend=default_backend()
                )
        except (OSError, ValueError, TypeError) as exc:
            raise AuthError(
                "manager_not_configured",
                "정책 설정기 공개키가 설치되지 않았습니다.",
                status=503,
            ) from exc
        if not isinstance(key, Ed25519PublicKey):
            raise AuthError(
                "manager_not_configured",
                "정책 설정기 공개키 형식이 올바르지 않습니다.",
                status=503,
            )
        return key

    def manager_configured(self):
        try:
            self._load_public_key()
            return True
        except AuthError:
            return False

    def cleanup(self):
        """요청 주기에 맞춰 만료 세션과 소비 완료 JTI를 정리한다."""
        now = self._now()
        with self._lock:
            self._cleanup_locked(now)

    def _verify_capability(self, token, expected_action, max_lifetime):
        if not isinstance(token, str) or len(token) > MAX_TOKEN_LENGTH:
            raise AuthError("invalid_token", "관리자 승인 토큰 형식이 올바르지 않습니다.")
        parts = token.split(".")
        if len(parts) != 2:
            raise AuthError("invalid_token", "관리자 승인 토큰 형식이 올바르지 않습니다.")

        payload_bytes = _urlsafe_b64decode(parts[0])
        signature = _urlsafe_b64decode(parts[1])
        try:
            self._load_public_key().verify(signature, payload_bytes)
        except InvalidSignature as exc:
            raise AuthError("invalid_signature", "관리자 승인 토큰 서명이 올바르지 않습니다.") from exc

        try:
            payload = json.loads(payload_bytes.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            raise AuthError("invalid_token", "관리자 승인 토큰 payload가 올바르지 않습니다.") from exc
        if not isinstance(payload, dict):
            raise AuthError("invalid_token", "관리자 승인 토큰 payload가 올바르지 않습니다.")

        jti = payload.get("jti")
        iat = payload.get("iat")
        exp = payload.get("exp")
        target_uid = payload.get("target_uid")
        if not isinstance(jti, str) or not 32 <= len(jti) <= 256:
            raise AuthError("invalid_token", "관리자 승인 토큰 ID가 올바르지 않습니다.")
        if any(isinstance(value, bool) or not isinstance(value, int) for value in (iat, exp, target_uid)):
            raise AuthError("invalid_token", "관리자 승인 토큰 시각 또는 UID가 올바르지 않습니다.")
        if payload.get("aud") != AUDIENCE:
            raise AuthError("invalid_audience", "관리자 승인 토큰 대상이 올바르지 않습니다.")
        if payload.get("action") != expected_action:
            raise AuthError("invalid_action", "관리자 승인 토큰 동작이 올바르지 않습니다.")
        server_instance = payload.get("server_instance")
        if not isinstance(server_instance, str) or not hmac.compare_digest(
                server_instance, self.instance_id):
            raise AuthError(
                "server_instance_mismatch",
                "다른 Flask 실행 인스턴스용 관리자 승인 토큰입니다.",
            )
        if exp <= iat or exp - iat > max_lifetime:
            raise AuthError("invalid_lifetime", "관리자 승인 토큰 유효시간이 허용 범위를 벗어났습니다.")

        now = self._now()
        if iat > now:
            raise AuthError("token_not_yet_valid", "관리자 승인 토큰의 발급 시각이 미래입니다.")
        if exp <= now:
            raise AuthError("token_expired", "관리자 승인 토큰이 만료되었습니다.")
        if target_uid != current_process_uid(self.config):
            raise AuthError("target_uid_mismatch", "이 Flask 프로세스용 관리자 승인 토큰이 아닙니다.")
        return payload, now

    def exchange(self, token):
        payload, now = self._verify_capability(
            token, "open", OPEN_TOKEN_MAX_LIFETIME_SECONDS
        )
        with self._lock:
            self._cleanup_locked(now)
            if payload["jti"] in self._used_jtis:
                raise AuthError("token_already_used", "이미 사용된 관리자 승인 토큰입니다.")

            # JTI 소비와 세션 발급은 같은 임계구역에서 처리해 동시 replay를 막는다.
            self._used_jtis[payload["jti"]] = payload["exp"]
            session_id = secrets.token_urlsafe(48)
            csrf_token = secrets.token_urlsafe(48)
            expires_at = now + int(
                self.config.get("CAAFS_ADMIN_SESSION_SECONDS", SESSION_LIFETIME_SECONDS)
            )
            self._sessions[session_id] = AdminSession(csrf_token, expires_at)
            return session_id, csrf_token, expires_at

    def get_session(self, session_id, touch=False):
        if not session_id:
            return None
        now = self._now()
        with self._lock:
            self._cleanup_locked(now)
            session = self._sessions.get(session_id)
            if session is None:
                return None
            if touch:
                session.expires_at = now + int(
                    self.config.get("CAAFS_ADMIN_SESSION_SECONDS", SESSION_LIFETIME_SECONDS)
                )
            return session

    def touch_session(self, session_id):
        """검증을 모두 통과한 정상 활동만 sliding expiration에 반영한다."""
        return self.get_session(session_id, touch=True)

    def active_session_count(self):
        now = self._now()
        with self._lock:
            self._cleanup_locked(now)
            return len(self._sessions)

    def logout(self, session_id):
        with self._lock:
            self._sessions.pop(session_id, None)

    def revoke_all(self, token):
        payload, now = self._verify_capability(
            token, "revoke", REVOKE_TOKEN_MAX_LIFETIME_SECONDS
        )
        with self._lock:
            self._cleanup_locked(now)
            if payload["jti"] in self._used_jtis:
                raise AuthError("token_already_used", "이미 사용된 revoke 명령입니다.")
            self._used_jtis[payload["jti"]] = payload["exp"]
            revoked_count = len(self._sessions)
            self._sessions.clear()
            return revoked_count

    def require_allowed_origin(self):
        origin = request.headers.get("Origin", "")
        if origin not in self.allowed_origins:
            raise AuthError(
                "origin_not_allowed",
                "허용되지 않은 Origin입니다.",
                status=403,
            )

    def require_csrf(self, session):
        supplied = request.headers.get("X-CSRF-Token", "")
        if not supplied or not hmac.compare_digest(supplied, session.csrf_token):
            raise AuthError(
                "csrf_validation_failed",
                "CSRF 토큰이 없거나 올바르지 않습니다.",
                status=403,
            )


def auth_error_response(error):
    return jsonify({"error": error.error, "message": error.message}), error.status


def admin_required(auth_manager, require_csrf=False, require_origin=False):
    """정책 라우트가 같은 인증·CSRF 검사를 공유하도록 하는 데코레이터."""

    def decorator(view):
        @wraps(view)
        def wrapped(*args, **kwargs):
            session_id = request.cookies.get(SESSION_COOKIE_NAME)
            session = auth_manager.get_session(session_id, touch=False)
            if session is None:
                return jsonify({
                    "error": "admin_authentication_required",
                    "message": "정책 설정기는 관리자 승인 후 사용할 수 있습니다.",
                }), 401
            try:
                if require_origin:
                    auth_manager.require_allowed_origin()
                if require_csrf:
                    auth_manager.require_csrf(session)
            except AuthError as error:
                return auth_error_response(error)
            session = auth_manager.touch_session(session_id)
            if session is None:
                return jsonify({
                    "error": "admin_authentication_required",
                    "message": "정책 설정기는 관리자 승인 후 사용할 수 있습니다.",
                }), 401
            g.caafs_admin_session_id = session_id
            g.caafs_admin_session = session
            return view(*args, **kwargs)

        return wrapped

    return decorator
