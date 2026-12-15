# Demo video script: Sentinel-RT

> **Silent cut with QNX footage exists (2026-12-12); the voiceover does not yet.**
> [`docs/media/video/sentinel-rt-demo-silent.mp4`](../media/video/sentinel-rt-demo-silent.mp4)
> follows this script shot by shot with the timings below (2:47), built by
> `scripts/make-video-qnx.sh`. Shots 4 to 9 come from a live run on the QNX 8.0 VM (emulated
> QEMU, no KVM, labelled on every frame; the dashboard replays that run's recorded telemetry and
> says so), shot 10 puts the QNX histogram (N = 500) beside the Linux host's, and shot 11 shows
> QNX 10/11 (`ci` profile; strict 1/11). See [what was recorded](#what-must-be-re-recorded-on-qnx)
> and [`docs/media/video/README.md`](../media/video/README.md). The voiceover lines, timed to the
> cut, are in [`voiceover.srt`](../media/video/voiceover.srt).

- **Length:** 2:47, as cut (window 2:30 to 2:50; hard limit 3:00, rule: under 3 minutes).
- **Voiceover budget:** about 150 words per minute. 2:47 of picture holds ~420 words; this
  script uses **366 words** of voiceover so the live segment has room to breathe.
- **Voice:** the presenter, recorded in one take per segment (see [pre-flight](#pre-flight)).
- **Music:** none. See the [rules](#no-third-party-music-or-marks).

## Sources on screen

| Code | Source | How to produce it |
| --- | --- | --- |
| **D** | Diagram / B-roll | `docs/codelab/assets/*.svg` (static, or animated per the [codelab storyboard](../codelab/CODELAB.md#diagram-storyboard-for-the-animated-visuals)) |
| **Q** | Live QNX terminal | `ssh root@<vm-ip>` into the QEMU x86_64 VM; or the QEMU console |
| **L** | Live dashboard, fed by the QNX target | `python3 host/viz/viz.py --bind 0.0.0.0` on the host, `./run-target.sh <host-ip>` on the VM; browser at `http://127.0.0.1:8080/?kiosk=1`. The platform strip must read `QNX <release> · emulated QEMU, no KVM` (or `QNX <release> native` on real hardware) |
| **R** | Dashboard **replay** (host recording) | `python3 host/viz/viz.py --demo-replay host/viz/samples/host-scenarios-strict.jsonl.gz`, `?kiosk=1`. Always shows **SIMULATED REPLAY**; never cut so the label is hidden |
| **T** | Title / end cards | plain text on the dashboard background (`#1F1F1F`), Geist / Geist Mono (OFL, bundled in `host/viz/design/fonts`) |

## Shot list

Times are cumulative. Word counts are for the voiceover cell only.

| # | Time | On screen (action) | Src | Voiceover | Words | Caption (burned in / SRT) |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | 0:00–0:12 | Diagram: a robot arm tip descending toward a vessel; a teleop link line between "surgeon console" and the arm; the line breaks; the arm keeps moving; freeze frame. | D | "A surgeon steers a robot arm over a network. The link drops. For the next fraction of a second, the arm keeps doing the last thing it heard." | 28 | *Teleoperated robot, network link lost* |
| 2 | 0:12–0:28 | Title card "Sentinel-RT", then `microkernel.svg`: the core, processes in orbit, the sentinel highlighted at priority 60. | T, D | "Sentinel-RT is a safety supervisor for teleoperated arms, built on QNX 8.0. It is a separate, highest-priority process that watches every link, and moves the arm to a safe state within a bounded, measured time." | 35 | *Sentinel-RT: a separate, highest-priority safety supervisor on QNX 8.0* |
| 3 | 0:28–0:50 | `deadline-timeline.svg` animated: heartbeat dots, the deadline flag riding ahead, dots stop, flag turns into a pulse, state wheel to DEGRADED then HOLD. Then `stop-path.svg` right half: pulse out, stopwatch, red lever. | D | "Every component sends heartbeat pulses. Each one re-arms a kernel timer whose expiry arrives as a message, in the same loop. Commands to the arm are pulses too, so the supervisor can never block on the thing it supervises. If the arm doesn't confirm in time, it escalates." | 48 | *Heartbeats: MsgSendPulse · Deadlines: SIGEV_PULSE timers · Commands: pulses + ack deadline* |
| 4 | 0:50–1:02 | Split screen: left Q, `./run-target.sh 10.0.2.2`; right L comes alive, platform strip readable. Zoom on strip for 1 s. | Q + L | "This is QNX 8.0 in an emulated QEMU VM, no KVM. The dashboard replays telemetry recorded from the target during a live run, and the platform strip says what it ran on." | 27 | *QNX 8.0 in emulated QEMU (no KVM): replay of a recorded live run* |
| 5 | 1:02–1:15 | Q: `cat /dev/sentinel` (status scrolls), then `./bin/faultinj stall 300`. L: RUN → DEGRADED → HOLD → RUN on the timeline. | Q + L | "The safety interface is a resource manager: cat it for status. Now I cut the operator link for 300 milliseconds. Degraded at 25, hold at 50, and back by itself." | 30 | *`faultinj stall 300` → HOLD at the 50 ms deadline* |
| 6 | 1:15–1:29 | Q: `./bin/faultinj wedge`. L: ESTOP, cause `arm_no_ack`, brake line ASSERTED. Q: sentinel log ESCALATION line visible. | Q + L | "Harder: the controller's command thread hangs, while its heartbeat still looks healthy. The command isn't acknowledged within ten milliseconds, so the sentinel latches E-stop, asserts the brake line, and kills the controller." | 32 | *Wedged controller → ESTOP (no ack within 10 ms)* |
| 7 | 1:29–1:41 | Q: restart, `echo reset > /dev/sentinel`, then `slay armsim`. L: SAFE_STOP, latched. | Q + L | "Reset is a write to the device. Now I kill the controller outright. Its deadline passes, safe stop, and it stays latched until an operator resets it." | 27 | *`slay armsim` → SAFE_STOP (latched)* |
| 8 | 1:41–1:50 | Q: `./bin/faultinj hog --threads 4 --prio 55 --for 1500` (one hog thread per vCPU; 2 threads on 4 vCPUs do not starve the controller). L: controller starved; sentinel reacts; supervisor loop gap stays near its tick. | Q + L | "A CPU hog above the controller, below the supervisor. The controller starves; the supervisor still runs on time." | 18 | *CPU hog at priority 55: the sentinel at 60 still on time* |
| 9 | 1:50–1:55 | Q: `echo estop > /dev/sentinel`. L: ESTOP: operator. | Q + L | "And any shell is an emergency stop button." | 8 | *`echo estop > /dev/sentinel`* |
| 10 | 1:55–2:17 | Benchmark: histogram of detect → ack latency on QNX, bound line, p50 / p99 / **max** numbers; then the Linux-host histogram beside it, labelled "Linux host, no RT". | D (from bench CSVs) | "Safety is about the worst case, not the average. Over 500 injected stalls on QNX in an emulated VM, the worst reaction was 2,152 microseconds. On a general-purpose Linux host, the median looks similar, but under load the tail stretches into milliseconds." | 38 | *Reaction latency: p50 · p99 · max (QNX 8.0 vs Linux host)* |
| 11 | 2:17–2:35 | Text card over the arm diagram: "Research and education project. Not a medical device." Then the 11 scenarios list from `scenarios/README.md` with the QNX results (scenario 04 shown failed), footer: QNX 10/11 (`ci` profile; strict 1/11) · Linux host 11/11 strict. | T, D | "Teleoperated surgery and assistive robots need exactly this: isolation, deterministic scheduling, and reactions you can measure. Sentinel-RT is a research prototype, not a medical device. Eleven fault scenarios are scripted, and every one is checked." | 35 | *Research / education only · not a medical device* |
| 12 | 2:35–2:47 | End card: repository URL, codelab URL, "Built on QNX 8.0". | T | "The code is open source, and the codelab teaches you to build this watchdog yourself on QNX 8.0. Links below." | 20 | *github.com/StardustModulator/sentinel-rt · codelab: docs/codelab* |
| | **2:47** | | | **Total** | **346** + intro lines below | |

The presenter's own opening line (pre-flight) adds about 20 words, which is how the total reaches the
**366** budgeted above. If the cut runs long, shorten shot 11 first, then shot 3; never shorten
the live segment below 50 seconds.

### B-roll and diagram segments

| Segment | Asset | Motion (3Blue1Brown-style: dark ground, one idea, objects move instead of cutting) |
| --- | --- | --- |
| Shot 1 hook | new: arm + vessel + link line | line snaps; the arm keeps gliding 0.4 s; freeze; a small red "?" over the gap |
| Shot 2 | `docs/codelab/assets/microkernel.svg` | processes ease into orbit; the sentinel pill glows |
| Shot 3a | `docs/codelab/assets/deadline-timeline.svg` | dots arrive at 200 Hz; the flag slides ahead with each; dots stop; flag folds into a pulse |
| Shot 3b | `docs/codelab/assets/stop-path.svg` (right half) | paper-plane pulse, stopwatch rings, red lever |
| Shot 10 | histogram built from the real CSVs (`build/bench/latency-*.csv` from the VM and the host) | bars grow as samples arrive; camera pans to the tail; bound line |

Only real data in shot 10: if the QNX CSVs do not exist, the QNX panel shows an empty frame
labelled "QNX 8.0: pending" and the voiceover drops the QNX numbers.

## Recording checklist

- [ ] **1920 x 1080**, 30 fps (or 60), screen recorder set to the full display; no scaling in
      the editor. Export H.264, AAC 48 kHz.
- [ ] Dashboard in **kiosk mode** (`?kiosk=1`), dark theme; browser in full-screen (no tabs,
      bookmarks, profile pictures or extensions visible).
- [ ] Terminal: large font (20 pt or more at 1080p), dark theme, short prompt with no user
      name, host name or path you don't want public (`PS1='# '` on the VM is fine).
- [ ] Notifications off; no email, chat or calendar visible anywhere.
- [ ] **Live vs replay.** Shots 4 to 9 use **L** (live, fed by the QNX target). The platform
      strip must read `QNX ... native` or, on the emulated VM, `QNX ... · emulated QEMU, no KVM`. If it says `host: Linux shim`, that take is not live
      QNX footage and is not used in shots 4 to 9.
- [ ] **Replay (R) is never passed off as live.** If any replay footage is used (for example a
      backdrop behind a title card), the **SIMULATED REPLAY** label stays fully visible in
      every frame, and the caption says "Simulated replay of a recorded Linux-host run".
      Never crop, blur or cover the label.
- [ ] Record each live command at least twice; keep the take where the dashboard and terminal
      are both readable.
- [ ] Keep the raw recordings (`.mkv`/`.mp4`) and the sentinel logs/CSVs from the same run:
      they back up every number said aloud.
- [ ] Voiceover: quiet room, one take per shot, 1 s of silence before and after; no music bed.
- [ ] Captions: upload an `.srt` made from the caption column + the voiceover (YouTube
      auto-captions misspell QNX API names).

### No third-party music or marks

- No music at all (or only music we made ourselves). No stock tracks, no "royalty-free"
  library audio, no sound effects from third-party packs.
- No third-party logos or trademarks on screen beyond naming QNX accurately as the platform.
  No QNX logo artwork unless the hackathon's brand rules explicitly allow it. Hide browser and
  OS branding (full-screen).
- No medical claims: say "research prototype, not a medical device". No hospital, device
  maker or product names.

## What must be (re-)recorded on QNX

**Done 2026-12-12: shots 4 to 9 are QNX footage.** They were recorded from a live run on the QNX 8.0 QEMU VM
(emulated, **no KVM**, so everything is slower than real hardware and says so on screen).
The dashboard in those shots replays the telemetry recorded from that run
(`docs/media/video/qnx-live/qnx-live-run.jsonl.gz`), so its own flag reads **REPLAY OF A RECORDED QNX RUN**
(not "live") and the platform strip reads `QNX 8.0.0 · emulated QEMU, no KVM`. The terminal text is the
target's real output, with each command stamped at the moment it was typed
(`scripts/video/capture-qnx-live.sh`, `docs/media/video/qnx-live/`). Voiceover shot 4 says "replays telemetry
recorded from the target during a live run", not "live". Details: `docs/media/video/README.md`.

Deadlines said in shots 6 and 7, checked against the code on 2026-12-11: ack deadline 10 ms
and keepalive 100 ms are the sentinel's defaults (`src/sentinel/sentinel_main.c`, `main`);
controller heartbeat deadlines 5 ms (warn) and 25 ms (stop) are the defaults in
`srt_cfg_default` (`src/sentinel/sentinel_core.c`); `qnx/run-target.sh` starts the sentinel
with those defaults, and `scenarios/run.sh` passes the same 5 / 25 / 10 ms on QNX (the Linux
host uses 20 / 150 / 20 ms). The bracketed `[N]` and `[max]` in shot 10 are filled from the
QNX benchmark by `scripts/qnx-fill-docs.py`.

| Shot | Must show (from the QNX run) | Host stand-in today |
| --- | --- | --- |
| 4 | `run-target.sh` on the VM; dashboard platform strip `QNX <release> · emulated QEMU, no KVM` | none (do not substitute); done in the 2026-12-12 cut |
| 5 | `cat /dev/sentinel` (real resource manager); stall → HOLD at the 50 ms deadline | host: `faultinj stall 300` gave DEGRADED at 25.02 ms, HOLD at 50.03 ms (2026-12-03) |
| 6 | `faultinj wedge` → ESTOP `arm_no_ack`, ESCALATION log line | host: ESTOP after a 10.0 ms ack timeout, armsim killed (2026-12-03) |
| 7 | `echo reset > /dev/sentinel`; `slay armsim` → SAFE_STOP at the 25 ms controller deadline | host scenario 07: SAFE_STOP at 150.2 ms (host deadline 150 ms) |
| 8 | `faultinj hog --threads 4 --prio 55` as root (one thread per vCPU) → controller starved, sentinel on time | host cannot show it (no `SCHED_FIFO` without root) |
| 9 | `echo estop > /dev/sentinel` → ESTOP: operator | host shim (FIFO), not the real path |
| 10 | QNX latency histogram + p50/p99/max | host: HOLD detect → ack p50 982.3 µs, p99 1393.6 µs, max 1539.5 µs; with 2 hogs max 6045.9 µs (200 stalls each, 2026-12-03) |

## Pre-flight

**Say in your own voice (about 20 words, before shot 2 or over the title card).** Introduce
yourself and why you built it, in your own words. Prompts: who you are (one line); why
bounded reaction time matters to you; "this is Sentinel-RT". Don't read the codelab; don't
claim clinical use.

**Before recording**

1. Confirm the QNX run is green: on the VM, `./scenarios/run.sh --bin ./bin` → 11 passed.
2. Start the host dashboard with `--bind 0.0.0.0`, then `./run-target.sh <host-ip>` on the VM;
   check the platform strip says QNX.
3. Close everything personal; full-screen browser; terminal font up.

**YouTube upload (after the final edit)**

1. YouTube Studio → **Create** → **Upload videos** → choose the exported file.
2. Title: "Sentinel-RT: a deadline-guaranteed safety supervisor on QNX 8.0 (QNX Global
   Hackathon)". Description: two sentences + repository and codelab links + "Research and
   education project, not a medical device. No music." 
3. Audience: **No, it's not made for kids.**
4. Upload the `.srt` captions (Subtitles → Add language → Upload file).
5. Checks: wait for the copyright check to finish with **no issues**.
6. Visibility: **Public** (the rules ask for a public video; unlisted/private may not be
   accepted). Publish, open the link in a private window to confirm it plays, and check the
   length shows **under 3:00**.
7. Paste the URL into the Devpost video field.

**15-second fallback cut**

For a short teaser, or if the full edit is late. Built only from live QNX footage
(shots 4 and 5) plus the end card:

| Time | On screen | Voiceover (29 words) |
| --- | --- | --- |
| 0:00–0:04 | Title card | "Sentinel-RT: a safety supervisor on QNX 8.0." |
| 0:04–0:12 | Shot 5, live: `faultinj stall 300` → HOLD on the dashboard | "I cut the operator link. The supervisor holds the arm at the fifty-millisecond deadline, then resumes by itself." |
| 0:12–0:15 | End card with links | "Code and codelab below." |

The fallback is not a substitute for the main submission video if the QNX recording does not
exist: in that case the submission video must say plainly that the footage is a Linux-host
simulation, and the presenter decides whether to submit.
