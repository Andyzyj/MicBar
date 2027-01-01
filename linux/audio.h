#pragma once

#include "meter.h"

#include <pulse/glib-mainloop.h>
#include <pulse/pulseaudio.h>

#include <string>
#include <vector>

enum class MuteControl { Unavailable, Mute, Unmute, Pending, Failed };

struct AudioStatus {
    Reading reading{State::Paused};
    bool otherAppActive = false;
    MuteControl muteControl = MuteControl::Unavailable;
};

struct MuteTarget {
    uint64_t revision;
    bool muted;
};

class Audio {
public:
    using Publish = void (*)(void*, AudioStatus, const std::string&);

    Audio(Publish publish, void* receiver);
    ~Audio();
    void enable(bool on);
    MuteTarget muteTarget() const;
    void setMute(MuteTarget target);

private:
    struct Source {
        std::string name;
        std::string description;
        pa_channel_map channels{};
        uint32_t index = PA_INVALID_INDEX;
        State state = State::Missing;
    };

    struct UsageQuery {
        pa_operation* operation = nullptr;
        gint64 deadline = 0;
        std::vector<uint32_t> sources;
        bool pending = false;
        bool active = false;
    };

    struct MuteRequest {
        uint32_t index = PA_INVALID_INDEX;
        bool muted = false;
        bool sent = false;
    };

    void connect();
    void disconnect();
    void retry(State state);
    void subscribe(bool watchUsage);
    void refreshUsage();
    void finishUsage(bool active);
    void refresh();
    void selectSource();
    MuteControl muteControl() const;
    void openStream();
    void closeStream();
    void report(Reading reading);

    static gboolean maintain(gpointer data);
    static void contextChanged(pa_context*, void* data);
    static void subscriptionReady(pa_context*, int success, void* data);
    static void serverEvent(pa_context*, pa_subscription_event_type_t event, uint32_t index, void* data);
    static void recordingInfo(pa_context*, const pa_source_output_info* info, int end, void* data);
    static void recordingSource(pa_context*, const pa_source_info* info, int end, void* data);
    static void serverInfo(pa_context*, const pa_server_info* info, void* data);
    static void sourceInfo(pa_context*, const pa_source_info* info, int end, void* data);
    static void muteCompleted(pa_context*, int success, void* data);
    static void streamChanged(pa_stream*, void* data);
    static void capture(pa_stream*, size_t, void* data);

    Publish publish;
    void* receiver;
    pa_glib_mainloop* loop = nullptr;
    pa_context* context = nullptr;
    pa_stream* stream = nullptr;
    guint task = 0;
    gint64 connectDeadline = 0;
    gint64 queryDeadline = 0;
    gint64 muteErrorUntil = 0;
    gint64 nextConnect = 0;
    gint64 lastSample = 0;
    bool refreshPending = false;
    bool watchingUsage = false;
    bool otherAppActive = false;
    UsageQuery usage;
    uint64_t muteRevision = 0;
    MuteRequest muteRequest;
    Source source;
    Source candidate;
    Meter meter;
    Reading lastReading{State::Paused};
};
