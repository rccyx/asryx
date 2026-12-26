import os
import signal
import time
import unittest

from desk import DeskTest

DAY = 24 * 60 * 60


class Sessions(DeskTest):
    def archive(self, name, days_old):
        session = self.desk.sessions / name
        session.mkdir(parents=True)
        (session / "recording.wav").write_bytes(b"old audio")
        finished = time.time() - days_old * DAY
        os.utime(session, (finished, finished))
        return session

    def test_recording_from_before_a_reboot_is_archived(self):
        self.desk.speak(seconds=11)
        for process in ("rec.pid", "stream.pid"):
            self.desk.kill(process, signal.SIGKILL)
        (self.desk.active / "boot").write_text("previous-boot")
        interrupted = (self.desk.active / "recording.wav").read_bytes()

        self.assertEqual(self.desk.status(), "idle")
        self.desk.speak(seconds=2)

        others = [kept for kept in self.desk.sessions.iterdir() if kept.is_dir() and kept != self.desk.active]
        self.assertEqual([(kept / "recording.wav").read_bytes() for kept in others], [interrupted])

    def test_only_archives_past_ten_days_are_deleted(self):
        expired = self.archive("2025-01-01_01-02-03", days_old=11)
        recent = self.archive("2025-01-02_01-02-03", days_old=9)
        unrelated = self.archive("keep", days_old=11)

        self.desk.speak(seconds=2)

        self.assertFalse(expired.exists())
        self.assertTrue(recent.exists())
        self.assertTrue(unrelated.exists())

    def test_unusable_lock_is_reported(self):
        (self.desk.sessions / "lock").mkdir(parents=True)

        self.assert_exit(os.EX_IOERR, self.desk.run())
        self.assertEqual(self.desk.notifications, ["couldn't take the session lock"])


if __name__ == "__main__":
    unittest.main()
