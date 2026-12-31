// EasyEffects Android - legacy AudioEffect HAL library ("soundfx" library).
//
// AudioFlinger loads this library for our effects (see android/fx/README.md).
// One "master" effect runs the whole Engine chain; the 32 per-effect UUIDs
// expose each effect as a normal Android AudioEffect. Parameters are pulled
// from a JSON state file written by the Android app.
#include "ae_abi.h"
#include "ee_uuids.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include "ee/engine.h"
#include "ee/dsp.h"

#ifdef __ANDROID__
#include <android/log.h>
#define EE_LOG_INFO(fmt, ...) __android_log_print(ANDROID_LOG_INFO, "EasyEffectsHAL", fmt, ##__VA_ARGS__)
#define EE_LOG_ERR(fmt, ...) __android_log_print(ANDROID_LOG_ERROR, "EasyEffectsHAL", fmt, ##__VA_ARGS__)
#else
#define EE_LOG_INFO(fmt, ...) do { std::fprintf(stderr, "[ee-hal] " fmt "\n", ##__VA_ARGS__); } while (0)
#define EE_LOG_ERR(fmt, ...) do { std::fprintf(stderr, "[ee-hal] ERROR: " fmt "\n", ##__VA_ARGS__); } while (0)
#endif

namespace {

constexpr const char* kDefaultStateFile = "/data/local/tmp/easyeffects/state.json";

std::string stateFilePath() {
    const char* env = std::getenv("EE_STATE_FILE");
    if (env != nullptr && *env != '\0') return env;
    return kDefaultStateFile;
}

std::string metersFilePath() {
    const std::string state = stateFilePath();
    const size_t slash = state.find_last_of('/');
    if (slash == std::string::npos) return "meters.json";
    return state.substr(0, slash + 1) + "meters.json";
}

// The audio HAL service usually runs as `audioserver`, so it cannot create
// files in the app-owned control directory. deploy.sh pre-creates meters.json
// with mode 0666; rewrite it in place and truncate the previous content.
void writeMetersFile(const std::string& json) {
    const std::string path = metersFilePath();
    FILE* f = std::fopen(path.c_str(), "r+b");
    if (f == nullptr) f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) return;
    std::fseek(f, 0, SEEK_SET);
    std::fwrite(json.data(), 1, json.size(), f);
    if (ftruncate(fileno(f), static_cast<off_t>(json.size())) != 0) {
        // nothing useful to do; the written prefix is still valid JSON
    }
    std::fflush(f);
    std::fclose(f);
}

std::string readStateFile() {
    const std::string path = stateFilePath();
    FILE* f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) return {};
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return {};
    }
    const long sz = std::ftell(f);
    if (sz <= 0 || sz > 8 * 1024 * 1024) {
        std::fclose(f);
        return {};
    }
    std::rewind(f);
    std::string s(static_cast<size_t>(sz), '\0');
    const size_t rd = std::fread(s.data(), 1, s.size(), f);
    std::fclose(f);
    s.resize(rd);
    return s;
}

const ee_hal::UuidDef* findDefById(const char* id) {
    for (int i = 0; i < ee_hal::kUuidDefCount; ++i) {
        if (std::strcmp(ee_hal::kUuidDefs[i].id, id) == 0) return &ee_hal::kUuidDefs[i];
    }
    return nullptr;
}

const ee_hal::UuidDef* findDefByUuid(const effect_uuid_t* uuid) {
    if (uuid == nullptr) return nullptr;
    for (int i = 0; i < ee_hal::kUuidDefCount; ++i) {
        if (std::memcmp(&ee_hal::kUuidDefs[i].uuid, uuid, sizeof(effect_uuid_t)) == 0) {
            return &ee_hal::kUuidDefs[i];
        }
    }
    return nullptr;
}

struct EeEffect;

