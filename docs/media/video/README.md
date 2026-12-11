# Demo video: silent draft cut (Linux host)

> **No QNX footage in this cut.** Every dashboard shot is a replay of a recorded
> **Linux-host** run (`host/viz/samples/host-scenarios-strict.jsonl.gz`) and is labelled
> "Linux host replay · QNX re-record pending" next to the dashboard's own SIMULATED REPLAY
> flag. Terminal cards and the benchmark are real runs of the Linux host build, labelled
> "Linux host". Shots 4 to 9 and the QNX half of shot 10 must be re-recorded on QNX 8.0
> before this is a submission video (see [`docs/video/SCRIPT.md`](../../video/SCRIPT.md)).

| File | What |
| --- | --- |
| `sentinel-rt-demo-silent.mp4` | 1920x1080, 30 fps, H.264 (yuv420p), no audio track, 2:47 (167.0 s), ~18.6 MB |
| `voiceover.srt` | the voiceover lines of `SCRIPT.md`, timed to this cut (shot 4 is tagged `[QNX take only]`: its line describes the live QNX take) |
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
| 4 | 0:50–1:02 | dashboard full screen (scenario 09 approach, arm moving); from 0:58 the rest dims and the platform strip ("host: Linux shim ... no SCHED_FIFO") is shown magnified | replay 28.55 → 31.75 s |
| 5 | 1:02–1:15 | split: terminal `cat dev/sentinel`, `faultinj stall 300`, `sentinelctl events` · dashboard RUN → DEGRADED → HOLD → RUN | replay 0.27 → 1.5 s (scenario 01) |
| 6 | 1:15–1:29 | `faultinj wedge` → ESTOP `arm_no_ack`, brake line, ESCALATION log line | replay 20.0 → 20.985 s (scenario 06) |
| 7 | 1:29–1:41 | `echo reset > dev/sentinel.ctl`, then `faultinj kill armsim` → SAFE_STOP, latched after the restart | replay 21.09 → 21.6, 23.0 → 23.8 s (06 reset, 07) |
| 8 | 1:41–1:50 | `faultinj hog --threads 8 --prio 55 --for 1500` (host: SCHED_FIFO refused, normal priority) | replay 37.8 → 40.1 s (scenario 10) |
| 9 | 1:50–1:55 | `echo estop > dev/sentinel.ctl` → ESTOP: operator | replay 41.3 → 41.95 s (scenario 11) |
| 10 | 1:55–2:17 | latency card: "QNX 8.0: pending" frame + Linux host histograms idle / 2 CPU hogs (p50, p99, max) | `bench/run-bench.sh`, this host |
| 11 | 2:17–2:35 | "Research and education project. Not a medical device." over the dimmed arm illustration, then the 11 scenarios, ticked, with the host run's summary | `scenarios/README.md`, `scenarios/run.sh` on this host |
| 12 | 2:35–2:47 | end card: repository URL (github.com/StardustModulator/sentinel-rt), `Codelab: docs/codelab/CODELAB.md`, "Built on QNX 8.0", fade out | |

The cut keeps `SCRIPT.md`'s per-shot timings exactly (2:47 total).

## Rebuild

```sh
./scripts/make-video.sh                      # end to end, ~15-25 min on 8 cores
REPO_URL=github.com/OWNER/REPO ./scripts/make-video.sh   # set the end-card URL
BENCH=0 ./scripts/make-video.sh              # reuse the last benchmark CSVs
```

It builds the host binaries with gcc into `$WORK/bin` (default `/tmp/srtfin/video/work`),
runs `bench/run-bench.sh` (N=200, idle and with `HOG_THREADS=2 HOG_PRIO=45`),
`scenarios/run.sh` (strict profile), and
[`scripts/video/capture-host-terminal.sh`](../../../scripts/video/capture-host-terminal.sh)
(starts the host system and records the real output of every terminal command shown), then
[`scripts/video/build_video.py`](../../../scripts/video/build_video.py) renders the cards
(HTML with the dashboard's Geist / Geist Mono / Instrument Serif fonts) and one dashboard
frame per 1/30 s of replay time, and assembles everything with ffmpeg.

Dashboard frames: for each replay offset `t` the script computes the same `/api/state`
snapshot that `viz.py --demo-replay SAMPLE --replay-at t` serves (it imports `viz.py` and runs
its `Replay` into a fresh `Telemetry`), and the dashboard's own `index.html` / `app.js` render
it from a `file://` page (server-side replay flag set, so SIMULATED REPLAY is always shown).
Screenshots go through a few private headless Chromes driven over the DevTools protocol
(`scripts/video/cdp.py`, stdlib only); one-shot `google-chrome --screenshot` calls on the
shared default profile serialize and can hang when another Chrome is running.

Intermediates (frames, segments) stay in `$WORK`; only the files above are kept in the repo.

## Swapping in the QNX recordings

Record at 1920x1080, 30 fps, per the recording checklist in `SCRIPT.md`. Then, per shot,
cut the take to the shot's length and replace that segment:

1. Run `make-video.sh` once; the per-shot segments are in `$WORK/seg/s01.mp4` ... `s12.mp4`.
2. Trim and normalise each QNX take to the segment's exact length, for example shot 5
   (13 s, starting 4.2 s into the take):

   ```sh
   ffmpeg -ss 4.2 -t 13 -i qnx-shot5.mkv -vf "scale=1920:1080,fps=30,format=yuv420p" \
          -an -c:v libx264 -crf 16 $WORK/seg/s05.mp4
   ```

3. Re-run only the final concat (the same command `build_video.py` uses):

   ```sh
   (cd $WORK/seg && for i in 01 02 03 04 05 06 07 08 09 10 11 12; do echo "file 's$i.mp4'"; done) > $WORK/seg/all.txt
   ffmpeg -f concat -safe 0 -i $WORK/seg/all.txt -an -c:v libx264 -preset slow -crf 22 \
          -tune stillimage -pix_fmt yuv420p -r 30 -g 60 -movflags +faststart sentinel-rt-demo-silent.mp4
   ```

A live QNX segment no longer needs the "Linux host replay" label; its platform strip must
read `QNX ... native`. For shot 10, put the QNX CSVs next to the host ones and extend
`bench_page()` (the QNX panel currently says "QNX 8.0: pending"). If a take runs long or short,
change the shot's length in `SHOTS` (and `DASH`/terminal timings) in `build_video.py` and
re-time `voiceover.srt` (it is regenerated from `SHOTS`).

## Adding the voiceover

Record `voiceover.wav` against this cut (the SRT gives the timing), then:

```sh
ffmpeg -i sentinel-rt-demo-silent.mp4 -i voiceover.wav -c:v copy -c:a aac -b:a 160k -shortest sentinel-rt-demo.mp4
```

The voiceover of shots 4 to 9 describes the live QNX run ("Live, not a replay", "ten
milliseconds", priority 55 starving the controller). Over this host cut those lines would be
wrong; record them only over the QNX takes. On the Linux host the ack deadline is 20 ms, the
controller deadlines are 20 / 150 ms, and the hog runs at normal priority (no SCHED_FIFO), as
the on-screen captions say.

No music, no third-party audio or logos; "QNX" appears only as plain text naming the platform.
