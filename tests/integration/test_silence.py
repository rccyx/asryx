import random
import struct
import unittest

from desk import RATE, DeskTest


def pcm(samples):
    return struct.pack(f"<{len(samples)}h", *samples)


class Silence(DeskTest):
    def assert_nothing_is_copied(self, frames):
        self.desk.play(frames)
        self.assert_exit(0, self.desk.run())
        self.assertIsNone(self.desk.clipboard)
        self.assertEqual(self.desk.notifications[-1], "no output")

    def test_stop_right_after_start_copies_nothing(self):
        self.assert_nothing_is_copied(b"")

    def test_long_silence_copies_nothing(self):
        self.assert_nothing_is_copied(pcm([0] * 40 * RATE))

    def test_microphone_hiss_copies_nothing(self):
        noise = random.Random(256)
        self.assert_nothing_is_copied(pcm([noise.randint(-160, 160) for _ in range(RATE // 2)]))

    def test_key_click_copies_nothing(self):
        samples = [0] * RATE
        samples[300:310] = [10000, -7200, 5900, -4500, 2800, -1800, 800, -400, 100, 0]
        self.assert_nothing_is_copied(pcm(samples))


if __name__ == "__main__":
    unittest.main()
