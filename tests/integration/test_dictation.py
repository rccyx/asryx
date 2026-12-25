import difflib
import re
import unittest

from desk import SPEECH, DeskTest, wait_for


def words(text):
    return re.findall(r"\w+", text.casefold().replace("'s", " is"))


def lost_and_invented(spoken, heard):
    lost = invented = 0
    for _, i, j, k, m in difflib.SequenceMatcher(None, spoken, heard, autojunk=False).get_opcodes():
        lost += max(0, (j - i) - (m - k))
        invented += max(0, (m - k) - (j - i))
    return lost, invented


class Dictation(DeskTest):
    def test_long_speech_is_copied_without_lost_or_invented_words(self):
        self.desk.speak()
        self.assert_exit(0, self.desk.run())

        spoken = words(SPEECH.with_suffix(".txt").read_text())
        lost, invented = lost_and_invented(spoken, words(self.desk.clipboard))
        self.assertLessEqual(lost, len(spoken) * 0.03, self.desk.clipboard)
        self.assertLessEqual(invented, len(spoken) * 0.03, self.desk.clipboard)

    def test_last_words_before_the_stop_are_kept(self):
        self.desk.speak()
        self.assert_exit(0, self.desk.run())

        self.assertEqual(words(self.desk.clipboard)[-4:], ["service", "to", "all", "humanity"])

    def test_text_is_ready_before_the_recording_stops(self):
        self.desk.speak()

        transcript = self.desk.active / "transcript.txt"
        wait_for(lambda: transcript.exists() and "Columbia" in transcript.read_text(), "early text")
        self.assertEqual(self.desk.status(), "recording")
        self.assertIsNone(self.desk.clipboard)

    def test_finished_recording_is_kept_as_latest(self):
        self.desk.speak(seconds=11)
        self.assert_exit(0, self.desk.run())

        self.assertEqual(self.desk.status(), "idle")
        self.assertFalse(self.desk.active.exists())
        self.assertEqual((self.desk.latest / "transcript.txt").read_text().strip(), self.desk.clipboard)
        self.assertEqual(self.desk.notifications, ["recording...", "transcription copied to clipboard."])


if __name__ == "__main__":
    unittest.main()
