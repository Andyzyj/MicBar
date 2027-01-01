#include "transparency.h"
#include <assert.h>
#include <stdio.h>

static void checkTransparency() {
    using Mode = Transparency;
    assert(savedTransparency(0) == Mode::Opaque);
    assert(savedTransparency(4) == Mode::Automatic);
    assert(savedTransparency(5) == Mode::Opaque);
    assert(savedTransparency(MAXDWORD) == Mode::Opaque);
    OverlayFade fade;
    const struct { Mode mode; BYTE alpha; } fixed[] = {
        {Mode::Opaque, 255}, {Mode::Quarter, 191}, {Mode::Half, 128}, {Mode::ThreeQuarters, 64}
    };
    for (auto item : fixed) {
        assert(fade.update(item.mode, Status::Silent, MicUsage::Idle, false, 0) == item.alpha);
        assert(fade.update(item.mode, Status::Active, MicUsage::Idle, true, 5000) == item.alpha);
        assert(fade.update(item.mode, Status::Silent, MicUsage::Idle, false, 10000) == item.alpha);
        assert(!fade.deadline(10000));
    }
    const auto automatic = Mode::Automatic;
    assert(fade.update(automatic, Status::Silent, MicUsage::Idle, false, 10000) == 255);
    assert(fade.deadline(10000) == 13000);
    assert(fade.update(automatic, Status::Silent, MicUsage::Idle, false, 12999) == 255);
    assert(fade.update(automatic, Status::Silent, MicUsage::Idle, false, 13000) == 89);
    assert(!fade.deadline(13000));
    assert(fade.update(automatic, Status::Silent, MicUsage::Idle, true, 13001) == 255);
    assert(fade.update(automatic, Status::Silent, MicUsage::Idle, false, 13002) == 89);
    ULONGLONG now = 14000;
    const Status wake[] = {Status::Weak, Status::Active, Status::Muted, Status::ZeroVolume, Status::Missing,
                           Status::Connecting, Status::Denied, Status::Busy, Status::Unavailable};
    for (auto status : wake) {
        assert(fade.update(automatic, status, MicUsage::Idle, false, now) == 255);
        assert(fade.update(automatic, Status::Silent, MicUsage::Idle, false, now + 1) == 255);
        assert(fade.update(automatic, Status::Silent, MicUsage::Idle, true, now + 3001) == 255);
        assert(fade.update(automatic, Status::Silent, MicUsage::Idle, false, now + 3002) == 89);
        now += 4000;
    }
    assert(fade.update(Mode::Half, Status::Silent, MicUsage::Idle, false, now) == 128);
    assert(fade.update(automatic, Status::Silent, MicUsage::Idle, false, now + 1) == 255);
    assert(fade.update(automatic, Status::Weak, MicUsage::Idle, false, now + 2800) == 255);
    assert(fade.update(automatic, Status::Silent, MicUsage::Idle, false, now + 3001) == 255);
    assert(fade.update(automatic, Status::Silent, MicUsage::Idle, false, now + 6001) == 89);
    assert(fade.update(automatic, Status::Silent, MicUsage::InUse, false, now + 6002) == 255);
    assert(!fade.deadline(now + 6002));
    assert(fade.update(automatic, Status::Silent, MicUsage::InUse, false, now + 9500) == 255);
    assert(fade.update(automatic, Status::Silent, MicUsage::Idle, false, now + 9600) == 255);
    assert(fade.update(automatic, Status::Silent, MicUsage::Idle, false, now + 12599) == 255);
    assert(fade.update(automatic, Status::Silent, MicUsage::Idle, false, now + 12600) == 89);
    assert(fade.update(automatic, Status::Silent, MicUsage::InUse, false, now + 12601) == 255);
    assert(fade.update(Mode::Half, Status::Silent, MicUsage::InUse, false, now + 12602) == 128);
    assert(fade.update(automatic, Status::Silent, MicUsage::Unknown, false, now + 12603) == 255);
    assert(fade.update(automatic, Status::Silent, MicUsage::Unknown, false, now + 15603) == 89);
    puts("Transparency checks passed.");
}

int main() {
    checkTransparency();
    Meter meter;
    const auto live = InputState::Live;
    auto reading = meter.update({live, 0}, 1000);
    assert(reading.status == Status::Silent && reading.bars == 0);
    assert(meter.update({live, 0.0001f}, 1100).status == Status::Silent);
    const auto weak = meter.update({live, 0.004f}, 1200);
    assert(weak.status == Status::Weak && weak.bars > 0);
    reading = meter.update({live, 0.1f}, 1230);
    assert(reading.status == Status::Active && reading.bars > weak.bars);
    assert(meter.update({live, 1}, 1260).bars == Meter::Segments);
    const auto falling = meter.update({live, 0}, 1320);
    assert(falling.status == Status::Active && falling.bars > 0 && falling.bars < Meter::Segments);
    reading = meter.update({live, 0}, 2000);
    assert(reading.status == Status::Silent && reading.bars == 0);
    assert(meter.update({live, 1}, 2090).status == Status::Active);
    const auto replacement = meter.update({live, 0, {}, true}, 2120);
    assert(replacement.status == Status::Silent && replacement.bars == 0);
    assert(meter.update({live, 0.008f}, 2200).status == Status::Active);
    for (ULONGLONG t = 2230; t < 2900; t += 30) {
        const auto tail = meter.update({live, 0}, t);
        assert((tail.status == Status::Silent) == (tail.bars == 0));
    }
    assert(meter.update({live, 0.008f}, 2900).status == Status::Active);
    assert(meter.update({live, 0}, 3140).status == Status::Silent);
    assert(meter.update({live, 0.0011f}, 3230).status == Status::Weak);
    const struct { InputState input; Status status; } states[] = {
        {InputState::Connecting, Status::Connecting},
        {InputState::Muted, Status::Muted}, {InputState::ZeroVolume, Status::ZeroVolume},
        {InputState::Missing, Status::Missing}, {InputState::Denied, Status::Denied},
        {InputState::Busy, Status::Busy}, {InputState::Unavailable, Status::Unavailable}
    };
    ULONGLONG time = 3300;
    for (auto state : states) {
        assert(meter.update({live, 0.5f}, time).status == Status::Active);
        const auto interrupted = meter.update({state.input, 1}, time + 30);
        assert(interrupted.status == state.status && interrupted.bars == 0);
        assert(meter.update({live, 0}, time + 60).status == Status::Silent);
        time += 90;
    }
    puts("Meter checks passed.");
}
