# What is left for Shiva (as of Fri Dec 11, 2026)

Everything that an agent may do is done: code, tests, QNX stubs check, the capture/fill/deploy
scripts, the silent video cut, the codelab and the Devpost text. What is left needs **your
accounts, your licence, your QNX machine, your voice and your submit button**. Agents create
no accounts, accept no licences, publish and submit nothing.

> **Update Sat Dec 12, 2026 (IST): steps a to e are done by Sylvie on her box.** QNX SDP 8.0 was
> installed with the QNX Software Center CLI into `~/qnx800` (qcc 12.2.0), a QEMU x86_64 image was
> built with `mkqnximage`, `make TARGET=qnx` builds clean with `-Werror` (one resmgr fix), the
> capture ran on the VM and `qnx-fill-docs.py` filled 24 of 25 markers (raw files in `docs/qnx-run/`).
> **Every QNX timing is from an emulated QEMU VM with no KVM** and the docs say so next to each
> number; scenarios used the `ci` profile (strict output kept too). Still yours: f (optional
> live re-record, **done 2026-12-12 by Sylvie, see step f**), g, h, i, j.
>
> **Update Tue Dec 15, 2026 (IST):** the repository is already **public** and GitHub detects the
> **MIT licence** (step h, checked with `gh repo view`); only the About topics are not set yet
> (optional). Left for you: **g** (voiceover), **i** (YouTube, then paste the URL into
> `docs/devpost/SUBMISSION.md`), **j** (Devpost).

**Hard deadline:** Devpost closes **Wed Dec 16, 12:30 AM IST** (Dec 15, 2:00 PM EST).
**Our deadline:** submitted by **Tue Dec 15, 6:00 PM IST**.

| Step | What | Time | Do by (IST) |
| --- | --- | --- | --- |
| a | myQNX account, free licence, QNX Software Center, SDP 8.0 | 1.5–3 h (mostly download) | **Sat Dec 12, 12:00 PM** |
| b | QEMU image with `mkqnximage` | 30–45 min | Sat Dec 12, 6:00 PM |
| c | `make TARGET=qnx` | 15 min (+ fixes, see c) | Sat Dec 12, 8:00 PM |
| d | `scripts/qnx-deploy.sh` (build, deploy, capture, fetch) | 30 min, ~15 of them unattended | **Sun Dec 13, 12:00 PM** |
| e | `python3 scripts/qnx-fill-docs.py` + review + commit | 45 min | Sun Dec 13, 3:00 PM |
| f | Re-record the live shots on QNX (optional but strongly advised) | 1–2 h | Sun Dec 13, 9:00 PM |
| g | Record the voiceover, mix it in with one `ffmpeg` command | 1 h | Mon Dec 14, 1:00 PM |
| h | Repository public, MIT in About, topics | 10 min | Mon Dec 14, 6:00 PM |
| i | Upload the video to YouTube, **Public** | 30 min | Mon Dec 14, 9:00 PM |
| j | Submit on Devpost | 45 min | **Tue Dec 15, 6:00 PM** |

If a step slips, keep the order; the buffer between Dec 15, 6 PM and the hard deadline is for
emergencies only.

---

## a. Account, licence, QNX Software Center, SDP 8.0 (by Sat Dec 12, 12:00 PM IST)

