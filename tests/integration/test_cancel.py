import unittest

from desk import DeskTest, wait_for


class Cancel(DeskTest):
    def assert_discarded(self):
        self.assertEqual(self.desk.notifications[-1], "cancelled")
        self.assertEqual(self.desk.status(), "idle")
        self.assertFalse(self.desk.active.exists())
        self.assertFalse(self.desk.latest.exists())

    def test_cancel_while_idle_is_silent(self):
        self.assert_exit(0, self.desk.run("cancel"))

        self.assertEqual(self.desk.notifications, [])

    def test_cancel_while_recording_discards_the_recording(self):
        self.desk.speak(seconds=11)
        self.assert_exit(0, self.desk.run("cancel"))

        self.assert_discarded()
        self.assertIsNone(self.desk.clipboard)

    def test_cancel_while_transcribing_copies_nothing(self):
        self.desk.speak()
        finishing = self.desk.start_in_background()
        wait_for(lambda: self.desk.status() == "transcribing", "transcription to start")
        self.assert_exit(0, self.desk.run("cancel"))

        self.assertEqual(finishing.wait(timeout=30), 0)
        self.assert_discarded()
        self.assertIsNone(self.desk.clipboard)

    def test_cancel_during_the_copy_never_reaches_the_pipe(self):
        piped = self.desk.root / "piped"
        self.desk.configure(pipe_to=f"cat > {piped}")
        (self.desk.root / "clipboard-hangs").touch()
        self.desk.speak(seconds=11)
        finishing = self.desk.start_in_background()
        wait_for((self.desk.root / "clipboard-open").exists, "the copy to start")
        self.assert_exit(0, self.desk.run("cancel"))

        self.assertEqual(finishing.wait(timeout=30), 0)
        self.assert_discarded()
        self.assertFalse(piped.exists())


if __name__ == "__main__":
    unittest.main()
