#include "meter.h"

#include <cassert>

int main() {
    Meter meter;
    const auto silent = meter.update(0, 1000);
    assert(silent.state == State::Silent && silent.segments == 0);
    const auto weak = meter.update(80, 1050);
    assert(weak.state == State::Weak && weak.segments > 0);
    const auto loud = meter.update(32768, 1100);
    assert(loud.state == State::Active && loud.segments == Meter::Segments);
    const auto held = meter.update(0, 1150);
    assert(held.state == State::Active && held.segments < loud.segments);
    const auto fading = meter.update(0, 1550);
    assert(fading.state == State::Weak && fading.segments > 0);
    const auto settled = meter.update(0, 1750);
    assert(settled.state == State::Silent && settled.segments == 0);
    meter.update(32768, 1800);
    meter = {};
    assert(meter.update(0, 1850).state == State::Silent);
}
