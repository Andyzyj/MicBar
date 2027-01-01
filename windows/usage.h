#pragma once

#include "microphone.h"
#include <audiosessiontypes.h>

template <class Session>
MicUsage captureSessionUsage(Session& session) {
    AudioSessionState state;
    if (session.GetState(&state) != S_OK) return MicUsage::Unknown;
    if (state != AudioSessionStateActive) return MicUsage::Idle;

    DWORD process = 0;
    if (FAILED(session.GetProcessId(&process)) || !process) return MicUsage::Unknown;
    return process == GetCurrentProcessId() ? MicUsage::Idle : MicUsage::InUse;
}

template <class Index, class Read>
MicUsage combinedUsage(Index count, Read read) {
    auto result = MicUsage::Idle;
    for (Index i = 0; i < count; ++i) {
        const auto usage = read(i);
        if (usage == MicUsage::InUse) return usage;
        if (usage == MicUsage::Unknown) result = usage;
    }
    return result;
}
