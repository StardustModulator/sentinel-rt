# Demo video: silent cut (QNX 8.0 in emulated QEMU, plus Linux-host comparison)

> **What is real here.** Shots 4 to 9 show the QNX 8.0 target: the terminal text is the real output
> of commands typed on the QEMU VM (**emulated, no KVM**, so slower than hardware and labelled so on
> every frame), and the dashboard replays the telemetry recorded from that same run
> (`qnx-live/qnx-live-run.jsonl.gz`). The dashboard's own flag says **REPLAY OF A RECORDED QNX RUN**, never
> "live". Shot 10 puts the QNX latency histogram next to the Linux host's (no RT), shot 11 lists the 11 scenarios
> with the QNX results (10 of 11 in the `ci` profile; the strict profile is 1 of 11, shown on the card).
> The earlier all-Linux-host stand-in cut is in git history (before the PR "QNX live re-record").

| File | What |
| --- | --- |
| `sentinel-rt-demo-silent.mp4` | 1920x1080, 30 fps, H.264 (yuv420p), no audio track, 2:47 (167.0 s), ~18 MB |
| `voiceover.srt` | the voiceover lines of `SCRIPT.md`, timed to this cut; shot 4 says the dashboard "replays telemetry recorded from the target during a live run" |
| `qnx-live/` | the recording behind shots 4 to 9: `qnx-live-run.jsonl.gz` (telemetry from the QNX target), `marks.txt` (when each command was typed), `shot5.txt` to `shot9.txt` (terminal output), `meta.txt`, `run-target.txt` |
| `preview.gif` | 8 s, 960x540: shot 5 (`faultinj stall 300` → HOLD → RUN) |
| `poster.png` | the title card, 1920x1080 |
| `timings.json` | shot start/end times of this cut |
| `bench-host/` | the two latency CSVs and run notes behind shot 10 (Linux host, N=200 each) |
| `../devsentinel-host.png`, `../sentinelctl-status-host.png` | stills of the host terminal output (labelled Linux host) |

## Shots

| # | Time | On screen | Source |
| --- | --- | --- | --- |
| 1 | 0:00–0:12 | animated illustration: console, teleop link, arm descending toward a vessel; link snaps, arm keeps gliding (slow motion), freeze, "?" | drawn per frame (`HOOK_JS` in `build_video.py`) |
| 2 | 0:12–0:28 | title card, crossfade to `microkernel.svg` (slow zoom) | `docs/codelab/assets/` |
| 3 | 0:28–0:50 | `deadline-timeline.svg`, then `stop-path.svg`, then its right half | `docs/codelab/assets/` |
| 4 | 0:50–1:02 | dashboard full screen (QNX run, arm moving), the flag reads REPLAY OF A RECORDED QNX RUN and a label says "QNX 8.0 · emulated QEMU, no KVM"; from 0:58 the rest dims and the platform strip ("QNX 8.0.0 · emulated QEMU, no KVM ... SCHED_FIFO prio 60") is shown magnified | QNX telemetry replay 0.3 → 13 s |
| 5 | 1:02–1:15 | split: terminal `cat /dev/sentinel`, `faultinj stall 300`, `sentinelctl events` · dashboard RUN → DEGRADED → HOLD → RUN | QNX run, shot 5 marks |
| 6 | 1:15–1:29 | `faultinj wedge` → ESTOP `arm_no_ack` (about 11 ms), brake line, ESCALATION log line | QNX run, shot 6 marks |
| 7 | 1:29–1:41 | `echo reset > /dev/sentinel`, then `slay armsim` → SAFE_STOP at the 25 ms controller deadline | QNX run, shot 7 marks |
| 8 | 1:41–1:50 | `faultinj hog --threads 4 --prio 55 --for 1500` (one hog thread per vCPU) → controller starved → ESTOP; the dashboard (priority 10) freezes until the hog ends while the supervisor does not | QNX run, shot 8 marks |
| 9 | 1:50–1:55 | `echo estop > /dev/sentinel` → ESTOP: operator | QNX run, shot 9 marks |
| 10 | 1:55–2:17 | latency card: QNX 8.0 (emulated QEMU, no KVM, N = 500 stalls) beside the Linux host (no RT, N = 200), idle and with 2 CPU hogs (p50, p99, max) | `docs/qnx-run/bench/` (`scripts/qnx-capture.sh`), `bench-host/` |
| 11 | 2:17–2:35 | "Research and education project. Not a medical device." over the dimmed arm illustration, then the 11 scenarios (scenario 04 shown failed on QNX), footer: QNX 10/11 (`ci` profile; strict 1/11) · Linux host 11/11 strict | `docs/qnx-run/scenarios-summary.txt`, `scenarios/run.sh` on the host |
| 12 | 2:35–2:47 | end card: repository URL (github.com/StardustModulator/sentinel-rt), `Codelab: docs/codelab/CODELAB.md`, "Built on QNX 8.0", fade out | |