class ConfigManager {
public:
    static ConfigManager& get() {
        static ConfigManager m;
        return m;
    }
    void add(EeEffect* e);
    void remove(EeEffect* e);

private:
    ConfigManager() : thread_([this] { run(); }) {}
    ~ConfigManager() {
        stop_.store(true, std::memory_order_relaxed);
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }
    ConfigManager(const ConfigManager&) = delete;
    ConfigManager& operator=(const ConfigManager&) = delete;

    void run();

    std::mutex mu_;
    std::condition_variable cv_;
    std::atomic<bool> stop_{false};
    std::vector<EeEffect*> effects_;
    std::thread thread_;
    std::string lastText_;
    int meterTick_ = 0;
    bool haveBaseline_ = false;
    long long lastMtimeSec_ = -1;
    long long lastMtimeNsec_ = -1;
    long long lastSize_ = -1;
};

struct EeEffect {
    // Must be the first member: the handle returned to AudioFlinger is the
    // address of this field, and self is cast back to EeEffect*.
    const effect_interface_s* itfe;
    std::string targetId;  // empty => master chain, otherwise single effect id
    ee::Engine engine;
    std::mutex mutex;
    effect_config_t config{};
    bool configured_ = false;
    bool enabled_ = false;
    int channels_ = 0;
    int format_ = 0;
    int capacity_ = 0;
    std::vector<std::vector<float>> scratch_;
    // Diagnostics: log input/output RMS every ~2 s of processed audio.
    uint64_t statFrames_ = 0;
    double statIn_ = 0.0;
    double statOut_ = 0.0;
    FILE* dumpIn_ = nullptr;
    FILE* dumpOut_ = nullptr;
    long long dumpFramesLeft_ = 0;
    bool dumpChecked_ = false;
    // Master output stage: make-up of the static input/output attenuation of
    // the enabled effects (preset "preamp") plus an always-on safety limiter.
    float compTarget_ = 1.0F;
    float compCur_ = 1.0F;
    float compCoeff_ = 0.0F;
    ee::DelayLine limDelay_;
    std::vector<uint64_t> limQIdx_;
    std::vector<float> limQVal_;
    int limQCap_ = 0;
    int limQHead_ = 0;
    int limQTail_ = 0;
    uint64_t limSample_ = 0;
    int limLookahead_ = 0;
    float limCeil_ = 0.97F;
    float limGain_ = 1.0F;
    float limAttackCoeff_ = 0.0F;
    float limReleaseCoeff_ = 0.0F;

    explicit EeEffect(const char* id) : targetId(id != nullptr && std::strcmp(id, "master") != 0 ? id : "") {
        engine.prepare(48000.0, 1024, 2);
        const std::string initial = readStateFile();
        if (!initial.empty()) applyConfigInternal(initial);
    }

    ~EeEffect() { closeDump(); }

    void closeDump() {
        if (dumpIn_ != nullptr) std::fclose(dumpIn_);
        if (dumpOut_ != nullptr) std::fclose(dumpOut_);
        dumpIn_ = nullptr;
        dumpOut_ = nullptr;
        dumpFramesLeft_ = 0;
    }

    void writeDump(bool input, int ch, int n) {
        if (dumpFramesLeft_ <= 0) return;
        FILE* f = input ? dumpIn_ : dumpOut_;
        if (f == nullptr) return;
        std::vector<float> tmp(static_cast<size_t>(n) * static_cast<size_t>(ch));
        for (int i = 0; i < n; ++i) {
            for (int c = 0; c < ch; ++c) {
                tmp[static_cast<size_t>(i) * static_cast<size_t>(ch) + static_cast<size_t>(c)] =
                    scratch_[static_cast<size_t>(c)][static_cast<size_t>(i)];
            }
        }
        std::fwrite(tmp.data(), sizeof(float), tmp.size(), f);
        if (!input) {
            dumpFramesLeft_ -= n;
            if (dumpFramesLeft_ <= 0) {
                closeDump();
                EE_LOG_INFO("pcm dump finished");
            }
        }
    }

