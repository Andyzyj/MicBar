#pragma once

#include <objbase.h>
#include "meter.h"

struct Snapshot {
    Reading reading;
    wchar_t device[160] = {};
    ULONGLONG updated = 0;
};

class Monitor {
public:
    static constexpr UINT Changed = WM_APP + 1;
    enum class Mode { Off, On, Quit };

    bool start(HWND owner) {
        window = owner;
        worker = CreateThread(nullptr, 0, run, this, 0, nullptr);
        return worker != nullptr;
    }

    void request(Mode next) {
        AcquireSRWLockExclusive(&lock);
        mode = next;
        ++generation;
        latest = {};
        latest.updated = GetTickCount64();
        ReleaseSRWLockExclusive(&lock);
        WakeConditionVariable(&wake);
    }

    Snapshot snapshot() {
        AcquireSRWLockShared(&lock);
        Snapshot value = latest;
        ReleaseSRWLockShared(&lock);
        if (value.updated && GetTickCount64() - value.updated > 2500)
            value.reading = {Status::Unavailable};
        return value;
    }

    void stop() {
        if (!worker) return;
        request(Mode::Quit);
        WaitForSingleObject(worker, 2000);
        CloseHandle(worker);
        worker = nullptr;
    }

private:
    static DWORD WINAPI run(void* context) {
        static_cast<Monitor*>(context)->loop();
        return 0;
    }

    void loop() {
        for (;;) {
            AcquireSRWLockExclusive(&lock);
            while (mode == Mode::Off) SleepConditionVariableSRW(&wake, &lock, INFINITE, 0);
            const bool done = mode == Mode::Quit;
            const unsigned session = generation;
            ReleaseSRWLockExclusive(&lock);
            if (done) return;

            if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
                listen(session);
                CoUninitialize();
            } else {
                publish(session, {Status::Unavailable}, L"");
            }
        }
    }

    void listen(unsigned session) {
        MicInput input;
        Meter meter;
        for (;;) {
            const auto sample = input.read();
            const auto reading = meter.update(sample, GetTickCount64());
            if (!publish(session, reading, sample.device)) return;
        }
    }

    bool publish(unsigned session, Reading reading, const wchar_t* device) {
        AcquireSRWLockExclusive(&lock);
        if (session == generation) {
            const bool changed = latest.reading != reading || wcscmp(latest.device, device) != 0;
            latest.updated = GetTickCount64();
            if (changed) {
                latest.reading = reading;
                wcscpy_s(latest.device, device);
                PostMessageW(window, Changed, 0, 0);
            }
            SleepConditionVariableSRW(&wake, &lock, Meter::delay(reading.status), 0);
        }
        const bool keep = session == generation;
        ReleaseSRWLockExclusive(&lock);
        return keep;
    }

    SRWLOCK lock = SRWLOCK_INIT;
    CONDITION_VARIABLE wake = CONDITION_VARIABLE_INIT;
    HANDLE worker = nullptr;
    HWND window = nullptr;
    Mode mode = Mode::Off;
    unsigned generation = 0;
    Snapshot latest;
};