The cut keeps `SCRIPT.md`'s per-shot timings exactly (2:47 total).

## Rebuild

The shipped cut is the QNX one. It needs no VM and no QNX install, only `python3`, `ffmpeg` and
Chrome, because it renders from the committed recording:

```sh
./scripts/make-video-qnx.sh        # about 8 min on 8 cores; writes docs/media/video/*
```

[`scripts/video/build_video.py`](../../../scripts/video/build_video.py) (with `--qnx-live docs/media/video/qnx-live`,
helpers in `scripts/video/qnx_mode.py`) renders the cards as HTML through private headless Chromes
(`scripts/video/cdp.py`), one dashboard frame per 1/30 s of replay time, and assembles everything with
ffmpeg. For each replay offset it computes the same `/api/state` snapshot that
`viz.py --demo-replay FILE --replay-at t` serves, and the dashboard's own `index.html` / `app.js` draw it from a
`file://` page, with the server-side replay flag set. Because the recording's platform says `qnx-native`, the
flag reads "Replay of a recorded QNX run"; the platform strip shows the VM label that the target put in its
own telemetry (`SRT_VM_LABEL`, set by `scripts/qnx-capture.sh` and `capture-qnx-live.sh`; it is an operator
label, not something the target measures).

**Re-capture on the QNX VM** (needs the VM, `ssh qnxvm`, and the cross-built `build/qnx`):
`SRT_VM_LABEL="emulated QEMU, no KVM" scripts/video/capture-qnx-live.sh OUTDIR` starts the dashboard server
(recording its telemetry), starts `run-target.sh` on the VM, types each shot's commands over a multiplexed ssh
session (one login per command would cause real DEGRADED blips on the emulated CPU), stamps each command in
`marks.txt` and saves the terminal output. Copy the result into `docs/media/video/qnx-live/` and rebuild.

**Linux-host stand-in (older).** `./scripts/make-video.sh` builds the all-host cut (shots 4 to 9 replay a
Linux-host recording, labelled "Linux host replay · QNX re-record pending") and would overwrite the QNX cut; it
is kept for machines that have no QNX recording.

Intermediates (frames, segments) stay in `$WORK`; only the files above are kept in the repo.

## Adding the voiceover

Record `voiceover.wav` against this cut (the SRT gives the timing), then:

```sh
ffmpeg -i sentinel-rt-demo-silent.mp4 -i voiceover.wav -c:v copy -c:a aac -b:a 160k -shortest sentinel-rt-demo.mp4
```

The voiceover of shots 4 to 9 matches the QNX footage: shot 4 says the dashboard "replays telemetry recorded from
the target during a live run" (it is a replay of a recording, and the flag on screen says so), shot 8 describes the
hog at priority 55 starving the controller, and the ack deadline is ten milliseconds. Say "emulated" where the
script does; the VM has no KVM, so every QNX time is slower than real hardware. If you swap back to the
Linux-host cut (`make-video.sh`), those lines would be wrong: there the ack deadline is 20 ms and the hog runs at
normal priority.

No music, no third-party audio or logos; "QNX" appears only as plain text naming the platform.