    void applyConfigInternal(const std::string& text) {
        std::string err;
        if (!engine.applyStateJson(text, &err)) {
            EE_LOG_ERR("failed to apply state: %s", err.c_str());
            return;
        }
        if (!targetId.empty()) {
            for (auto& slot : engine.slots()) {
                slot->setEnabled(targetId == slot->info().id);
            }
            return;
        }
        // Loudness compensation: the enabled chain's static input/output gains
        // (typically an upstream preset's EQ preamp) are attenuated on purpose
        // for headroom; add the attenuation back at the master output so the
        // result keeps the loudness of the dry signal. Only attenuation is
        // compensated, capped at +24 dB, and the limiter below guards peaks.
        float sumDb = 0.0F;
        for (auto& slot : engine.slots()) {
            if (!slot->enabled() || slot->bypass()) continue;
            sumDb += slot->inputGainDb() + slot->outputGainDb();
            const auto params = slot->effect().params();
            for (std::size_t i = 0; i < params.size(); ++i) {
                const char* key = params[i].key;
                if (std::strcmp(key, "inputGain") == 0 || std::strcmp(key, "outputGain") == 0) {
                    sumDb += slot->effect().getParam(static_cast<uint32_t>(i));
                }
            }
        }
        const float compDb = std::clamp(-sumDb, 0.0F, 24.0F);
        compTarget_ = ee::dbToLin(compDb);
        EE_LOG_INFO("loudness compensation %.2f dB", static_cast<double>(compDb));
    }

    void applyConfig(const std::string& text) {
        std::lock_guard<std::mutex> lock(mutex);
        applyConfigInternal(text);
    }

    int setConfig(const effect_config_t* cfg) {
        const uint32_t sr = cfg->inputCfg.samplingRate != 0 ? cfg->inputCfg.samplingRate
                                                             : cfg->outputCfg.samplingRate;
        uint32_t chMask = cfg->inputCfg.channels != 0 ? cfg->inputCfg.channels : cfg->outputCfg.channels;
        int ch = __builtin_popcount(chMask);
        if (ch < 1 || ch > 2) return -EINVAL;
        int fmt = cfg->inputCfg.format != 0 ? cfg->inputCfg.format : cfg->outputCfg.format;
        if (cfg->outputCfg.format != 0 && cfg->outputCfg.format != fmt) return -EINVAL;
        if (fmt != AE_AUDIO_FORMAT_PCM_FLOAT && fmt != AE_AUDIO_FORMAT_PCM_16_BIT) return -EINVAL;
        if (sr < 8000 || sr > 192000) return -EINVAL;
        uint32_t cap = static_cast<uint32_t>(cfg->inputCfg.buffer.frameCount);
        if (cap == 0) cap = static_cast<uint32_t>(cfg->outputCfg.buffer.frameCount);
        if (cap == 0) cap = 1024;
        if (cap > 16384) cap = 16384;

        config = *cfg;
        configured_ = true;
        channels_ = ch;
        format_ = fmt;
        capacity_ = static_cast<int>(cap);
        scratch_.assign(static_cast<size_t>(ch), std::vector<float>(static_cast<size_t>(cap), 0.0F));
        engine.prepare(static_cast<double>(sr), capacity_, ch);
        limLookahead_ = std::max(1, static_cast<int>(std::lround(0.002 * static_cast<double>(sr))));
        limDelay_.prepare(limLookahead_ + capacity_ + 8, ch);
        limQCap_ = limLookahead_ + 8;
        limQIdx_.assign(static_cast<std::size_t>(limQCap_), 0);
        limQVal_.assign(static_cast<std::size_t>(limQCap_), 1.0F);
        limQHead_ = limQTail_ = 0;
        limSample_ = 0;
        limGain_ = 1.0F;
        limAttackCoeff_ = std::exp(-1.0F / std::max(1.0F, 0.0005F * static_cast<float>(sr)));
        limReleaseCoeff_ = std::exp(-1.0F / std::max(1.0F, 0.050F * static_cast<float>(sr)));
        compCoeff_ = 1.0F - std::exp(-1.0F / std::max(1.0F, 0.030F * static_cast<float>(sr)));
        compCur_ = compTarget_;
        return 0;
    }

