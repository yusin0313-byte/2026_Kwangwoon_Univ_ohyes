import os
from pathlib import Path
import tempfile
import types
import unittest
from unittest import mock

from src import policy_generation


class PolicyGenerationPublicationTests(unittest.TestCase):
    def test_begin_and_finish_publish_distinct_atomic_states(self):
        with tempfile.TemporaryDirectory() as directory:
            generation_file = Path(directory) / "generation"
            with mock.patch.dict(os.environ, {
                policy_generation.POLICY_GENERATION_FILE_ENV: str(generation_file)
            }), mock.patch.object(policy_generation.os, "name", "posix"):
                token = policy_generation.begin_policy_cache_update()
                self.assertEqual(
                    f"UPDATING:{token}\n", generation_file.read_text("ascii")
                )
                policy_generation.finish_policy_cache_update(token, committed=True)

            self.assertEqual(
                f"COMMITTED:{token}\n", generation_file.read_text("ascii")
            )

    def test_linux_writer_lock_is_released_when_commit_publication_fails(self):
        fake_fcntl = types.SimpleNamespace(
            LOCK_EX=1, LOCK_UN=2, flock=mock.Mock()
        )
        with mock.patch.object(policy_generation, "fcntl", fake_fcntl), \
                mock.patch.object(policy_generation.os, "open", return_value=42), \
                mock.patch.object(policy_generation.os, "close") as close, \
                mock.patch.object(
                    policy_generation, "publish_policy_generation",
                    side_effect=[None, OSError("commit failed")],
                ):
            token = policy_generation.begin_policy_cache_update()
            with self.assertRaises(OSError):
                policy_generation.finish_policy_cache_update(token, committed=True)

        self.assertEqual(
            [mock.call(42, fake_fcntl.LOCK_EX),
             mock.call(42, fake_fcntl.LOCK_UN)],
            fake_fcntl.flock.call_args_list,
        )
        close.assert_called_once_with(42)


if __name__ == "__main__":
    unittest.main()
