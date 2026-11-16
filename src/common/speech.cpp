#include "speech.h"

#include "log.h"

#include <prism.h>

#include <atomic>
#include <mutex>

namespace Speech {

namespace {

std::mutex sMutex;
PrismContext* sCtx = nullptr;
PrismBackend* sBackend = nullptr;

// Set from Prism's availability thread; consumed on the next Speak so the swap happens under sMutex.
std::atomic<bool> sRebindRequested{false};

void PRISM_CALL OnPrismLog(void*, PrismLogLevel level, const char* source, const char* message) {
    const char* src = source ? source : "prism";
    const char* msg = message ? message : "";
    switch (level) {
        case PRISM_LOG_LEVEL_ERROR: LOG_ERROR("[%s] %s", src, msg); break;
        case PRISM_LOG_LEVEL_WARN:  LOG_WARN("[%s] %s", src, msg); break;
        case PRISM_LOG_LEVEL_INFO:  LOG_INFO("[%s] %s", src, msg); break;
        default:                    LOG_DEBUG("[%s] %s", src, msg); break;
    }
}

void PRISM_CALL OnBackendAvailability(void*, PrismBackendId, const char* name, bool available) {
    LOG_INFO("Speech backend '%s' became %s", name ? name : "?", available ? "available" : "unavailable");
    sRebindRequested.store(true, std::memory_order_relaxed);
}

// Caller holds sMutex.
bool RebindBackend() {
    if (sBackend) {
        (void)prism_backend_stop(sBackend);
        prism_backend_free(sBackend);
        sBackend = nullptr;
    }
    sBackend = prism_registry_create_best(sCtx);
    if (!sBackend) {
        LOG_WARN("No speech backend available");
        return false;
    }
    LOG_INFO("Speech backend: %s", prism_backend_name(sBackend));
    return true;
}

} // namespace

bool Init() {
    std::lock_guard lock(sMutex);
    if (sCtx) return true;

    (void)prism_set_log_handler(PrismLogHandler{&OnPrismLog, nullptr});
    (void)prism_set_log_level(PRISM_LOG_LEVEL_INFO);

    PrismConfig cfg = prism_config_init();
    cfg.availability_callback = &OnBackendAvailability;
    cfg.availability_poll_interval_ms = 2000;
    cfg.availability_debounce_samples = 2;
    cfg.availability_backoff_max_ms = 30000;
    cfg.availability_auto_power_manage = true;

    sCtx = prism_init(&cfg);
    if (!sCtx) {
        LOG_ERROR("prism_init failed");
        return false;
    }
    RebindBackend();
    return true;
}

void Shutdown() {
    std::lock_guard lock(sMutex);
    if (!sCtx) return;
    if (sBackend) {
        (void)prism_backend_stop(sBackend);
        prism_backend_free(sBackend);
        sBackend = nullptr;
    }
    prism_shutdown(sCtx);
    sCtx = nullptr;
    (void)prism_set_log_handler(PrismLogHandler{nullptr, nullptr});
}

namespace {
std::atomic<SpeakObserver> sObserver{nullptr};
std::atomic<bool> sMuted{false};
} // namespace

void SetObserver(SpeakObserver observer) { sObserver.store(observer); }
void SetMuted(bool muted) { sMuted.store(muted); }
bool Muted() { return sMuted.load(); }

void Speak(const std::string& text, bool interrupt) {
    if (text.empty()) return;
    if (SpeakObserver obs = sObserver.load()) obs(text);
    std::lock_guard lock(sMutex);
    if (!sCtx) return;

    LOG_INFO("Speak: \"%s\"%s", text.c_str(), sMuted.load() ? " (muted)" : "");
    if (sMuted.load()) return;

    if (sRebindRequested.exchange(false, std::memory_order_relaxed) || !sBackend)
        RebindBackend();
    if (!sBackend) return;

    PrismError err = prism_backend_speak(sBackend, text.c_str(), interrupt);
    if (err == PRISM_OK) return;

    LOG_WARN("Speech failed on '%s': %s", prism_backend_name(sBackend), prism_error_string(err));
    if (RebindBackend()) {
        err = prism_backend_speak(sBackend, text.c_str(), interrupt);
        if (err != PRISM_OK) LOG_ERROR("Speech failed after re-bind: %s", prism_error_string(err));
    }
}

void Silence() {
    std::lock_guard lock(sMutex);
    if (sBackend) (void)prism_backend_stop(sBackend);
}

} // namespace Speech
