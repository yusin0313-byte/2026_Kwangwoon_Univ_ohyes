"""Shared policy-cache generation publication for first-party xattr writers."""

import os
import tempfile
import threading
import time

try:
    import fcntl
except ImportError:  # Windows unit tests do not enforce Linux FUSE locking.
    fcntl = None


POLICY_GENERATION_FILE_ENV = "CAAFS_POLICY_GENERATION_FILE"
DEFAULT_POLICY_GENERATION_FILE = "/tmp/caafs-policy-generation"
_active_update_locks = {}
_active_update_locks_guard = threading.Lock()


def get_policy_generation_file():
    return os.path.abspath(os.path.expanduser(os.environ.get(
        POLICY_GENERATION_FILE_ENV, DEFAULT_POLICY_GENERATION_FILE
    )))


def publish_policy_generation(state, token):
    """Atomically publish one phase of a policy-xattr update."""
    if os.name == "nt":
        return

    target = get_policy_generation_file()
    directory = os.path.dirname(target) or "."
    fd, temporary_path = tempfile.mkstemp(
        prefix=".caafs-policy-generation-", dir=directory
    )
    try:
        payload = f"{state}:{token}\n".encode("ascii")
        with os.fdopen(fd, "wb") as generation_file:
            generation_file.write(payload)
            generation_file.flush()
            os.fsync(generation_file.fileno())
        os.chmod(temporary_path, 0o644)
        os.replace(temporary_path, target)
    except Exception:
        try:
            os.unlink(temporary_path)
        except OSError:
            pass
        raise


def begin_policy_cache_update():
    token = f"{time.time_ns()}-{os.getpid()}-{threading.get_ident()}"
    lock_fd = None
    if fcntl is not None:
        lock_path = f"{get_policy_generation_file()}.lock"
        lock_fd = os.open(lock_path, os.O_CREAT | os.O_RDWR, 0o644)
        try:
            fcntl.flock(lock_fd, fcntl.LOCK_EX)
        except Exception:
            os.close(lock_fd)
            raise
    try:
        publish_policy_generation("UPDATING", token)
    except Exception:
        if lock_fd is not None:
            fcntl.flock(lock_fd, fcntl.LOCK_UN)
            os.close(lock_fd)
        raise
    if lock_fd is not None:
        with _active_update_locks_guard:
            _active_update_locks[token] = lock_fd
    return token


def finish_policy_cache_update(token, committed):
    try:
        publish_policy_generation("COMMITTED" if committed else "ABORTED", token)
    finally:
        with _active_update_locks_guard:
            lock_fd = _active_update_locks.pop(token, None)
        if lock_fd is not None:
            fcntl.flock(lock_fd, fcntl.LOCK_UN)
            os.close(lock_fd)