    // Output stage of the master effect: loudness compensation gain (smoothed)
    // followed by a linked look-ahead brick-wall limiter.
    void applyMasterStage(int n) {
        if (n <= 0 || !targetId.empty() || !configured_) return;
        const int ch = channels_;
        if (compCur_ != compTarget_) {
            for (int i = 0; i < n; ++i) {
                compCur_ += (compTarget_ - compCur_) * compCoeff_;
                for (int c = 0; c < ch; ++c) scratch_[static_cast<std::size_t>(c)][static_cast<std::size_t>(i)] *= compCur_;
            }
        } else if (compCur_ != 1.0F) {
            for (int c = 0; c < ch; ++c) {
                float* p = scratch_[static_cast<std::size_t>(c)].data();
                for (int i = 0; i < n; ++i) p[i] *= compCur_;
            }
        }
        const int L = limLookahead_;
        for (int i = 0; i < n; ++i) {
            const uint64_t sample = limSample_++;
            float peak = 0.0F;
            for (int c = 0; c < ch; ++c) {
                peak = std::max(peak, std::fabs(scratch_[static_cast<std::size_t>(c)][static_cast<std::size_t>(i)]));
            }
            const float required = peak > limCeil_ ? limCeil_ / peak : 1.0F;
            // Monotonic queue of the minimum required gain over [sample-L, sample].
            while (limQHead_ != limQTail_) {
                const int last = (limQTail_ - 1 + limQCap_) % limQCap_;
                if (limQVal_[static_cast<std::size_t>(last)] >= required) {
                    limQTail_ = last;
                } else {
                    break;
                }
            }
            limQIdx_[static_cast<std::size_t>(limQTail_)] = sample;
            limQVal_[static_cast<std::size_t>(limQTail_)] = required;
            limQTail_ = (limQTail_ + 1) % limQCap_;
            while (limQHead_ != limQTail_ &&
                   limQIdx_[static_cast<std::size_t>(limQHead_)] + static_cast<uint64_t>(L) < sample) {
                limQHead_ = (limQHead_ + 1) % limQCap_;
            }
            const float windowMin = limQHead_ == limQTail_ ? 1.0F : limQVal_[static_cast<std::size_t>(limQHead_)];
            if (windowMin < limGain_) {
                limGain_ = windowMin + limAttackCoeff_ * (limGain_ - windowMin);
            } else {
                limGain_ = windowMin + limReleaseCoeff_ * (limGain_ - windowMin);
            }
            const float applied = std::min(limGain_, windowMin);
            for (int c = 0; c < ch; ++c) {
                limDelay_.push(c, scratch_[static_cast<std::size_t>(c)][static_cast<std::size_t>(i)]);
            }
            for (int c = 0; c < ch; ++c) {
                scratch_[static_cast<std::size_t>(c)][static_cast<std::size_t>(i)] =
                    limDelay_.read(c, static_cast<float>(L)) * applied;
            }
        }
    }

