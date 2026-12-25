#include <stdio.h>
#include <stdlib.h>
#include <limits>
#include "EncoderInput.h"
#include "ScanControl.h"
#include "SunTable.h"
TwoWire Wire;
uint32_t fake_ms=0, fake_pwm=0, fake_bus_us=0; int fake_reset_reason=0;
#include "SensorFrame.h"
static unsigned checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static void registers(TwoWire& bus, float angle) { sensorFrame(bus,n36::wrap(angle)); }
static n36::Observation obs(float angle, uint32_t now) {
    n36::Observation o; o.valid = true; o.degrees = angle; o.at_ms = now;
    return o;
}
static n36::SunTarget sun(float angle, float altitude = 30) {
    n36::SunTarget s; s.azimuth = angle; s.elevation = altitude; s.valid = true; return s;
}
// Every stop latched until B, as N36 did before hold became the default.
static n36::Policy latched() { n36::Policy p; p.hold_ms = 0; return p; }
static void adapter_tests() {
    TwoWire bus; m2enc::M2Encoder encoder(bus); registers(bus,120);
    CHECK(encoder.begin()==m2enc::Ok);
    auto o=n36::readEncoder(encoder,0,2); CHECK(o.valid && fabs(o.degrees-122)<.001);
    bus.nack=true; o=n36::readEncoder(encoder,0,0); CHECK(!o.valid && !isfinite(o.degrees));
    registers(bus,120); bus.short_read=true; CHECK(!n36::readEncoder(encoder,0,0).valid);
    registers(bus,120); bus.corrupt=true; CHECK(!n36::readEncoder(encoder,0,0).valid);
    for(uint8_t version : {0,7,13,255}) {
        registers(bus,120); bus.status[24]=version;
        CHECK(n36::readEncoder(encoder,0,0).error==n36::Reason::Firmware);
    }
    for(uint8_t flag : {uint8_t(m2enc::ConfigurationError),uint8_t(m2enc::NeedMotion)}) {
        registers(bus,120); bus.status[7]|=flag; CHECK(!n36::readEncoder(encoder,0,0).valid);
    }
    // The sensor's own states are named, not folded into BUS ERROR.
    registers(bus,120); bus.status[7]|=m2enc::NeedMotion; o=n36::readEncoder(encoder,0,0);
    CHECK(!o.valid && o.error==n36::Reason::NeedMotion && !o.degraded);
    registers(bus,120); bus.status[7]|=m2enc::NeedMotion|m2enc::Degraded; o=n36::readEncoder(encoder,0,0);
    CHECK(!o.valid && o.error==n36::Reason::NeedMotion && o.degraded);
    registers(bus,120); bus.status[7]|=m2enc::TooFast|m2enc::NeedMotion; CHECK(n36::readEncoder(encoder,0,0).error==n36::Reason::TooFast);
    // Probation with the sensor's valid bit: the sensor calls the angle confirmed, so it is used (M2Encoder 0.4.0).
    registers(bus,120); bus.status[7]|=m2enc::Probation; o=n36::readEncoder(encoder,0,2);
    CHECK(o.valid && fabs(o.degrees-122)<.001 && o.error==n36::Reason::Ok);
    // Probation without an angle and without NeedMotion is named.
    registers(bus,120); bus.status[7]|=m2enc::Probation; bus.status[25]&=uint8_t(~1u);
    CHECK(n36::readEncoder(encoder,0,0).error==n36::Reason::Probation);
    registers(bus,120); bus.status[7]|=m2enc::ConfigurationError; CHECK(n36::readEncoder(encoder,0,0).error==n36::Reason::SensorConfig);
    registers(bus,120); bus.status[6]=3; CHECK(n36::readEncoder(encoder,0,0).error==n36::Reason::NotScanning);
    registers(bus,120); bus.status[25]&=~2; CHECK(n36::readEncoder(encoder,0,0).error==n36::Reason::NotScanning);
    // A running sensor without a lock, as the board reports it: state 0 or 1, never NOT SCANNING.
    for(uint8_t state : {uint8_t(0),uint8_t(1)}) {
        registers(bus,120); unlockedFrame(bus,state); o=n36::readEncoder(encoder,0,0);
        CHECK(!o.valid && o.error==n36::Reason::NeedMotion && !o.degraded);
    }
    // TooFast arrives with state 1 and NeedMotion; it is named, also while the wiring check is open.
    registers(bus,120); unlockedFrame(bus,1,m2enc::TooFast); CHECK(n36::readEncoder(encoder,0,0).error==n36::Reason::TooFast);
    registers(bus,120); unlockedFrame(bus,1,m2enc::TooFast|m2enc::Probation); CHECK(n36::readEncoder(encoder,0,0).error==n36::Reason::TooFast);
    // Probation without an angle: the board asks for travel (NeedMotion), which is what withholds the angle.
    registers(bus,120); unlockedFrame(bus,1,m2enc::Probation); CHECK(n36::readEncoder(encoder,0,0).error==n36::Reason::NeedMotion);
    // A running state without a lock and without a reason flag is not absolute; an unknown state is never NOT SCANNING.
    for(uint8_t state : {uint8_t(1),uint8_t(4)}) {
        registers(bus,120); unlockedFrame(bus,state); bus.status[7]&=uint8_t(~m2enc::NeedMotion);
        CHECK(n36::readEncoder(encoder,0,0).error==n36::Reason::NotAbsolute);
    }
    registers(bus,120); unlockedFrame(bus,3); CHECK(n36::readEncoder(encoder,0,0).error==n36::Reason::NotScanning);
    registers(bus,120); bus.nack=true; CHECK(n36::readEncoder(encoder,0,0).error==n36::Reason::BusError);
    for(uint16_t cell : {uint16_t(1800),uint16_t(65535)}) {
        registers(bus,120); m2enc::em_p16(bus.status.data()+8,cell);
        CHECK(!n36::readEncoder(encoder,0,0).valid);
    }
    registers(bus,120); bus.status[7]|=m2enc::Degraded;
    o=n36::readEncoder(encoder,0,0); CHECK(o.valid && o.degraded);
    CHECK(!n36::readEncoder(encoder,0,NAN).valid);
    registers(bus,359.8f); o=n36::readEncoder(encoder,0,1); CHECK(o.valid && o.degrees<1.1f);
    // Device origin-adjusted angle, plus explicit host mounting offset.
    registers(bus,120); m2enc::em_p32(bus.position.data()+6,119000);
    m2enc::em_p32(bus.position.data()+10,1000);
    o=n36::readEncoder(encoder,0,2); CHECK(o.valid && fabs(o.degrees-121)<.001);
    registers(bus,120); m2enc::em_p32(bus.status.data()+26,50000);
    m2enc::em_p32(bus.position.data()+18,20000);
    o=n36::readEncoder(encoder,0,0); CHECK(o.valid && o.valid_for_ms==19);
    n36::Tracking t; t.observe(o); t.arm(0); t.tick(18,sun(121)); CHECK(t.motorOn());
    t.tick(19,sun(121)); CHECK(!t.motorOn() && t.reason()==n36::Reason::Stale);
    registers(bus,120); bus.latency_us=10000; fake_bus_us=0;
    m2enc::em_p32(bus.status.data()+26,19000);
    CHECK(!n36::readEncoder(encoder,0,0).valid); // Status expires during Position read.
    registers(bus,120); fake_bus_us=0;
    m2enc::em_p32(bus.status.data()+26,50000); m2enc::em_p32(bus.position.data()+18,30000);
    o=n36::readEncoder(encoder,0,0); CHECK(o.valid && o.valid_for_ms==19);
    bus.latency_us=0; fake_bus_us=0;
    registers(bus,120); m2enc::em_p32(bus.position.data()+18,1999);
    CHECK(!n36::readEncoder(encoder,0,0).valid); // Sub-2ms uncertainty must not become 150ms.
    CHECK(bus.command_count==0);
}
static void controller_tests() {
    n36::Tracking t; t.observe(obs(359, 0)); t.tick(0, sun(1)); CHECK(!t.motorOn());
    t.arm(0); t.tick(0, sun(1)); CHECK(t.motorOn() && t.pulseLengthMs() == 20); // adaptive: first pulse is the minimum
    t.observe(obs(359, 10)); t.tick(19, sun(1)); CHECK(t.motorOn());
    t.arm(19); // Repeated arm must not restart the pulse.
    t.tick(20, sun(1)); CHECK(!t.motorOn());
    t.observe(obs(359, 819)); t.tick(819, sun(1)); CHECK(!t.motorOn() && t.reason() == n36::Reason::Cooldown);
    t.tick(820, sun(1)); CHECK(t.motorOn() && t.pulseLengthMs() == 40); // no measurable motion: the pulse doubles
    t.stop(821); t.tick(822, sun(1)); CHECK(!t.motorOn() && !t.armed());
    // Overshoot: within wait_deg the controller waits for the sun, beyond it ALIGN MANUALLY.
    t.arm(822); t.observe(obs(2, 822)); t.tick(822, sun(1));
    CHECK(!t.motorOn() && t.armed() && t.reason() == n36::Reason::WaitSun);
    t.observe(obs(2, 900)); t.tick(900, sun(2.6f)); CHECK(t.motorOn()); // the sun passed: tracking resumes
    t.stop(901); t.arm(901); t.observe(obs(4, 901)); t.tick(901, sun(1));
    CHECK(!t.motorOn() && !t.armed() && t.reason() == n36::Reason::Alignment);
    // Learned rate sizes the next pulse to 70 % of the remaining angle, clamped to [min, max].
    n36::Tracking l; l.arm(0); l.observe(obs(10, 0)); l.tick(0, sun(14)); CHECK(l.motorOn());
    l.observe(obs(10.4f, 20)); l.tick(20, sun(14)); CHECK(!l.motorOn());       // 0.4 deg in 20 ms = 0.02 deg/ms
    l.observe(obs(10.4f, 820)); l.tick(820, sun(14));
    CHECK(l.motorOn() && fabs(l.rateDegPerMs() - 0.02f) < 1e-4f && l.pulseLengthMs() == 126); // 0.7 * 3.6 / 0.02
    l.observe(obs(13.9f, 946)); l.tick(946, sun(14)); l.observe(obs(13.9f, 1746)); l.tick(1746, sun(14));
    CHECK(!l.motorOn() && l.reason() == n36::Reason::AtTarget); // 0.1 deg short is inside the deadband
    n36::Policy fixed; fixed.adaptive = false; n36::Tracking f(fixed); f.arm(0); f.observe(obs(10, 0)); f.tick(0, sun(14));
    CHECK(f.motorOn() && f.pulseLengthMs() == 200);
    auto long_lived=obs(10,0); long_lived.valid_for_ms=500;
    t.arm(0); t.observe(long_lived); t.tick(10, sun(11)); CHECK(t.motorOn());
    t.tick(150, sun(11)); CHECK(!t.motorOn() && t.reason() == n36::Reason::Stale);
    t.observe(obs(10, 151)); t.tick(151, sun(11)); CHECK(!t.armed()); // No auto-restart.
    for (int mode = 0; mode < 4; ++mode) {
        t.arm(0); t.observe(obs(10, 0)); auto s = sun(11);
        if (mode == 0) s.valid = false;
        if (mode == 1) s.azimuth = NAN;
        if (mode == 2) s.elevation = 0;
        if (mode == 3) s.azimuth = 360;
        t.tick(0, s); CHECK(!t.motorOn() && !t.armed());
    }
    t.arm(0); t.observe(obs(10, 0)); t.tick(0, sun(10.2)); CHECK(!t.motorOn());
    t.stop(0);
    t.arm(UINT32_MAX - 99); t.observe(obs(10, UINT32_MAX - 99));
    t.tick(UINT32_MAX - 99, sun(11)); CHECK(t.motorOn());
    t.observe(obs(10, 0)); t.tick(100, sun(11)); CHECK(!t.motorOn()); // pulse ended across the wrap.
    t.stop(100); t.arm(0);
    for (uint32_t ms = 0; ms <= 20000; ms += 10) {
        if (ms % 100 == 0 && t.armed()) t.arm(ms);
        t.observe(obs(10, ms)); t.tick(ms, sun(12));
    }
    CHECK(!t.motorOn() && t.reason() == n36::Reason::Stall);
    t.arm(0); t.observe(obs(10, 0)); t.tick(0, sun(12)); CHECK(t.motorOn());
    t.observe(n36::Observation()); t.tick(1, sun(12)); CHECK(!t.motorOn() && !t.armed());
}
static void resolve_tests() {
    n36::Observation need; need.error = n36::Reason::NeedMotion;
    n36::Tracking off(latched()); off.arm(0); off.observe(need); off.tick(0, sun(121));
    CHECK(!off.motorOn() && !off.armed() && off.reason() == n36::Reason::NeedMotion); // no resolve budget: no blind motion
    n36::Tracking def; def.arm(0); def.observe(need); def.tick(0, sun(121));
    CHECK(!def.motorOn() && def.armed() && def.holding() && def.reason() == n36::Reason::NeedMotion); // default: held, and still no blind motion
    def.tick(4999, sun(121)); CHECK(def.armed() && !def.motorOn());
    def.tick(5000, sun(121)); CHECK(!def.armed() && def.reason() == n36::Reason::NeedMotion); // default hold is 5 s
    n36::Policy p = latched(); p.resolve_pulses = 2; n36::Tracking t(p); t.arm(0); t.observe(need);
    unsigned on = 0;
    for (uint32_t ms = 0; ms <= 3000; ++ms) { t.tick(ms, sun(121)); if (t.motorOn()) ++on; }
    CHECK(on == 200 && !t.armed() && t.reason() == n36::Reason::NeedMotion && t.resolvePulsesUsed() == 2); // 2 x 100 ms, then halt
    n36::Tracking fault(p); fault.arm(0); need.degraded = true; fault.observe(need); fault.tick(0, sun(121));
    CHECK(!fault.motorOn() && !fault.armed()); // a faulty sensor never gets blind pulses
    need.degraded = false; n36::Tracking resolved(p); resolved.arm(0); resolved.observe(need);
    resolved.tick(0, sun(121)); CHECK(resolved.motorOn());
    resolved.observe(obs(120, 50)); resolved.tick(50, sun(121)); CHECK(!resolved.motorOn() && resolved.reason() == n36::Reason::Cooldown); // valid angle: the blind pulse ends
    resolved.observe(obs(120, 900)); resolved.tick(900, sun(121)); CHECK(resolved.motorOn() && resolved.reason() == n36::Reason::Tracking);
    resolved.arm(3000); CHECK(resolved.resolvePulsesUsed() <= 2); // budget is per arm
}
static void hold_tests() {
    n36::Observation need; need.error = n36::Reason::NeedMotion;
    n36::Observation fast; fast.error = n36::Reason::TooFast;
    n36::Policy h; CHECK(h.hold_ms == 5000); // the default policy holds
    // A withheld angle without a fault: armed, motor off, the sensor's reason shown; a valid angle resumes without B.
    n36::Tracking t(h); t.arm(0); t.observe(obs(120, 0)); t.tick(0, sun(121)); CHECK(t.motorOn());
    t.observe(fast); t.tick(10, sun(121)); CHECK(!t.motorOn() && t.armed() && t.reason() == n36::Reason::Cooldown); // mid-pulse: off at once
    t.tick(900, sun(121)); CHECK(!t.motorOn() && t.armed() && t.holding() && t.reason() == n36::Reason::TooFast);
    t.tick(4000, sun(121)); CHECK(!t.motorOn() && t.armed());
    t.observe(obs(120.2f, 4100)); t.tick(4100, sun(121)); CHECK(t.armed() && !t.holding() && t.motorOn());
    // The hold is bounded: still withheld after hold_ms, the stop latches as before.
    n36::Tracking b(h); b.arm(0); b.observe(need); b.tick(0, sun(121)); CHECK(b.armed() && b.holding() && !b.motorOn());
    b.tick(4999, sun(121)); CHECK(b.armed());
    b.tick(5000, sun(121)); CHECK(!b.armed() && b.reason() == n36::Reason::NeedMotion);
    b.observe(obs(120, 5001)); b.tick(5001, sun(121)); CHECK(!b.armed() && !b.motorOn()); // latched: B is needed
    // Never held: a sensor fault, a bus error, probation, a restart.
    n36::Observation bad = need; bad.degraded = true;
    n36::Tracking f(h); f.arm(0); f.observe(bad); f.tick(0, sun(121)); CHECK(!f.armed());
    for (n36::Reason r : {n36::Reason::BusError, n36::Reason::Probation, n36::Reason::Restarted, n36::Reason::NotScanning,
                          n36::Reason::SensorConfig, n36::Reason::Firmware, n36::Reason::Stale}) {
        n36::Observation o; o.error = r; n36::Tracking x(h); x.arm(0); x.observe(o); x.tick(0, sun(121)); CHECK(!x.armed() && !x.holding());
    }
    // Night, stall and alignment are judged on a valid angle and still latch.
    n36::Tracking n(h); n.arm(0); n.observe(obs(120, 0)); n.tick(0, sun(121, -1)); CHECK(!n.armed() && n.reason() == n36::Reason::Night);
    // Resolve budget per loss of the angle, capped per arm. 2 pulses per loss, 5 per arm.
    n36::Policy p = h; p.resolve_pulses = 2; p.resolve_total = 5; p.hold_ms = 60000;
    n36::Tracking r(p); r.arm(0); uint32_t ms = 0; unsigned on = 0;
    auto run = [&](const n36::Observation& o, uint32_t span) { for (uint32_t e = ms + span; ms < e; ++ms) { n36::Observation c = o; c.at_ms = ms; r.observe(c); r.tick(ms, sun(121)); if (r.motorOn()) ++on; } };
    run(need, 4000); CHECK(on == 200 && r.armed() && r.resolvePulsesUsed() == 2 && r.resolvePulsesThisArm() == 2); // one loss: 2 pulses, then hold
    run(obs(121, 0), 10); CHECK(r.armed() && r.resolvePulsesUsed() == 0);                                         // a valid angle refills
    on = 0; run(need, 4000); CHECK(on == 200 && r.resolvePulsesThisArm() == 4);
    run(obs(121, 0), 10);
    on = 0; run(need, 4000); CHECK(on == 100 && r.resolvePulsesThisArm() == 5 && r.armed());                      // the arm's cap: one pulse left
    run(obs(121, 0), 10);
    on = 0; run(need, 4000); CHECK(on == 0 && r.resolvePulsesThisArm() == 5);                                     // none left
    // A blind pulse cut short by TOO FAST (the shaft outran the scan) still uses up one of the budget.
    {
        n36::Policy c = h; c.resolve_pulses = 2; c.resolve_total = 5; c.hold_ms = 60000;
        n36::Tracking k(c); k.arm(0); unsigned started = 0; bool was = false;
        for (uint32_t m = 0; m < 6000; ++m) {
            n36::Observation o = (k.motorOn() && m % 50 == 0) ? fast : need; // every blind pulse is cut at the next poll
            o.at_ms = m; k.observe(o); k.tick(m, sun(121));
            if (k.motorOn() && !was) ++started; was = k.motorOn();
        }
        CHECK(started == 2 && k.resolvePulsesUsed() == 2 && k.resolvePulsesThisArm() == 2 && k.armed() && k.holding());
    }
    // A loss that starts with a short TOO FAST and then needs motion: the hold counts from the end of the blind pulses,
    // so the loss gets the full hold after its last pulse, and it still latches by the loss deadline.
    {
        n36::Policy c = h; c.resolve_pulses = 2; c.resolve_total = 5; // hold_ms stays at the default
        const uint32_t deadline = 2 * (c.resolve_pulse_ms + c.gap_ms) + c.hold_ms;
        n36::Tracking k(c); k.arm(0); uint32_t last_off = 0, latched = 0; bool was = false;
        for (uint32_t m = 0; m < 20000 && !latched; ++m) {
            n36::Observation o = m < 250 ? fast : need; o.at_ms = m; k.observe(o); k.tick(m, sun(121));
            if (was && !k.motorOn()) last_off = m;
            was = k.motorOn();
            if (!k.armed()) latched = m;
        }
        CHECK(k.resolvePulsesThisArm() == 2 && last_off > 250 && latched && k.reason() == n36::Reason::NeedMotion);
        CHECK(latched - last_off >= c.hold_ms && latched <= deadline); // full hold after the last pulse, within the deadline
    }
    // One loss latches by a deadline fixed when it starts: resolve_pulses x (resolve_pulse_ms + gap_ms) + hold_ms, 14 s with
    // the sketch defaults, however TOO FAST / NO ABSOLUTE / NEED MOTION alternate between the blind pulses.
    {
        n36::Policy c = h; c.resolve_pulses = 10; c.resolve_total = 30; c.resolve_pulse_ms = 100;
        const uint32_t deadline = 10 * (100 + c.gap_ms) + c.hold_ms;
        CHECK(deadline == 14000);
        for (int pattern = 0; pattern < 4; ++pattern) {
            n36::Tracking k(c); k.arm(0); uint32_t latched = 0;
            for (uint32_t m = 0; m < 120000 && !latched; ++m) {
                n36::Observation o = need;
                if (pattern == 1) o = (m % 5000 < 4900) ? fast : need;                       // long TOO FAST, short NEED MOTION
                if (pattern == 2) o.error = ((m / 900) % 2) ? n36::Reason::NotAbsolute : n36::Reason::NeedMotion;
                if (pattern == 3) o = ((m / 1800) % 2) ? fast : need;
                o.at_ms = m; if (m % 50 == 0) k.observe(o); k.tick(m, sun(121));
                if (!k.armed()) latched = m;
            }
            CHECK(latched && latched <= deadline);
            if (pattern == 0) CHECK(latched == deadline && k.resolvePulsesThisArm() == 10); // back to back: pulses, gap, full hold
        }
        // A loss with no blind pulses (TOO FAST throughout) is held for hold_ms only: the deadline is an upper bound, not the hold.
        n36::Tracking f(c); f.arm(0); uint32_t latched = 0;
        for (uint32_t m = 0; m < 20000 && !latched; ++m) { n36::Observation o = fast; o.at_ms = m; f.observe(o); f.tick(m, sun(121)); if (!f.armed()) latched = m; }
        CHECK(latched == c.hold_ms && f.resolvePulsesThisArm() == 0);
    }
    // A blind pulse never teaches a rate or a pulse length: its start angle is unknown. (a) First angle during a blind pulse
    // that the tracking branch then ends (pulse_start_deg_ is NAN): the pulse length must not double. (b) A tracking pulse
    // cut by the lost lock leaves a measurement pending; the blind pulses that follow move the shaft, so that measurement
    // is dropped and the stale start angle teaches nothing. (c) As (b), but the blind pulse is stopped at the target and the
    // pending measurement would run at the next pulse start.
    {
        n36::Policy c = h; c.resolve_pulses = 2; c.resolve_total = 5;
        n36::Tracking a(c); a.arm(0);
        for (uint32_t m = 0; m <= 835; ++m) {                          // the blind pulse, its gap, and the next pulse's start
            n36::Observation o = m < 30 ? need : obs(120.1f, m); if (m < 30) o.at_ms = m;
            a.observe(o); a.tick(m, sun(121));
        }
        CHECK(a.motorOn() && a.pulseLengthMs() == c.min_pulse_ms && !isfinite(a.rateDegPerMs()));
        n36::Tracking b(c); b.arm(0); float shaft = 120;
        for (uint32_t m = 0; m < 5000; ++m) {
            n36::Observation o = obs(shaft, m);
            if (m >= 100 && m < 850) { o = need; o.at_ms = m; }          // the lock breaks after the first tracking pulse
            b.observe(o); b.tick(m, sun(124));
            if (b.motorOn() && m >= 820 && m < 850) shaft += .03f;      // the blind pulse moves the shaft 0.9 deg
            if (m < 20) CHECK(m == 0 || b.motorOn());
        }
        CHECK(!isfinite(b.rateDegPerMs()) || b.rateDegPerMs() < .01f);  // the 20 ms tracking pulse moved nothing measurable
        n36::Tracking t(c); t.arm(0); shaft = 120; float target = 120.9f;
        for (uint32_t m = 0; m < 5000; ++m) {
            n36::Observation o = obs(shaft, m);
            if (m >= 100 && m < 850) { o = need; o.at_ms = m; }
            if (m >= 2000) target = shaft + 2.0f;                         // the sun moves on: the next pulse starts
            t.observe(o); t.tick(m, sun(target));
            if (t.motorOn() && m >= 820 && m < 850) shaft += .03f;
        }
        CHECK(!isfinite(t.rateDegPerMs()) || t.rateDegPerMs() < .01f);
    }
    // A pulse that began blind teaches nothing however it ends, also when the angle appears during it and the lock is lost
    // again within the same pulse. (d) TOO FAST right after the angle appeared, then the angle back: the first tracking
    // pulse keeps min_pulse_ms. (e) The same with NEED MOTION. (f) A tracking pulse from 118 deg loses the lock; a blind
    // pulse, the angle (120 deg) during it, the lock lost again; then the angle back: no rate from the stale start angle.
    {
        n36::Policy c = h; c.resolve_pulses = 10; c.resolve_total = 30; c.resolve_pulse_ms = 100;
        for (const n36::Observation& again : {fast, need}) {
            n36::Tracking k(c); k.arm(0); uint32_t first_track = 0, len = 0;
            for (uint32_t m = 1; m < 3000 && !first_track; ++m) {
                n36::Observation o = need; o.at_ms = m;
                if (m >= 11) o = obs(120, m);                               // the angle appears 10 ms into the blind pulse
                if (m >= 13 && m < 1000) { o = again; o.at_ms = m; }        // and is lost again within the same pulse
                const bool was = k.motorOn(); k.observe(o); k.tick(m, sun(121));
                if (!was && k.motorOn() && k.reason() == n36::Reason::Tracking) { first_track = m; len = k.pulseLengthMs(); }
            }
            CHECK(first_track && len == c.min_pulse_ms && !isfinite(k.rateDegPerMs()));
        }
        n36::Tracking k(c); k.arm(0); uint32_t blind_at = 0, tracked = 0; bool prev = false;
        for (uint32_t m = 1; m < 5000 && !tracked; ++m) {
            n36::Observation o = obs(118, m);
            if (m >= 10) { o = need; o.at_ms = m; }                         // lost during the first tracking pulse
            if (blind_at && m >= blind_at + 10) o = obs(120, m);
            if (blind_at && m >= blind_at + 12 && m < blind_at + 500) { o = need; o.at_ms = m; }
            k.observe(o); k.tick(m, sun(121));
            if (k.motorOn() && !prev && !blind_at && k.reason() == n36::Reason::NeedMotion) blind_at = m;
            if (k.motorOn() && !prev && blind_at && k.reason() == n36::Reason::Tracking) tracked = m;
            prev = k.motorOn();
        }
        CHECK(blind_at && tracked && k.pulseLengthMs() == c.min_pulse_ms && !isfinite(k.rateDegPerMs()));
    }
    // A tracking pulse that loses the lock stops at once, whatever the budget: NEED MOTION at 10 ms into a 20 ms tracking
    // pulse, sketch budget. Motor off at that tick, the pulse is not counted as blind, and the first blind pulse starts
    // only after the gap and runs resolve_pulse_ms.
    {
        n36::Policy c = h; c.resolve_pulses = 10; c.resolve_total = 30; c.resolve_pulse_ms = 100;
        n36::Tracking k(c); k.arm(0); uint32_t blind_at = 0, blind_off = 0; bool was = false;
        for (uint32_t m = 0; m < 2000; ++m) {
            n36::Observation o = obs(120, m); if (m >= 10) { o = need; o.at_ms = m; }
            k.observe(o); k.tick(m, sun(121));
            if (m < 10) CHECK(k.motorOn() && k.pulseLengthMs() == c.min_pulse_ms); // a 20 ms tracking pulse
            if (m == 10) CHECK(!k.motorOn() && k.armed() && k.reason() == n36::Reason::Cooldown && k.resolvePulsesThisArm() == 0);
            if (k.motorOn() && !was && m > 0 && !blind_at) blind_at = m;
            if (!k.motorOn() && was && m > 10 && !blind_off) blind_off = m;
            was = k.motorOn();
        }
        CHECK(blind_at >= 10 + c.gap_ms && blind_at <= 10 + c.gap_ms + 1 && blind_off - blind_at == c.resolve_pulse_ms);
    }
    // Resume without B from inside the hold after the loss's blind pulses have ended: sketch budget and the default 5 s hold.
    // The pulses end at 8.2 s, the hold runs from 9.0 s; the angle returns at 11.0 s (2 s into the hold) and tracking resumes.
    {
        n36::Policy c = h; c.resolve_pulses = 10; c.resolve_total = 30; c.resolve_pulse_ms = 100;
        n36::Tracking k(c); k.arm(0); uint32_t last_off = 0, held_from = 0; bool was = false, resumed = false;
        for (uint32_t m = 0; m < 11500; ++m) {
            n36::Observation o = need; o.at_ms = m; if (m >= 11000) o = obs(120, m);
            k.observe(o); k.tick(m, sun(121));
            if (was && !k.motorOn() && m < 11000) last_off = m;
            was = k.motorOn();
            if (!held_from && k.holding()) held_from = m;
            if (m == 10999) CHECK(k.armed() && k.holding() && !k.motorOn() && k.resolvePulsesThisArm() == 10);
            if (m == 11000) CHECK(k.armed() && !k.holding() && k.motorOn() && k.resolvePulsesUsed() == 0); // resumed, no B
            if (m > 11000 && k.motorOn()) resumed = true;
            if (m >= 11000) CHECK(k.armed());
        }
        CHECK(last_off == 8200 && held_from == 9000 && resumed);
    }
    // No blind pulse and no hold at night or without sun data, also while the angle is missing: NEED MOTION (and TOO FAST,
    // NO ABSOLUTE) halt with NIGHT or NO SUN DATA at once, as with an angle. Sketch budget; a fault keeps its own reason.
    {
        n36::Policy c = h; c.resolve_pulses = 10; c.resolve_total = 30; c.resolve_pulse_ms = 100;
        n36::SunTarget none; // valid = false
        n36::SunTarget nan_el = sun(121); nan_el.elevation = NAN;
        const n36::SunTarget skies[] = {sun(121, -1), none, nan_el};
        const n36::Reason want[] = {n36::Reason::Night, n36::Reason::NoSun, n36::Reason::NoSun};
        n36::Observation nab; nab.error = n36::Reason::NotAbsolute;
        for (int i = 0; i < 3; ++i) {
            for (const n36::Observation& lost : {need, fast, nab}) {
                n36::Tracking k(c); k.arm(0); unsigned on = 0;
                for (uint32_t m = 0; m < 3000; ++m) { n36::Observation o = lost; o.at_ms = m; k.observe(o); k.tick(m, skies[i]); if (k.motorOn()) ++on; }
                CHECK(on == 0 && !k.armed() && !k.holding() && k.reason() == want[i] && k.resolvePulsesThisArm() == 0);
            }
        }
        // Night falls during a blind pulse: the motor stops at that tick with NIGHT.
        n36::Tracking k(c); k.arm(0);
        for (uint32_t m = 0; m < 50; ++m) { n36::Observation o = need; o.at_ms = m; k.observe(o); k.tick(m, sun(121)); }
        CHECK(k.motorOn());
        n36::Observation o = need; o.at_ms = 50; k.observe(o); k.tick(50, sun(121, -1));
        CHECK(!k.motorOn() && !k.armed() && k.reason() == n36::Reason::Night);
        // A sensor fault at night keeps its own reason.
        n36::Observation bad = need; bad.degraded = true;
        n36::Tracking f(c); f.arm(0); f.observe(bad); f.tick(0, sun(121, -1)); CHECK(!f.armed() && f.reason() == n36::Reason::NeedMotion);
    }
    // Without hold the budget stays per arm, and resolve_total changes nothing below it.
    n36::Policy q = latched(); q.resolve_pulses = 2; q.resolve_total = 5;
    n36::Tracking s(q); s.arm(0); s.observe(need); on = 0;
    for (uint32_t k = 0; k <= 3000; ++k) { s.tick(k, sun(121)); if (s.motorOn()) ++on; }
    CHECK(on == 200 && !s.armed() && s.resolvePulsesThisArm() == 2);
    // Without hold a valid angle between two losses does not refill: one pulse used, one left for the whole arm.
    n36::Tracking w(q); w.arm(0); uint32_t at = 0; unsigned won = 0;
    auto step = [&](const n36::Observation& o, uint32_t span) { for (uint32_t e = at + span; at < e; ++at) { n36::Observation c = o; c.at_ms = at; w.observe(c); w.tick(at, sun(121)); if (w.motorOn()) ++won; } };
    step(need, 500); CHECK(won == 100 && w.armed() && w.resolvePulsesUsed() == 1);
    step(obs(121, 0), 600); CHECK(w.armed() && w.resolvePulsesUsed() == 1);
    won = 0; step(need, 3000); CHECK(won == 100 && !w.armed() && w.resolvePulsesThisArm() == 2);
}
static void settling_tests() {
    n36::Observation need; need.error = n36::Reason::NeedMotion;
    n36::Tracking t(latched()); t.arm(0); t.observe(obs(120, 0)); t.tick(0, sun(121)); CHECK(t.motorOn());
    t.observe(obs(120.3f, 20)); t.tick(20, sun(121)); CHECK(!t.motorOn());
    t.observe(need); t.tick(100, sun(121)); CHECK(t.armed() && t.reason() == n36::Reason::Cooldown); // lock lost while coasting: wait
    t.tick(819, sun(121)); CHECK(t.armed());
    t.tick(820, sun(121)); CHECK(!t.armed() && t.reason() == n36::Reason::NeedMotion);           // still lost after the gap: halt
    // Default policy: after the gap the loss is held, not latched, and a valid angle resumes without B.
    n36::Tracking d; d.arm(0); d.observe(obs(120, 0)); d.tick(0, sun(121)); CHECK(d.motorOn());
    d.observe(obs(120.3f, 20)); d.tick(20, sun(121)); CHECK(!d.motorOn());
    d.observe(need); d.tick(820, sun(121)); CHECK(d.armed() && d.holding() && !d.motorOn() && d.reason() == n36::Reason::NeedMotion);
    d.observe(obs(120.3f, 2000)); d.tick(2000, sun(121)); CHECK(d.armed() && !d.holding() && d.motorOn());
    n36::Tracking m; m.arm(0); m.observe(obs(120, 0)); m.tick(0, sun(121)); CHECK(m.motorOn());
    m.observe(need); m.tick(10, sun(121)); CHECK(!m.motorOn() && m.armed() && m.reason() == n36::Reason::Cooldown); // lock lost mid-pulse: motor off at once
    m.observe(obs(120.4f, 900)); m.tick(900, sun(121)); CHECK(m.motorOn()); // re-locked after the gap: tracking resumes
    n36::Tracking b; b.arm(0); b.observe(obs(120, 0)); b.tick(0, sun(121)); b.observe(obs(120.3f, 20)); b.tick(20, sun(121));
    n36::Observation bus; bus.error = n36::Reason::BusError; b.observe(bus); b.tick(100, sun(121));
    CHECK(!b.armed() && b.reason() == n36::Reason::BusError); // a bus error is never "settling"
}
static void scan_tests() {
    n36::ScanProfile profile; profile.period_us = 50000; profile.settle_us = 2000; profile.blank_us = 500; profile.stable_reads = 3;
    TwoWire bus; registers(bus, 120); bus.status[6] = 3; bus.status[25] &= ~2; // stopped, unconfigured
    m2enc::M2Encoder enc(bus); CHECK(enc.begin() == m2enc::Ok);
    CHECK(n36::readEncoder(enc, 0, 0).error == n36::Reason::NotScanning);
    n36::ScanStarter disabled; CHECK(!disabled.request(enc, 0) && bus.command_count == 0);
    n36::ScanStarter s(profile); CHECK(s.request(enc, 0) && s.active() && bus.command_count == 1 && bus.last_op == m2enc::M2_FIXED);
    m2enc::Reading r; s.service(enc, r, 50); CHECK(s.state() == n36::ScanStarter::Starting && bus.last_op == m2enc::M2_START);
    s.service(enc, r, 100); CHECK(s.state() == n36::ScanStarter::Done && bus.command_count == 2);
    CHECK(n36::readEncoder(enc, 100, 0).valid);
    // A profile outside the sensor's limits is refused (M2_RANGE): 10 x (2000 + 500) us > 20000 us.
    TwoWire range; registers(range, 120); range.status[6] = 3; range.status[25] &= ~2;
    m2enc::M2Encoder e1(range); CHECK(e1.begin() == m2enc::Ok);
    n36::ScanProfile tight = profile; tight.period_us = 20000; tight.stable_reads = 2; n36::ScanStarter s1(tight);
    CHECK(s1.request(e1, 0)); s1.service(e1, r, 50);
    CHECK(s1.state() == n36::ScanStarter::Failed && s1.lastResult() == m2enc::M2_RANGE && range.command_count == 1);
    CHECK(n36::readEncoder(e1, 100, 0).error == n36::Reason::NotScanning);
    // Rejected receipt fails, does not retry with a new id.
    TwoWire rej; registers(rej, 120); rej.status[6] = 3; rej.ack_result = m2enc::M2_MUST_STOP;
    m2enc::M2Encoder e2(rej); CHECK(e2.begin() == m2enc::Ok); n36::ScanStarter s2(profile); CHECK(s2.request(e2, 0));
    s2.service(e2, r, 50); CHECK(s2.state() == n36::ScanStarter::Failed && s2.lastResult() == m2enc::M2_MUST_STOP && rej.command_count == 1);
    // No receipt: one retry with the same id, then failure. Never a third transmission.
    TwoWire quiet; registers(quiet, 120); quiet.status[6] = 3; quiet.auto_ack = false;
    m2enc::M2Encoder e3(quiet); CHECK(e3.begin() == m2enc::Ok); n36::ScanStarter s3(profile, 500); CHECK(s3.request(e3, 0));
    uint16_t first = quiet.last_id;
    for (uint32_t ms = 50; ms <= 2000; ms += 50) s3.service(e3, r, ms);
    CHECK(s3.state() == n36::ScanStarter::Failed && quiet.command_count == 2 && quiet.last_id == first);
}
static void table_tests() {
    n36::SunRow a, b;
    CHECK(n36::parseSunRow("0 2026-01-01 00:00:00 30.0 359.8", a));
    CHECK(a.utc == 1767225600UL);
    CHECK(n36::parseSunRow("1 2026-01-01 00:05:00 31.0 0.2\r", b));
    CHECK(b.utc - a.utc == 300);
    for (const char* bad : {"", "0 2026-02-29 00:00:00 30 1", "0 2026-01-01 25:00:00 30 1",
            "0 2026-01-01 00:00:00 nan 1", "0 2026-01-01 00:00:00 30 360",
            "0 2026-01-01 00:00:00 30 1 garbage", "0 2026-01-01 00:00:00 30"}) {
        n36::SunRow invalid; CHECK(!n36::parseSunRow(bad, invalid));
    }
    n36::SunTable table; CHECK(!table.target(a.utc).valid);
    CHECK(table.push(a, a.utc)); CHECK(!table.target(a.utc).valid); // EOF is not an endless target.
    CHECK(table.push(b, a.utc)); CHECK(table.target(a.utc + 299).valid);
    CHECK(!table.target(a.utc + 300).valid); // Must load a following row.
    n36::SunTable future; CHECK(future.push(b, a.utc)); CHECK(!future.target(a.utc).valid);
    n36::SunTable reversed; CHECK(reversed.push(a, a.utc)); CHECK(!reversed.push(a, a.utc)); CHECK(reversed.failed());
    n36::SunTable jump; CHECK(jump.push(a, a.utc)); CHECK(jump.push(b, a.utc));
    CHECK(jump.target(a.utc + 20).valid); CHECK(!jump.target(a.utc + 10).valid); // RTC backwards.
    n36::SunTable gap; b.utc = a.utc + 301; CHECK(gap.push(a, a.utc)); CHECK(gap.push(b, a.utc));
    CHECK(!gap.target(a.utc).valid);
}
// Independent physical state: only PWM drives angle. Sun/IMU do not assign
// encoder position. A quantized register-file model supplies the REAL library.
// Encoder lock model: above `ceiling` deg/s the single-LED scan cannot follow; the sensor reports
// TOO FAST while outrun and NEED MOTION once it slows. rest_resolves=true re-locks after 100 ms at
// rest, which the product firmware does NOT do (it needs two corroborating transitions of slow
// motion); it is kept only as an optimistic bound. rest_resolves=false is the firmware-like case.
struct LockModel {
    double ceiling = 5.0; bool rest_resolves = true, locked = true; unsigned rest_ms = 0;
    void observe(double velocity, unsigned dt_ms) {
        if (fabs(velocity) > ceiling) { locked = false; rest_ms = 0; return; }
        if (!locked) { if (fabs(velocity) < .05) rest_ms += dt_ms; else rest_ms = 0; if (rest_resolves && rest_ms >= 100) locked = true; }
    }
};
struct Plant {
    double angle = 120, velocity = 0, rate = .8, tau = .05, slack = .1;
    bool jammed = false;
    void step(bool pwm) {
        double wanted = pwm && !jammed ? rate : 0;
        velocity += (wanted - velocity) * (.001 / tau);
        double movement = velocity * .001;
        if (slack > 0) { double used = fmin(slack, movement); slack -= used; movement -= used; }
        angle += movement;
    }
};
static void world_tests() {
    unsigned scenarios = 0; double max_error = 0; unsigned max_pulse = 0;
    // Fast plants: the pulse length is learned from the encoder; accuracy is bounded by min_pulse x speed.
    for (double rate : {10.0, 40.0}) for (bool rest_resolves : {true, false}) {
        Plant plant; plant.rate = rate; plant.tau = .05; LockModel lock; lock.rest_resolves = rest_resolves;
        TwoWire bus; registers(bus, 120); m2enc::M2Encoder enc(bus); CHECK(enc.begin()==m2enc::Ok);
        n36::Tracking tracking; tracking.arm(0); double max_err = 0, start = plant.angle; unsigned pulses = 0; bool was_on = false;
        for (uint32_t ms = 0; ms <= 60000; ++ms) {
            fake_ms = ms; plant.step(tracking.motorOn()); lock.observe(plant.velocity, 1);
            auto target = sun(float(121 + .003 * ms / 1000.0));
            // Lost lock as the board reports it: state 1, no angle, NeedMotion, and TooFast while outrun.
            if (ms % 50 == 0) { registers(bus, plant.angle); if (!lock.locked) unlockedFrame(bus, 1, fabs(plant.velocity) > lock.ceiling ? m2enc::TooFast : 0); tracking.observe(n36::readEncoder(enc, ms, 0)); }
            tracking.tick(ms, target);
            if (tracking.motorOn() && !was_on) ++pulses; was_on = tracking.motorOn();
            CHECK(tracking.pulseLengthMs() <= 200);
            if (ms > 20000 && tracking.armed()) { double e = n36::distance(plant.angle, target.azimuth); if (e > max_err) max_err = e; }
        }
        if (rest_resolves) {
            // Re-lock at rest: the controller keeps tracking; the error stays within the wait band and never ALIGN MANUALLY.
            CHECK(tracking.armed() && max_err < 2.0);
        } else {
            // No re-lock: the first pulse breaks the lock; the default policy holds 5 s, then halts on NEED MOTION, with no blind motion.
            CHECK(!tracking.armed() && tracking.reason() == n36::Reason::NeedMotion && pulses <= 3 && plant.angle - start < 2.0);
        }
        ++scenarios;
    }
    // The same firmware-like fast plants (no re-lock) with the sketch's blind resolve budget (10 per loss, 30 per arm, 100 ms,
    // hold 5 s). Every blind pulse outruns the scan, so TOO FAST cuts it short; each one still uses up the budget, and the
    // controller halts after 10 of them and the hold instead of pulsing blind without end.
    for (double rate : {10.0, 40.0}) {
        Plant plant; plant.rate = rate; plant.tau = .05; LockModel lock; lock.rest_resolves = false;
        TwoWire bus; registers(bus, 120); m2enc::M2Encoder enc(bus); CHECK(enc.begin()==m2enc::Ok);
        n36::Policy p; p.resolve_pulses = 10; p.resolve_total = 30; p.resolve_pulse_ms = 100; p.hold_ms = 5000; p.wait_deg = 2.0f;
        n36::Tracking tracking(p); tracking.arm(0); double start = plant.angle; unsigned pulses = 0; bool was_on = false;
        for (uint32_t ms = 0; ms <= 60000; ++ms) {
            fake_ms = ms; plant.step(tracking.motorOn()); lock.observe(plant.velocity, 1);
            if (ms % 50 == 0) { registers(bus, plant.angle); if (!lock.locked) unlockedFrame(bus, 1, fabs(plant.velocity) > lock.ceiling ? m2enc::TooFast : 0); tracking.observe(n36::readEncoder(enc, ms, 0)); }
            tracking.tick(ms, sun(float(121 + .003 * ms / 1000.0)));
            if (tracking.motorOn() && !was_on) ++pulses; was_on = tracking.motorOn();
        }
        CHECK(!tracking.armed() && tracking.resolvePulsesThisArm() == 10 && pulses <= 3 + 10); // up to 3 tracking pulses before the lock breaks
        CHECK(plant.angle - start < 10 * .1 * rate + 2.0); // 10 blind pulses of at most 100 ms each, plus the tracking pulses and coasting
        ++scenarios;
    }
    for (double rate : {.4, .8, 1.2}) for (double inertia : {.02, .08}) {
        Plant plant; plant.rate = rate; plant.tau = inertia;
        TwoWire bus; registers(bus, plant.angle); m2enc::M2Encoder enc(bus); CHECK(enc.begin()==m2enc::Ok);
        n36::Tracking tracking; tracking.arm(0); unsigned pulse = 0;
        for (uint32_t ms = 0; ms < 120000; ++ms) {
            fake_ms=ms; plant.step(tracking.motorOn());
            // Analytic sensitivity fixture, NOT astronomical ephemeris accuracy.
            auto target = sun(float(121 + .003 * ms / 1000.0));
            if (ms % 50 == 0) { registers(bus, plant.angle); tracking.observe(n36::readEncoder(enc, ms, 0)); }
            tracking.tick(ms, target);
            if (tracking.motorOn()) { ++pulse; if (pulse > max_pulse) max_pulse = pulse; } else pulse = 0;
            CHECK(tracking.armed()); CHECK(pulse <= 200);
            if (ms > 30000) { double error = n36::distance(plant.angle, target.azimuth); if (error > max_error) max_error = error; CHECK(error < .65); }
        }
        ++scenarios;
    }
    // Wiring not verified yet: the sensor sets PROBATION on every frame and still marks the angle valid
    // (sensor image 50db0200 after a power-up, until about 324 cells of travel). Tracking must not stop on it.
    {
        Plant plant; TwoWire bus; registers(bus, plant.angle); m2enc::M2Encoder enc(bus); CHECK(enc.begin()==m2enc::Ok);
        n36::Tracking tracking; tracking.arm(0);
        for (uint32_t ms = 0; ms < 120000; ++ms) {
            fake_ms=ms; plant.step(tracking.motorOn());
            auto target = sun(float(121 + .003 * ms / 1000.0));
            if (ms % 50 == 0) { registers(bus, plant.angle); bus.status[7] |= m2enc::Probation; tracking.observe(n36::readEncoder(enc, ms, 0)); }
            tracking.tick(ms, target);
            CHECK(tracking.armed());
            if (ms > 30000) { double error = n36::distance(plant.angle, target.azimuth); if (error > max_error) max_error = error; CHECK(error < .65); }
        }
        ++scenarios;
    }
    // Bus break while driving stops immediately when the next read fails.
    for (bool short_read : {false, true}) {
        fake_ms=0;
        TwoWire bus; registers(bus, 120); m2enc::M2Encoder enc(bus); CHECK(enc.begin()==m2enc::Ok);
        n36::Tracking tracking; tracking.arm(0);
        tracking.observe(n36::readEncoder(enc, 0, 0)); tracking.tick(0, sun(121)); CHECK(tracking.motorOn());
        bus.nack = !short_read; bus.short_read = short_read;
        fake_ms=50; tracking.observe(n36::readEncoder(enc, 50, 0)); tracking.tick(50, sun(121)); CHECK(!tracking.motorOn());
        fake_ms=100; registers(bus, 120); tracking.observe(n36::readEncoder(enc, 100, 0)); tracking.tick(100, sun(121));
        CHECK(!tracking.armed()); ++scenarios;
    }
    // Jam / frozen register model must trip the cumulative no-motion policy.
    for (bool frozen : {false, true}) {
        Plant plant; plant.jammed = !frozen; TwoWire bus; registers(bus, 120);
        m2enc::M2Encoder enc(bus); CHECK(enc.begin()==m2enc::Ok); n36::Tracking tracking; tracking.arm(0);
        for (uint32_t ms = 0; ms < 20000; ++ms) {
            fake_ms=ms; plant.step(tracking.motorOn());
            if (ms % 50 == 0) { registers(bus, frozen ? 120 : plant.angle); tracking.observe(n36::readEncoder(enc, ms, 0)); }
            tracking.tick(ms, sun(122));
        }
        CHECK(!tracking.motorOn() && tracking.reason() == n36::Reason::Stall); ++scenarios;
    }
    printf("{\"world_scenarios\":%u,\"max_tracking_error_deg\":%.6f,\"max_pulse_ms\":%u,\"checks\":%u,\"physical_proven\":false}\n",
           scenarios, max_error, max_pulse, checks);
}
int main() { adapter_tests(); controller_tests(); resolve_tests(); hold_tests(); settling_tests(); scan_tests(); table_tests(); world_tests(); return 0; }
