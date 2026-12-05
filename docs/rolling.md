# Rolling transcription

Recording sessions use rolling transcription by default. The CLI and hotkeys
are unchanged.

```sh
asryx         # start recording and background transcription
asryx status  # recording
asryx         # stop, drain the remaining audio and copy the transcript
asryx cancel  # discard the session
```

## Session lifecycle

The recorder writes mono 16 kHz PCM16 to the session WAV. The transcription
worker starts alongside it, initializes the selected Whisper and Silero VAD
models once, then follows the growing file by byte offset. The file is the
queue: audio can accumulate while a window is being decoded, without retaining
the entire recording as floating-point samples in the process.

The worker examines recent speech activity after the window reaches 20 seconds,
then rechecks every two seconds. A window seals after at least 750 ms of
trailing silence, or at a hard limit of 30 seconds. Continuous speech retains five seconds of PCM for the next window;
verified silence permits a shorter overlap. Silence-only windows do not run
Whisper. Exact digital silence also bypasses Silero; nonzero samples are still
inspected, without introducing a quiet-audio threshold.

If recording stops before any window seals, use the original single-buffer
Whisper path with default Silero VAD settings and no overlap processing.
Silence does not invoke Whisper. For rolling windows, the decoder uses the
regular Whisper quality settings, original PCM timestamps and the existing
suspicious-output retry heuristic. VAD is external to these decodes so that
removing silence does not distort the overlap timeline. The permissive retry
requires at least one second of VAD-detected speech, as in the original path.

The processor commits words outside the shared audio, then reconciles the
remaining words with the next decode. It matches normalized words by both
sequence and absolute sample time, retaining unmatched words with distinct
acoustic intervals. Conflicting shared intervals trigger one bounded local
re-decode with audio on either side. Unresolved disagreements retain the
recording for review rather than silently discarding the evidence.

The first window receives the configured prompt. Subsequent windows also
receive the original Whisper token IDs from stable text, within the existing
224-token prompt budget. Pending overlap words are
not included in the context. A suspicious result is retried without accumulated
conversation context.

When stopping, the runtime first asks the recorder to stop. The worker waits
for the finalized-WAV marker, drains all remaining PCM, resolves the last
overlap, then publishes the complete transcript. A window containing only
already-decoded overlap does not run inference again. Clipboard and optional
pipe delivery happen once, after the worker finishes.

Recorder PID visibility is not an end-of-stream signal. If capture becomes
unavailable, the worker keeps its decoded prefix and waits for the stop
hotkey. The session remains open until it is stopped or cancelled. Stop
drains available audio even if the recorder has already exited. If a crashed
recorder left stale WAV lengths, the worker recovers complete PCM samples
from its current offset, without reopening inference over the decoded prefix.
An interrupted recording cannot recover samples the recorder never wrote.
Before reporting normal completion, the worker checks its absolute PCM cursor
against the finalized WAV reader. Speech-positive windows with no recovered
words (including short utterances) and suspicious results surviving the
existing retry retain the original audio. A clean silence-only recording
reports `no output` and removes the active session without touching the
clipboard. Empty output with a recovery warning retains the recording.

## Latency

The maximum inference window is 30 seconds of audio, including up to five
seconds of overlap. The audio buffer is bounded independently of the total
session duration. Committed text is appended to disk and released from memory at each seal.
The WAV and transcript grow linearly on disk; the entire text is read once
for delivery. At 16 kHz mono PCM16, the WAV uses about 115 MB per hour.

The final wait is bounded by unread audio, queued inference, and the remaining
window. A CPU or GPU must process windows at least as quickly as new audio
arrives to keep the queue small. A slower model can accumulate backlog; a
30-second inference window is not a guarantee of 30-second wall-clock latency.
No second full-recording decode is started when rolling transcription fails.
The Whisper audio context remains at its model default even for short tails
and boundary replays. Shortening the encoder context is experimental and can
change recognized words; it is not enabled. The worker reuses its PCM read
buffer and precomputes normalized overlap words before alignment.

## Diagnostics

While recording:

```sh
session="$HOME/.local/state/asryx/sessions/active"
tail -f "$session/stream.err"
# Read the stable transcript before stopping:
cat "$session/transcript.txt"
```

The rolling log reports the wall time of each primary and retry inference,
average Whisper encode/decode/prompt/batch/sample times per run, and cumulative
VAD time since the previous decode. These component averages are not totals;
use wall time for end-to-end latency.

Successful delivery (clipboard and configured pipe target) and explicit
cancellation, as well as clean no-output sessions, delete the active directory.
On failure, recovery warning or interruption, the session is retained as a directory named
`YYYY-MM-DD_HH-MM-SS` (with a suffix if necessary) under
`~/.local/state/asryx/sessions/`, including the original `recording.wav`,
any committed `transcript.txt`, and diagnostics. The next recording archives
an abandoned active directory from a previous boot and deletes retained
sessions older than 10 days. No cleanup timer or daemon is required.
Each committed prefix and the corresponding audio are synced before
continuing. A crash can still lose samples the recorder never wrote; a
crashed recorder's original WAV may need its length fields repaired.

## Testing

The unit suite exercises continuous three-hour simulated sessions, repeated
words, shifted timestamps, silence, short tails, error propagation, stop and
cancel behavior, and final WAV integrity.

To run the real inference and growing-WAV tests using an installed model:

```sh
bash tests/rolling-wav.sh /path/to/asryx /path/to/speech.wav
bash tests/rolling-live.sh /path/to/asryx /path/to/speech.wav
ASRYX_TEST_MODE=pid-gap bash tests/rolling-live.sh /path/to/asryx /path/to/speech.wav
ASRYX_TEST_MODE=recorder-exit bash tests/rolling-live.sh /path/to/asryx /path/to/speech.wav
ASRYX_TEST_MODE=recorder-crash bash tests/rolling-live.sh /path/to/asryx /path/to/speech.wav
```

The live test needs speech longer than 30 seconds in a mono 16 kHz PCM16 WAV.
It isolates the runtime and clipboard, verifies decoding before stop, holds
back 200 ms until capture shutdown, and compares live delivery with the same
rolling pipeline reading the finalized file. Use CPU inference for a
deterministic comparison.

These tests establish audio coverage and incremental behavior. Recognition
accuracy still depends on the selected model, language, audio quality and
timestamp reliability. Compare rolling and offline WER on representative
multi-hour recordings before asserting equal accuracy for every model.