    int32_t process(audio_buffer_t* inBuffer, audio_buffer_t* outBuffer) {
        if (!configured_) return 0;  // nothing configured yet, pass-through
        if (inBuffer == nullptr || outBuffer == nullptr) return -EINVAL;
        const size_t frames = std::min(inBuffer->frameCount, outBuffer->frameCount);
        if (frames == 0) return 0;
        if (!dumpChecked_) {
            dumpChecked_ = true;
            if (targetId.empty() && access("/data/local/tmp/easyeffects/pcm_dump_on", F_OK) == 0) {
                dumpIn_ = std::fopen("/data/local/tmp/easyeffects/pcm_in.f32", "wb");
                dumpOut_ = std::fopen("/data/local/tmp/easyeffects/pcm_out.f32", "wb");
                dumpFramesLeft_ = 48000LL * 15LL;
                EE_LOG_INFO("pcm dump started");
            }
        }
        const int ch = channels_;
        const bool accumulate = config.outputCfg.accessMode == EFFECT_BUFFER_ACCESS_ACCUMULATE;
        float* ptrs[2] = {scratch_[0].data(), ch > 1 ? scratch_[1].data() : nullptr};
        size_t done = 0;
        while (done < frames) {
            const int n = static_cast<int>(
                std::min<size_t>(frames - done, static_cast<size_t>(capacity_)));
            if (format_ == AE_AUDIO_FORMAT_PCM_FLOAT) {
                const float* in = inBuffer->f32 + done * static_cast<size_t>(ch);
                float* out = outBuffer->f32 + done * static_cast<size_t>(ch);
                for (int c = 0; c < ch; ++c) {
                    float* dst = scratch_[static_cast<size_t>(c)].data();
                    for (int i = 0; i < n; ++i) dst[i] = in[i * ch + c];
                }
                writeDump(true, ch, n);
                for (int c = 0; c < ch; ++c) {
                    const float* s = scratch_[static_cast<size_t>(c)].data();
                    for (int i = 0; i < n; ++i) statIn_ += s[i] * s[i];
                }
                engine.process(ptrs, ch, n);
                applyMasterStage(n);
                writeDump(false, ch, n);
                for (int c = 0; c < ch; ++c) {
                    const float* s = scratch_[static_cast<size_t>(c)].data();
                    for (int i = 0; i < n; ++i) statOut_ += s[i] * s[i];
                }
                statFrames_ += static_cast<uint64_t>(n) * static_cast<uint64_t>(ch);
                if (statFrames_ >= 48000ull * 2ull * 2ull) {
                    EE_LOG_INFO("processed rms in=%.6f out=%.6f frames=%llu",
                                std::sqrt(statIn_ / static_cast<double>(statFrames_)),
                                std::sqrt(statOut_ / static_cast<double>(statFrames_)),
                                static_cast<unsigned long long>(statFrames_));
                    statFrames_ = 0;
                    statIn_ = 0.0;
                    statOut_ = 0.0;
                }
                for (int c = 0; c < ch; ++c) {
                    const float* src = scratch_[static_cast<size_t>(c)].data();
                    for (int i = 0; i < n; ++i) {
                        if (accumulate) {
                            out[i * ch + c] += src[i];
                        } else {
                            out[i * ch + c] = src[i];
                        }
                    }
                }
            } else {
                const int16_t* in = inBuffer->s16 + done * static_cast<size_t>(ch);
                int16_t* out = outBuffer->s16 + done * static_cast<size_t>(ch);
                for (int c = 0; c < ch; ++c) {
                    float* dst = scratch_[static_cast<size_t>(c)].data();
                    for (int i = 0; i < n; ++i) dst[i] = static_cast<float>(in[i * ch + c]) * (1.0F / 32768.0F);
                }
                writeDump(true, ch, n);
                engine.process(ptrs, ch, n);
                applyMasterStage(n);
                writeDump(false, ch, n);
                for (int c = 0; c < ch; ++c) {
                    const float* src = scratch_[static_cast<size_t>(c)].data();
                    for (int i = 0; i < n; ++i) {
                        int32_t v = static_cast<int32_t>(std::lrintf(src[i] * 32768.0F));
                        v = std::clamp(v, -32768, 32767);
                        if (accumulate) {
                            const int32_t s = static_cast<int32_t>(out[i * ch + c]) + v;
                            out[i * ch + c] = static_cast<int16_t>(std::clamp(s, -32768, 32767));
                        } else {
                            out[i * ch + c] = static_cast<int16_t>(v);
                        }
                    }
                }
            }
            done += static_cast<size_t>(n);
        }
        return 0;
    }

