# N36: RTC/SD tracking with an M2 absolute encoder

N36 is derived from `N34_rtc_sd_pwm_BNO055_WIP` at repository commit
`1f214b38a5af322c932c6e5059fc260a6ff26146`. N34 and N35 are unchanged.
N35 is the separate button/GPIO experiment, not the next tracking application:
its initial commit `153f22b` calls it WIP, and its latest code toggles GPIOs.
N34 is the latest BNO055/RTC/SD/PWM tracking branch in this repository, but is
itself named WIP; this copy does not establish that it is deployed or qualified.

This version uses the existing public
[M2Encoder host library](https://github.com/bakemocho/m2-absolute-encoder-i2c-host)
at `b0f9fc090717ce60a6398ac89280359b48dff5a7` (0.4.0). The dependency is pinned,
not vendored. It requires **protocol 1 / core 0x0E**; the old 0x07 interface is
rejected. This sample contains no sensor decoder or sensor firmware.

## Changes from N34

| N34 feature | N36 behavior |
| --- | --- |
| M5Stack Core ESP32, GPIO 5 PWM, 100 Hz, 8-bit duty 16 | Retained, with physical output disabled by default |
| PCF8563 RTC and `/info_sun_angle.csv` on SD | Retained; UTC, ordered/finite rows, bounded parsing and expiration |
| BNO055 at 0x28 | Display-only heading/calibration; never an automatic substitute for encoder feedback |
| Estimated angle increment after a pulse | Replaced by encoder feedback; no assumed degrees per pulse |
| Button A aligns the estimate to the target | A now stops; it does not change angle or origin |
| Button B selects sensor mode | B explicitly arms, subject to valid encoder and sun inputs |
| Button C toggles continuous motion | C now stops; continuous unobserved motion is not retained |
| Blocking 200 ms motor pulse | Foreground pulse state machine, nominal limit 200 ms |
| BNO055 I2C calls from Ticker | Serialized with RTC/encoder reads in `loop()` |
| Large commented-out BMM150/legacy code | Omitted from N36; original remains in N34 |

The BNO heading retains N34's +90 degree display convention. That is a mounting
convention in this sample, not a universal BNO055 correction. It never silently
sets the encoder origin or establishes true north.

## Build and use

```sh
pio run -d N36_rtc_sd_pwm_M2Encoder
```

No upload is part of the tests. The platform is pinned to espressif32 6.9.0;
the build uses Arduino-ESP32 2.0.17 and the N34 M5Stack board target. M5Stack
0.4.3 is pinned by its official Git commit because that version was unavailable
through the PlatformIO package lookup during validation. It does not
claim compatibility with every Core/Core2/CoreS3 model or Arduino-ESP32 3.x.

The monitor configuration was built successfully with PlatformIO 6.1.19 and
Xtensa GCC 8.4.0+2021r2-patch5: RAM 23,364/327,680 bytes and flash
427,497/1,310,720 bytes. No device was flashed. Both output configurations
were also exercised by the host sketch tests below.

Start with the monitor-only configuration. Inspect actual I2C wiring, voltage,
address conflicts, pull-ups, direction, driver behavior and mechanical travel
limits before enabling output. GPIO 5 is inherited, not a new pin assignment.
I2C uses SDA 21/SCL 22, 100 kHz and a 30 ms Wire timeout. This does not qualify
clock stretching or any cable length. No extra pull-ups are installed by code.

To enable a bench motor only after those checks, set both
`N36_ENABLE_MOTOR=1` and `N36_ALIGNMENT_CONFIRMED=1` in `platformio.ini`.
Set `N36_ENCODER_OFFSET_DEG` to the measured offset from encoder zero to the
north/east/south/west convention of the sun data. Offset is host configuration;
N36 reads the device's origin-adjusted Position and then applies this host
offset. It does not write the sensor's persistent origin. Default offset zero does not
mean alignment has been established. Then press B to arm. A or C stops; faults
disarm, and recovery from a fault never automatically rearms. An angle the sensor
withholds without a fault is held instead (see "Hold and resolve budget").
Repeated B presses while armed do not restart a pulse or reset the no-motion budget.

N36 attaches to an already configured, running sensor. Configure its fixed or
automatic scan and qualified optical timing with the public host API before
using this sample. N36 does not silently configure/start scanning or store
settings. When the encoder reports NEED MOTION after B, the sample gives a bounded number
of blind forward pulses to get the first angle (10 by default; 0 disables this, and
the shaft must then be turned under a separate supervised procedure). Valid degraded readings remain usable and show a service indication;
an angle the sensor marks valid while its wiring or sensor check is still open
(PROBATION flag) is used as well, as M2Encoder 0.4.0 reports it; PROBATION without
an angle, contradictory status, multiple candidates and invalid ranges stop.

This remains one-way control, matching N34's single PWM output. It will only
move forward toward a target within 5 degrees; it will not take a near-full
revolution to correct a small overshoot. For example 359 to 1 is permitted,
but 2 to 1 requires manual alignment. Reversal/limit-switch/driver interlocks
would need an explicitly specified hardware interface.

## Sun data

The input format is the space-separated output of the repository's
`Document/test_year_sun_az_al-1.py` (despite the `.csv` extension):

```text
0 2026-01-01 00:00:00 30.0 120.0
1 2026-01-01 00:05:00 30.1 121.0
```

These two lines are synthetic format examples, not a solar prediction for a
site. Configure the generating script's date and location separately. Both
RTC and file timestamps must be UTC. No automatic RTC adjustment to compile
time is performed. Invalid/stopped/lost-power RTC disables targets.

The lookup requires an ordered current and following row, no more than 300
seconds apart. It holds the current row until the following one, without
interpolating across north. The target therefore lags the true sun by up to
one row spacing. Near solar noon the azimuth rate is about
15 deg/h x cos(declination) / sin(latitude - declination): at 35 deg N that is
roughly 0.43 deg/min at the equinoxes and 1.1 deg/min at the June solstice, so
300 s rows lag by 2 to 6 degrees, far beyond the 0.4 degree deadband, and even
60 s rows lag by up to about 1 degree. Choose the row spacing so that
spacing x local azimuth rate stays below the deadband (about 20 s at 35 deg N
in June), or accept the lag as a documented tracking error. The world model
moves the sun at 0.003 deg/s, which does not exercise this limit. Future-only data, reversed timestamps, malformed or
overlong lines, out-of-range/non-finite values, gaps, exhaustion and missing SD
do not become valid targets. Reload/restart after repairing the input; there is
no silent seek back to an earlier day. Night (elevation <= 0) disarms.
The scanner consumes at most 1024 bytes per loop and never scans SD while the
policy requests a motor pulse. Searching a large file at startup can take time;
output stays off and a later explicit arm is required.

## Sensor states, diagnostics and scan start

The adapter names the sensor's own states instead of folding them into a bus
error: NOT SCANNING (stopped or unconfigured), SENSOR CONFIG, PROBATION (no
angle while the sensor's own check is open, without a request for motion),
NEED MOTION, TOO FAST and SENSOR RESTART. Only acquisition state 3 (stopped) or
an unconfigured sensor is NOT SCANNING. A running sensor without a lock reports
state 0 (waiting for fresh reads) or 1 (reacquiring) together with NeedMotion,
and N36 reads it as NEED MOTION (NO ABSOLUTE if no flag says why), so B arms
instead of re-configuring a running scan; in a motor build that arm then gives
the blind resolve pulses of "Hold and resolve budget". TOO FAST is core flag 0x80
(`m2enc::TooFast`, M2Encoder 0.2.1): the sensor's edges outran its scan window,
the angle is withheld, and the controller ends any pulse at once and waits out
the gap. The sensor sends it with state 1, so it is checked before the state.
Without that flag (older sensor firmware) a shaft that outruns the scan reads
as a frozen but valid angle, which the no-motion latch would report as a jam. A detected restart re-attaches with
`begin()` on the next read; nothing is re-armed. A NEED MOTION reading with no
sensor fault may, when `N36_RESOLVE_PULSES` is greater than zero, receive that
many blind forward pulses before the controller halts; see "Hold and resolve
budget" below for the defaults.
Choose the budget from the measured shaft speed of the actual installation,
never from a no-load bench figure.

While the reading is unusable or degraded, and never during PWM, the sketch
reads the board diagnostic (reset cause, fault count) and the candidate quality
(dead and suspect sensor counts) once per second and shows them on the display.
The sensor fills the dead and suspect masks only when a CAPTURE completes, and
N36 sends no CAPTURE, so without a completed capture the display shows
`dead=- sus=-` and the log's `dead` field is empty: unknown, not zero.
These are read-only selectors; the sketch still sends no command by default.

`N36_SCAN_PERIOD_US`, `N36_SCAN_SETTLE_US`, `N36_SCAN_BLANK_US`,
`N36_SCAN_STABLE_READS` and `N36_SCAN_INVERTED` describe a qualified scan
profile. With a profile, pressing B on a NOT SCANNING sensor sends
configure-fixed and then start, each with receipt checking (matching command
id and `M2_OK`), one retry with the same id after 500 ms, then failure shown as
SCAN FAILED. It never arms; a second B press arms once the reading is valid.
The sensor refuses a profile outside its FIXED limits (period 1 to 1000 ms,
settling and blanking 10 to 10000 us each, 2 to 32 stable reads, and
10 x (settling + blanking) <= period) with `M2_RANGE`, so the build rejects
such a profile at compile time. For example 20000/2000/500/2 is refused
(10 x 2500 us > 20000 us) and 50000/2000/500/3 is accepted. Choose a period
whose remaining validity outlasts the 50 ms encoder poll: at 20 ms scans the
sensor image 50db0200 reports about 39 to 46 ms, so the tracker would report
STALE right after B; 50 ms scans report about 101 to 121 ms.
Without a profile (the default) B on a stopped sensor does nothing, and the
sensor must be configured and started with the host library separately.

## Hold and resolve budget

A sensor may withhold its angle for a while without being faulty: it needs
motion before it can report (NEED MOTION, NO ABSOLUTE), or the shaft outran its
scan (TOO FAST). N36 used to treat that like any other error: stop, and stay
stopped until B. **It now holds and resumes by itself, and it may move the
shaft forward a little to get the first angle.** The old behaviour is one flag
away.

| Flag | Default | Meaning |
|---|---|---|
| `N36_HOLD_MS` | 5000 | While the angle is withheld and the sensor reports no fault, stay armed with the motor off for this long after the loss's blind pulses end, but never past the loss deadline below; a valid angle resumes tracking without B. After it the stop latches. 0 means no hold: the stop latches once any blind pulses (then counted per arm) are spent |
| `N36_RESOLVE_PULSES` | 10 | Blind forward pulses per loss of the angle while the sensor reports NEED MOTION and no fault. 0 means the shaft never moves without a valid angle, as before |
| `N36_RESOLVE_TOTAL` | 30 | The most blind pulses one press of B may ever give |
| `N36_RESOLVE_PULSE_MS` | 100 | Length of one blind pulse, 1 to 200 ms |
| `N36_WAIT_DEG` | 2.0 | Overshoot ahead of the sun that is waited out instead of stopping with ALIGN MANUALLY, 0 to 30 degrees |

A loss of the angle latches no later than `N36_RESOLVE_PULSES` x (`N36_RESOLVE_PULSE_MS`
+ 800 ms gap) + `N36_HOLD_MS` after it began, however NEED MOTION, NO ABSOLUTE and TOO FAST
alternate: 14.0 s with the defaults (10 x (100 + 800) ms + 5000 ms), and `N36_HOLD_MS` with
`N36_RESOLVE_PULSES=0`. When the blind pulses run back to back the hold after the last pulse
and its gap is the full `N36_HOLD_MS`; when other readings delay the pulses, the deadline wins.

To get the earlier behaviour, build with
`-D N36_HOLD_MS=0 -D N36_RESOLVE_PULSES=0`. One exception, at night or without sun
data: with no angle from the start both stop, but the earlier build shows NEED MOTION,
NO ABSOLUTE or TOO FAST and this one NIGHT or NO SUN DATA; and when the angle is lost
during a tracking pulse or its 800 ms gap, the earlier build waits out the gap and
resumes if the angle and the sun data both return, while this one stops at once.

Never held, with any setting: a bus error, a sensor fault (degraded or bit
fault), a sensor restart, PROBATION without an angle, NOT SCANNING, SENSOR
CONFIG, a stale reading, NO MOTION, ALIGN MANUALLY, NIGHT and NO SUN DATA. These latch until B.
NIGHT and NO SUN DATA are checked also while the angle is missing, before any blind
pulse or hold, with the same test as with an angle: no blind pulse runs at night or
without valid sun data. A sensor fault keeps its own reason.

Blind pulses move the shaft without a measured angle, and this drive cannot
back up. They run only with both motor flags set and only after B. The
defaults give one second of motor per loss: about 0.4 to 1.2 degrees at the
shaft speeds the world model uses, inside the default `N36_WAIT_DEG`. That is
a guess until the loaded shaft speed is measured. Then size them together:

- travel per blind pulse = `N36_RESOLVE_PULSE_MS` times the loaded shaft speed
  (the flight log gives it);
- `N36_RESOLVE_PULSES` times that travel should cover what the sensor firmware
  needs before it reports an angle;
- `N36_WAIT_DEG` must be at least that total, or the first valid angle after a
  resolve is further ahead of the sun than the controller will wait for.

A blind pulse that the sensor cuts short with TOO FAST (the shaft outran the
scan) is stopped at once and still counts against both budgets, so a shaft too
fast for the scan gets at most `N36_RESOLVE_PULSES` short blind pulses per loss.
A pulse that began blind never teaches the learned pulse length or shaft rate,
since its start angle is unknown, however it ends: at length, cut short, stopped
when the angle appears, or with the angle appearing and lost again in the same
pulse; it also drops a measurement still pending from the
tracking pulse before it.

The world-model and sketch tests cover hold, both budgets, the first angle by
blind pulses, resume without B from inside the hold after the blind pulses have
ended, a tracking pulse that loses the lock, and night or no sun data without an
angle. They reject the 17 mutants of
them in `test/run_world.py` (the names starting with `resolve_`, `hold_`,
`loss_` and `blind_`), and four sketch builds with `N36_HOLD_MS` 0 or 1, motor
off and on, must fail: there the tracker latches without a hold. The sensor
model is a status flag that clears after a set travel; it is not the sensor
firmware, and nothing here was run on hardware.

## Pulse sizing, overshoot and settling

The pulse length is learned, not assumed. Each arm starts with the 20 ms
minimum pulse; after the 800 ms gap the encoder reports how far the shaft
moved, the controller keeps a degrees-per-millisecond estimate, and the next
pulse is sized to 70 % of the remaining angle, never above the 200 ms maximum.
A pulse with no measurable motion (under one 0.2 degree cell) doubles the next
one. Overshoot up to 2 degrees becomes WAIT SUN: the motor stays off, the
controller stays armed, and tracking resumes when the sun passes. Beyond that,
ALIGN MANUALLY. With a fast shaft the reachable accuracy is bounded by the
minimum pulse times the loaded shaft speed, which must be measured on the
installation.

If the sensor loses lock during a tracking pulse (NEED MOTION, NO ABSOLUTE or
TOO FAST) the pulse ends at once and the controller waits out the 800 ms gap;
only then may blind resolve pulses follow, if the budget allows. A tracking
pulse is never continued as a blind pulse, and it does not count against the
budget. Without blind pulses an unusable reading after the gap still halts, or
is held. Bus, firmware and scan-state errors halt
immediately as before.

## Flight log and task watchdog

`/n36_log.csv` on the SD card receives a header with the ESP32 reset reason and
one row per encoder sample: time, UTC, angle, validity, controller reason,
target, PWM state, pulse length, learned rate, resolve pulses, reset cause,
fault count and dead sensors. Rows are buffered in RAM and written only while
no pulse is requested; a full buffer drops the oldest rows. From the angle
column during and after pulses the loaded shaft speed can be read.

The ESP32 task watchdog (`N36_WDT_S`, 3 s) reboots the board if `loop()` stops
running. After a reboot GPIO 5 has no LEDC output until `setup()` configures
it, and `setup()` drives it LOW first. This narrows the software-stall case; it
is not an independent stop circuit.

## Software limits, not machine safety ratings

The sample policy caps freshness at 150 ms after the adapter read and also
honors the shorter remaining device TTL. Both I2C reads are charged against
that TTL, rounded down with a 1 ms phase margin. It uses learned pulses of 20 to 200 ms,
800 ms minimum pulse gaps, 0.4 degree deadband, and a no-motion latch after
2000 ms cumulative requested PWM with less than 0.5 degree progress. The initial
1000 ms no-motion setting falsely stopped the low-speed/backlash model; the
2000 ms policy passes the documented model range. These are configurable
engineering choices, not measured actuator or sensor limits.

The no-motion threshold is 2.5 sensor cells (0.2 degree cells), so a
two-cell edge flicker of a stationary shaft cannot keep resetting the
no-motion budget; it is not a single-pulse movement requirement. A motionless read at an already-reached target is not
necessarily detectable if a faulty device keeps issuing plausible frames.
The current interface checks payload CRC and remaining validity, but neither
proves physical sensor health. Do not use this sample as a
safety interlock or as evidence of compatibility with a different firmware.

Pulse and timeout enforcement occurs when foreground code runs. I2C/framework
latency or a stuck CPU can extend output beyond the nominal limit. Slow SD,
BNO and LCD work is excluded while requesting PWM, but an independent hardware
stop/enable interlock is still required for hazardous machinery. No hardware
watchdog or emergency-stop circuit is implemented by this sample.

## Reproduce the world-model tests

```sh
git clone https://github.com/bakemocho/m2-absolute-encoder-i2c-host.git /tmp/m2-host
git -C /tmp/m2-host checkout b0f9fc090717ce60a6398ac89280359b48dff5a7
python3 N36_rtc_sd_pwm_M2Encoder/test/run_world.py /tmp/m2-host
```

Use an unused checkout path if `/tmp/m2-host` already exists. The runner refuses
a different or dirty library version and makes temporary test binaries only.
It compiles the real, unmodified library with the N36 production adapter and
policy. It also executes N36's actual `setup()`/`loop()` against mocked M5Stack,
SD, RTC, BNO055, PWM and Wire interfaces, in monitor and enabled configurations.
No motor/device is connected and no network access occurs in the test runner.

The physical model integrates a rotating object's independent angle from PWM,
with speed, first-order inertia, initial backlash and optional jam. The sun is
an analytic moving target, not a measured/astronomically qualified ephemeris.
The synthetic sensor quantizes that angle into protocol-1 Status/Position frames;
it never copies the target into the measurement. The BNO stub deliberately
disagrees with the encoder to check that it cannot override the feedback.

The suite covers a PROBATION case (the sensor marks every angle valid while
its wiring check is open, as after a power-up), six speed/inertia combinations (0.4/0.8/1.2 deg/s and
20/80 ms, initial 0.1 degree backlash), four fast-shaft cases (10 and 40 deg/s
with an assumed 5 deg/s sensor lock ceiling; a lost lock is sent as the sensor
firmware builds the frame, state 1 without an angle, with TOO FAST while outrun;
"re-lock at rest" is an optimistic bound the product firmware does not
implement, it needs two corroborating transitions of slow motion, so the
firmware-like case is the one without re-lock, where the default policy halts
on NEED MOTION after bounded motion and the 5 s hold), NACK/short-read
recovery and jam/frozen register cases; unit cases add north wrap, stale data, night, STOP, no rearm,
bad firmware/status/range, CRC corruption, origin adjustment, device TTL and
expiry during the second read, and sun-table boundaries. ASan/UBSan check host runs.
Thirty-three separately compiled gate-removal mutants must fail at runtime, not merely
fail compilation. `test/validation.json` records the observed result and source
hashes. Model error/PWM timings are not hardware specifications, all-input
proof, ESP32 instruction timing or sensor-firmware emulation.

## Remaining validation before use

- Actual sensor protocol 1 / core 0x0E compatibility and independent angle reference.
- Real M5Stack bus timing, RTC/SD behavior, electrical and motor-off behavior.
- Installation offset, motor speed/direction/limits, inertia/backlash under load,
  outdoor disturbances and shutdown behavior.

Do not infer these from a passing host test or a successful ESP32 build.
