#pragma once

#include <windows.h>
#include <memory>

struct IMMDevice;
struct IMMDeviceEnumerator;
struct IAudioClient;
struct IAudioCaptureClient;
struct IAudioEndpointVolume;
struct IAudioSessionManager2;

enum class MicUsage { Unknown, Idle, InUse };

class MicUsageMonitor {
public:
    MicUsageMonitor() = default;
    ~MicUsageMonitor();
    MicUsageMonitor(const MicUsageMonitor&) = delete;
    MicUsageMonitor& operator=(const MicUsageMonitor&) = delete;

    MicUsage read();

private:
    void reset();
    bool refresh();
    MicUsage readEndpoint(IAudioSessionManager2* manager);

    IMMDeviceEnumerator* enumerator_ = nullptr;
    IAudioSessionManager2** managers_ = nullptr;
    UINT count_ = 0;
    bool watching_ = false;
    LONG revision_ = 0;
    ULONGLONG nextRefresh_ = 0;
};

using EndpointId = std::shared_ptr<const wchar_t>;
HRESULT setDefaultMute(const wchar_t* expected, bool muted);

template <class Volume>
HRESULT setEndpointMute(Volume& volume, const wchar_t* expected, const wchar_t* actual, bool muted) {
    if (!expected || !actual || !*expected || wcscmp(expected, actual) != 0) return HRESULT_FROM_WIN32(ERROR_RETRY);
    BOOL current = FALSE;
    const HRESULT result = volume.GetMute(&current);
    if (FAILED(result) || (current != FALSE) == muted) return result;
    return volume.SetMute(muted ? TRUE : FALSE, nullptr);
}

enum class InputState { Connecting, Live, Muted, ZeroVolume, Missing, Denied, Busy, Unavailable };

struct InputSample {
    InputState state;
    float peak;
    wchar_t device[160] = {};
    bool newStream = false;
    EndpointId endpoint;
};

class MicInput {
public:
    MicInput() = default;
    ~MicInput();
    MicInput(const MicInput&) = delete;
    MicInput& operator=(const MicInput&) = delete;

    InputSample read();

private:
    HRESULT refreshDevice();
    HRESULT openStream(IMMDevice* device);
    HRESULT refreshVolume();
    HRESULT drain(bool measure, bool& received);
    void closeStream();
    void disconnect();
    InputSample recover(HRESULT result);

    IMMDeviceEnumerator* enumerator_ = nullptr;
    IAudioClient* client_ = nullptr;
    IAudioCaptureClient* capture_ = nullptr;
    IAudioEndpointVolume* volume_ = nullptr;
    float (*packetPeak_)(const BYTE*, size_t) = nullptr;
    UINT16 channels_ = 0;
    UINT32 bufferFrames_ = 0;
    bool watchingDevice_ = false;
    bool watchingVolume_ = false;
    LONG deviceRevision_ = 0;
    LONG volumeRevision_ = 0;
    ULONGLONG nextDeviceCheck_ = 0;
    ULONGLONG nextVolumeCheck_ = 0;
    ULONGLONG lastRead_ = 0;
    ULONGLONG lastPacket_ = 0;
    InputSample sample_ = {InputState::Unavailable, 0};
};
