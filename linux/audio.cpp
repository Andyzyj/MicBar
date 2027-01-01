#include "audio.h"

#include <cstring>
#include <utility>

namespace {
constexpr gint64 Millisecond = 1000;
constexpr gint64 Second = 1000 * Millisecond;

std::string localServer() {
    const char* server = g_getenv("PULSE_SERVER");
    if (server && (server[0] == '/' || g_str_has_prefix(server, "unix:/")) && !std::strpbrk(server, " \t\r\n")) {
        return server;
    }
    const char* runtime = g_getenv("PULSE_RUNTIME_PATH");
    const std::string base = runtime && runtime[0] == '/' ? runtime : std::string(g_get_user_runtime_dir()) + "/pulse";
    if (base.find_first_of(" \t\r\n") != std::string::npos) return {};
    return "unix:" + base + "/native";
}

State errorState(pa_context* context) {
    switch (pa_context_errno(context)) {
        case PA_ERR_ACCESS: return State::Denied;
        case PA_ERR_NOENTITY: return State::Missing;
        default: return State::Unavailable;
    }
}

bool isMicrophone(const pa_source_info& source) {
    return source.monitor_of_sink == PA_INVALID_INDEX &&
           (!source.active_port || source.active_port->available != PA_PORT_AVAILABLE_NO);
}
}

Audio::Audio(Publish publish, void* receiver) : publish(publish), receiver(receiver) {}

Audio::~Audio() {
    if (task) g_source_remove(task);
    disconnect();
    if (loop) pa_glib_mainloop_free(loop);
}

void Audio::enable(bool on) {
    if (on == (task != 0)) return;
    if (on) {
        task = g_timeout_add(500, maintain, this);
        report({State::Connecting});
        connect();
    } else {
        g_source_remove(task);
        task = 0;
        disconnect();
        report({State::Paused});
    }
}

