"""A throwaway home and desktop that runs the real asryx binary with the real models."""

import os
import shutil
import signal
import subprocess
import tempfile
import time
import unittest
import wave
from pathlib import Path

HERE = Path(__file__).resolve().parent
BINARY = Path(os.environ["ASRYX_BINARY"]).resolve()
INSTALLED = Path.home() / ".local/share/osyx/asryx"
MODEL = "ggml-base.en.bin"
VAD = "ggml-silero-v6.2.0.bin"
SPEECH = HERE / "speech/columbia.wav"
RATE = 16000
TIMEOUT = 120


def wait_for(happened, what):
    deadline = time.monotonic() + TIMEOUT
    while not happened():
        if time.monotonic() > deadline:
            raise AssertionError(f"timed out waiting for {what}")
        time.sleep(0.02)


class Desk:
    def __init__(self):
        self.root = Path(tempfile.mkdtemp(prefix="asryx-desk-"))
        self.home = self.root / "home"
        self.sessions = self.home / ".local/state/osyx/asryx/sessions"
        self.active = self.sessions / "active"
        self.latest = self.sessions / "latest"
        self.config = self.home / ".config/osyx/asryx/config.conf"
        self.models = self.home / ".local/share/osyx/asryx/models"
        self.environment = os.environ | {
            "HOME": str(self.home),
            "PATH": f"{HERE / 'desktop'}:{os.environ['PATH']}",
            "XDG_SESSION_TYPE": "wayland",
            "ASRYX_TEST_DESK": str(self.root),
        }
        self.models.mkdir(parents=True)
        for model in (MODEL, VAD):
            (self.models / model).symlink_to(INSTALLED / "models" / model)
        (self.models.parent / "deps").symlink_to(INSTALLED / "deps")
        self.configure()

    def configure(self, **settings):
        lines = {"model": "base.en", "language": "en", "pipe_to": ""} | settings
        self.config.parent.mkdir(parents=True, exist_ok=True)
        self.config.write_text("".join(f"{key}={value}\n" for key, value in lines.items()))

    def close(self):
        self.run("cancel")
        for name in ("rec.pid", "stream.pid"):
            self.kill(name, signal.SIGKILL, missing_ok=True)
        shutil.rmtree(self.root)

    def run(self, *arguments):
        return subprocess.run(
            [BINARY, *arguments], env=self.environment, capture_output=True, text=True, timeout=TIMEOUT
        )

    def start_in_background(self, *arguments):
        return subprocess.Popen(
            [BINARY, *arguments],
            env=self.environment,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )

    def status(self):
        return self.run("status").stdout.strip()

    def speak(self, seconds=None):
        """Starts a recording and waits until the microphone has heard the speech."""
        with wave.open(str(SPEECH)) as speech:
            frames = speech.readframes(int(seconds * RATE) if seconds else speech.getnframes())
        return self.play(frames)

    def play(self, frames):
        with wave.open(str(self.root / "microphone.wav"), "wb") as microphone:
            microphone.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
            microphone.writeframes(frames)
        (self.root / "spoken").unlink(missing_ok=True)
        started = self.run()
        if started.returncode:
            raise AssertionError(started.stderr)
        wait_for((self.root / "spoken").exists, "the microphone to finish")

    def pid(self, name):
        return int((self.active / name).read_text().split()[0])

    def kill(self, name, signal_number, missing_ok=False):
        try:
            os.kill(self.pid(name), signal_number)
        except (FileNotFoundError, ProcessLookupError):
            if not missing_ok:
                raise

    @property
    def clipboard(self):
        copied = self.root / "clipboard"
        return copied.read_text() if copied.exists() else None

    @property
    def notifications(self):
        shown = self.root / "notifications"
        return shown.read_text().splitlines() if shown.exists() else []


class DeskTest(unittest.TestCase):
    def setUp(self):
        self.desk = Desk()
        self.addCleanup(self.desk.close)

    def assert_exit(self, code, finished):
        self.assertEqual(finished.returncode, code, finished.stderr)
