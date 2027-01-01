#include "monitor.h"
#include "usage.h"
#include <assert.h>
#include <stdio.h>

struct CaptureSession {
    AudioSessionState state;
    DWORD process;
    HRESULT stateResult = S_OK;
    HRESULT processResult = S_OK;

    HRESULT GetState(AudioSessionState* out) const {
        *out = state;
        return stateResult;
    }

    HRESULT GetProcessId(DWORD* out) const {
        *out = process;
        return processResult;
    }
};

static void checkSessions() {
    const auto self = GetCurrentProcessId();
    const auto other = self + 1;
    const auto active = AudioSessionStateActive;
    const struct { CaptureSession session; MicUsage expected; } tests[] = {
        {{active, self}, MicUsage::Idle},
        {{active, other}, MicUsage::InUse},
        {{AudioSessionStateInactive, other}, MicUsage::Idle},
        {{AudioSessionStateExpired, other}, MicUsage::Idle},
        {{active, 0}, MicUsage::Unknown},
        {{active, other, E_FAIL}, MicUsage::Unknown},
        {{active, other, S_OK, E_ACCESSDENIED}, MicUsage::Unknown},
        {{active, other, S_OK, S_FALSE}, MicUsage::InUse},
        {{active, self, S_OK, S_FALSE}, MicUsage::Idle}
    };
    for (const auto& test : tests) assert(captureSessionUsage(test.session) == test.expected);

    CaptureSession inputs[][2] = {
        {{active, self}, {AudioSessionStateInactive, other}},
        {{active, other}, {active, other + 1}}
    };
    const auto readEndpoint = [&](UINT i) {
        return combinedUsage(2, [&](int j) { return captureSessionUsage(inputs[i][j]); });
    };
    assert(combinedUsage(0u, readEndpoint) == MicUsage::Idle);
    assert(combinedUsage(1u, readEndpoint) == MicUsage::Idle);
    assert(combinedUsage(2u, readEndpoint) == MicUsage::InUse);
    inputs[0][0].stateResult = E_FAIL;
    inputs[1][0].state = AudioSessionStateInactive;
    assert(combinedUsage(2u, readEndpoint) == MicUsage::InUse);
    inputs[1][1].state = AudioSessionStateExpired;
    assert(combinedUsage(2u, readEndpoint) == MicUsage::Unknown);
    inputs[0][0] = {active, self};
    assert(combinedUsage(2u, readEndpoint) == MicUsage::Idle);
}

static void checkExpiry() {
    Snapshot value;
    assert(value.usage == MicUsage::Unknown);
    value.reading = {Status::Muted};
    value.updated = 1000;
    value.usage = MicUsage::InUse;
    value.usageUpdated = 3000;
    value.expire(4000);
    assert(value.usage == MicUsage::InUse && value.reading.status == Status::Unavailable);
    value.reading = {Status::Silent};
    value.updated = 5000;
    value.expire(6000);
    assert(value.usage == MicUsage::Unknown && value.reading.status == Status::Silent);
}

struct TestVolume {
    BOOL muted = FALSE;
    HRESULT readResult = S_OK;
    HRESULT writeResult = S_OK;
    int writes = 0;

    HRESULT GetMute(BOOL* out) const {
        *out = muted;
        return readResult;
    }

    HRESULT SetMute(BOOL value, LPCGUID) {
        ++writes;
        if (SUCCEEDED(writeResult)) muted = value;
        return writeResult;
    }
};

static void checkMute() {
    TestVolume volume;
    assert(setEndpointMute(volume, L"input-a", L"input-a", true) == S_OK && volume.muted && volume.writes == 1);
    assert(setEndpointMute(volume, L"input-a", L"input-a", true) == S_OK && volume.muted && volume.writes == 1);
    assert(setEndpointMute(volume, L"input-a", L"input-a", false) == S_OK && !volume.muted && volume.writes == 2);
    volume.muted = TRUE;
    assert(FAILED(setEndpointMute(volume, L"input-a", L"input-b", false)));
    assert(FAILED(setEndpointMute(volume, nullptr, L"input-b", false)));
    assert(FAILED(setEndpointMute(volume, L"input-a", nullptr, false)));
    assert(FAILED(setEndpointMute(volume, L"", L"", false)));
    assert(volume.muted && volume.writes == 2);
    assert(setEndpointMute(volume, L"input-a", L"input-a", true) == S_OK && volume.muted && volume.writes == 2);
    volume.readResult = E_ACCESSDENIED;
    assert(setEndpointMute(volume, L"input-a", L"input-a", false) == E_ACCESSDENIED && volume.muted && volume.writes == 2);
    volume.readResult = S_OK;
    volume.writeResult = E_FAIL;
    assert(setEndpointMute(volume, L"input-a", L"input-a", false) == E_FAIL && volume.muted && volume.writes == 3);
}

int main() {
    checkSessions();
    checkExpiry();
    checkMute();
    puts("Microphone usage and mute checks passed.");
}
