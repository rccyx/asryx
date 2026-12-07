# asryx

<p align="center">
  <a href="./assets/demo.gif">
    <img src="./assets/demo.gif" alt="asryx demo" width="100%">
  </a>
</p>



## Overview

Ultra-lightweight C++ speech recognition program, offline and native for Linux.  But not like any other though:

This is a [CLI](#cli) that's also a stateless toggle (you can [keybind](#keybind) to Hyprland, Sway, i3, GNOME, KDE, etc).

Runs local transcription against [GGML Whisper](https://github.com/ggml-org/whisper.cpp), linked in [process](/src/engine/transcription/whisper/api.cpp).

> [!IMPORTANT]
> Since `v3`, I implemented a rolling transcription [architecture](#architecture). You can speak for 11, 2, 57 minutes or 2 hours straight and have the entire transcript in a few seconds. Transcription runs while you speak.

Daemonless, and there is no ASR server, permanent background daemon, hosted API, cloud, Python/PyTorch abstractions, pip, cargo, npm, Docker, GUIs, dashboards, subscriptions, telemetry, etc.

Nothing but bare metal and open weights.

Runs on the CPU by default (AVX2/AVX-512 on supported hardware). [GPU](docs/gpu.md) is supported of course.

The final ELF binary is ~2.1mb. 

Not 2 Gigs of Torch, 600MB of electron or 70MB of Rust crates/bindings. Here's my issue with [bloat](#my-issues-with-the-ecosystem).

Works out of the box, no setup needed: just one command [install](#installation), you compile the program on your own machine (native to your architecture).

And more importantly easily [removed](#uninstallation), also one command, everything is wiped clean as if it never was installed.

This is just pure C++ (albeit C++23) and standard Linux [tools](#dependencies).

The transcription runs against locally downloaded [GGML models](https://huggingface.co/ggml-org) (supports [99 languages](https://github.com/openai/whisper#available-models-and-languages)). The weights load into memory at the start of the recording to supply inference (and offload when done), while `asryx` owns the entire native runtime.

Daemonless as in, when you're not in a recording or transcription session, the process doesn't exist in memory. No need for background Docker, listeners, daemons, HTTP ports, etc.

You press a key once, say you hit `Alt + W` (or whatever keybind you set the toggle to), it launches, tells Linux to record audio, starts a background transcription worker, and the controller exits.

You get a native Linux notification, it says "recording...".

You can walk around and talk (no need to press and hold anything) as long as you want. The worker transcribes what you have already said while you continue talking and retries on suspicious output. 

The transcription is made to be **extremely reliable.** Reliability is the word.

You can spend 20 minutes in a complete zen flow state, talking through an idea you might never be able to articulate again. The last thing you want when you hit the keybind is some "Sorry, something went wrong" or "Hey, Hey, Hey"/"Thank you for watching" hallucinated message.

Twenty minutes of pure unadulted alpha gone to dust.

The program writes the original audio to disk as you speak and progressively saves the transcription alongside it. If inference fails, the recorder crashes, clipboard delivery fails, pkill, shutdown, etc, the captured audio and any committed text are retained locally for recovery (10 days).

Plus it runs offline, so an interrupted internet connection can't affect the recording.

I built this around the assumption that what you're saying might be irreplaceable. **An inference failure should never cost the recording.**

Done rambling?

Hit `Alt + W` again, it launches, stops recording, finishes the remaining audio using the local [Whisper](https://github.com/openai/whisper) model (you choose/download through the CLI) and [VAD](https://developers.openai.com/api/docs/guides/realtime-vad) model, copies the entire text, notifies you, or pipes to another command, removes the completed session, and kills itself again (back to 0 MB RAM).

Optional [advanced options](#advanced) also exists (GPU acceleration, quantization, build tuning). 

## Architecture 

<img width="1600" height="1612" alt="image" src="https://github.com/user-attachments/assets/82f42591-afcf-489c-9609-499d1f3c2edb" />

## My issues with the ecosystem

### One

The Unix philosophy is nonexistent, especially for Linux, what happened to "do one thing and do it well"?

Almost every tool I see is trying to support every workflow, OS, inference engine, deployment topology, cloud provider, hypothetical user requirement, trying to max out the most theoretical market imaginable, serving everyone, yet no one.

This program is made by a [Linux power user](https://github.com/rccyx/osyx) for Linux power users.

### Two

I don't trust black box tools, things I can't audit or fully understand the workings of.

I'm not fond of supply chain attacks either.

I prefer to compile it on my own machine if possible, but before this I need to read the code, if it's not readable, I'm not using it.

Also, I ask:

- How do I remove this later? What if I don't like it? 
- What does it actually do to my machine? Can I trace the calls it makes in code? What's it doing? Can I parse the code logic? 
- Is it badly architected and going to blow up randomly? 
- Does removal just mean `cargo uninstall <BINARY>` while orphan directories are scattered deep inside `~/.cache`, `~/.config`, or `/tmp`? 

An many more questions.

So, the codebase is written in a way that's easily parseable (reads like pseudocode + no 3k LOC files doing 50 different things).

<details>
<summary><strong>Plus, here's the mechanism explaining why and how everything works</strong></summary>

<br/>

I wanted to build the best possible solution for Linux users who rely on keybinds all day and demand hyper-efficiency.

There's no macOS or Windows support, no GUIs, and no permanently running asryx process. Claude doesn't tell me what to do either, so this will not be bloated with hypothetical features.

It simply follows a strict bare metal philosophy to make everything intuitively fast.

Even on my own daily driver, I don't even use a top bar to maximize speed. So I defintely won't click a GUI to transcribe my voice. By the way, I'm building a distro, no really, this actually belongs to it. I create my own programs, Rust CLIs doing basically eveyrthing, C++ control center, power menu, boot setup, you can even control the machine with vision (not a bash script degen, 100k+ LOC, [check it out](https://github.com/rccyx/osyx)).

But anyway, the thing is:

When I use a machine, I just want to get straight to the point. Everything on my desktop comes through notifications, like getting a heads-up when my battery runs low for example. I switch between workspaces super fast and wanted a speech recognition tool that fit that exact workflow.

"If I'm curt with you it's because time is a factor. I think fast, I talk fast, and I need you guys to act fast if you wanna get out of this. So, pretty please... with sugar on top. Clean the...build this tool"

I couldn't find anything like it anywhere (read [comparison](#comparisons)).

Also, I don't want to reinvent the wheel.

Installing a massive 3rd party audio library just to capture sound makes no sense. Why would I need extra libs or 3rd party bindings just to show notifications if standard tooling supports it?

People usually choose a tool and force a solution onto it. Take Rust, for example. You need to record audio, so you embed library like cpal or rodio. You need to copy text, so you embed a cross-platform clipboard manager. You need desktop alerts, so you embed a notification framework and try to make it cross-platform anyway, because why not? Claude said "The weakest part is..." so I guess I'll merge this one real quick.

Basically this program relies on delegation. Linux already has world class tools running natively, so why not use them?

If you're running a physical daily Linux machine, those native tools are already installed and working.

The reason this is written in C++ is because whisper.cpp integrates exceptionally well. No need for binds, plus it runs fast. I removed some compilation bloat to keep the footprint lightweight though.

But even if the backend changes, the CLI and overall user experience stay identical.

Now, building this, I was thinking about how I should go about managing state. I want to tap a key, talk, then tap again. There should be a way to keep state to know if I'm recording, transcribing, or idling. There should be a mechanism to have some sort of a mutex or guard, also so it doesn't corrupt files, etc.

It turns out, for this, a stateless toggle is the way.

The program acts as an orchestrator over standard Linux tools. You delegate tasks out to standard utilities and avoid embedding redundant features into a massive binary.

The controller starts when you invoke it, performs one operation, and exits.

```bash
asryx
```

On the first press, it starts the recorder and a separate instance of the same binary running as the transcription worker, then exits.

Meaning, while you're talking, the native recorder (`pw-record` or `arecord`) keeps writing audio, and Asryx processes what has already been recorded. The WAV file is effectively the queue between the two processes. If a Whisper inference takes a few seconds, the recorder continues writing during that time.

On the second press, the controller stops the recorder and tells the worker that the WAV is finished. The worker processes the remaining audio, writes the final transcript to disk and exits. The controller then delivers the result and cleans the session.

## Runtime and locking

What happens if you spam the global key 55 times? Nothing.

You won't create multiple recorders, run multiple transcriptions, or mutate the same session simultaneously.

Reliability.

Also, a dead process can't leave the application permanently stuck in a bad state.

Every active transcription session is under:

```text
~/.local/state/asryx/sessions/active
```

The runtime uses an exclusive, nonblocking Linux `flock` on:

```text
~/.local/state/asryx/sessions/lock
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
| `stream.err` | Captures worker diagnostics and inference timings. |
| `transcript.txt` | Contains the committed portion of the transcript. |
| `stream.stopping` | The controller is stopping capture. |
| `stream.finish` | The recorder has stopped; the worker can make its final reads. |
| `stream.done` | The worker finished writing the transcript. |
| `stream.failed` | The worker encountered a transcription failure. |
| `stream.warning` | The session needs to be retained for review. |
| `stream.interrupted` | The recorder exited before the stop invocation. |
| `cancel` | Requests that active inference abort. |
| `error.log` | Preserves the actual failure when something goes wrong. |

Successful sessions and explicitly cancelled sessions are cleaned up. Failed or interrupted recordings are kept under a timestamped directory in the same parent so the evidence doesn't disappear with the cleanup.

## Recording and transcription

The first invocation archives any abandoned session, reads the configuration, checks that the selected models are installed, and starts a native recorder.

PipeWire is preferred. ALSA is the fallback.

The recorder writes a normal 16 kHz mono PCM WAV file to:

```text
recording.wav
```

Its process identity goes into `rec.pid`, its errors go into `rec.err`, and the session flips to a `recording` state.

The controller also starts the transcription worker, releases the lock and exits. The worker initializes Whisper and Silero once and keeps the models loaded for the session.

The WAV is read and parsed directly (have a look at [`src/engine/audio`](/src/engine/audio/)).

It avoids external dynamic multimedia libraries like FFmpeg, PortAudio, or SDL2 so it stays lean.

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

If you talk for 45 minutes, it doesn't load 45 minutes of PCM into the inference buffer. It processes windows as they become available.

Whisper has a 30 second audio context. It's not "streaming", but we can do pseudo-streaming.

If we simply cut a recording into 30-second chunks, transcribe each chunk and append the text, we'd risk cutting words in half and losing parts of sentences at the boundaries.

The worker starts looking for a pause once a window reaches 20 seconds. It checks the last 3 seconds of audio every 2 seconds, verifies a candidate boundary against the full window, and seals it if there is at least 750 ms of trailing silence. If I keep talking, it seals the window at 30 seconds.

At a hard cut it keeps the last 5 seconds of audio for the next window. If it finds a verified pause, it can reduce that overlap to part of the silence.

```text
             25s  30s                50s  55s
Window 1  |------|====|
Window 2         |====|--------------|====|
Window 3                             |====|---------- ...

                 shared audio        shared audio
```

The worker doesn't append every word from each inference result blindly. Each word carries its absolute position in the original recording and its Whisper token IDs. The committed prefix is written to disk. Words near the boundary remain pending until the next inference resolves the shared region.

The reconciliation logic matches normalized words by sequence and time. If I say "yes, yes", for example, the second "yes" might be a real second word rather than a duplicate caused by the overlap. It needs both sequence and timing to distinguish the two.

If the results disagree, the worker can run a localized re-decode with audio on either side of the disputed boundary. It keeps the original recording if there's missing speech or unverified coverage.

The next primary inference also receives a short history of the committed transcript in the form of the original Whisper token IDs. That history stays within Whisper's 224-token prompt budget and is limited to 220 bytes of text. Unresolved words aren't included in the prompt. Read about prompting below.

This is how you can keep talking for minutes on end and still get one coherent transcript. The audio, pending text, or history needed for processing are all bounded. Committed text and the original WAV are kept on disk.

One inference backend is selected when the binary is compiled:

```text
CPU
CUDA
Vulkan
```

The CPU build chooses a bounded thread count based on the machine instead of consuming every logical core it can find. GPU builds use the selected GPU backend with a smaller CPU helper pool.

When you hit the keybind again, the controller finds the live recorder PID and stops it. It begins with `SIGINT` so the recorder can finish and close the WAV correctly. If the recorder refuses to exit, it escalates through `SIGTERM` and finally `SIGKILL`.

Once capture has stopped, the controller publishes `stream.finish`. The worker drains the remaining audio, reconciles the last overlap, and publishes the finished transcript. If the remaining window consists entirely of audio it already processed, it doesn't run inference again.

After a successful transcription and delivery, `recording.wav` is deleted along with the rest of the disposable session.


### VAD safety net

The worker uses the local Silero VAD model (downloaded automatically upon installation along with the `base.en` model at `~/.local/share/asryx/models`).

VAD tells the worker which regions contain speech and helps it find boundaries in the recording. 

Rolling windows retain their original PCM, including silence, so the word timestamps can be reconciled against the original recording. 

VAD isn't infallible. Sometimes it can classify real speech as silence, and Whisper can return far less text than it should.

For example, say you speak for 30 seconds about the political and economic state of the world and then all you get is: "Hey, Hey".

It runs a check here.

It compares the amount of meaningful content Whisper returned against how many seconds of speech Silero detected.

The threshold is conservative. It assumes that even extremely slow speech should produce roughly 1 meaningful content unit for every 8 seconds of detected speech, with a minimum of 1.

When it has detected at least a second of speech and the result is suspicious, it performs a second inference pass using the same loaded model and samples, with non-speech handling made more permissive. On rolling windows it also drops the accumulated conversation context from the prompt, keeping the user's configured prompt.

It replaces the first result only when it is no longer suspicious or contains at least twice as much meaningful content. If the retry is empty or worse, the original output stays.

There's another recovery check for a window that appears to only contain the already-transcribed overlap despite having new speech. If the result doesn't cover the new audio, it retries the window and retains the recording if that speech still can't be recovered.

## Clipboard and piping

The clipboard is always handled first:

```text
wl-copy
```

with:

```text
xclip -selection clipboard
```

as the X11 fallback.

The transcript is sent through the clipboard process's standard input.

If clipboard delivery succeeds and no custom command is configured, the session is finished and cleaned.

When `pipe_to` is configured, the transcript is then passed to the configured command through standard input:

The configured command is executed by the shell, while the text moves separately through stdin.

This makes the clipboard the safety path.

If the custom command fails, the transcript has already been copied. The program writes the failure to the log, notifies you, and retains the recording and transcript.

## Failure handling

The source relies heavily on `std::expected`.

Errors are first class citizens here. There's no "do these 55 steps and catch all" just to say "oops something happened."

Quite a refresher from exceptions to say the least.

Also, there's a bit of perf gains here, since errors are handled at compile-time as value types rather than runtime exceptions, keeping the execution path extremely tight (compiles with `-fno-exceptions` and `-fno-rtti`).

The worker can encounter an error, the recorder can die, and your configured pipe command can fail. I want to know exactly what happened without losing the recording in the process.

Here's a snippet of the result-able code:

```cpp
YX_TRY(request, _request_for(dir));
YX_TRY(context, asr::whisper::load_context(request.model_path));
YX_TRY(vad, asr::whisper::load_vad_context(request.vad_model_path));
YX_TRY(initial_prompt, asr::whisper::tokenize_prompt(context, request.prompt));
```

Failure propagation in [`src/runtime/stream/worker.cpp`](/src/runtime/stream/worker.cpp).

If the recorder disappears while you're speaking, the worker keeps the prefix it has already decoded. It doesn't assume that the recording has finished and discard the session. So hit the keybind to finish processing the audio that's actually available. If the recorder crashed without updating its WAV header, the worker can recover complete samples from its current byte offset.

If transcription fails, the program preserves the original recording and the partial transcript instead of throwing them away.

```text
~/.local/state/asryx/sessions/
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

The worker syncs the committed text and the corresponding audio before moving on. A recorder that wasn't capturing audio can't recover samples it never wrote, but an inference failure shouldn't cost me the recording I actually made.

During a recording you can inspect the text that has already been committed:

```bash
cat ~/.local/state/asryx/sessions/active/transcript.txt
```

Or follow the actual inference timings:

```bash
tail -f ~/.local/state/asryx/sessions/active/stream.err
```

## Diagram

TL;DR:

```mermaid
flowchart LR
    A(["invoked"]) --> B{"lock free?"}
    B -->|"no"| Z(["exit: busy"])
    B -->|"yes"| C{"active session?"}

    C -->|"no"| D["start recorder"] --> E["start worker"] --> X1(["controller exits"])
    D --> W["growing WAV"]
    E --> H["load Whisper + Silero"]
    H --> I["follow PCM"]
    W --> I
    I --> J["VAD + window selection"]
    J --> K["run inference"]
    K --> L["reconcile overlap"]
    L --> M["append committed text"]
    M -->|"more audio"| I

    C -->|"yes"| F["stop recorder"] --> G["publish stream.finish"]
    G --> I
    M -->|"finished"| P["publish transcript"]
    P --> Q["copy clipboard"]
    Q --> R{"pipe_to set?"}
    R -->|"yes"| S["pipe + notify"]
    R -->|"no"| T["notify"]
    S --> U["cleanup or retain"]
    T --> U
    K -->|"failure"| V["retain session for recovery"]

    classDef entry fill:#EEEDFE,stroke:#534AB7,color:#26215C
    classDef decision fill:#FAEEDA,stroke:#854F0B,color:#412402
    classDef process fill:#E1F5EE,stroke:#0F6E56,color:#04342C
    classDef terminal fill:#F1EFE8,stroke:#5F5E5A,color:#2C2C2A

    class A entry
    class B,C,R decision
    class D,E,F,G,H,I,J,K,L,M,P,Q,S,T,W process
    class Z,X1,U,V terminal
```

</details>

### Three

I don't want to deal with Python venv hell or run containers. Nor do I want a CLI with 70 flags to memorize, a new "best" model dropping every other week from the 8th provider, or a README that requires me to weigh options for "hybrid CTC/DTC decoders, 0.6B vs 1B parameter counts, EOU detection, RNN..." I have no time for this.

All I want is to press a key, talk for 15 minutes straight walking around, and have my transcription magically copied to my clipboard as fast and accurately as humanly possible, and most importantly, never lose my recording.

Maybe I'll paste it later, or [pipe](https://man7.org/linux/man-pages/man2/pipe.2.html) it to another program.

I don't want to read, configure, tweak anything. I just want to run one command, and it just works.

It also had to be as light as possible. Speaking of which:

## Footprint & Performance

The final compiled CPU binary is ~2.1 MB.

That footprint contains a neural network tensor matrix multiplication logic, execution logic, the application runtime, process management, a custom WAV parser, and more.

AI model weights are separate.

A speech recognition program that's smaller than a single 12MP iPhone JPEG photo is basically unheard of in the [ecosystem](#comparisons). (`whisper-cli` itself is 2.6 MB and nowhere near this UX)

The footprint grows only when a phase actually needs it.

Starting from idle, when you hit the toggle, it checks its configuration and runtime state, validates the local model files, launches the recorder and the transcription worker, writes their process identities and state, notifies you, and exits.

While you're speaking, the model is loaded in the transcription worker, which processes the audio while the recorder keeps capturing it. 

The actual audio buffer is bounded to a 30-second primary window (1.92 MB of floating-point PCM), with additional bounded space for overlap and replays. It doesn't grow with the duration of the recording. The original PCM16 audio takes roughly 115 MB per hour on disk, and the committed transcript accumulates on disk as well.

When you hit the toggle again, the recorder stops and the worker finishes the remaining audio.

I spoke for 11 minutes straight using `small.en`. It took 7 seconds after stopping to get the entire transcription.

Earlier, I spoke for 8 minutes using `medium.en` (Q4 quantized). It took 2 seconds after stopping. I had been silent for the last 12 seconds trying to fix a tab, so the worker had already processed most of it.

Both were on my mid range 3 year old i7 using CPU inference. 

When transcription finishes, the transcript is copied, the model context is released, the temporary audio is removed (unless there was a failure or recovery warning), and the process exits.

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

Is this apples to oranges? Yes. But my point is when it comes to full apps, Python, Node, JVM, and Chromium runtime apps are quite heavy and bloated.

### Comparisons

To give you an illustration:

#### Electron-based voice apps

Go anywhere between ~200 MB and ~600 MB of pure unadulterated bloat, take seconds to boot up (on a good day), and since most are GUIs, good luck moving the cursor to the red circle to click the button.

#### Rust and Go STT CLIs/daemons

Start at about 10 MB and go up to 40 MB. Voxtype for example is 12MB. 

But size doesn't matter, my issue is bloat and unsophistication.

These are usually bloated, they have to bind or rely on heavy deps, and mostly, or realistically, chosen because LLMs know Rust better than C++ with the alibi of "memory safety and cargo ecosystem", which means more supply chain attacks. `arrayref` got hit in August 2026.

When I look at these codebases, I'm flabbergasted. The software does everything for everyone (LLM feature creep fatigue) which means it does nothing for no one.

I open a file and see a single 2.5k line file with CLI dispatching, config loading, 200 lines of manual flag overrides (copy-pasted), daemon PID management, inline DSP resampling, notifications wired straight to a status bar's JSON format (hardcoded), an update checker, first launch macOS setup, and more.

That's all I need to know. Not even Gemini 3 Pro has enough context to understand what's going on here, let alone me. 

#### Python

Aside from env hell, and aside from README hell, and all the hurdles you have to go through to set it up, it takes seconds just to run `import pytorch` and initialize it into memory before touching an audio file or doing anything. By the time Python loads, `asryx` has probably finished processing a 5s sentence (cold).

Also, Python `faster-whisper` and similar setups pull anywhere from 150 MB to 4 GB+ of PyTorch, CTranslate2 bindings, NumPy, and CUDA runtimes before they're even ready to run.

#### Background servers

wMost of these AI and transcription setups make you run a background server (API daemon, systemd, Docker containers etc), that sits there permanently eating 500 MB to 2 GB of idle RAM just waiting for audio. That, in case you actually finished the grueling setup first.

#### SaaS

I'm not sending my voice to a server.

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
├── .asryx.conf <-- config file
└── .local/
    ├── bin/
    │   └── asryx <-- binary
    └── share/
        └── asryx/ <-- all assets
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

If you hear sound, see notifications, and have installed a non-TTY distro, you probably have everything you need already, but check in case you spawned in a bare metal box:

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

Or Lua [config](https://github.com/rccyx/osyx/blob/main/config/.config/hypr/_keybinds.lua) for `v0.55+`:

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

`asryx --pipe-to '<COMMAND>'` simply updates `pipe_to` in `~/.asryx.conf` and exits. You can also do it manually.

`--pipe-to` is just a shell command string, so it can be a script path, a binary, or any command expression the shell can run.

> [!IMPORTANT]
> It doesn't verify that the command exists, resolves on `PATH`, or is executable. The command string can point at a shell script, binary, or any command expression. That's your responsibility to verify.

Clear the post copy pipe hook:

```bash
asryx --no-pipe
```

This clears `pipe_to` in `~/.asryx.conf` and exits.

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
~/.local/share/asryx/models/
```

Examples:

```text
~/.local/share/asryx/models/ggml-base.en.bin
~/.local/share/asryx/models/ggml-silero-v6.2.0.bin
```

Want smaller/faster local copies of any of these? See [Quantization](/docs/quantization.md).

I personally use a quantized `medium.en` for my main rig.

## Configuration

Everything is under `~/.asryx.conf`.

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
~/.local/share/asryx/
~/.asryx.conf
~/.local/state/asryx/
```

> [!NOTE]
> The [uninstaller](/package/uninstall) removes only the owned paths listed above, including retained recordings and transcripts.

## License

Apache-2.0 © @rccyx
