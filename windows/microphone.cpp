#include "microphone.h"
#include "usage.h"

#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <new>
#include <propsys.h>
#include <wrl/client.h>

namespace {
using Microsoft::WRL::ComPtr;

constexpr ULONGLONG SafetyRefreshMs = 15000;
constexpr ULONGLONG RetryMs = 1000;
constexpr ULONGLONG PacketTimeoutMs = 900;
constexpr ULONGLONG BufferMs = 220;
constexpr PROPERTYKEY FriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
constexpr GUID PcmFormat = {1, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
constexpr GUID FloatFormat = {3, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};

class AudioEvents final : public IMMNotificationClient, public IAudioEndpointVolumeCallback {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        if (id == __uuidof(IUnknown) || id == __uuidof(IMMNotificationClient)) {
            *out = static_cast<IMMNotificationClient*>(this);
        } else if (id == __uuidof(IAudioEndpointVolumeCallback)) {
            *out = static_cast<IAudioEndpointVolumeCallback*>(this);
        } else {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&references)); }
    ULONG STDMETHODCALLTYPE Release() override { return static_cast<ULONG>(InterlockedDecrement(&references)); }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eCapture && role == eConsole) InterlockedIncrement(&device);
        if (flow == eCapture) InterlockedIncrement(&endpoints);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnNotify(AUDIO_VOLUME_NOTIFICATION_DATA*) override {
        InterlockedIncrement(&volume);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return endpointsChanged(); }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return endpointsChanged(); }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return endpointsChanged(); }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

    LONG deviceRevision() { return InterlockedCompareExchange(&device, 0, 0); }
    LONG volumeRevision() { return InterlockedCompareExchange(&volume, 0, 0); }
    LONG endpointRevision() { return InterlockedCompareExchange(&endpoints, 0, 0); }

private:
    HRESULT endpointsChanged() {
        InterlockedIncrement(&endpoints);
        return S_OK;
    }

    LONG references = 1;
    LONG device = 0;
    LONG volume = 0;
    LONG endpoints = 0;
};

AudioEvents events;
AudioEvents usageEvents;

template <class T>
void release(T*& value) {
    if (value) {
        value->Release();
        value = nullptr;
    }
}

template <class T>
HRESULT activate(IMMDevice* device, T** value) {
    return device->Activate(__uuidof(T), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(value));
}

HRESULT createDeviceEnumerator(IMMDeviceEnumerator** enumerator) {
    return CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(enumerator));
}

template <class T, int Center, unsigned Divisor>
float peakOf(const BYTE* data, size_t count) {
    const auto* samples = reinterpret_cast<const T*>(data);
    T low = Center;
    T high = Center;
    for (size_t index = 0; index < count; ++index) {
        const T value = samples[index];
        if (value < low) low = value;
        if (value > high) high = value;
    }
    const double negative = Center - static_cast<double>(low);
    const double positive = static_cast<double>(high) - Center;
    return static_cast<float>((negative > positive ? negative : positive) / Divisor);
}

float peakOfPacked24(const BYTE* data, size_t count) {
    int low = 0;
    int high = 0;
    for (size_t index = 0; index < count; ++index, data += 3) {
        const int value = (((data[2] ^ 0x80) << 16) | (data[1] << 8) | data[0]) - 0x800000;
        if (value < low) low = value;
        if (value > high) high = value;
    }
    return static_cast<float>(-low > high ? -low : high) / 8388608.0f;
}

using PeakFunction = float (*)(const BYTE*, size_t);

PeakFunction selectPeakFunction(const WAVEFORMATEX& format) {
    if (!format.nChannels || format.wBitsPerSample % 8 ||
        format.nBlockAlign != format.nChannels * (format.wBitsPerSample / 8)) {
        return nullptr;
    }

    WORD tag = format.wFormatTag;
    if (tag == WAVE_FORMAT_EXTENSIBLE) {
        if (format.cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) return nullptr;
        const auto& subFormat = reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(format).SubFormat;
        if (IsEqualGUID(subFormat, PcmFormat)) tag = WAVE_FORMAT_PCM;
        if (IsEqualGUID(subFormat, FloatFormat)) tag = WAVE_FORMAT_IEEE_FLOAT;
    }

    if (tag == WAVE_FORMAT_PCM) {
        switch (format.wBitsPerSample) {
            case 8: return peakOf<BYTE, 128, 128>;
            case 16: return peakOf<INT16, 0, 32768>;
            case 24: return peakOfPacked24;
            case 32: return peakOf<INT32, 0, 2147483648u>;
        }
    }
    if (tag == WAVE_FORMAT_IEEE_FLOAT) {
        switch (format.wBitsPerSample) {
            case 32: return peakOf<float, 0, 1>;
            case 64: return peakOf<double, 0, 1>;
        }
    }
    return nullptr;
}

void readFriendlyName(IMMDevice* device, wchar_t (&name)[160]) {
    name[0] = L'\0';
    IPropertyStore* properties = nullptr;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &properties))) return;
    PROPVARIANT value = {};
    if (SUCCEEDED(properties->GetValue(FriendlyName, &value)) && value.vt == VT_LPWSTR && value.pwszVal) {
        lstrcpynW(name, value.pwszVal, 160);
    }
    PropVariantClear(&value);
    properties->Release();
}

