#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

enum class State { Connecting, Silent, Weak, Active, Muted, ZeroVolume, Missing, Denied, Unavailable, Paused };

struct Reading {
    State state;
    int segments = 0;
};

class Meter {
public:
    static constexpr int Segments = 22;

    Reading update(int peak, std::int64_t now) {
        const float db = peak > 32 ? 20 * std::log10(std::min(peak, 32768) / 32768.0f) : -60;
        const float level = std::max(0.0f, (db + 60) * (Segments / 60.0f));
        previous = std::max(level, previous - static_cast<float>(now - lastUpdate) / 26);
        lastUpdate = now;
        if (db >= -42) activeUntil = now + 420;
        if (level > 0) visibleUntil = now + 230;
        if (previous <= 0 && now >= visibleUntil) {
            activeUntil = 0;
            return {State::Silent};
        }
        return {now < activeUntil ? State::Active : State::Weak, std::max(1, static_cast<int>(std::ceil(previous)))};
    }

private:
    float previous = 0;
    std::int64_t lastUpdate = 0;
    std::int64_t activeUntil = 0;
    std::int64_t visibleUntil = 0;
};