**Which machine: the Ryzen 5900HX laptop, not the M1 Max Mac.** QNX SDP 8.0 does not run on
macOS, and not on ARM hosts at all: the SDP 8.0 quickstart says *"QNX SDP 8.0 doesn't support
macOS"* and *"isn't supported on host systems that use ARM processors"*
(<https://qnx.com/developers/docs/8.0/com.qnx.doc.qnxsdp.quickstart/topic/install_host.html>);
the release notes list Windows 11 / 10, Ubuntu 22.04 / 20.04 and RHEL 9
(<https://www.qnx.com/developers/docs/relnotes8.0/com.qnx.doc.release_notes/topic/sdp8_rn.html>).
Use **Ubuntu 22.04 on the 5900HX** (native install or dual boot; the QEMU and `mkqnximage`
steps and all our scripts assume an x86_64 Linux host with KVM). Windows 11 on the same machine
can run the SDP, but our scripts and the QEMU steps are written for Linux, so prefer Ubuntu.
The Mac stays useful for editing, YouTube and Devpost.

1. Create a myQNX account (or sign in); the sign-in / register link is on
   <https://www.qnx.com/getqnx>.
2. Open <https://www.qnx.com/getqnx> ("Free Access to QNX SDP 8.0 for Non-Commercial Use"),
   signed in. Read and accept the non-commercial licence terms, then get the free licence.
3. Download and install the **QNX Software Center** for your host OS from your myQNX
   account / the QNX download pages.
4. In the QNX Software Center: add (deploy) your licence, then install **QNX Software
   Development Platform 8.0** into `~/qnx800` (the location the codelab and our scripts assume).
   The QSC user's guide says to *"click Add Installation"* and that *"You need a valid license
   key to install QNX SDP"*
   (<https://qnx.com/developers/docs/qsc/com.qnx.doc.qsc.user_guide/topic/install_qnx_sdp.html>),
   so do it after the licence shows up in your myQNX account (it may take a little while).
5. Check:
   ```sh
   source ~/qnx800/qnxsdp-env.sh
   which qcc mkqnximage          # two paths under ~/qnx800
   qcc -V 2>&1 | grep gcc_ntox86_64
   ```
6. If anything went wrong on the way (an error message, a menu that was not where the docs
   said), write it down in a line or two: it goes into `notes/snags.md` at step e.

## b. QEMU image (by Sat Dec 12, 6:00 PM IST)

Ubuntu host packages (from the QNX QEMU quick-start page, also in the codelab, step 0.3):

```sh
# Ubuntu 22.04
sudo apt install qemu qemu-system-x86 qemu-kvm libvirt-daemon-system libvirt-clients bridge-utils
# Ubuntu 24.04
sudo apt install qemu-system qemu-utils qemu-user qemu-user-binfmt qemu-block-extra libvirt-daemon-system libvirt-clients libguestfs-tools bridge-utils
sudo mkdir -p /usr/local/etc/qemu /etc/qemu
sudo sh -c 'echo "allow virbr0" >> /etc/qemu/bridge.conf'
sudo ln -sf /etc/qemu/bridge.conf /usr/local/etc/qemu/bridge.conf
```

Then:

```sh
source ~/qnx800/qnxsdp-env.sh
[ -f ~/.ssh/id_ed25519.pub ] || ssh-keygen -t ed25519
mkdir -p ~/qnx-target/sentinel-vm && cd ~/qnx-target/sentinel-vm
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --build
mkqnximage --run                 # leave this terminal open (console; quit: Ctrl+A then x)
# second terminal:
source ~/qnx800/qnxsdp-env.sh && cd ~/qnx-target/sentinel-vm
mkqnximage --getip               # prints the VM's IP
ssh root@$(mkqnximage --getip) uname -a    # must print QNX ... 8.0...
```

Reference: <https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html>.
The image has users with deliberately obvious passwords: keep the VM on a private network.

## c. Build for QNX (by Sat Dec 12, 8:00 PM IST)

```sh
source ~/qnx800/qnxsdp-env.sh
cd ~/sentinel-rt                 # this repository
git pull
make TARGET=qnx 2>&1 | tee /tmp/qnx-build.log
file build/qnx/bin/sentinel      # ELF 64-bit ... x86-64 (QNX)
```

This is the **first real `qcc` build** of the project. If it fails, do not fight it alone:
`make TARGET=qnx WERROR=` usually still produces binaries (warnings stay visible), and send
`/tmp/qnx-build.log` to Sylvie so an agent can fix the sources. Note anything that needed a fix
in two lines: it goes into `notes/portability.md` (step e).

## d. Deploy and capture: one command (by Sun Dec 13, 12:00 PM IST)

With the VM running (step b) and the SDP environment sourced:

```sh
cd ~/sentinel-rt
scripts/qnx-deploy.sh            # or: scripts/qnx-deploy.sh <vm-ip>
```

It rebuilds, copies everything to `/data/home/root/sentinel-rt` on the VM, runs
`scripts/qnx-capture.sh` there as root (tests, the codelab watchdog, stall / hog / wedge /
crash, `/dev/sentinel`, the 11 scenarios, the benchmark 2 x 500 stalls), records the dashboard
while it runs, takes a screenshot of the dashboard fed live by the VM, and copies all of it to
`build/qnx-capture/<time>/` (symlink `build/qnx-capture/latest`). About 15 minutes; leave the
machine alone while the benchmark runs. At the end it lists any step that exited non-zero.

Check the platform strip in `build/qnx-capture/latest/dashboard-qnx-live.png`: it must say
`QNX ... native`. If the dashboard stays empty, the VM cannot reach the host on UDP 47000:
re-run with `SRT_HOST_IP=<host address the VM can reach> scripts/qnx-deploy.sh`.

## e. Fill the docs (by Sun Dec 13, 3:00 PM IST)

```sh
mkdir -p build/qnx-capture/latest/notes
# optional, two or three lines each, in your words:
#   notes/portability.md  what the first qcc build / run needed fixing ("No source changes were needed." if none)
#   notes/snags.md        errors you hit while installing / building / running, with the fix
python3 scripts/qnx-fill-docs.py build/qnx-capture/latest
python3 scripts/qnx-fill-docs.py --check      # lists what is still open
git diff --stat && git add docs SHIVA-STEPS.md && git commit -m "QNX 8.0 run: captured outputs"
```

The filler pastes every real output into the codelab, the Devpost text and the video script,
removes the "Draft: host data" banners it covers, copies the raw files to `docs/qnx-run/`,
draws `docs/codelab/assets/latency-qnx.svg`, and fills `[N]` / `[max]` in the video script and
`voiceover.srt`. It refuses a capture that did not run on QNX. **Read the diff**: if a number
is bad (a failed scenario, a max over the claim), the text says so; do not edit it away.

Afterwards `--check` listed one open marker, `script-live` (re-recording the live video shots, step f);
step f is now done, so `--check` reports 0 open markers.

## f. Re-record the live shots on QNX: DONE (Sat Dec 12, 2026 IST, by Sylvie)

Shots 4 to 9 of `docs/media/video/sentinel-rt-demo-silent.mp4` are now QNX 8.0 footage, from one live run on the
emulated VM (QEMU, **no KVM**, labelled on every frame). The terminal text is the real output; the dashboard
replays the telemetry recorded from that run, and its flag says "REPLAY OF A RECORDED QNX RUN" (not live). The
platform strip reads "QNX 8.0.0 · emulated QEMU, no KVM". The recording is in
`docs/media/video/qnx-live/`; rebuild with `scripts/make-video-qnx.sh`. The shot 4 voiceover line was changed to
match ("replays telemetry recorded from the target during a live run"). The `script-live` marker is gone.
Nothing is left for you here except recording the voiceover (step g).

## g. Voiceover (by Mon Dec 14, 1:00 PM IST)

Read the lines in `docs/media/video/voiceover.srt` (timed to the cut), plus your own ~20-word
intro over the title card. Quiet room, one take per shot. Export `voiceover.wav`, then:

```sh
ffmpeg -i docs/media/video/sentinel-rt-demo-silent.mp4 -i voiceover.wav \
       -map 0:v -map 1:a -c:v copy -c:a aac -b:a 160k -shortest sentinel-rt-demo.mp4
```

Check: plays to the end, under 3:00 (`ffprobe sentinel-rt-demo.mp4`), no music.

## h. Repository public (by Mon Dec 14, 6:00 PM IST)

**Visibility and licence: done** (public, MIT detected, checked 2026-12-15). Still open, optional: the
About topics below.

GitHub → the repository → Settings → General → Danger zone → **Change visibility → Public**.
Then on the main page, About (gear icon): description "Bounded-time safety stops for
teleoperated robot arms on QNX 8.0", topics `qnx`, `qnx8`, `rtos`, `real-time`, `robotics`,
`safety`, `watchdog`, `qemu`, `codelab`. Check the About box shows **MIT license** (it reads
`LICENSE`). Open the repo in a private window to confirm it is visible.

## i. YouTube (by Mon Dec 14, 9:00 PM IST)

Follow "YouTube upload" in `docs/video/SCRIPT.md` (pre-flight section): title, description,
not made for kids, upload `voiceover.srt` as captions, wait for the copyright check, visibility
**Public**, open the link logged out, check the length shows under 3:00. Paste the URL into
`docs/devpost/SUBMISSION.md` (Links table) and commit.

## j. Devpost (by Tue Dec 15, 6:00 PM IST)

Copy each field from `docs/devpost/SUBMISSION.md`:

- category **Robotics & Medical**;
- opt into **Best Codelab / Tutorial** (codelab URL:
  `https://github.com/StardustModulator/sentinel-rt/blob/main/docs/codelab/CODELAB.md`) and
  **Best use of QNX-specific Technologies** (the pitch text from SUBMISSION.md);
- repository URL, YouTube URL;
- your two decisions in SUBMISSION.md: keep or drop the AI-assistant sentence (and the
  `claude-code` tag), and the team details.

Run the pre-submit checklist at the end of SUBMISSION.md, submit, and open the public project
page in a private window.

---

## If the licence or the SDP is not there in time

> **No longer applies (Dec 15):** the QNX 8.0 build and run exist (`docs/qnx-run/`, emulated QEMU,
> no KVM) and the docs report them. Kept for the record.

The rules ask for a project **built for and running on QNX 8.0** (QEMU is fine) with proof in
the repository and a video of it running on the target. Our host evidence does not meet that:
everything we have today runs on Linux, and `make qnx-check` is only a syntax check against
stub headers. So:

- **The licence is required.** Get it first (step a); the free non-commercial licence is meant
  for exactly this. If the licence request is pending, check your myQNX account and email the
  same day; do not wait until Dec 14.
- If you hit a blocker you cannot solve by **Sun Dec 13, 9:00 PM IST**, steps d–f can be
  squeezed into Mon Dec 14 morning (the scripts make it about one hour), at the cost of the
  re-record.
- If there is still no QNX run on **Tue Dec 15, 12:00 PM IST**, you decide whether to submit
  anyway. If you do, the text must say plainly that the project has not run on QNX yet: keep
  the "Draft: host data" banners, the "QNX status" line in Limitations as it is, and the video's
  on-screen "Linux host replay" labels. Never present host output as QNX output.
