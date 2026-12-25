import os
import signal
import unittest

from desk import DeskTest


class Delivery(DeskTest):
    def setUp(self):
        super().setUp()
        self.piped = self.desk.root / "piped"

    def test_transcript_goes_to_the_clipboard_and_the_pipe(self):
        self.desk.configure(pipe_to=f"cat > {self.piped}")
        self.desk.speak(seconds=11)
        self.assert_exit(0, self.desk.run())

        self.assertIn("terrible news", self.piped.read_text())
        self.assertEqual(self.piped.read_text(), self.desk.clipboard)
        self.assertEqual(self.desk.notifications[-1], "piped and copied to clipboard.")

    def test_failing_pipe_keeps_the_copy(self):
        self.desk.configure(pipe_to="cat > /dev/null; exit 7")
        self.desk.speak(seconds=11)
        self.assert_exit(0, self.desk.run())

        self.assertIn("terrible news", self.desk.clipboard)
        self.assertEqual(self.desk.notifications[-1], "copied to clipboard (pipe failed).")

    def test_unreliable_transcript_is_copied_but_never_piped(self):
        self.desk.configure(pipe_to=f"cat > {self.piped}")
        self.desk.speak(seconds=11)
        self.desk.kill("rec.pid", signal.SIGKILL)
        self.assert_exit(0, self.desk.run())

        self.assertIn("terrible news", self.desk.clipboard)
        self.assertFalse(self.piped.exists())

    def test_settings_changed_while_recording_apply_to_the_next_one(self):
        self.desk.speak(seconds=11)
        self.assert_exit(0, self.desk.run("--pipe-to", f"cat > {self.piped}"))
        self.assert_exit(0, self.desk.run())

        self.assertIn("terrible news", self.desk.clipboard)
        self.assertFalse(self.piped.exists())

    def test_broken_clipboard_tool_keeps_the_transcript(self):
        (self.desk.root / "clipboard-broken").touch()
        self.desk.speak(seconds=11)
        self.assert_exit(os.EX_UNAVAILABLE, self.desk.run())

        self.assertIn("terrible news", (self.desk.latest / "transcript.txt").read_text())
        self.assertEqual(
            self.desk.notifications[-1], "the clipboard tool failed, the transcript wasn't copied"
        )

    def test_session_without_a_clipboard_keeps_the_transcript(self):
        self.desk.environment["XDG_SESSION_TYPE"] = "tty"
        self.desk.speak(seconds=11)
        self.assert_exit(os.EX_UNAVAILABLE, self.desk.run())

        self.assertIn("terrible news", (self.desk.latest / "transcript.txt").read_text())
        self.assertIn("[ClipboardUnavailable]", (self.desk.latest / "error.log").read_text())


if __name__ == "__main__":
    unittest.main()
