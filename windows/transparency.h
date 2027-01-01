#pragma once

#include "meter.h"

enum class Transparency : DWORD { Opaque, Quarter, Half, ThreeQuarters, Automatic };

constexpr Transparency savedTransparency(DWORD value) {
    return value <= static_cast<DWORD>(Transparency::Automatic)
        ? static_cast<Transparency>(value) : Transparency::Opaque;
}

class OverlayFade {
public:
    BYTE update(Transparency mode, Status status, MicUsage usage, bool hover, ULONGLONG now) {
        if (mode != Transparency::Automatic || status != Status::Silent || usage == MicUsage::InUse) {
            dimAt = 0;
            switch (mode) {
                case Transparency::Quarter: return 191;
                case Transparency::Half: return 128;
                case Transparency::ThreeQuarters: return 64;
                default: return 255;
            }
        }
        if (!dimAt) dimAt = now + 3000;
        return !hover && now >= dimAt ? 89 : 255;
    }

    ULONGLONG deadline(ULONGLONG now) const { return now < dimAt ? dimAt : 0; }

private:
    ULONGLONG dimAt = 0;
};
