#pragma once

#include "microphone.h"
#include <math.h>

enum class Status { Connecting, Silent, Weak, Active, Muted, ZeroVolume, Missing, Denied, Busy, Unavailable };

struct Reading {
    Status status = Status::Connecting;
    int bars = 0;

    bool operator!=(Reading other) const {
        return status != other.status || bars != other.bars;
    }
};

class Meter {
public:
    static constexpr int Segments = 22;

    Reading update(const InputSample& sample, ULONGLONG now) {
        if (sample.newStream || sample.state != InputState::Live) *this = Meter{};
        if (sample.state != InputState::Live) {
            switch (sample.state) {
                case InputState::Connecting: return {Status::Connecting};
                case InputState::Muted: return {Status::Muted};
                case InputState::ZeroVolume: return {Status::ZeroVolume};
                case InputState::Missing: return {Status::Missing};
                case InputState::Denied: return {Status::Denied};
                case InputState::Busy: return {Status::Busy};
                default: return {Status::Unavailable};
            }
        }

        const float db = sample.peak > 0.001f ? 20 * log10f(sample.peak) : -60;
        const float level = (db + 60) * (Segments / 60.0f);
        const float tail = previousLevel - static_cast<float>(now - lastUpdate) / 26;
        previousLevel = level > tail ? level : tail;
        lastUpdate = now;
        if (db >= -42) activeUntil = now + 420;
        if (db > -60) visibleUntil = now + 230;
        const int bars = previousLevel > 0 ? static_cast<int>(ceilf(previousLevel)) : now < visibleUntil ? 1 : 0;
        if (!bars) {
            activeUntil = 0;
            return {Status::Silent};
        }
        if (now < activeUntil) return {Status::Active, bars};
        return {Status::Weak, bars};
    }

    static DWORD delay(Status status) {
        switch (status) {
            case Status::Connecting:
            case Status::Active:
            case Status::Weak: return 30;
            case Status::Silent: return 90;
            case Status::Muted:
            case Status::ZeroVolume: return 125;
            default: return 1000;
        }
    }

private:
    float previousLevel = 0;
    ULONGLONG lastUpdate = 0;
    ULONGLONG activeUntil = 0;
    ULONGLONG visibleUntil = 0;
};