    void getDescriptor(effect_descriptor_t* d) const {
        const ee_hal::UuidDef* def = findDefById(targetId.empty() ? "master" : targetId.c_str());
        if (def == nullptr) return;
        std::memset(d, 0, sizeof(*d));
        d->type = def->type;
        d->uuid = def->uuid;
        d->apiVersion = EFFECT_CONTROL_API_VERSION;
        d->flags = EFFECT_FLAG_TYPE_INSERT | EFFECT_FLAG_INSERT_LAST;
        d->cpuLoad = 10;
        d->memoryUsage = 128;
        if (targetId.empty()) {
            std::snprintf(d->name, sizeof(d->name), "EasyEffects DSP");
        } else {
            std::snprintf(d->name, sizeof(d->name), "EasyEffects %s", def->name);
        }
        std::snprintf(d->implementor, sizeof(d->implementor), "Lychee0829 / EasyEffects Android");
    }
};

void ConfigManager::add(EeEffect* e) {
    std::lock_guard<std::mutex> lock(mu_);
    effects_.push_back(e);
}

void ConfigManager::remove(EeEffect* e) {
    std::lock_guard<std::mutex> lock(mu_);
    effects_.erase(std::remove(effects_.begin(), effects_.end(), e), effects_.end());
}

void ConfigManager::run() {
    std::unique_lock<std::mutex> lock(mu_);
    while (!stop_.load(std::memory_order_relaxed)) {
        cv_.wait_for(lock, std::chrono::milliseconds(100),
                     [this] { return stop_.load(std::memory_order_relaxed); });
        if (stop_.load(std::memory_order_relaxed)) break;

        const std::string path = stateFilePath();
        struct stat st {};
        bool changed = false;
        ++meterTick_;
        if (meterTick_ >= 5) {
            meterTick_ = 0;
            std::string meters;
            for (EeEffect* e : effects_) {
                if (!e->targetId.empty()) continue;
                std::unique_lock<std::mutex> fxLock(e->mutex, std::try_to_lock);
                if (fxLock.owns_lock()) {
                    meters = e->engine.meterJson();
                    break;
                }
            }
            if (!meters.empty()) writeMetersFile(meters);
        }
        if (stat(path.c_str(), &st) == 0) {
            const long long mtsec = static_cast<long long>(st.st_mtim.tv_sec);
            const long long mtnsec = static_cast<long long>(st.st_mtim.tv_nsec);
            const long long sz = static_cast<long long>(st.st_size);
            if (!haveBaseline_ || mtsec != lastMtimeSec_ || mtnsec != lastMtimeNsec_ || sz != lastSize_) {
                changed = true;
                haveBaseline_ = true;
                lastMtimeSec_ = mtsec;
                lastMtimeNsec_ = mtnsec;
                lastSize_ = sz;
            }
        } else {
            haveBaseline_ = false;
        }
        if (!changed) continue;
        std::string text = readStateFile();
        if (text.empty() || text == lastText_) continue;
        lastText_ = text;
        for (EeEffect* e : effects_) e->applyConfig(text);
    }
}

int32_t halProcess(effect_handle_t self, audio_buffer_t* inBuffer, audio_buffer_t* outBuffer) {
    auto* fx = reinterpret_cast<EeEffect*>(self);
    if (fx == nullptr) return -EINVAL;
    std::lock_guard<std::mutex> lock(fx->mutex);
    if (!fx->enabled_) return 0;
    return fx->process(inBuffer, outBuffer);
}

int32_t halProcessReverse(effect_handle_t self, audio_buffer_t* inBuffer, audio_buffer_t* outBuffer) {
    (void)self;
    (void)inBuffer;
    (void)outBuffer;
    return 0;
}

