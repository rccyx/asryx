import os
import signal
import unittest

from desk import DeskTest, wait_for

UNRELIABLE = "copied to clipboard, unreliable audio"


class Interruption(DeskTest):
    def test_killed_recorder_still_delivers_what_it_heard(self):
        self.desk.speak()
        self.desk.kill("rec.pid", signal.SIGKILL)
        self.assert_exit(0, self.desk.run())

        self.assertIn("The Columbia", self.desk.clipboard)
        self.assertIn("great risk", self.desk.clipboard)
        self.assertTrue(self.desk.notifications[-1].startswith(UNRELIABLE))
        self.assertIn("Recovered available PCM", (self.desk.latest / "error.log").read_text())

    def test_killed_recorder_is_announced_while_recording(self):
        self.desk.speak(seconds=11)
        self.desk.kill("rec.pid", signal.SIGKILL)

        warning = "recording interrupted (press hotkey to finish)"
        wait_for(lambda: warning in self.desk.notifications, "the interruption popup")
        self.assertEqual(self.desk.status(), "recording")

    def test_killed_worker_still_delivers_the_whole_recording(self):
        self.desk.speak()
        self.desk.kill("stream.pid", signal.SIGKILL)
        self.assert_exit(0, self.desk.run())

        self.assertIn("terrible news", self.desk.clipboard)
        self.assertIn("humanity", self.desk.clipboard)
        self.assertTrue(self.desk.notifications[-1].startswith(UNRELIABLE))
        self.assertIn("[RollingFailed]", (self.desk.latest / "error.log").read_text())

    def test_missing_recorder_pid_file_still_stops_the_recorder(self):
        self.desk.speak(seconds=11)
        recorder = self.desk.pid("rec.pid")
        (self.desk.active / "rec.pid").unlink()
        self.assert_exit(0, self.desk.run())

        self.assertIn("terrible news", self.desk.clipboard)
        with self.assertRaises(ProcessLookupError):
            os.kill(recorder, 0)


if __name__ == "__main__":
    unittest.main()