void Audio::connect() {
    const auto server = localServer();
    if (!loop) loop = pa_glib_mainloop_new(nullptr);
    if (loop && !server.empty()) context = pa_context_new(pa_glib_mainloop_get_api(loop), "MicBar");
    if (!context) {
        retry(State::Unavailable);
        return;
    }
    connectDeadline = g_get_monotonic_time() + 5 * Second;
    pa_context_set_state_callback(context, contextChanged, this);
    if (pa_context_connect(context, server.c_str(), PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0 && context) {
        retry(errorState(context));
    }
}

void Audio::disconnect() {
    closeStream();
    if (usage.operation) {
        pa_operation_cancel(usage.operation);
        pa_operation_unref(usage.operation);
    }
    usage = {};
    watchingUsage = false;
    otherAppActive = false;
    if (context) {
        pa_context_set_state_callback(context, nullptr, nullptr);
        pa_context_set_subscribe_callback(context, nullptr, nullptr);
        pa_context_disconnect(context);
        pa_context_unref(context);
        context = nullptr;
    }
    ++muteRevision;
    source = {};
    candidate = {};
    muteRequest = {};
    muteErrorUntil = 0;
    refreshPending = false;
    queryDeadline = 0;
    connectDeadline = 0;
}

void Audio::retry(State state) {
    disconnect();
    nextConnect = g_get_monotonic_time() + 2 * Second;
    report({state});
}

gboolean Audio::maintain(gpointer data) {
    auto& self = *static_cast<Audio*>(data);
    const gint64 now = g_get_monotonic_time();
    if (self.muteErrorUntil && now >= self.muteErrorUntil) {
        self.muteErrorUntil = 0;
        self.report(self.lastReading);
    }
    if (self.usage.operation && now >= self.usage.deadline) {
        pa_operation_cancel(self.usage.operation);
        self.usage.pending = false;
        self.finishUsage(false);
        self.refreshUsage();
    }
    if (!self.context) {
        if (now >= self.nextConnect) self.connect();
    } else if ((self.connectDeadline && now >= self.connectDeadline) ||
               (self.queryDeadline && now >= self.queryDeadline)) {
        self.retry(State::Unavailable);
    } else if (self.stream) {
        const gint64 age = now - self.lastSample;
        const auto state = pa_stream_get_state(self.stream);
        const bool stalled = state == PA_STREAM_CREATING ||
                             (state == PA_STREAM_READY && pa_stream_is_suspended(self.stream) == 0);
        if (age > 5 * Second && stalled) {
            self.retry(State::Unavailable);
        } else if (age > 700 * Millisecond && state == PA_STREAM_READY) {
            self.meter = {};
            self.report({State::Unavailable});
        }
    }
    return G_SOURCE_CONTINUE;
}

void Audio::contextChanged(pa_context* context, void* data) {
    auto& self = *static_cast<Audio*>(data);
    switch (pa_context_get_state(context)) {
        case PA_CONTEXT_READY: {
            pa_context_set_subscribe_callback(context, serverEvent, &self);
            self.subscribe(true);
            break;
        }
        case PA_CONTEXT_FAILED:
        case PA_CONTEXT_TERMINATED:
            self.retry(errorState(context));
            break;
        default: break;
    }
}

void Audio::subscribe(bool watchUsage) {
    watchingUsage = watchUsage;
    const auto events = static_cast<pa_subscription_mask_t>(PA_SUBSCRIPTION_MASK_SERVER | PA_SUBSCRIPTION_MASK_SOURCE |
        (watchUsage ? PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT : PA_SUBSCRIPTION_MASK_NULL));
    if (auto* op = pa_context_subscribe(context, events, subscriptionReady, this)) pa_operation_unref(op);
    else subscriptionReady(context, 0, this);
}

void Audio::subscriptionReady(pa_context* context, int success, void* data) {
    auto& self = *static_cast<Audio*>(data);
    if (success) {
        self.connectDeadline = 0;
        self.refreshUsage();
        self.refresh();
    } else if (self.watchingUsage) {
        self.subscribe(false);
    } else {
        self.retry(errorState(context));
    }
}

void Audio::serverEvent(pa_context*, pa_subscription_event_type_t event, uint32_t index, void* data) {
    auto& self = *static_cast<Audio*>(data);
    const int facility = event & PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
    const int change = event & PA_SUBSCRIPTION_EVENT_TYPE_MASK;
    self.refreshUsage();
    if (facility != PA_SUBSCRIPTION_EVENT_SERVER && (facility != PA_SUBSCRIPTION_EVENT_SOURCE ||
        (index != self.source.index && change == PA_SUBSCRIPTION_EVENT_CHANGE))) return;

    self.meter = {};
    if (self.lastReading.segments) self.report({State::Silent});
    self.refresh();
}

void Audio::refreshUsage() {
    if (!watchingUsage) return;
    if (usage.operation) {
        usage.pending = true;
        return;
    }
    usage.deadline = g_get_monotonic_time() + 5 * Second;
    usage.operation = pa_context_get_source_output_info_list(context, recordingInfo, this);
    if (!usage.operation) finishUsage(false);
}

void Audio::recordingInfo(pa_context* context, const pa_source_output_info* info, int end, void* data) {
    auto& self = *static_cast<Audio*>(data);
    auto& usage = self.usage;
    if (!end) {
        const auto ownClient = pa_context_get_index(context);
        if (ownClient != PA_INVALID_INDEX && info->client != PA_INVALID_INDEX && info->client != ownClient &&
            !info->corked && info->source != PA_INVALID_INDEX) usage.sources.push_back(info->source);
        return;
    }
    if (end > 0 && !usage.pending && !usage.sources.empty()) {
        pa_operation_unref(usage.operation);
        usage.operation = pa_context_get_source_info_list(context, recordingSource, &self);
        if (usage.operation) return;
    }
    self.finishUsage(false);
}

void Audio::recordingSource(pa_context*, const pa_source_info* info, int end, void* data) {
    auto& self = *static_cast<Audio*>(data);
    auto& usage = self.usage;
    if (end) {
        self.finishUsage(end > 0 && usage.active);
    } else if (info->state == PA_SOURCE_RUNNING && isMicrophone(*info) &&
               std::find(usage.sources.begin(), usage.sources.end(), info->index) != usage.sources.end()) {
        usage.active = true;
    }
}

void Audio::finishUsage(bool active) {
    if (usage.operation) pa_operation_unref(usage.operation);
    const bool pending = usage.pending;
    usage = {};
    if (pending) {
        refreshUsage();
    } else if (otherAppActive != active) {
        otherAppActive = active;
        report(lastReading);
    }
}

void Audio::refresh() {
    if (queryDeadline) {
        refreshPending = true;
        return;
    }
    candidate = {};
    queryDeadline = g_get_monotonic_time() + 5 * Second;
    if (auto* op = pa_context_get_server_info(context, serverInfo, this)) pa_operation_unref(op);
    else retry(errorState(context));
}

void Audio::serverInfo(pa_context* context, const pa_server_info* info, void* data) {
    auto& self = *static_cast<Audio*>(data);
    if (!info) self.retry(errorState(context));
    else if (!info->default_source_name || !*info->default_source_name) self.selectSource();
    else if (auto* op = pa_context_get_source_info_by_name(context, info->default_source_name, sourceInfo, &self)) {
        pa_operation_unref(op);
    } else self.retry(errorState(context));
}

void Audio::sourceInfo(pa_context* context, const pa_source_info* info, int end, void* data) {
    auto& self = *static_cast<Audio*>(data);
    if (end) {
        if (end < 0 && pa_context_errno(context) != PA_ERR_NOENTITY) self.retry(errorState(context));
        else self.selectSource();
        return;
    }
    auto& source = self.candidate;
    source.name = info->name;
    source.description = info->description ? info->description : info->name;
    source.channels = info->channel_map;
    source.index = info->index;
    if (!isMicrophone(*info)) {
        source.state = State::Missing;
    } else if (info->mute) {
        source.state = State::Muted;
    } else if (pa_cvolume_max(&info->volume) == PA_VOLUME_MUTED) {
        source.state = State::ZeroVolume;
    } else {
        source.state = State::Connecting;
    }
}

MuteControl Audio::muteControl() const {
    if (source.state == State::Missing) return MuteControl::Unavailable;
    if (muteRequest.index != PA_INVALID_INDEX) return MuteControl::Pending;
    if (muteErrorUntil) return MuteControl::Failed;
    return source.state == State::Muted ? MuteControl::Unmute : MuteControl::Mute;
}

MuteTarget Audio::muteTarget() const {
    return {muteRevision, source.state != State::Muted};
}

void Audio::setMute(MuteTarget target) {
    if (target.revision != muteRevision || source.state == State::Missing || muteRequest.index != PA_INVALID_INDEX) return;
    muteErrorUntil = 0;
    muteRequest = {source.index, target.muted};
    report(lastReading);
    refresh();
}

void Audio::muteCompleted(pa_context*, int, void* data) {
    auto& self = *static_cast<Audio*>(data);
    self.queryDeadline = 0;
    self.refreshPending = false;
    self.refresh();
}

void Audio::selectSource() {
    queryDeadline = 0;
    if (std::exchange(refreshPending, false)) {
        refresh();
        return;
    }
    const bool switched = source.index != candidate.index || source.name != candidate.name;
    if (switched || source.state != candidate.state) ++muteRevision;
    if (switched) muteErrorUntil = 0;
    if (muteRequest.index != PA_INVALID_INDEX) {
        const bool sameMic = !switched && candidate.index == muteRequest.index && candidate.state != State::Missing;
        const bool atTarget = (candidate.state == State::Muted) == muteRequest.muted;
        if (sameMic && !atTarget && !muteRequest.sent) {
            muteRequest.sent = true;
            queryDeadline = g_get_monotonic_time() + 5 * Second;
            if (auto* op = pa_context_set_source_mute_by_index(context, muteRequest.index, muteRequest.muted,
                                                               muteCompleted, this)) {
                pa_operation_unref(op);
                return;
            }
            queryDeadline = 0;
        }
        if (!sameMic || !atTarget) muteErrorUntil = g_get_monotonic_time() + 2 * Second;
        muteRequest = {};
    }
    if (switched ||
        candidate.state != State::Connecting || !pa_channel_map_equal(&source.channels, &candidate.channels)) closeStream();
    source = std::move(candidate);
    if (source.state != State::Connecting) report({source.state});
    else if (!stream) openStream();
    else report(lastReading);
}

void Audio::openStream() {
    if (!pa_channel_map_valid(&source.channels)) {
        retry(State::Unavailable);
        return;
    }
    const pa_sample_spec format{PA_SAMPLE_S16NE, 16000, source.channels.channels};
    const auto fragment = static_cast<uint32_t>(pa_usec_to_bytes(50000, &format));
    const pa_buffer_attr buffer{4 * fragment, UINT32_MAX, UINT32_MAX, UINT32_MAX, fragment};
    stream = pa_stream_new(context, "麦克风输入电平", &format, &source.channels);
    if (!stream) {
        retry(errorState(context));
        return;
    }
    lastSample = g_get_monotonic_time();
    report({State::Connecting});
    pa_stream_set_state_callback(stream, streamChanged, this);
    pa_stream_set_suspended_callback(stream, streamChanged, this);
    pa_stream_set_read_callback(stream, capture, this);
    const auto flags = static_cast<pa_stream_flags_t>(PA_STREAM_DONT_MOVE | PA_STREAM_ADJUST_LATENCY);
    if (pa_stream_connect_record(stream, source.name.c_str(), &buffer, flags) < 0 && stream) retry(errorState(context));
}

void Audio::closeStream() {
    meter = {};
    if (!stream) return;
    pa_stream_set_state_callback(stream, nullptr, nullptr);
    pa_stream_set_suspended_callback(stream, nullptr, nullptr);
    pa_stream_set_read_callback(stream, nullptr, nullptr);
    pa_stream_disconnect(stream);
    pa_stream_unref(stream);
    stream = nullptr;
}

void Audio::streamChanged(pa_stream* stream, void* data) {
    auto& self = *static_cast<Audio*>(data);
    switch (pa_stream_get_state(stream)) {
        case PA_STREAM_READY:
            self.lastSample = g_get_monotonic_time();
            if (pa_stream_is_suspended(stream) > 0) {
                self.meter = {};
                self.report({State::Unavailable});
            }
            break;
        case PA_STREAM_FAILED:
        case PA_STREAM_TERMINATED:
            self.retry(errorState(self.context));
            break;
        default: break;
    }
}

void Audio::capture(pa_stream* stream, size_t, void* data) {
    auto& self = *static_cast<Audio*>(data);
    int peak = 0;
    bool received = false;
    while (true) {
        const void* bytes = nullptr;
        size_t count = 0;
        if (pa_stream_peek(stream, &bytes, &count) < 0) {
            self.retry(errorState(self.context));
            return;
        }
        if (!count) break;
        if (bytes) {
            received = true;
            const auto* samples = static_cast<const unsigned char*>(bytes);
            for (size_t offset = 0; offset + sizeof(int16_t) <= count; offset += sizeof(int16_t)) {
                int16_t sample;
                std::memcpy(&sample, samples + offset, sizeof(sample));
                peak = std::max(peak, std::abs(static_cast<int>(sample)));
            }
        }
        pa_stream_drop(stream);
    }
    if (received && !self.queryDeadline && pa_stream_is_suspended(stream) == 0) {
        self.lastSample = g_get_monotonic_time();
        self.report(self.meter.update(peak, self.lastSample / Millisecond));
    }
}

void Audio::report(Reading reading) {
    lastReading = reading;
    publish(receiver, {reading, otherAppActive, muteControl()}, source.description);
}