int32_t replyStatus(uint32_t* replySize, void* pReplyData, int32_t value) {
    // Several HAL wrappers issue commands without a reply buffer (notably
    // SET_CONFIG); the command must still succeed.
    if (replySize != nullptr && pReplyData != nullptr && *replySize >= sizeof(int32_t)) {
        *reinterpret_cast<int32_t*>(pReplyData) = value;
        *replySize = sizeof(int32_t);
    }
    return 0;
}

int32_t halCommand(effect_handle_t self, uint32_t cmdCode, uint32_t cmdSize, void* pCmdData,
                   uint32_t* replySize, void* pReplyData) {
    auto* fx = reinterpret_cast<EeEffect*>(self);
    if (fx == nullptr) return -EINVAL;
    switch (cmdCode) {
        case EFFECT_CMD_INIT: {
            std::lock_guard<std::mutex> lock(fx->mutex);
            fx->engine.reset();
            return replyStatus(replySize, pReplyData, 0);
        }
        case EFFECT_CMD_SET_CONFIG: {
            if (pCmdData == nullptr || cmdSize < sizeof(effect_config_t)) {
                return -EINVAL;
            }
            std::lock_guard<std::mutex> lock(fx->mutex);
            const int rc = fx->setConfig(reinterpret_cast<const effect_config_t*>(pCmdData));
            replyStatus(replySize, pReplyData, rc);
            return rc;
        }
        case EFFECT_CMD_RESET: {
            std::lock_guard<std::mutex> lock(fx->mutex);
            fx->engine.reset();
            return 0;
        }
        case EFFECT_CMD_ENABLE: {
            std::lock_guard<std::mutex> lock(fx->mutex);
            fx->enabled_ = true;
            return replyStatus(replySize, pReplyData, 0);
        }
        case EFFECT_CMD_DISABLE: {
            std::lock_guard<std::mutex> lock(fx->mutex);
            fx->enabled_ = false;
            return replyStatus(replySize, pReplyData, 0);
        }
        case EFFECT_CMD_SET_CONFIG_REVERSE: {
            return replyStatus(replySize, pReplyData, 0);
        }
        case EFFECT_CMD_GET_CONFIG: {
            if (pReplyData == nullptr || replySize == nullptr || *replySize < sizeof(effect_config_t)) {
                return -EINVAL;
            }
            std::lock_guard<std::mutex> lock(fx->mutex);
            *reinterpret_cast<effect_config_t*>(pReplyData) = fx->config;
            *replySize = sizeof(effect_config_t);
            return 0;
        }
        case EFFECT_CMD_GET_CONFIG_REVERSE: {
            if (pReplyData == nullptr || replySize == nullptr || *replySize < sizeof(effect_config_t)) {
                return -EINVAL;
            }
            std::lock_guard<std::mutex> lock(fx->mutex);
            *reinterpret_cast<effect_config_t*>(pReplyData) = fx->config;
            *replySize = sizeof(effect_config_t);
            return 0;
        }
        case EFFECT_CMD_SET_PARAM:
        case EFFECT_CMD_SET_PARAM_DEFERRED:
        case EFFECT_CMD_GET_PARAM:
        case EFFECT_CMD_SET_PARAM_COMMIT:
            // Parameters are controlled through the JSON state file, not the
            // legacy param interface.
            return replyStatus(replySize, pReplyData, -ENOSYS);
        case EFFECT_CMD_SET_DEVICE:
        case EFFECT_CMD_SET_VOLUME:
        case EFFECT_CMD_SET_AUDIO_MODE:
        case EFFECT_CMD_SET_INPUT_DEVICE:
        case EFFECT_CMD_SET_AUDIO_SOURCE:
        case EFFECT_CMD_OFFLOAD:
        case EFFECT_CMD_DUMP:
        case EFFECT_CMD_GET_FEATURE_SUPPORTED_CONFIGS:
        case EFFECT_CMD_GET_FEATURE_CONFIG:
        case EFFECT_CMD_SET_FEATURE_CONFIG:
            if (pReplyData != nullptr && replySize != nullptr && *replySize >= sizeof(int32_t)) {
                return replyStatus(replySize, pReplyData, 0);
            }
            return 0;
        default:
            return -EINVAL;
    }
}

