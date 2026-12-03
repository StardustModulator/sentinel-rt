# Sentinel-RT: hackathon plan

Deadline: **Dec 15, 2026, 2:00 PM EST = Dec 16, 2026, 12:30 AM IST**. Submit by **Dec 15, 6:00 PM IST** at the latest (6.5 h buffer).
Category: **Robotics & Medical**. Bonus prizes targeted: **Best Codelab / Tutorial**, **Best use of QNX-specific Technologies**.

## Rules that shape the build (from qnx.devpost.com, read Dec 3)

- Must genuinely build for / run on QNX 8.0 (QEMU is fine). Repo must contain QNX build files and proof, not just a README mention.
- Public GitHub repo with an OSI licence visible in the About section (MIT here). Repo must be created in the submission period (Nov 2 to Dec 15). This repo was created Dec 3.
- Demo video **under 3 minutes**, public on YouTube, footage of it running on the target, no third-party trademarks or copyrighted music.
- Text description must name the QNX-specific files/functions so reviewers can verify the QNX connection.
- Build/run instructions must state QNX version, target (QEMU x86_64), toolchain (qcc).
- Codelab bonus: a tutorial authored in the submission period that teaches a task on/for QNX 8.0; URL goes in a separate form field.
- Judging (equal weight): Technological Implementation, Design (complete product, not a PoC), Potential Impact (credible market case + why RTOS), Innovation & AI Creativity.
- One project can win one overall prize + one bonus prize + Community Choice.

## Concepts considered

1. **Sentinel-RT (chosen)**: separate highest-priority safety supervisor for a teleoperated surgical / assistive arm. Pulses for heartbeats,
   `SIGEV_PULSE` deadline timers, priority-inheriting message passing, `/dev/sentinel` resource manager, fault injection, measured
   bounded reaction latency under stress. Codelab: "Build a deadline-guaranteed safety watchdog on QNX 8.0".
2. **Closed-loop infusion pump controller**: dosing loop + occlusion/air-in-line detection as resource-manager "drivers", fault containment.
   Strong medical story, weaker robotics visuals, needs more clinical validation narrative than we can do credibly in 12 days.
3. **Tremor-cancelling assistive feeding arm**: real-time IMU tremor filter (weighted Fourier linear combiner) at 1 kHz on QNX driving a
   simulated spoon stabiliser. Very visual, but the RTOS advantage is less obvious to judges than a safety supervisor's bounded reaction time.

Why Sentinel-RT: it is the most direct "why QNX" story (microkernel isolation + message passing + timers are exactly what the safety
case needs), it maps onto the *Best use of QNX-specific Technologies* list almost line for line, it can be fully demoed in QEMU
with no hardware, and the codelab falls out of it naturally. It also matches Shiva's medical-robotics direction (JHU Robotics MSE).

## Day-by-day plan (IST)

| Day | Work | Owner |
| --- | --- | --- |
| Thu Dec 3 | Rules + plan, repo scaffold, host-portable core (IPC shim, armsim, teleop, sentinel rules + state machine, tests), first Claude session | Sylvie + Claude |
| Fri Dec 4 | Host demo end-to-end; fault injection; telemetry over UDP; host dashboard v1; QNX-native IPC path written behind `__QNXNTO__` | Claude |
| Sat Dec 5 | **Shiva: QNX account + free licence + SDP install path decided.** Resource manager `/dev/sentinel`; QNX Makefile/qcc build; bench harness | Shiva (15 min) / Claude |
| Sun Dec 6 | First build with `qcc`; boot QEMU image via `mkqnximage`; deploy and run on QNX; fix portability issues | Sylvie + Claude |
| Mon Dec 7 | Reaction-latency benchmark on QNX under CPU hog + `hogs`; histograms; compare host-Linux numbers as baseline | Claude |
| Tue Dec 8 | Dashboard polish (athrix palette, Instrument Serif / Geist / Geist Mono); scenario scripts (network stall, controller crash, joint-limit breach, no-fly zone) | Claude |
| Wed Dec 9 | Codelab draft (docs/codelab): 6 steps, 3Blue1Brown-style diagrams (Manim or SVG), each step runnable in QEMU | Claude + Sylvie |
| Thu Dec 10 | Codelab dry run from a clean QEMU image; fix every snag; record terminal captures | Sylvie |
| Fri Dec 11 | Demo video: script locked, screen captures from QEMU, Manim explainer segments, voiceover draft | Sylvie + Shiva |
| Sat Dec 12 | Video edit v1 (< 2:50); Devpost description draft naming QNX-specific files/functions | Sylvie |
| Sun Dec 13 | Shiva reviews video + description + codelab; fixes | Shiva / Sylvie |
| Mon Dec 14 | Freeze. Tag v1.0. Shiva makes repo public, uploads video to YouTube (public) | Shiva |
| Tue Dec 15 | Shiva submits on Devpost by 6:00 PM IST (hard deadline Dec 16, 12:30 AM IST) | Shiva |

## Demo video plan (target 2:45)

1. 0:00-0:15 Hook: arm moving toward a vessel; the link drops; the arm keeps going on Linux-style "best effort". Freeze frame.
2. 0:15-0:40 The idea in one diagram (Manim): teleop -> armsim -> sentinel, pulses and deadline timers, `/dev/sentinel`.
3. 0:40-1:40 Live on QNX 8.0 in QEMU: normal run; inject network stall -> HOLD in < X ms; `slay` the controller -> SAFE_STOP; CPU hog -> sentinel still on time; `cat /dev/sentinel`.
4. 1:40-2:15 Numbers: reaction-latency histogram under load (QNX) vs host baseline; worst case, not average.
5. 2:15-2:35 Why it matters: surgical/assistive teleop market, IEC 62304 / ISO 14971 framing (honest: not certified).
6. 2:35-2:45 Repo + codelab URL. Original music only (or none).

## Submission checklist

- [ ] Repo public (Shiva's OK), MIT licence shown in About, topics set
- [ ] README: QNX 8.0, QEMU x86_64, qcc toolchain, exact build/run steps, verified from clean clone
- [ ] QNX build files committed (`qnx/`, `Makefile` QNX target), proof output / screenshots from QEMU
- [ ] Description lists QNX-specific files and functions (ChannelCreate, MsgSend/MsgReceive, MsgSendPulse, SIGEV_PULSE timers, resmgr)
- [ ] Video < 3:00, public on YouTube, no third-party trademarks or music
- [ ] Codelab URL (docs site or repo `docs/codelab`) in the bonus field
- [ ] Category: Robotics & Medical
- [ ] Submitted by Shiva on Devpost before Dec 15, 6:00 PM IST
