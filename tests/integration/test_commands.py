import os
import unittest

from desk import VAD, DeskTest


class Commands(DeskTest):
    def test_invalid_arguments_are_refused_without_recording(self):
        for arguments in (
            ["--output", "clipboard"],
            ["--model"],
            ["--pipe-to", ""],
            ["--prompt", ""],
            ["--model", "install", "not-a-model"],
            ["--language", "jrnfejfef"],
        ):
            with self.subTest(arguments=arguments):
                self.assert_exit(os.EX_USAGE, self.desk.run(*arguments))
                self.assertFalse(self.desk.active.exists())

    def test_clearing_the_pipe_keeps_the_prompt(self):
        self.assert_exit(0, self.desk.run("--pipe-to", "tee -a ~/notes.txt"))
        self.assert_exit(0, self.desk.run("--prompt", "Atlas, Kubernetes, PostgreSQL"))
        self.assert_exit(0, self.desk.run("--no-pipe"))

        saved = self.desk.config.read_text().splitlines()
        self.assertIn("pipe_to=", saved)
        self.assertIn("prompt=Atlas, Kubernetes, PostgreSQL", saved)

    def test_prompt_past_the_token_limit_is_not_saved(self):
        self.assert_exit(os.EX_USAGE, self.desk.run("--prompt", "Kubernetes " * 300))

        self.assertNotIn("Kubernetes", self.desk.config.read_text())

    def test_missing_speech_detector_refuses_to_record(self):
        (self.desk.models / VAD).unlink()

        self.assert_exit(os.EX_UNAVAILABLE, self.desk.run())
        self.assertEqual(self.desk.status(), "idle")

    def test_quantized_model_transcribes_speech(self):
        self.assert_exit(0, self.desk.run("--model", "quantize", "base.en", "q5_0"))
        self.assert_exit(0, self.desk.run("--model", "use", "base.en-q5_0"))
        self.desk.speak(seconds=11)
        self.assert_exit(0, self.desk.run())

        self.assertIn("terrible news", self.desk.clipboard)


if __name__ == "__main__":
    unittest.main()
