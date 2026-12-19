# asryx

<p align="center">
  <a href="./assets/demo.gif">
    <img src="./assets/demo.gif" alt="asryx demo" width="100%">
  </a>
</p>

## Overview

Ultra-lightweight C++ speech recognition program, offline and native for Linux. 

This is a [CLI](#cli) that's also a stateless toggle (you can [keybind](#keybind) to Hyprland, Sway, i3, GNOME, KDE, etc).

Runs local transcription against [GGML Whisper](https://github.com/ggml-org/whisper.cpp), linked in [process](/src/engine/transcription/whisper/api.cpp).

And no, this is not another Whisper wrapper.

I built a custom [rolling transcription architecture](#architecture) around Whisper and [Silero VAD](https://github.com/snakers4/silero-vad) so it runs close to streaming on a plain laptop (~1s regardless of how long I speak on my rig). 

Plus it's super fast, crash proof, hallucination resistant. But more on this later.

Daemonless. There is no ASR server, permanent background daemon, hosted API, cloud, Python/PyTorch abstractions, pip, cargo, npm, Docker, GUIs, dashboards, subscriptions, telemetry, etc.

Nothing but bare metal and open weights.

Runs on the CPU by default (AVX2/AVX-512 on supported hardware). 

[GPU](docs/gpu.md) is also supported (opt in). CUDA and Vulkan.

Built assuming you're a totally normal human being running a normal laptop, not a degen sitting on a rack of liquid cooled fanned out RTXs priced like a square foot in Manhattan, and don't want to stream your voice 24/7 to "allow us to improve the model for everyone".

My current laptop is some mid range i7 with 32 GB RAM and integrated Intel graphics.

I personally only use ultrabooks, so I rent cloud VMs for heavy compute. 

Speaking of compute.

The final ELF binary is ~2.56 MB.

Not 2 Gigs of Torch, 600MB of electron or 70MB of Rust crates/bindings. Here's my issue with [bloat](#my-issues-with-the-ecosystem).

Works out of the box, no setup needed: just one command [install](#installation), you compile the program on your own machine (native to your architecture).

And more importantly easily [removed](#uninstallation), also one command, everything is wiped clean as if it never was installed.

This is just pure C++ (albeit C++23) and standard Linux [tools](#dependencies).

The transcription runs against locally downloaded [GGML models](https://huggingface.co/ggml-org) (supports [99 languages](https://github.com/openai/whisper#available-models-and-languages)). The weights load into memory at the start of the recording to supply inference (and offload when done), while `asryx` owns the entire native runtime.

Daemonless as in, when you're not in a recording or transcription session, the process doesn't exist in memory. No need for background Docker, listeners, daemons, HTTP ports, etc.

You press a key once, say you hit `Alt + W` (or whatever [keybind](#keybind) you set the toggle to), it launches, tells Linux to record audio, starts a background transcription worker, and the controller exits.

You get a native Linux notification, it says "recording...".

You can walk around and talk (no need to press and hold anything) as long as you want. The worker transcribes what you have already said while you continue talking and retries on suspicious output in the background. 

The transcription is made to be **extremely reliable.** 

You can spend 20 minutes in a complete zen flow state, talking through an idea you might never be able to articulate again. The last thing you want when you hit the keybind is some "Sorry, something went wrong" or "Hey, Hey, Hey"/"Thank you for watching" hallucinated message.

Twenty minutes of pure unadulterated alpha gone to dust.

The program writes the original audio to disk as you speak and progressively saves the transcription alongside it. If inference fails, the recorder crashes, clipboard delivery fails, pkill, shutdown, etc, the captured audio and any committed text are retained locally for recovery (for 10 days).

Plus it runs offline, so an interrupted internet connection can't affect the recording.

I built this around the assumption that what you're saying might be irreplaceable. **An inference failure should never cost the recording.**


> [!NOTE]
> Reliability and accuracy are two different things though:
>
> This is Whisper running locally. There are no LLMs rewriting your transcript afterward, no cloud APIs, and no GPU clusters cleaning up output behind the scenes.
>
> There are two kinds of Whisper failures:
> - **Hallucinations:** outputting "Hey, Hey, Hey", "Thank you for watching", or dropping a lone comma after 20 seconds of talking. The rolling worker checks for these in the background and retries them from the raw audio.
> - **Misheard words:** the model weights simply picking the wrong word. No runtime can fix that. If you want higher raw accuracy, step up to a stronger model like `large-v3-turbo` (or a quantized build of it). More on this later.

Done rambling?

Hit `Alt + W` again, it launches, stops recording, finishes the remaining audio using the local [Whisper](https://github.com/openai/whisper) model (you choose/download through the CLI) and [VAD](https://developers.openai.com/api/docs/guides/realtime-vad) model, copies the entire text, notifies you, or pipes to another command, archives the session, and kills itself again (back to 0 MB RAM).

Optional [advanced options](#advanced) exists (GPU acceleration, quantization, build tuning). 

## Architecture 

<img width="1600" height="964" alt="image" src="https://github.com/user-attachments/assets/54bbd46b-8ac2-4723-b7b0-b092fee94ce0" />

<br/>

<details>
<summary><strong>Read the mechanism of why and how everything works</strong></summary>

<br/>

I wanted to build the best possible solution for Linux users who rely on keybinds all day and demand hyper-efficiency.

There's no macOS or Windows support, no GUIs, and no permanently running asryx process. Claude doesn't tell me what to do either, so this will not be bloated with hypothetical features.

It simply follows a strict bare metal philosophy to make everything intuitively fast.

When I use a machine, I just want to get straight to the point. Everything on my desktop comes through notifications, like getting a heads-up when my battery runs low for example. I switch between workspaces super fast and wanted a speech recognition tool that fit that exact workflow.

"If I'm curt with you it's because time is a factor. I think fast, I talk fast, and I need you guys to act fast if you wanna get out of this. So, pretty please... with sugar on top. Build asryx"

I couldn't find anything like it anywhere (read [comparison](#comparisons)).

Also, I don't want to reinvent the wheel.

Installing a massive 3rd party audio library just to capture sound makes no sense. Why would I need extra libs or 3rd party bindings just to show notifications if standard tooling supports it?

People usually choose a tool and force a solution onto it. Take Rust, for example. You need to record audio, so you embed library like cpal or rodio. You need to copy text, so you embed a cross-platform clipboard manager. You need desktop alerts, so you embed a notification framework and try to make it cross-platform anyway, because why not? Claude said "The weakest part is.../the setup is more deliberate than it looks" so I guess I'll merge this one real quick.

Basically this program relies on delegation. Linux already has world class tools running natively, so why not use them?

If you're running a physical daily Linux machine, those native tools are already installed and working.

The reason this is written in C++ is because whisper.cpp integrates exceptionally well. No need for binds, plus it runs fast. I removed some compilation bloat to keep the footprint lightweight though.

But even if the backend changes, the CLI and overall user experience stay identical.

Basically, the way this works is:

The program acts as an orchestrator over standard Linux tools. You delegate tasks out to standard utilities and avoid embedding redundant features into a massive binary.

The controller starts when you invoke it, performs one operation, and exits.

```bash
asryx
```

On the first press, it starts the recorder and a separate instance of the same binary running as the transcription worker, then exits.

Meaning, while you're talking, the native recorder (`pw-record` or `arecord`) keeps writing audio, and asryx processes what has already been recorded. The WAV file is effectively the queue between the two processes. If a Whisper inference takes a few seconds, the recorder continues writing during that time.

On the second press, the controller stops the recorder and tells the worker that the WAV is finished. The worker processes the remaining audio, writes the final transcript to disk and exits. The controller then delivers the result and cleans the session.

## Runtime and locking

What happens if you spam the global key 55 times? Nothing.

You won't create multiple recorders, run multiple transcriptions, or mutate the same session simultaneously.

Reliability.

Also, a dead process can't leave the application permanently stuck in a bad state.

Every active transcription session is under:

```text
~/.local/state/osyx/asryx/sessions/active
```

The runtime uses an exclusive, nonblocking Linux `flock` on:

```text
~/.local/state/osyx/asryx/sessions/lock
```

Why?

Because I don't want two invocations trying to control the same recording. Only one controller can hold the lock at a time. If another invocation arrives while the lock is held, it exits without touching the session.

The kernel releases the lock when the descriptor is closed, including when its owner dies. The file can remain on disk without being locked.

The controller also records the PID, kernel process start time, and boot ID for both the recorder and the worker. A PID on its own can be reused by Linux, so it isn't enough to identify the original process.

## Runtime files (Session files)

A session may contain:

| File | Purpose |
| ---- | ------- |
| `boot` | Identifies the boot during which the session started. |
| `state` | Records whether the session is recording or transcribing. |
| `rec.pid` | Identifies the active PipeWire or ALSA recorder. |
| `recording.wav` | Contains the original captured audio. |
| `rec.err` | Captures errors written by the recorder. |
| `stream.pid` | Identifies the worker and recorder. |
| `stream.err` | Records model settings, VAD intervals, exact audio ranges, raw hypotheses, word timing, confidence, repairs and failures. |
| `rec.stop` | Records the signal that stopped the recorder. |
| `chunk-N.txt` | Stores the latest window with speech intervals and recognized words. |
| `transcript.txt` | Contains the current transcript. Earlier passages can change during recovery. |
| `coverage.tsv` | Lists processed sample ranges and the state of the window that advanced each range. |
| `unresolved.tsv` | Lists outstanding issues by start sample, exclusive end sample, reason, window ID and attempts. |
| `stream.stopping` | The controller is stopping capture. |
| `stream.finish` | The recorder has stopped; the worker can make its final reads. |
| `stream.done` | The worker finished writing the transcript. |
| `stream.failed` | The worker encountered a transcription failure. |
| `stream.warning` | The session needs to be retained for review. |
| `stream.interrupted` | The recorder exited before the stop invocation. |
| `cancel` | Requests that active inference abort. |
| `error.log` | Preserves the actual failure when something goes wrong. |

Asryx archives rolling sessions in timestamped directories, including successful sessions. Explicit cancellation discards the session. The audio and logs can contain everything you said, including text that never reached the clipboard.

When a transcript looks wrong, check `unresolved.tsv` and find the matching `job=` in `stream.err`. Divide sample positions by 16,000 to get seconds. For example, samples 208000 through 336000 correspond to 13 through 21 seconds. Compare the raw hypothesis, the repair decision and `transcript.txt` with that part of `recording.wav`. A complete `coverage.tsv` only establishes which audio the worker processed.

## Recording and transcription

The first invocation validates the configuration and checks that the selected models are installed, archives any abandoned session, saves a session configuration snapshot, and starts a native recorder. The worker and delivery use that snapshot.

PipeWire is preferred. ALSA is the fallback.

The recorder writes a normal 16 kHz mono PCM WAV file to:

```text
recording.wav
```

Its process identity goes into `rec.pid`, its errors go into `rec.err`, and the session flips to a `recording` state.

The controller also starts the transcription worker, releases the lock, and exits. The worker loads two local AI models as needed and keeps them in memory for the session:

- **Silero VAD (Voice Activity Detection):** A lightweight model that listens for actual human speech versus dead air or background noise. It tracks speech intervals while the worker reads the WAV.
- **Whisper:** The speech-to-text model.

The WAV is read and parsed directly (have a look at this tiny audio package [`src/engine/audio`](/src/engine/audio/)).

It avoids external dynamic multimedia libraries like FFmpeg, PortAudio, SDL2, etc so it stays lean.

RIFF/WAVE validation, chunk traversal, PCM16 decoding, and sample conversion are implemented directly in standard C++.

If you run `ldd` against the binary, you'll see that there's just the normal system runtime and basically nothing else:

```bash
$ ldd build/release/asryx
    linux-vdso.so.1
    libm.so.6
    libstdc++.so.6
    libgcc_s.so.1
    libc.so.6
    ld-linux-x86-64.so.2
```

No FFmpeg tree. No missing `libwhatever.so.47` whatsoever when you move to another machine.

The worker follows the growing WAV by byte offset. It reads only complete samples and keeps the original timing of the audio. It also accounts for the fact that the recorder may not have written the final WAV length yet.

If you talk for 45 minutes, the older versions used to load 45 minutes of PCM into the inference buffer, now it processes windows as they become available.

Whisper has a 30 second audio context. It's not really "streaming", but we can do pseudo-streaming. Can call it rolling.

If we simply cut a recording into 30-second chunks, transcribe each chunk and append the text, we'd risk cutting words in half and losing parts of sentences at the boundaries.

The worker decodes 25 seconds at a time and advances by 20 seconds. Each pair of windows shares five seconds of audio. The last window includes any remaining samples, even if only one new sample arrived.

```text
Window 1    0 .. 25 s
Window 2   20 .. 45 s
Window 3   40 .. 65 s
```

Each nonzero window goes through [whisper.cpp](https://github.com/ggml-org/whisper.cpp) using GGML for inference. Whisper converts the PCM into a log-mel spectrogram, runs it through the audio encoder and decodes the text with token timestamps. Internal Whisper VAD filtering is disabled, and each primary pass uses the configured prompt without carrying decoder context from the previous window.

The worker maps word positions back to the original WAV. It matches the suffix of one window against the prefix of the next within their shared audio, removes duplicate words and preserves repetitions spoken at different times. Ambiguous cuts are replayed with surrounding context.

A checkpoint of the current transcript is available while you speak. The transcript is assembled from the individual windows and their reconciled overlaps. An earlier window can still be repaired after later ones have finished.

### Inference backend 

One inference backend is selected when the binary is compiled:

```text
CPU
CUDA
Vulkan
```

The CPU build chooses a bounded thread count based on the machine instead of consuming every logical core it can find. GPU builds use the selected GPU backend with a smaller CPU helper pool.

When you hit the keybind again, the controller finds the live recorder PID and stops it. It begins with `SIGINT` so the recorder can finish and close the WAV correctly. If the recorder refuses to exit, it escalates through `SIGTERM` and finally `SIGKILL`.

Once capture has stopped, the controller publishes `stream.finish`. The worker drains the remaining audio, reconciles the last overlap, checks that the processed sample count matches the WAV reader, finishes recovery and publishes the finished transcript. If the remaining window consists entirely of audio it already processed, it doesn't run inference again.

### Validation and recovery

Silero processes new samples in order and maps detected speech to the original WAV timeline. A window containing only zero samples skips Whisper. Every nonzero window goes through Whisper, including windows where Silero detects no speech. If VAD fails, the affected interval is marked as uncertain. The worker checks for missing passages, empty or punctuation-only results, sparse text, repeated patterns and windows that only repeat the previous overlap.

The same worker uses spare time between primary passes to read suspect intervals from the WAV. A small wording difference in an otherwise matching overlap can be settled immediately. For ambiguous cuts, the worker looks for a single replay that connects both sides without dropping words between matching phrases.

For suspected missing speech or hallucinations, the worker tries up to five local decodes. Each pass reads the original WAV and includes surrounding audio when available, within Whisper's 30-second limit.

| Attempt | Surrounding audio per side | Decoding |
| --- | --- | --- |
| 1 | 2 seconds | Configured prompt, greedy decoding, relaxed silence threshold |
| 2 | 4 seconds | Deterministic greedy decoding without a prompt |
| 3 | 3 seconds | Beam search without a prompt |
| 4 | 1 second | Beam search without a prompt, relaxed silence threshold |
| 5 | 6 seconds | Deterministic greedy decoding without a prompt, relaxed silence threshold |

Only readings that pass the speech checks enter the comparison. Boundary repairs can finish as soon as a replay connects both windows. Other local repairs require at least three valid candidates. The worker compares normalized words in the target interval using word edit distance. It picks the reading closest to its two nearest neighbours once each differs by at most a third of the longer word sequence. The chosen passage keeps its original wording. The session log records the raw readings, rejection reasons and selection.

Stopping drains the WAV and finishes pending attempts. If at least one second of suspected missing speech remains across intervals, or inference itself failed and is still unresolved, the worker runs Whisper on the full recording with the loaded model. Internal VAD filtering stays disabled. The full-recording result is used to repair the unresolved intervals in the existing transcript. This fallback can take substantially longer and uses memory proportional to the recording length.

Unresolved intervals stay in `unresolved.tsv` and trigger a session warning. Any non-whitespace transcript is copied to the clipboard, including warned results and text recovered before worker failure. Warned transcripts never run through `pipe_to`. The original WAV, transcript and diagnostics remain in the timestamped session directory. The notification names that directory, for example `copied to clipboard (check 2026-12-15_19-24-38).`

## Clipboard and piping

The clipboard is always handled first:

```text
wl-copy
```

for Wayland, with:

```text
xclip -selection clipboard
```

as the X11 fallback.

The transcript is sent through the clipboard process's standard input.

If clipboard delivery succeeds and no custom command is configured, the rolling session is archived.

When `pipe_to` is configured, the transcript is then passed to the configured command through standard input:

The configured command is executed by the shell, while the text moves separately through stdin. Clipboard execution is bounded to 10 seconds; cancellation stops pending delivery and terminates the active clipboard or pipe process. Commands that have already acted cannot be undone.

This makes the clipboard the safety path.

If the custom command fails, the transcript has already been copied. The program writes the failure to the log, notifies you, and retains the recording and transcript.

## Failure handling

[The worker](/src/runtime/stream/worker.cpp) uses ryx to distinguish an operation failure from a decode that ran successfully but left speech unresolved. For example, `WhisperFullFailed` records Whisper’s status alongside the model and decoding mode. The preceding `decode` line gives the job and the exact WAV range.

If the recorder disappears while you're speaking, the worker keeps the prefix it has already decoded. It doesn't assume that the recording has finished and discard the session. So hit the keybind to finish processing the audio that's actually available. If the recorder crashed without updating its WAV header, the worker can recover complete samples from its current byte offset.

If the rolling worker fails, stopping attempts batch recovery from the WAV. Existing text survives a failed batch attempt. Differing readings may be retained together to avoid dropping content. A failed session with no text leaves the clipboard unchanged.

```text
~/.local/state/osyx/asryx/sessions/
├── lock
└── YYYY-MM-DD_HH-MM-SS/
    ├── recording.wav
    ├── transcript.txt
    ├── error.log
    ├── rec.err
    ├── stream.err
    └── ...
```

A new recording archives a session left behind by a previous boot and removes retained sessions older than 10 days. There's no timer or background service doing cleanup.

The worker syncs each window and its corresponding audio before moving on. A recorder that wasn't capturing audio can't recover samples it never wrote, but an inference failure shouldn't cost me the recording I actually made.

During a recording you can inspect the current transcript:

```bash
cat ~/.local/state/osyx/asryx/sessions/active/transcript.txt
```

Or follow the actual inference timings:

```bash
tail -f ~/.local/state/osyx/asryx/sessions/active/stream.err
```

</details>


## My issues with the ecosystem

<details>
<summary>The Unix philosophy is nonexistent</summary>

Especially for Linux, what happened to "do one thing and do it well"?

Almost every tool I see is trying to support every workflow, OS, inference engine, deployment topology, cloud provider, hypothetical user requirement, trying to max out the most theoretical market imaginable, serving everyone, yet no one.

This program is made by a [Linux power user](https://github.com/rccyx/osyx) for Linux power users.

</details>

<details>
<summary>I don't trust black box tools</summary>

Things I can't audit or fully understand the workings of.

I'm not fond of supply chain attacks either.

I prefer to compile it on my own machine if possible, but before this I need to read the code, if it's not readable, I'm not using it.

Also, I ask:

- How do I remove this later? What if I don't like it? 
- What does it actually do to my machine? Can I trace the calls it makes in code? What's it doing? Can I parse the code logic? 
- Is it badly architected and going to blow up randomly? 
- Does removal just mean `cargo uninstall <BINARY>` while orphan directories are scattered deep inside `~/.cache`, `~/.config`, or `/tmp`? 

And many more questions.

So, the codebase is written in a way that's easily parseable (reads like pseudocode + no 3k LOC files doing 50 different things).

</details>

<details>
<summary>I don't want to deal with Python venv hell or run containers, or slop</summary>

Nor do I want a CLI with 70 flags to memorize, a new "best" model dropping every other week from the 8th provider, or a README that requires me to weigh options for "hybrid CTC/DTC decoders, 0.6B vs 1B parameter counts, EOU detection, RNN..." I have no time for this.

All I want is to press a key, talk for 15 minutes straight walking around, and have my transcription magically copied to my clipboard as fast and accurately as humanly possible, and most importantly, never lose my recording.

Maybe I'll paste it later, or [pipe](https://man7.org/linux/man-pages/man2/pipe.2.html) it to another program.

I don't want to read, configure, tweak anything. I just want to run one command, and it just works.

It also had to be as light as possible. Speaking of which:

</details>

## Footprint & Performance

The final compiled CPU binary is ~2.56 MB.

That footprint contains a neural network tensor matrix multiplication logic, execution logic, the application runtime, process management, a custom WAV parser, and more.

AI model weights are separate.

A speech recognition program that's smaller than a single 12MP iPhone JPEG photo is basically unheard of in the [ecosystem](#comparisons). (`whisper-cli` itself is 2.6 MB and nowhere near this UX)

The footprint grows only when a phase actually needs it.

<details>
<summary><b>Here's how</b></summary>

<br>


Starting from idle, when you hit the toggle, it checks its configuration and runtime state, validates the local model files, launches the recorder and the transcription worker, writes their process identities and state, notifies you, and exits.

While you're speaking, the model is loaded in the transcription worker, which processes the audio while the recorder keeps capturing it. 

The primary audio buffer holds up to 25 seconds (1.60 MB of floating-point PCM), including the overlap. Localized replays use up to 30 seconds (1.92 MB). The window results and speech intervals accumulate as you speak. Only the full-recording recovery fallback loads the entire recording into the inference buffer. The original PCM16 audio takes roughly 115 MB per hour on disk, and the committed transcript accumulates on disk as well.

When you hit the toggle again, the recorder stops and the worker finishes the remaining audio.

Earlier, I spoke for 26 minutes straight using `small.en` on the CPU. Flow state, no interruptions.

It took exactly 3 seconds after stopping to copy everything to the clipboard.

With [Vulkan](docs/gpu.md) on a mid-range Intel notebook with no dedicated GPU (heats up on heavy compute and can't run games), stop latency drops is (~1 second max) even after talking for 3 minutes straight.

When transcription finishes, the transcript is copied, the model context is released, the rolling session is archived, and the process exits.

The footprint returns to zero.

`asryx status` starts, checks the runtime, prints the result, and exits in 1.1ms (on average across 1,000 runs.)

It prints either "recording", "transcribing" or "idle". "Recording" includes the background inference that is running while you speak.

Why even mention it? What's this for? 

This output can be used for status surfaces such as Waybar or Polybar, [control centers](https://github.com/rccyx/osyx), or even high frequency tmux/shell loops every few milliseconds without impacting system load or CPU thermals.

The control plane here is still in the same low millisecond world as classic native Linux utilities:

```
/usr/bin/true           0.22ms  (Bare-metal process spawn floor)
/usr/bin/ls -d .        0.42ms  (Standard C coreutils VFS traversal)
asryx status            1.10ms  (Native C++ state & lockfile resolution)
```

Running just docker ps or even hello in python is 7x at least:

```
docker ps               7.50ms  (Daemon IPC & socket serialization)
python3 -c "hello"       8.90ms  (VM runtime initialization)
```

Is this apples to oranges? Yes. 

</details>

But my point is when it comes to full apps, Python, Node, JVM, and Chromium runtime apps are quite heavy and bloated.

### Comparisons

To give you an illustration:



<details>
<summary><b>Electron-based voice apps (500MB of bloat)</b></summary>

<br>


Go anywhere between ~200 MB and ~600 MB of pure unadulterated bloat, take seconds to boot up (on a good day), and since most are GUIs, good luck moving the cursor to the red circle to click the button.

</details>



<details>
<summary><b>Rust and Go STT CLIs/daemons</b></summary>

<br>



Start at about 10 MB and go up to 40 MB. Voxtype for example is 12MB. 

But size doesn't matter, my issue is bloat and unsophistication.

These are usually bloated, they have to bind or rely on heavy deps, and mostly, or realistically, chosen because LLMs know Rust better than C++ with the alibi of "memory safety and cargo ecosystem", which means more supply chain attacks. `arrayref` got hit in August 2026.

When I look at these codebases, I'm flabbergasted. The software does everything for everyone (LLM feature creep fatigue) which means it does nothing for no one.

I open a file and see a single 2.5k line file with CLI dispatching, config loading, 200 lines of manual flag overrides (copy-pasted), daemon PID management, inline DSP resampling, notifications wired straight to a status bar's JSON format (hardcoded), an update checker, first launch macOS setup, and more.

That's all I need to know. Not even Gemini 3 Pro has enough context to understand what's going on here, let alone me. 

</details>


<details>
<summary><b>Python (venv/conda, Torch, ML hell)</b></summary>

<br>
Aside from env hell, and aside from README hell, and all the hurdles you have to go through to set it up, it takes seconds just to run `import pytorch` and initialize it into memory before touching an audio file or doing anything. By the time Python loads, `asryx` has probably finished processing a 5s sentence (cold).

Also, Python `faster-whisper` and similar setups pull anywhere from 150 MB to 4 GB+ of PyTorch, CTranslate2 bindings, NumPy, and CUDA runtimes before they're even ready to run.

</details>

<details>
<summary><b>Background servers (systemd, docker, HTTP, loaded RAM)</b></summary>

<br>


Most of these AI and transcription setups make you run a background server (API daemon, systemd, Docker containers etc), that sits there permanently eating 500 MB to 2 GB of idle RAM just waiting for audio. That, in case you actually finished the grueling setup first.

</details>


<details>
<summary><b>SaaS</b></summary>

<br>


"Sorry, something went wrong".

"Updates to our Privacy Policy."

</details>


## Installation

Clone the repository

```bash
git clone https://github.com/rccyx/asryx && cd asryx
```

Compile and install

```bash
bash ./package/install
```

That's it.

> [!TIP]
> If you've changed your mind, see the [uninstaller](#uninstallation).

CPU inference works out of the box on x86_64 and ARM64.

> [!NOTE]
> `main` is branch protected and force pushes are disabled. Anything merged into `main` builds and installs. If you want a versioned snapshot instead (outlining features and everything), see [releases](https://github.com/rccyx/asryx/releases).

<details>
<summary><strong>What the installer does</strong></summary>

<br/>

The installer validates the user environment, checks required tools, clones the pinned native inference source, builds the binary locally, installs the executable, writes the default config, installs the VAD model, installs the default transcription model, selects it, and prints a PATH note when `~/.local/bin` is unavailable from the current shell.

Installed paths:

```text
~
├── .config/
│   └── osyx/asryx/config.conf <-- config file
└── .local/
    ├── bin/
    │   └── asryx <-- binary
    └── share/
        └── osyx/asryx/ <-- all assets
            ├── deps/
            │   └── whisper.cpp/
            └── models/
                ├── ggml-base.en.bin  <-- Whisper model
                ├── ggml-silero-v6.2.0.bin  <-- VAD model
                └── ...    <-- More models here

```

Default transcription model:

```text
base.en
```

Default VAD model:

```text
ggml-silero-v6.2.0.bin
```

Model downloads pull from [Hugging Face](https://huggingface.co/ggerganov/whisper.cpp).

</details>

## Advanced

None of this is required. 

You can just run `./package/install`, set a [keybind](#keybind), and forget this exists for a year. 

But just in case:

* **GPU Acceleration (Vulkan / CUDA):** See [GPU Setup](/docs/gpu.md). Requires your own drivers, toolkits, and dev headers installed on your host. Comes with a size tradeoff.
* **Model Quantization:** See [Quantization](/docs/quantization.md). Smaller, faster local model weights at the cost of minimal precision.
* **Build-Time Tuning:** See [Optimizations](/docs/optimizations.md). Enables OpenMP, ccache, and mold for faster compilation and tighter loop scheduling on multi-core CPUs.

## Dependencies

If you hear sound, see notifications, and have installed a non-TTY distro, you have everything you need already, but check in case you spawned in a bare metal box:

- **Build Tools:** `git`, `curl`, `cmake`, `ninja-build`, either `clang++` or `g++`
- **Audio Recording:** `pipewire` (for `pw-record`) **or** `alsa-utils` (for `arecord`)
- **Clipboard:** `wl-clipboard` (Wayland) **or** `xclip` (X11)
- **Desktop Notifications:** `libnotify-bin` (for `notify-send`)

> [!IMPORTANT]
> The build requires a **C++23** capable compiler and CMake >= 3.25. On old distros, install either Clang 19+ or GCC 14+ before running `./package/install`.

> [!NOTE]
> C++23 support is universal at this point. Ubuntu 26, Arch, Fedora, NixOS, or Debian Trixie (which is the current stable) automatically ship with compilers that work out of the box.

### Checks

Just to make sure, check the audio stack:

```bash
which pw-record || which arecord
```

PipeWire systems have `pw-record`, ALSA systems have `arecord`. If you have neither, install `pipewire` or `alsa-utils` through your package manager.

For the clipboard, it depends on your session. Hyprland and Sway are Wayland compositors, so they need `wl-clipboard`. i3 uses X11, so it needs `xclip`.

If you're not sure which session you're on, just run:

```bash
echo "$XDG_SESSION_TYPE"
```

For notifications, it uses `notify-send` (from `libnotify` / `libnotify-bin`), which is just a lightweight client binary that sends a standard D-Bus message. Most distros already ship with it.

Check for the standard Freedesktop notification dispatcher:

```bash
which notify-send
```

Install it if it doesn't exist.

> [!IMPORTANT]
> Full environments (GNOME, KDE) handle this natively. Tiling window managers like Hyprland require an active daemon like dunst, mako, or swaync for you to see notifications on your desktop. Here's my mako [configuration](https://github.com/rccyx/osyx/blob/main/home/flavors/templates/mako.conf.j2) used in the demo.

## Keybind

The binary takes no arguments to toggle, so bind it to a key in the active compositor or desktop environment.

I personally use `Alt + W`, so the config for each DE/WM becomes:

Hyprland:

```ini
bind = ALT, W, exec, asryx
```

Or Lua [config](https://github.com/rccyx/osyx/blob/main/home/.config/hypr/_keybinds.lua#L41) for `v0.55+`:

```lua
exec("ALT + W", variables.home .. "/.local/bin/asryx")
```

Sway / i3:

```ini
bindsym $mod+w exec asryx
```

GNOME:

```text
Settings > Keyboard > Custom Shortcuts
command: asryx
```

KDE Plasma:

```text
System Settings > Shortcuts > Custom Shortcuts
command: asryx
```

> [!WARNING]
> You need to have a clipboard manager for long recordings in case you copy something else by mistake after the transcription is emitted.

## CLI

The first invocation starts capture. You talk for as long as you want.

```bash
asryx
```

The next invocation stops capture, finishes the remaining transcription, copies the whole transcript, notifies the session, and cleans the active session.

```bash
asryx
```

Here is the full CLI surface area:

```text
asryx                        # Toggle recording and rolling transcription
asryx status                 # outputs "idle" or "recording" or "transcribing"
asryx --pipe-to '<COMMAND>'  # Set post copy pipe command
asryx --no-pipe              # Clear post copy pipe command
asryx --language <auto|CODE> # Set language
asryx --prompt '<TEXT>'      # Set Whisper prompt
asryx --no-prompt            # Clear Whisper prompt
asryx --model list           # List supported models
asryx --model install <MODEL># Download model
asryx --model quantize <MODEL> <QTYPE> # Make a smaller local copy
asryx --model use <MODEL>    # Switch model
asryx --model uninstall <MODEL># Remove model
asryx cancel                 # Made a mistake? Cancel active recording or transcription
```

List supported models:

```bash
asryx --model list
```

Install a model:

```bash
asryx --model install small.en
```

Select a model:

```bash
asryx --model use small.en
```

Quantization:

```bash
asryx --model install large-v3-turbo
asryx --model quantize large-v3-turbo q5_0
asryx --model use large-v3-turbo-q5_0
```

Remove a model:

```bash
asryx --model uninstall small.en
```

Set transcription language:

```bash
asryx --language auto
asryx --language en
asryx --language de
```

Set a [Whisper prompt](https://developers.openai.com/cookbook/examples/whisper_prompting_guide) for uncommon or domain-specific words:

```bash
asryx --prompt 'Project Atlas, Kubernetes, PostgreSQL, OAuth'
# or something like
asryx --prompt "We build low-level systems using C++23, io_uring, PostgreSQL, and gRPC."
```

Prompts over 224 tokens are rejected.

Clear the prompt:

```bash
asryx --no-prompt
```

Set the post copy pipe hook:

```bash
asryx --pipe-to 'tee -a ~/transcripts.txt'
```

`asryx --pipe-to '<COMMAND>'` simply updates `pipe_to` in `~/.config/osyx/asryx/config.conf` and exits. You can also do it manually.

`--pipe-to` is just a shell command string, so it can be a script path, a binary, or any command expression the shell can run.

> [!IMPORTANT]
> It doesn't verify that the command exists, resolves on `PATH`, or is executable. The command string can point at a shell script, binary, or any command expression. That's your responsibility to verify.

Clear the post copy pipe hook:

```bash
asryx --no-pipe
```

This clears `pipe_to` in `~/.config/osyx/asryx/config.conf` and exits.

Clipboard output is the default and always happens first. A completed clipboard-only transcription sends this notification:

```text
transcription copied to clipboard.
```

`pipe_to` configures an optional post copy hook:

```text
pipe_to=tee -a /tmp/transcripts.txt
```

When `pipe_to` is non-empty, bare `asryx` copies the transcript to the system clipboard first, then pipes the same text into `pipe_to` through stdin. The pipe path sends this notification:

```text
piped and copied to clipboard.
```

> [!NOTE]
> If your custom pipe command fails after clipboard delivery, the program retains the session, including the original audio and transcript, writes the failure to `error.log`, and notifies you with `copied to clipboard (pipe failed).`

## Models

| Model              | Disk    | RAM     | Speed vs large |
| :----------------- | :------ | :------ | :------------- |
| tiny / tiny.en     | 75 MiB  | ~273 MB | ~10x           |
| base / base.en     | 142 MiB | ~388 MB | ~7x            |
| small / small.en   | 466 MiB | ~852 MB | ~4x            |
| medium / medium.en | 1.5 GiB | ~2.1 GB | ~2x            |
| large-v3-turbo     | 1.5 GiB | ~2.3 GB | ~8x            |
| large-v1 / v2 / v3 | 2.9 GiB | ~3.9 GB | 1x             |

Speed is relative to large on CPU.

`base.en` is the default. It starts quickly and covers the default English offline transcription path.

`ggml-silero-v6.2.0.bin` is installed alongside the transcription models and used automatically for voice activity detection.

Installed models are stored here:

```text
~/.local/share/osyx/asryx/models/
```

Examples:

```text
~/.local/share/osyx/asryx/models/ggml-base.en.bin
~/.local/share/osyx/asryx/models/ggml-silero-v6.2.0.bin
```

Want smaller/faster local copies of any of these? See [Quantization](/docs/quantization.md).

I personally use a quantized `medium.en` for my main rig.

On a normal laptop, `small.en` hits a great balance of speed and accuracy. If you have stronger hardware (or a dedicated GPU) and want maximum word accuracy, use `large-v3-turbo` or quantize it.

## Configuration

Everything is under `~/.config/osyx/asryx/config.conf`.

**Model**

`model` selects the active transcription model. Switching via CLI updates the config instantly:

```bash
asryx --model use small.en
```

**Language**

`language` controls transcription language.

```bash
asryx --language es
asryx --language auto
```

English-only models (`tiny.en`, `base.en`, `small.en`, `medium.en`) only accept `en` or `auto`. Multilingual models accept any of the 99 supported language codes.

> [!NOTE]
> Language support and model transcription quality are a property of the [model weights](https://github.com/openai/whisper/blob/c5d42560760a05584c1c79546a098287e5a771eb/whisper/tokenizer.py#L10).

Invalid model and language values are rejected before recording starts.

<details>
<summary><strong>Supported language codes</strong></summary>

<br/>

| Code | Language       |
| ---- | -------------- |
| en   | english        |
| zh   | chinese        |
| de   | german         |
| es   | spanish        |
| ru   | russian        |
| ko   | korean         |
| fr   | french         |
| ja   | japanese       |
| pt   | portuguese     |
| tr   | turkish        |
| pl   | polish         |
| ca   | catalan        |
| nl   | dutch          |
| ar   | arabic         |
| sv   | swedish        |
| it   | italian        |
| id   | indonesian     |
| hi   | hindi          |
| fi   | finnish        |
| vi   | vietnamese     |
| he   | hebrew         |
| uk   | ukrainian      |
| el   | greek          |
| ms   | malay          |
| cs   | czech          |
| ro   | romanian       |
| da   | danish         |
| hu   | hungarian      |
| ta   | tamil          |
| no   | norwegian      |
| th   | thai           |
| ur   | urdu           |
| hr   | croatian       |
| bg   | bulgarian      |
| lt   | lithuanian     |
| la   | latin          |
| mi   | maori          |
| ml   | malayalam      |
| cy   | welsh          |
| sk   | slovak         |
| te   | telugu         |
| fa   | persian        |
| lv   | latvian        |
| bn   | bengali        |
| sr   | serbian        |
| az   | azerbaijani    |
| sl   | slovenian      |
| kn   | kannada        |
| et   | estonian       |
| mk   | macedonian     |
| br   | breton         |
| eu   | basque         |
| is   | icelandic      |
| hy   | armenian       |
| ne   | nepali         |
| mn   | mongolian      |
| bs   | bosnian        |
| kk   | kazakh         |
| sq   | albanian       |
| sw   | swahili        |
| gl   | galician       |
| mr   | marathi        |
| pa   | punjabi        |
| si   | sinhala        |
| km   | khmer          |
| sn   | shona          |
| yo   | yoruba         |
| so   | somali         |
| af   | afrikaans      |
| oc   | occitan        |
| ka   | georgian       |
| be   | belarusian     |
| tg   | tajik          |
| sd   | sindhi         |
| gu   | gujarati       |
| am   | amharic        |
| yi   | yiddish        |
| lo   | lao            |
| uz   | uzbek          |
| fo   | faroese        |
| ht   | haitian creole |
| ps   | pashto         |
| tk   | turkmen        |
| nn   | nynorsk        |
| mt   | maltese        |
| sa   | sanskrit       |
| lb   | luxembourgish  |
| my   | myanmar        |
| bo   | tibetan        |
| tl   | tagalog        |
| mg   | malagasy       |
| as   | assamese       |
| tt   | tatar          |
| haw  | hawaiian       |
| ln   | lingala        |
| ha   | hausa          |
| ba   | bashkir        |
| jw   | javanese       |
| su   | sundanese      |
| yue  | cantonese      |

</details>

## Uninstallation

Stop or cancel any active recording before uninstalling. Your Asryx files, including retained recordings, are removed.

```bash
./package/uninstall
```

This simply removes the owned files and folders:

```text
~/.local/bin/asryx
~/.local/share/osyx/asryx/
~/.config/osyx/asryx/config.conf
~/.local/state/osyx/asryx/
```

> [!NOTE]
> The [uninstaller](/package/uninstall) removes only the owned paths listed above, including retained recordings and transcripts.

## License

Apache-2.0 © @rccyx
