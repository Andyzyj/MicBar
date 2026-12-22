#include "meter.h"
#include <assert.h>
#include <stdio.h>

int main() {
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