InputState stateFor(HRESULT result) {
    switch (result) {
        case HRESULT_FROM_WIN32(ERROR_NOT_FOUND): return InputState::Missing;
        case E_ACCESSDENIED:
        case HRESULT_FROM_WIN32(ERROR_ACCESS_DISABLED_BY_POLICY): return InputState::Denied;
        case AUDCLNT_E_DEVICE_IN_USE:
        case HRESULT_FROM_WIN32(ERROR_BUSY):
        case HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION): return InputState::Busy;
        default: return InputState::Unavailable;
    }
}
}

MicUsageMonitor::~MicUsageMonitor() {
    reset();
}

void MicUsageMonitor::reset() {
    if (watching_) enumerator_->UnregisterEndpointNotificationCallback(&usageEvents);
    watching_ = false;
    for (UINT i = 0; i < count_; ++i) release(managers_[i]);
    delete[] managers_;
    managers_ = nullptr;
    count_ = 0;
    release(enumerator_);
    nextRefresh_ = 0;
}

bool MicUsageMonitor::refresh() {
    reset();
    revision_ = usageEvents.endpointRevision();
    if (FAILED(createDeviceEnumerator(&enumerator_))) return false;
    watching_ = SUCCEEDED(enumerator_->RegisterEndpointNotificationCallback(&usageEvents));
    ComPtr<IMMDeviceCollection> devices;
    UINT count = 0;
    if (FAILED(enumerator_->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &devices)) ||
        FAILED(devices->GetCount(&count))) return false;

    managers_ = new (std::nothrow) IAudioSessionManager2*[count]{};
    if (!managers_) return false;
    count_ = count;
    for (UINT i = 0; i < count_; ++i) {
        ComPtr<IMMDevice> device;
        if (SUCCEEDED(devices->Item(i, &device))) activate(device.Get(), &managers_[i]);
    }
    nextRefresh_ = GetTickCount64() + (watching_ ? SafetyRefreshMs : RetryMs);
    return true;
}

MicUsage MicUsageMonitor::readEndpoint(IAudioSessionManager2* manager) {
    ComPtr<IAudioSessionEnumerator> sessions;
    int count = 0;
    if (!manager || FAILED(manager->GetSessionEnumerator(&sessions)) || FAILED(sessions->GetCount(&count))) {
        nextRefresh_ = 0;
        return MicUsage::Unknown;
    }

    return combinedUsage(count, [&](int i) {
        ComPtr<IAudioSessionControl> control;
        ComPtr<IAudioSessionControl2> session;
        if (FAILED(sessions->GetSession(i, &control)) || FAILED(control.As(&session))) return MicUsage::Unknown;
        return captureSessionUsage(*session.Get());
    });
}

MicUsage MicUsageMonitor::read() {
    if (GetTickCount64() >= nextRefresh_ || revision_ != usageEvents.endpointRevision()) {
        if (!refresh()) return MicUsage::Unknown;
    }
    return combinedUsage(count_, [&](UINT i) { return readEndpoint(managers_[i]); });
}

HRESULT setDefaultMute(const wchar_t* expected, bool muted) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT result = createDeviceEnumerator(enumerator.GetAddressOf());
    if (FAILED(result)) return result;
    ComPtr<IMMDevice> device;
    result = enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device);
    if (FAILED(result)) return result;
    ComPtr<IAudioEndpointVolume> volume;
    result = activate(device.Get(), volume.GetAddressOf());
    if (FAILED(result)) return result;
    wchar_t* actual = nullptr;
    result = device->GetId(&actual);
    if (SUCCEEDED(result)) result = setEndpointMute(*volume.Get(), expected, actual, muted);
    CoTaskMemFree(actual);
    return result;
}

MicInput::~MicInput() {
    disconnect();
}

void MicInput::disconnect() {
    closeStream();
    if (watchingDevice_) enumerator_->UnregisterEndpointNotificationCallback(&events);
    watchingDevice_ = false;
    release(enumerator_);
}

void MicInput::closeStream() {
    if (capture_) client_->Stop();
    if (watchingVolume_) volume_->UnregisterControlChangeNotify(&events);
    watchingVolume_ = false;
    release(capture_);
    release(client_);
    release(volume_);
    sample_.endpoint.reset();
}

HRESULT MicInput::openStream(IMMDevice* device) {
    HRESULT result = activate(device, &volume_);
    if (FAILED(result)) return result;
    watchingVolume_ = SUCCEEDED(volume_->RegisterControlChangeNotify(&events));
    result = activate(device, &client_);
    if (FAILED(result)) return result;

    WAVEFORMATEX* format = nullptr;
    result = client_->GetMixFormat(&format);
    if (FAILED(result)) return result;
    channels_ = format->nChannels;
    packetPeak_ = selectPeakFunction(*format);
    result = packetPeak_ ? client_->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, static_cast<REFERENCE_TIME>(BufferMs * 10000),
                                               0, format, nullptr)
                         : AUDCLNT_E_UNSUPPORTED_FORMAT;
    CoTaskMemFree(format);
    if (FAILED(result)) return result;

    result = client_->GetBufferSize(&bufferFrames_);
    if (FAILED(result)) return result;
    result = client_->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&capture_));
    if (FAILED(result)) return result;
    result = client_->Start();
    lastPacket_ = GetTickCount64();
    lastRead_ = 0;
    sample_.newStream = SUCCEEDED(result);
    nextVolumeCheck_ = 0;
    return result;
}

