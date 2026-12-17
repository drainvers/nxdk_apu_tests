# APU loop-offset test XBEs (xemu issue #361)

These XBEs reproduce the hang from
[xemu #361](https://github.com/xemu-project/xemu/issues/361) (the Deadly Skies
attract demo) without needing the game. Each one sets up a single looping
buffer voice in the MCPX APU voice processor. In two of them the loop offset
(LBO) lies past the buffer's end offset (EBO). Deadly Skies (PAL) and
Airforce Delta II (NTSC-J) set up their looping missile alert sound this way,
with LBO = `0xFFFFFF`. Airforce Delta Storm (NTSC-U) uses LBO = 0 for the same
sound.

**Why xemu hangs.** When a looping buffer reaches EBO, xemu rewinds CBO to LBO.
If LBO is past EBO, CBO lands past the end again, so the voice never produces
another sample, yet stays active. xemu's sample fetch loop retries such a
voice forever while the APU lock is held, and the next guest write to the APU
then blocks the CPU thread with QEMU's global lock held. The whole emulator
freezes, QMP included.

**The fix** (`apu/vp: Loop from buffer start when the loop offset is past its
end`, proposed for #361) restarts the loop from the start of the buffer
(CBO = 0) when LBO is past EBO. CBO then always lands inside the buffer, so
the voice keeps looping and the hang can't occur. Without the fix, both
LBO-past-EBO variants freeze xemu within a second of starting. With it, all
three loop and print `RESULT: PASS`.

## Variants

| Variant        | LBO        | EBO        | What it checks                                         |
| -------------- | ---------- | ---------- | ------------------------------------------------------ |
| `control`      | `0x000000` | `0x0007FF` | An ordinary loop. The voice must wrap inside the buffer. |
| `lbo_past_end` | `0x000800` | `0x0007FF` | LBO one sample past EBO, the smallest bad value.       |
| `lbo_ffffff`   | `0xFFFFFF` | `0x0007FF` | LBO = 0xFFFFFF, the value Deadly Skies writes.         |

All three variants share their code in
[common/apu_loop_test.c](common/apu_loop_test.c). Each variant's `main.c`
only defines `TEST_NAME` and `TEST_LBO` and then includes that file.

## What the test does

1. Finds the APU through PCI config space (device 00:05.0, id `10DE:01B0`) and
   maps its MMIO BAR.
2. Stops the APU and holds the GP and EP DSPs in reset. Then points the voice
   processor at a voice array, an SGE table and one 4 KiB page of 16-bit mono
   PCM (a triangle wave), all in contiguous uncached memory.
3. Programs voice 128 (a 2D voice) through the front-end PIO methods, the
   same path DirectSound uses: buffer format S16 mono with LOOP set, pitch 0
   (48 kHz), CBO 0, EBO 0x7FF and LBO from the variant. It then turns the
   voice on and starts the APU.
4. For 3 seconds, polls the global sample counter (`XGSCNT`) and the voice's
   current offset (CBO) every 5 ms. The voice processor writes CBO back to
   the voice structure in memory. A trace row is printed every second.
5. **Long run, only if CBO is still climbing past EBO.** If the voice
   processor treats CBO as a plain 24-bit counter, a voice that rewinds to an
   LBO past EBO keeps counting up and only wraps at `0xFFFFFF`. From LBO
   `0x800` that takes about 349 seconds at 48 kHz, far longer than step 4
   watches. So in that case (and only then) the test keeps polling for up to
   7 minutes. It shows a row every 30 seconds, and logs a row every second
   plus every backwards jump of CBO. It stops early once CBO wraps (after
   watching 5 more seconds), when the voice stops, or when CBO stops moving,
   and prints a `long run verdict:` line. On xemu with the fix this step
   never runs.
6. Sends a `SET_CURRENT_VOICE` + `VOICE_LOCK` method pair. On an unfixed xemu
   this is the call that never returns. The text
   `probing VOICE_LOCK; if nothing follows, the emulator deadlocked` is
   printed first, so a frozen screen is easy to read.
7. Stops the APU and prints the result. The XBE then sits on that screen.

Pass criteria:

- `control`: the APU ran, the sample counter never stalled for 1 second or
  more, and CBO wrapped at least once while staying within 0..EBO.
- `lbo_past_end` and `lbo_ffffff`: the APU ran and the sample counter never
  stalled. What the voice did is only printed (the `observed:` line), because
  how real hardware handles LBO > EBO is unknown (see the caveats below).

## The log file

Each run writes `E:\xemu361\<variant>.txt` on the hard drive (for example
`E:\xemu361\lbo_past_end.txt`), replacing the file from the previous run of
that variant. The test mounts `E:` itself, so the log goes to the same place
whether the XBE runs from the hard drive, a burned disc or a mounted ISO.
The screen shows the path at the top and `log complete: ...` at the end; if
the log can't be written, it says so and the test runs anyway.

The log has:

- the same lines as the screen, including the test revision (`rev 2`);
- the console's kernel version, `XboxHardwareInfo` flags, MCP and GPU
  revisions, and the APU's PCI id and class/revision register;
- the full trace of step 4, one row per 5 ms poll: time, `XGSCNT`, CBO, the
  active flag and the raw `PAR_STATE` and `PAR_OFFSET` words of the voice;
- in a long run, one row per second and every CBO jump.

The trace is kept in memory during step 4 and written afterwards, so disk
writes don't disturb the polling. Writes go straight to disk and are flushed
at each checkpoint, so a hang or crash keeps everything logged up to then.

## Building

Prebuilt ISOs and XBEs are on the repository's
[Releases](https://github.com/drainvers/nxdk_apu_tests/releases/latest) page: `apu_loop_<variant>.iso` for each
variant, and `apu_loop_offset_xbe.zip` with a `xemu361-<variant>/default.xbe`
folder for each. You only need the steps below to build them yourself.

You need Docker or podman. From this directory:

```sh
./build.sh
```

This runs `ghcr.io/xboxdev/nxdk:latest` and builds each variant. The output
for each variant is `<variant>/bin/default.xbe` and
`<variant>/apu_loop_<variant>.iso`. The only expected warning is nxdk's
usual lld note `.edata=.rdata already merged`.

## Running on xemu

Load `apu_loop_<variant>.iso` as the DVD (`dvd_path` in xemu.toml, or
Machine > Load Disc). Results take about 5 seconds to appear.

**About the sound.** With its default settings (`use_dsp` off), xemu plays
the voice processor's output directly instead of going through the DSPs, so
you hear the test tone in xemu even though the test holds the DSPs in reset.
A real console plays nothing (see the next section). The sound in xemu only
reflects what that xemu build does. For example, a build that lets CBO count
past EBO outputs silence there by its own choice, so `lbo_past_end` plays
2048 samples (about 43 ms), then stays silent for about 6 minutes until CBO
wraps. Judge the results by the screen and the log, not by ear.

Results on xemu, Windows build (`./build.sh -p win64-cross`), 2026-12-17:

| Build             | control                   | lbo_past_end                  | lbo_ffffff                    |
| ----------------- | ------------------------- | ----------------------------- | ----------------------------- |
| without the fix\* | PASS, 70 wraps            | **emulator frozen, QMP dead** | **emulator frozen, QMP dead** |
| with the fix      | PASS, 70 wraps            | PASS, 70 wraps                | PASS, 70 wraps                |

\* A build whose `hw/xbox/mcpx/apu/vp/vp.c` is identical to xemu `master` at
`9896f073e7`.

With the fix, all three variants behave the same: CBO stays within 0..EBO and
wraps about 70 times in 3 seconds (0x800 samples per loop at 48 kHz), and the
sample counter advances about 48,000 per second.

Automated check: start xemu with
`-qmp tcp:127.0.0.1:4444,server=on,wait=off`, wait about 25 seconds after
boot, then send `query-status`. A deadlocked emulator does not answer.

## Running on real hardware

Copy `<variant>/bin/default.xbe` to the console (for example into
`E:\Apps\xemu361-<variant>\`; the release zip already has these folders)
and launch it from a dashboard. You can also
burn or mount the ISO. When the result is on screen, copy
`E:\xemu361\<variant>.txt` off the console (most modded dashboards have an
FTP server) and include it in your report. A photo of the screen helps too.
If the log couldn't be written, note the `observed:`, `CBO ...`, per-second
`CBO=` trace and `RESULT` lines instead.

**Expect silence on a real console, for every variant.** The test holds the
GP and EP DSPs in reset, so no audio reaches the speakers, whatever the voice
does. Silence is not a result and doesn't need reporting. The test also
can't tell what the voice would play while CBO is past EBO (silence, or
whatever memory lies past the buffer): it only records where CBO goes, the
active flag and the sample counter.

`control` and `lbo_ffffff` finish in about 5 seconds. `lbo_past_end` also
does, unless CBO keeps climbing past EBO: then it runs the long run (step 5
above) and can take up to 7 minutes. Let it finish. Run `control` first:
if it doesn't loop on hardware, the test's APU setup is wrong (see the
caveats) and the other two results don't mean anything.

The hardware results are the point of the two LBO > EBO variants. Nobody
seems to have documented or measured what the real voice processor does when
a loop restarts past the end of its buffer, so the xemu fix had to pick a
behavior. Possible outcomes:

- It restarts from the start of the buffer: both variants look like
  `control` (about 70 wraps, CBO within 0..EBO). This is what xemu does with
  the fix.
- CBO keeps counting past EBO and wraps at `0xFFFFFF`, as a 24-bit counter
  would. `lbo_ffffff` then looks almost the same as the restart (one extra
  sample per loop), but `lbo_past_end` shows CBO climbing past `0x800`
  during the 3 seconds (`observed: CBO counting up past EBO`). The long run then follows it until it wraps (about
  6 minutes) and reports what happens next, for example `long run verdict:
  wrapped, played the buffer, then went past EBO again`.
- It stays at CBO = LBO and outputs silence (`observed: voice stuck with CBO
  past EBO`, CBO not moving).
- It stops the voice (`observed: voice stopped (inactive)`).
- It does something else, which the CBO trace should show.

If hardware shows anything other than the first outcome, the xemu fix should
be changed to match it.

## Caveats

- **The `SECTL` value is a guess.** The test starts the APU by writing
  `0x18` (both bits of the `XCNTMODE` field) to `NV_PAPU_SECTL`. xemu only
  checks that this field is non-zero; the correct value for real hardware is
  not documented anywhere I could find. If `observed: APU never advanced`
  shows on hardware, this is the first thing to change.
- **The register sequence comes from xemu's model.** Offsets, method numbers
  and bit layouts are copied from xemu's `hw/xbox/mcpx/apu/apu_regs.h`, and
  the setup order follows what xemu needs. It has not been checked against
  hardware or against what DirectSound does. In particular, real hardware may
  need more setup (FE control bits, SE/VP enable bits) than xemu does.
- **The DSPs are held in reset.** The GP and EP DSPs are kept in reset, so no
  mixed audio reaches the output; the test only looks at the voice
  processor. On hardware you should hear nothing; in xemu you may hear the
  tone (see "Running on xemu").
- **The test takes over the APU.** It does not restore the APU's previous
  state. Reboot the console afterwards before running anything else.
- **The screen holds 43 lines.** The report is drawn with an 8x8 font
  (`common/text8x8.c`, using the public-domain font8x8 from nxdk) instead of
  nxdk's `debugPrint()`, which fits about 25 lines. The screen holds 43
  lines of 73 characters and clears itself when it fills, so keep the whole
  report, including a full long run, within that if you edit the messages.
  The log file has no such limit.
