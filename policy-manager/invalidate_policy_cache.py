#!/usr/bin/env python3
"""Publish an explicit CAAFS policy-cache invalidation token.

Run this immediately after changing user.cafs.policy directly in the backing
directory.  The web API performs the same protocol automatically.
"""

import argparse
import os
import tempfile
import time


DEFAULT_GENERATION_FILE = "/tmp/caafs-policy-generation"


def publish(path):
    target = os.path.abspath(os.path.expanduser(path))
    directory = os.path.dirname(target) or "."
    fd, temporary_path = tempfile.mkstemp(prefix=".caafs-policy-generation-",
                                          dir=directory)
    try:
        token = f"COMMITTED:manual-{time.time_ns()}-{os.getpid()}\n".encode("ascii")
        with os.fdopen(fd, "wb") as generation_file:
            generation_file.write(token)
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


def main():
    parser = argparse.ArgumentParser(
        description="Invalidate the bounded CAAFS inherited-policy cache."
    )
    parser.add_argument(
        "--generation-file",
        default=os.environ.get("CAAFS_POLICY_GENERATION_FILE",
                               DEFAULT_GENERATION_FILE),
        help="must match the daemon/API CAAFS_POLICY_GENERATION_FILE value",
    )
    args = parser.parse_args()
    publish(args.generation_file)
    print(f"CAAFS policy cache invalidated via {args.generation_file}")


if __name__ == "__main__":
    main()