int32_t halGetDescriptor(effect_handle_t self, effect_descriptor_t* pDescriptor) {
    auto* fx = reinterpret_cast<EeEffect*>(self);
    if (fx == nullptr || pDescriptor == nullptr) return -EINVAL;
    std::lock_guard<std::mutex> lock(fx->mutex);
    fx->getDescriptor(pDescriptor);
    return 0;
}

const effect_interface_s kInterface = {
    halProcess,
    halCommand,
    halGetDescriptor,
    halProcessReverse,
};

int32_t libGetDescriptor(const effect_uuid_t* uuid, effect_descriptor_t* pDescriptor) {
    if (uuid == nullptr || pDescriptor == nullptr) return -EINVAL;
    const ee_hal::UuidDef* def = findDefByUuid(uuid);
    if (def == nullptr) return -ENOENT;
    std::memset(pDescriptor, 0, sizeof(*pDescriptor));
    pDescriptor->type = def->type;
    pDescriptor->uuid = def->uuid;
    pDescriptor->apiVersion = EFFECT_CONTROL_API_VERSION;
    pDescriptor->flags = EFFECT_FLAG_TYPE_INSERT | EFFECT_FLAG_INSERT_LAST;
    pDescriptor->cpuLoad = 10;
    pDescriptor->memoryUsage = 128;
    if (std::strcmp(def->id, "master") == 0) {
        std::snprintf(pDescriptor->name, sizeof(pDescriptor->name), "EasyEffects DSP");
    } else {
        std::snprintf(pDescriptor->name, sizeof(pDescriptor->name), "EasyEffects %s", def->name);
    }
    std::snprintf(pDescriptor->implementor, sizeof(pDescriptor->implementor),
                  "Lychee0829 / EasyEffects Android");
    return 0;
}

int32_t libCreateEffect(const effect_uuid_t* uuid, int32_t sessionId, int32_t ioId,
                        effect_handle_t* pHandle) {
    (void)sessionId;
    (void)ioId;
    if (uuid == nullptr || pHandle == nullptr) return -EINVAL;
    const ee_hal::UuidDef* def = findDefByUuid(uuid);
    if (def == nullptr) return -ENOENT;
    auto* fx = new EeEffect(def->id);
    fx->itfe = &kInterface;
    ConfigManager::get().add(fx);
    *pHandle = (effect_handle_t)&fx->itfe;
    EE_LOG_INFO("created effect %s (session=%d io=%d)", def->id, sessionId, ioId);
    return 0;
}

int32_t libCreateEffect31(const effect_uuid_t* uuid, int32_t sessionId, int32_t ioId,
                          int32_t deviceId, effect_handle_t* pHandle) {
    (void)deviceId;
    return libCreateEffect(uuid, sessionId, ioId, pHandle);
}

int32_t libReleaseEffect(effect_handle_t handle) {
    if (handle == nullptr) return -EINVAL;
    auto* fx = reinterpret_cast<EeEffect*>(handle);
    ConfigManager::get().remove(fx);
    delete fx;
    return 0;
}

}  // namespace

extern "C" {
__attribute__((visibility("default"))) audio_effect_library_t AUDIO_EFFECT_LIBRARY_INFO_SYM = {
    AUDIO_EFFECT_LIBRARY_TAG,
    EFFECT_LIBRARY_API_VERSION_3_1,
    "EasyEffects Android",
    "Lychee0829 (EasyEffects Android port)",
    libCreateEffect,
    libReleaseEffect,
    libGetDescriptor,
    libCreateEffect31,
};
}