HRESULT MicInput::refreshDevice() {
    if (!enumerator_) {
        const HRESULT result = createDeviceEnumerator(&enumerator_);
        if (FAILED(result)) return result;
        watchingDevice_ = SUCCEEDED(enumerator_->RegisterEndpointNotificationCallback(&events));
    }

    IMMDevice* device = nullptr;
    HRESULT result = enumerator_->GetDefaultAudioEndpoint(eCapture, eConsole, &device);
    if (FAILED(result)) return result;

    wchar_t* id = nullptr;
    result = device->GetId(&id);
    if (SUCCEEDED(result) && (!sample_.endpoint || wcscmp(id, sample_.endpoint.get()) != 0)) {
        closeStream();
        sample_.endpoint.reset(id, CoTaskMemFree);
        id = nullptr;
        readFriendlyName(device, sample_.device);
        result = openStream(device);
    }

    CoTaskMemFree(id);
    device->Release();
    return result;
}

HRESULT MicInput::refreshVolume() {
    BOOL muted = FALSE;
    HRESULT result = volume_->GetMute(&muted);
    if (FAILED(result)) return result;
    if (muted) {
        sample_.state = InputState::Muted;
        return S_OK;
    }

    float volume = 0;
    result = volume_->GetMasterVolumeLevelScalar(&volume);
    if (SUCCEEDED(result)) sample_.state = volume > 0 ? InputState::Live : InputState::ZeroVolume;
    return result;
}

HRESULT MicInput::drain(bool measure, bool& received) {
    UINT32 remainingFrames = bufferFrames_;
    while (remainingFrames) {
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        const HRESULT result = capture_->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
        if (FAILED(result) || !frames) return result;

        received = true;
        if (measure && data && !(flags & AUDCLNT_BUFFERFLAGS_SILENT) && sample_.peak < 1) {
            const float peak = packetPeak_(data, static_cast<size_t>(frames) * channels_);
            if (peak > sample_.peak) sample_.peak = peak < 1 ? peak : 1;
        }

        const HRESULT released = capture_->ReleaseBuffer(frames);
        if (FAILED(released)) return released;
        remainingFrames -= frames < remainingFrames ? frames : remainingFrames;
    }
    return S_OK;
}

InputSample MicInput::recover(HRESULT result) {
    disconnect();
    sample_.state = stateFor(result);
    sample_.peak = 0;
    if (sample_.state == InputState::Missing) sample_.device[0] = L'\0';
    nextDeviceCheck_ = GetTickCount64() + RetryMs;
    return sample_;
}

InputSample MicInput::read() {
    sample_.peak = 0;
    sample_.newStream = false;
    ULONGLONG now = GetTickCount64();
    const LONG deviceRevision = events.deviceRevision();
    if (now >= nextDeviceCheck_ || deviceRevision_ != deviceRevision) {
        if (deviceRevision_ != deviceRevision) {
            closeStream();
            sample_.device[0] = L'\0';
        }
        deviceRevision_ = deviceRevision;
        const HRESULT result = refreshDevice();
        if (FAILED(result)) return recover(result);
        now = GetTickCount64();
        nextDeviceCheck_ = now + (watchingDevice_ ? SafetyRefreshMs : 750);
    }
    if (!capture_) return sample_;

    bool unmuted = false;
    const LONG volumeRevision = events.volumeRevision();
    if (now >= nextVolumeCheck_ || volumeRevision_ != volumeRevision) {
        volumeRevision_ = volumeRevision;
        const bool wasMuted = sample_.state == InputState::Muted || sample_.state == InputState::ZeroVolume;
        const HRESULT result = refreshVolume();
        if (FAILED(result)) return recover(result);
        now = GetTickCount64();
        nextVolumeCheck_ = now + (watchingVolume_ ? SafetyRefreshMs : 200);
        unmuted = wasMuted && sample_.state == InputState::Live;
    }

    const bool timely = !lastRead_ || now - lastRead_ <= BufferMs;
    lastRead_ = now;
    bool received = false;
    const HRESULT result = drain(timely && !unmuted && sample_.state == InputState::Live, received);
    if (events.deviceRevision() != deviceRevision_) return {InputState::Connecting, 0};
    if (FAILED(result)) return recover(result);
    if (!timely || unmuted || GetTickCount64() - now > BufferMs) {
        sample_.peak = 0;
        sample_.newStream = true;
    }
    if (received) lastPacket_ = now;
    else if (now >= lastPacket_ + PacketTimeoutMs) return recover(E_FAIL);
    return sample_;
}
