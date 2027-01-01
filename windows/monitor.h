#pragma once

#include <objbase.h>
#include "meter.h"

struct Snapshot {
    Reading reading;
    wchar_t device[160] = {};
    EndpointId endpoint;
    ULONGLONG updated = 0;
    MicUsage usage = MicUsage::Unknown;
    ULONGLONG usageUpdated = 0;

    void expire(ULONGLONG now) {
        constexpr ULONGLONG LifetimeMs = 2500;
        if (updated && now - updated > LifetimeMs) reading = {Status::Unavailable};
        if (now - usageUpdated > LifetimeMs) usage = MicUsage::Unknown;
    }
};

class Monitor {
public:
    static constexpr UINT Changed = WM_APP + 1;
    enum class Mode { Off, On, Quit };

    bool start(HWND owner) {
        window = owner;
        worker = CreateThread(nullptr, 0, run<Source::Input>, this, 0, nullptr);
        if (!worker) return false;
        usageWorker = CreateThread(nullptr, 0, run<Source::Usage>, this, 0, nullptr);
        return true;
    }

    void request(Mode next) {
        const auto now = GetTickCount64();
        AcquireSRWLockExclusive(&lock);
        mode = next;
        ++generation;
        latest = {};
        latest.updated = now;
        ReleaseSRWLockExclusive(&lock);
        WakeAllConditionVariable(&wake);
    }

    Snapshot snapshot() {
        AcquireSRWLockShared(&lock);
        Snapshot value = latest;
        ReleaseSRWLockShared(&lock);
        value.expire(GetTickCount64());
        return value;
    }

    void stop() {
        if (!worker) return;
        request(Mode::Quit);
        const HANDLE workers[] = {worker, usageWorker};
        WaitForMultipleObjects(usageWorker ? 2 : 1, workers, TRUE, 2000);
        if (usageWorker) CloseHandle(usageWorker);
        usageWorker = nullptr;
        CloseHandle(worker);
        worker = nullptr;
    }

private:
    enum class Source { Input, Usage };
    static constexpr DWORD UsageCheckMs = 500;

    template <Source source>
    static DWORD WINAPI run(void* context) {
        static_cast<Monitor*>(context)->loop(source);
        return 0;
    }

    void loop(Source source) {
        for (;;) {
            AcquireSRWLockExclusive(&lock);
            while (mode == Mode::Off) SleepConditionVariableSRW(&wake, &lock, INFINITE, 0);
            const bool done = mode == Mode::Quit;
            const unsigned session = generation;
            ReleaseSRWLockExclusive(&lock);
            if (done) return;

            const bool ready = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
            if (source == Source::Usage) watchUsage(session, ready);
            else listen(session, ready);
            if (ready) CoUninitialize();
        }
    }

    void listen(unsigned session, bool ready) {
        MicInput input;
        Meter meter;
        do {
            const auto sample = ready ? input.read() : InputSample{InputState::Unavailable, 0};
            const auto now = GetTickCount64();
            const auto reading = meter.update(sample, now);
            if (!publish(session, Meter::delay(reading.status), [&] {
                latest.updated = now;
                const bool changed = latest.reading != reading || latest.endpoint != sample.endpoint ||
                                     wcscmp(latest.device, sample.device) != 0;
                if (changed) {
                    latest.reading = reading;
                    latest.endpoint = sample.endpoint;
                    wcscpy_s(latest.device, sample.device);
                }
                return changed;
            })) return;
        } while (ready);
    }

    void watchUsage(unsigned session, bool ready) {
        MicUsageMonitor usageMonitor;
        do {
            const auto now = GetTickCount64();
            const auto usage = ready ? usageMonitor.read() : MicUsage::Unknown;
            if (!publish(session, UsageCheckMs, [&] {
                latest.usageUpdated = now;
                const bool changed = latest.usage != usage;
                latest.usage = usage;
                return changed;
            })) return;
        } while (ready);
    }

    template <class Update>
    bool publish(unsigned session, DWORD delay, Update update) {
        AcquireSRWLockExclusive(&lock);
        if (session == generation && update()) {
            ReleaseSRWLockExclusive(&lock);
            PostMessageW(window, Changed, 0, 0);
            AcquireSRWLockExclusive(&lock);
        }
        if (session == generation) SleepConditionVariableSRW(&wake, &lock, delay, 0);
        const bool keep = session == generation;
        ReleaseSRWLockExclusive(&lock);
        return keep;
    }

    SRWLOCK lock = SRWLOCK_INIT;
    CONDITION_VARIABLE wake = CONDITION_VARIABLE_INIT;
    HANDLE worker = nullptr;
    HANDLE usageWorker = nullptr;
    HWND window = nullptr;
    Mode mode = Mode::Off;
    unsigned generation = 0;
    Snapshot latest;
};
