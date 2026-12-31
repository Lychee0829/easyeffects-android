// EasyEffects Android - noise removal: noise reduction, speech processor,
// deep noise remover, echo canceller and voice suppressor.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#ifdef __ANDROID__
#include <android/log.h>
#endif
#include <rnnoise.h>

#include "common.h"
#include "ee/dsp.h"
#include "ee/effect_base.h"
#include "effects/effects.h"
#include "fft.h"

namespace ee {
namespace {

using namespace fx;

struct DenoiseSettings {
    float alpha = 1.5F;          // spectral over-subtraction factor
    float floor = 0.05F;         // minimum gain
    float releaseMs = 200.0F;
    bool vadEnforce = false;     // when false voice, force floor
    float vadThresDb = -50.0F;
    bool dereverb = false;
    float dereverbStrength = 0.0F;
    float postFilterBeta = 0.0F;
};

// Single-channel STFT spectral gate with noise tracking, VAD, dereverb and
// post-filter, shared by the noise-removal effects.
static const char* const kDeepModelLabels[] = {"DeepFilterNet", "DPDFNet"};
static const char* const kEchoNsLabels[] = {"Low", "Moderate", "High", "VeryHigh"};

class StftDenoiser {
public:
    static constexpr int kN = 1024;
    static constexpr int kH = 256;
    static constexpr int kBins = kN / 2 + 1;

    void prepare(double sr, int channels) {
        sr_ = sr;
        channels_ = std::clamp(channels, 1, 2);
        win_.resize(kN);
        for (int i = 0; i < kN; ++i) {
            const float h = 0.5F - 0.5F * std::cos(2.0F * static_cast<float>(kPi) * i / static_cast<float>(kN));
            win_[static_cast<size_t>(i)] = std::sqrt(h);
        }
        for (int c = 0; c < 2; ++c) {
            inRing_[c].assign(kN, 0.0F);
            outAccum_[c].assign(2 * kN, 0.0F);
            noise_[c].assign(kBins, 1e-4F);
            minConst_[c].assign(kBins, 1e9F);
            gainSm_[c].assign(kBins, 1.0F);
            reverb_[c].assign(kBins, 0.0F);
            prevMag_[c].assign(kBins, 0.0F);
        }
        reset();
    }

    void reset() {
        for (int c = 0; c < 2; ++c) {
            std::fill(inRing_[c].begin(), inRing_[c].end(), 0.0F);
            std::fill(outAccum_[c].begin(), outAccum_[c].end(), 0.0F);
            std::fill(noise_[c].begin(), noise_[c].end(), 1e-4F);
            std::fill(minConst_[c].begin(), minConst_[c].end(), 1e9F);
            std::fill(gainSm_[c].begin(), gainSm_[c].end(), 1.0F);
            std::fill(reverb_[c].begin(), reverb_[c].end(), 0.0F);
            std::fill(prevMag_[c].begin(), prevMag_[c].end(), 0.0F);
        }
        time_ = 0;
        hopCount_ = 0;
        frameCount_ = 0;
    }

    void process(float* const* audio, int channels, int frames, const DenoiseSettings& s) noexcept {
        if (channels <= 0 || frames <= 0) return;
        channels = std::min(channels, channels_);
        for (int i = 0; i < frames; ++i) {
            for (int ch = 0; ch < channels; ++ch) {
                const int slot = static_cast<int>(time_ & (kN - 1));
                float wetOut = 0.0F;
                if (time_ >= kN) {
                    const size_t idx = static_cast<size_t>((time_ - kN) & (2 * kN - 1));
                    wetOut = outAccum_[ch][idx];
                    outAccum_[ch][idx] = 0.0F;
                }
                inRing_[ch][static_cast<size_t>(slot)] = audio[ch][i];
                audio[ch][i] = wetOut;
            }
            ++time_;
            if (++hopCount_ >= kH) {
                hopCount_ = 0;
                processFrame(channels, s);
            }
        }
    }

private:
    void processFrame(int channels, const DenoiseSettings& s) {
        const int64_t frameEnd = time_ - 1;
        if (frameEnd < kN - 1) return;
        const float release = 1.0F - std::exp(-static_cast<float>(kH) /
                                              std::max(1.0F, s.releaseMs * 0.001F * static_cast<float>(sr_)));
        const float attack = 0.5F;
        ++frameCount_;
        for (int ch = 0; ch < channels; ++ch) {
            std::vector<float> re(kN, 0.0F), im(kN, 0.0F);
            for (int i = 0; i < kN; ++i) {
                const int64_t t = frameEnd - kN + 1 + i;
                const float x = inRing_[ch][static_cast<size_t>(t & (kN - 1))] * win_[static_cast<size_t>(i)];
                re[i] = x;
            }
            fftInPlace(re, im, false);
            double energy = 0.0;
            for (int k = 0; k < kBins; ++k) {
                energy += static_cast<double>(re[k]) * re[k] + static_cast<double>(im[k]) * im[k];
            }
            const float energyDb = 10.0F * std::log10(static_cast<float>(energy / kN) + 1e-12F);
            const bool voice = energyDb >= s.vadThresDb;
            for (int k = 0; k < kBins; ++k) {
                const float mr = re[k], mi = im[k];
                const float mag = std::sqrt(mr * mr + mi * mi);
                // Minimum-statistics noise estimate.
                float& mc = minConst_[ch][static_cast<size_t>(k)];
                mc = std::min(mag + 1e-9F, mc * 1.02F + 1e-9F);
                float& nz = noise_[ch][static_cast<size_t>(k)];
                nz = 0.97F * nz + 0.03F * std::max(1e-6F, mc * 1.5F);
                float gain = 1.0F - s.alpha * nz / (mag + 1e-6F);
                if (s.postFilterBeta > 0.0F) gain -= s.postFilterBeta * nz / (mag + 1e-6F);
                gain = std::clamp(gain, s.floor, 1.0F);
                if (s.dereverb && s.dereverbStrength > 0.0F) {
                    float& rv = reverb_[ch][static_cast<size_t>(k)];
                    rv = 0.7F * rv + 0.3F * prevMag_[ch][static_cast<size_t>(k)];
                    const float dg = 1.0F - s.dereverbStrength * rv / (mag + 1e-6F);
                    gain *= std::clamp(dg, 0.15F, 1.0F);
                }
                if (s.vadEnforce && !voice) gain = std::min(gain, s.floor);
                float& g = gainSm_[ch][static_cast<size_t>(k)];
                g += (gain < g ? attack : release) * (gain - g);
                prevMag_[ch][static_cast<size_t>(k)] = mag;
                re[k] = mr * g;
                im[k] = mi * g;
            }
            // Mirror the one-sided spectrum for the inverse FFT.
            for (int k = 1; k < kN / 2; ++k) {
                re[kN - k] = re[k];
                im[kN - k] = -im[k];
            }
            fftInPlace(re, im, true);
            for (int i = 0; i < kN; ++i) {
                const int64_t idx = frameEnd - kN + 1 + i;
                if (idx < 0) continue;
                outAccum_[ch][static_cast<size_t>(idx & (2 * kN - 1))] +=
                    re[i] * win_[static_cast<size_t>(i)] * 0.5F;
            }
        }
    }

    double sr_ = 48000.0;
    int channels_ = 2;
    std::vector<float> win_;
    std::vector<float> inRing_[2], outAccum_[2], noise_[2], minConst_[2], gainSm_[2], reverb_[2],
        prevMag_[2];
    int64_t time_ = 0;
    int hopCount_ = 0;
    int frameCount_ = 0;
};

// ---------------------------------------------------------------------------
// Noise reduction (real RNNoise, with optional custom .rnnn model files).
// ---------------------------------------------------------------------------
class NoiseReduction : public EffectBase {
public:
    NoiseReduction()
        : EffectBase(EffectInfo{"noise_reduction", "Noise reduction", "Noise Removal",
                                "RNNoise speech noise reduction with optional custom model files.",
                                "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PB("useStandardModel", "Use standard model", true),
                      PB("enableVad", "Enable VAD", false),
                      PC("vadThres", "VAD threshold", 0, 100, 50, 1, ParamKind::Float, "%"),
                      PC("wet", "Wet", -100, 20, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("release", "Release", 0, 20000, 20, 1, ParamKind::Float, "ms")}) {
        ixStd_ = indexOf("useStandardModel");
        ixVad_ = indexOf("enableVad");
        ixVadThres_ = indexOf("vadThres");
        ixWet_ = indexOf("wet");
        ixRelease_ = indexOf("release");

        // The default (compiled-in) model is ready before the first process().
        state_[0] = rnnoise_create(nullptr);
        state_[1] = rnnoise_create(nullptr);
        rebuildPipeline();
    }

    ~NoiseReduction() override {
        destroyStates();
        releaseModel();
    }

    const char* note() const override {
        return "RNNoise speech noise reduction with optional custom .rnnn model files.";
    }

    std::span<const char* const> textParamNames() const override { return kTextNames; }
    void setTextParam(std::string_view name, std::string_view value) override {
        if (name != "modelName") return;
        std::lock_guard<std::mutex> lock(modelMutex_);
        requestedModelName_.assign(value);
        // The audio thread performs the actual file/model swap in process(),
        // so concurrent setTextParam()/process() calls never touch the active
        // DenoiseState instances from two threads.
        modelPending_.store(true, std::memory_order_release);
    }
    std::string getTextParam(std::string_view name) const override {
        if (name != "modelName") return std::string();
        std::lock_guard<std::mutex> lock(modelMutex_);
        return requestedModelName_;
    }

    void reset() override {
        bool initOk = true;
        for (int c = 0; c < 2; ++c) {
            if (state_[c] == nullptr) {
                initOk = false;
            } else if (rnnoise_init(state_[c], model_) != 0) {
                initOk = false;
            }
        }
        if (!initOk) {
            standardActive_ = false;
            ensureStandardModel();
        }
        rebuildPipeline();
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (channels <= 0 || frames <= 0) return;

        bool reload = false;
        if (takeDirty()) {
            const bool useStd = valueBool(ixStd_);
            if (useStd != useStd_) {
                useStd_ = useStd;
                reload = true;
            }
            vad_ = valueBool(ixVad_);
            vadThres_ = value(ixVadThres_);
            const float wetDb = value(ixWet_);
            wetLin_ = wetDb <= -100.0F ? 0.0F : dbToLin(wetDb);
            const float rel = value(ixRelease_);
            if (rel != releaseMs_) {
                releaseMs_ = rel;
                releaseFrames_ = static_cast<int>(std::lrint(48000.0 * static_cast<double>(rel) / 1000.0 /
                                                             static_cast<double>(kFrame)));
                if (releaseFrames_ < 0) releaseFrames_ = 0;
                vadGrace_[0] = releaseFrames_;
                vadGrace_[1] = releaseFrames_;
            }
        }
        if (modelPending_.exchange(false, std::memory_order_acq_rel)) reload = true;
        if (reload) reloadActiveModel();

        const int ch = std::min(channels, 2);
        // Feed input through the optional resampler into the 480-sample
        // RNNoise frame accumulators.
        for (int c = 0; c < ch; ++c) {
            const float* in = audio[c];
            for (int i = 0; i < frames; ++i) {
                const float x = in[i];
                if (bypassResample_) {
                    pushSample(c, x);
                } else {
                    inRes_[c].push(x, [this, c](float v) noexcept { pushSample(c, v); });
                }
            }
        }
        // Emit exactly `frames` samples per channel. The output FIFO is primed
        // with the RNNoise frame latency, so it never underruns for any block
        // size.
        for (int c = 0; c < ch; ++c) {
            auto& fifo = outFifo_[c];
            std::size_t& head = outHead_[c];
            const std::size_t avail = fifo.size() - head;
            const std::size_t n = std::min(avail, static_cast<std::size_t>(frames));
            if (n > 0) std::memcpy(audio[c], fifo.data() + head, n * sizeof(float));
            if (n < static_cast<std::size_t>(frames)) {
                std::memset(audio[c] + n, 0, (static_cast<std::size_t>(frames) - n) * sizeof(float));
            }
            head += n;
            if (head >= 8192) {
                fifo.erase(fifo.begin(), fifo.begin() + static_cast<std::ptrdiff_t>(head));
                head = 0;
            }
        }
    }

private:
    static constexpr int kFrame = 480;             // RNNoise frame size at 48 kHz
    static constexpr float kScale = 32768.0F;      // RNNoise works in int16 scale
    static constexpr const char* kTextNames[1] = {"modelName"};

    // Streaming linear-interpolation resampler. One-sample latency; good
    // enough for sample-rate conversion around the 48 kHz RNNoise core.
    struct LinearResampler {
        double invStep_ = 1.0;  // inputRate / outputRate
        double nextPos_ = 0.0;  // next output position in input samples
        bool havePrev_ = false;
        float prev_ = 0.0F;

        void configure(double inRate, double outRate) {
            invStep_ = (inRate > 0.0 && outRate > 0.0) ? inRate / outRate : 1.0;
            reset();
        }
        void reset() {
            nextPos_ = 0.0;
            havePrev_ = false;
            prev_ = 0.0F;
        }
        template <typename Emit>
        void push(float x, Emit&& emit) noexcept {
            if (!havePrev_) {
                havePrev_ = true;
                prev_ = x;
                emit(x);
                nextPos_ = invStep_;
                return;
            }
            while (nextPos_ < 1.0) {
                const float t = static_cast<float>(nextPos_);
                emit(prev_ + (x - prev_) * t);
                nextPos_ += invStep_;
            }
            nextPos_ -= 1.0;
            prev_ = x;
        }
    };

    static void logModelFailure(const char* what, const char* detail) noexcept {
        char buf[512];
        std::snprintf(buf, sizeof(buf), "noise_reduction: %s: %s", what, detail ? detail : "");
#ifdef __ANDROID__
        __android_log_print(ANDROID_LOG_WARN, "EasyEffects", "%s", buf);
#else
        std::fprintf(stderr, "[ee] %s\n", buf);
#endif
    }

    static bool isRegularFile(const std::string& path) noexcept {
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (f == nullptr) return false;
        std::fclose(f);
        return true;
    }

    // Accepts either a full path (including the .rnnn extension) or a model
    // name without extension, mirroring upstream's appending of ".rnnn".
    static bool resolveModelPath(const std::string& name, std::string& out) {
        if (name.empty()) return false;
        if (isRegularFile(name)) {
            out = name;
            return true;
        }
        static constexpr const char* kExt = ".rnnn";
        const std::size_t extLen = 5;
        const bool hasExt = name.size() >= extLen && name.compare(name.size() - extLen, extLen, kExt) == 0;
        if (!hasExt) {
            std::string withExt = name + kExt;
            if (isRegularFile(withExt)) {
                out = withExt;
                return true;
            }
        }
        return false;
    }

    std::string requestedModelName() const {
        std::lock_guard<std::mutex> lock(modelMutex_);
        return requestedModelName_;
    }

    void destroyStates() noexcept {
        for (int c = 0; c < 2; ++c) {
            if (state_[c] != nullptr) {
                rnnoise_destroy(state_[c]);
                state_[c] = nullptr;
            }
        }
    }

    void releaseModel() noexcept {
        if (model_ != nullptr) {
            rnnoise_model_free(model_);
            model_ = nullptr;
        }
        if (modelFile_ != nullptr) {
            std::fclose(modelFile_);
            modelFile_ = nullptr;
        }
    }

    // (Re)creates the two states with the compiled-in model.
    void ensureStandardModel() noexcept {
        if (standardActive_ && model_ == nullptr && state_[0] != nullptr && state_[1] != nullptr) return;
        DenoiseState* l = rnnoise_create(nullptr);
        DenoiseState* r = l != nullptr ? rnnoise_create(nullptr) : nullptr;
        if (l == nullptr || r == nullptr) {
            if (l != nullptr) rnnoise_destroy(l);
            if (r != nullptr) rnnoise_destroy(r);
            return;
        }
        destroyStates();
        releaseModel();
        state_[0] = l;
        state_[1] = r;
        standardActive_ = true;
    }

    // Loads a custom model and only swaps it in after every allocation and
    // validation step succeeded, so a bad file never leaves the effect without
    // working states.
    bool loadCustomModel(const std::string& name) noexcept {
        std::string path;
        if (!resolveModelPath(name, path)) {
            logModelFailure("custom model file not found, using standard model", name.c_str());
            return false;
        }
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (f == nullptr) {
            logModelFailure("cannot open custom model file, using standard model", path.c_str());
            return false;
        }
        RNNModel* m = rnnoise_model_from_file(f);
        if (m == nullptr) {
            std::fclose(f);
            logModelFailure("invalid RNNoise model file, using standard model", path.c_str());
            return false;
        }
        DenoiseState* l = rnnoise_create(m);
        DenoiseState* r = l != nullptr ? rnnoise_create(m) : nullptr;
        if (l == nullptr || r == nullptr) {
            if (l != nullptr) rnnoise_destroy(l);
            if (r != nullptr) rnnoise_destroy(r);
            rnnoise_model_free(m);
            std::fclose(f);
            logModelFailure("incompatible RNNoise model, using standard model", path.c_str());
            return false;
        }
        destroyStates();
        releaseModel();
        state_[0] = l;
        state_[1] = r;
        model_ = m;
        modelFile_ = f;  // rnnoise_model_from_file() keeps a pointer into the file
        standardActive_ = false;
        return true;
    }

    // Called on the audio thread. Never throws (process() is noexcept).
    void reloadActiveModel() noexcept {
        try {
            if (useStd_) {
                ensureStandardModel();
                return;
            }
            const std::string name = requestedModelName();
            if (name.empty()) {
                // Mirror upstream: an empty model name means the standard model.
                ensureStandardModel();
                return;
            }
            if (!loadCustomModel(name)) {
                ensureStandardModel();
            }
        } catch (...) {
            ensureStandardModel();
        }
    }

    void rebuildPipeline() noexcept {
        bypassResample_ = std::fabs(sr_ - 48000.0) <= 0.5;
        if (bypassResample_) {
            latencyReserve_ = kFrame;
        } else {
            latencyReserve_ = static_cast<int>(std::ceil(0.01 * sr_)) + 2;
            if (latencyReserve_ < 1) latencyReserve_ = 1;
        }
        for (int c = 0; c < 2; ++c) {
            frameFill_[c] = 0;
            std::memset(frameBuf_[c], 0, sizeof(frameBuf_[c]));
            inRes_[c].configure(sr_, 48000.0);
            outRes_[c].configure(48000.0, sr_);
            outFifo_[c].assign(static_cast<std::size_t>(latencyReserve_), 0.0F);
            outHead_[c] = 0;
            vadGrace_[c] = releaseFrames_;
        }
    }

    void appendOutput(int c, float y) noexcept { outFifo_[c].push_back(y); }

    void pushSample(int c, float x) noexcept {
        frameBuf_[c][frameFill_[c]++] = x;
        if (frameFill_[c] == kFrame) {
            frameFill_[c] = 0;
            processFrame(c);
        }
    }

    void processFrame(int c) noexcept {
        float in[kFrame];
        float out[kFrame];
        for (int i = 0; i < kFrame; ++i) in[i] = frameBuf_[c][i] * kScale;

        DenoiseState* st = state_[c];
        if (st != nullptr) {
            const float vadProb = rnnoise_process_frame(st, out, in);
            bool open = true;
            if (vad_) {
                if (vadProb >= vadThres_ * 0.01F) vadGrace_[c] = releaseFrames_;
                if (vadGrace_[c] >= 0) {
                    --vadGrace_[c];
                } else {
                    open = false;
                }
            }
            if (open) {
                const float keepDry = 1.0F - wetLin_;
                for (int i = 0; i < kFrame; ++i) out[i] = out[i] * wetLin_ + in[i] * keepDry;
            } else {
                std::memset(out, 0, sizeof(out));
            }
        } else {
            // Defensive fallback: pass the (dry) frame through.
            std::memcpy(out, in, sizeof(out));
        }

        const float invScale = 1.0F / kScale;
        for (int i = 0; i < kFrame; ++i) {
            const float y = out[i] * invScale;
            if (bypassResample_) {
                appendOutput(c, y);
            } else {
                outRes_[c].push(y, [this, c](float v) noexcept { appendOutput(c, v); });
            }
        }
    }

    uint32_t ixStd_ = 0, ixVad_ = 0, ixVadThres_ = 0, ixWet_ = 0, ixRelease_ = 0;
    bool vad_ = false;
    float vadThres_ = 50.0F;
    float wetLin_ = 1.0F;
    float releaseMs_ = 20.0F;
    int releaseFrames_ = 2;

    // Control thread -> audio thread hand-off for the model name.
    mutable std::mutex modelMutex_;
    std::string requestedModelName_;
    std::atomic<bool> modelPending_{false};

    // Audio-thread-only model/state ownership.
    DenoiseState* state_[2] = {nullptr, nullptr};
    RNNModel* model_ = nullptr;
    FILE* modelFile_ = nullptr;
    bool standardActive_ = true;
    bool useStd_ = true;

    // Audio-thread-only DSP pipeline.
    LinearResampler inRes_[2];
    LinearResampler outRes_[2];
    bool bypassResample_ = true;
    int latencyReserve_ = kFrame;
    float frameBuf_[2][kFrame] = {};
    int frameFill_[2] = {0, 0};
    int vadGrace_[2] = {2, 2};
    std::vector<float> outFifo_[2];
    std::size_t outHead_[2] = {0, 0};
};

// ---------------------------------------------------------------------------
// Speech processor (SpeexDSP-compatible controls).
// ---------------------------------------------------------------------------
class SpeechProcessor : public EffectBase {
public:
    SpeechProcessor()
        : EffectBase(EffectInfo{"speech_processor", "Speech processor", "Noise Removal",
                                "Speech enhancement: denoise, AGC, VAD and dereverb.", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PB("enableDenoise", "Enable denoise", true),
                      PInt("noiseSuppression", "Noise suppression", -100, -1, -70),
                      PB("enableAgc", "Enable AGC", false),
                      PB("enableVad", "Enable VAD", false),
                      PInt("vadProbabilityStart", "VAD start", 0, 100, 95),
                      PInt("vadProbabilityContinue", "VAD continue", 0, 100, 90),
                      PB("enableDereverb", "Enable dereverb", false)}) {
        ixDenoise_ = indexOf("enableDenoise");
        ixSuppress_ = indexOf("noiseSuppression");
        ixAgc_ = indexOf("enableAgc");
        ixVad_ = indexOf("enableVad");
        ixDereverb_ = indexOf("enableDereverb");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        denoiser_.prepare(sampleRate, channels);
        reset();
    }
    void reset() override {
        denoiser_.reset();
        agcGain_ = 1.0F;
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) {
            denoise_ = valueBool(ixDenoise_);
            suppress_ = value(ixSuppress_);
            agc_ = valueBool(ixAgc_);
            vad_ = valueBool(ixVad_);
            dereverb_ = valueBool(ixDereverb_);
        }
        if (denoise_ || vad_ || dereverb_) {
            DenoiseSettings s;
            s.alpha = std::clamp(-suppress_ / 10.0F, 1.0F, 8.0F);
            s.floor = 0.02F;
            s.releaseMs = 120.0F;
            s.vadEnforce = vad_;
            s.vadThresDb = -55.0F;
            s.dereverb = dereverb_;
            s.dereverbStrength = dereverb_ ? 0.6F : 0.0F;
            denoiser_.process(audio, channels, frames, s);
        }
        if (agc_) {
            const float target = 0.125F;
            const float coef = 1.0F - std::exp(-1.0F / (0.12F * static_cast<float>(sr_)));
            for (int i = 0; i < frames; ++i) {
                float e = 0.0F;
                const int n = std::min(channels, 2);
                for (int c = 0; c < n; ++c) e += audio[c][i] * audio[c][i];
                e /= static_cast<float>(n);
                const float rms = std::sqrt(e + 1e-9F);
                const float desired = std::clamp(target / (rms + 1e-4F), 0.25F, 4.0F);
                agcGain_ += coef * (desired - agcGain_);
                for (int c = 0; c < n; ++c) audio[c][i] *= agcGain_;
            }
        }
    }

private:
    uint32_t ixDenoise_, ixSuppress_, ixAgc_, ixVad_, ixDereverb_;
    bool denoise_ = true, agc_ = false, vad_ = false, dereverb_ = false;
    float suppress_ = -70.0F, agcGain_ = 1.0F;
    StftDenoiser denoiser_;
};

// ---------------------------------------------------------------------------
// Deep noise remover (DeepFilterNet-compatible controls).
// ---------------------------------------------------------------------------
class DeepNoiseRemover : public EffectBase {
public:
    DeepNoiseRemover()
        : EffectBase(EffectInfo{"deep_noise_remover", "Deep noise remover", "Noise Removal",
                                "Speech noise reduction with DeepFilterNet-style controls.", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PE("model", "Model", kDeepModelLabels, 2, 0),
                      PB("monoProcessing", "Mono processing", false),
                      PC("attenuationLimit", "Attenuation limit", 0, 100, 100, 1, ParamKind::Float, "dB"),
                      PC("minProcessingThreshold", "Min threshold", -15, 35, -10, 0.1F, ParamKind::Float, "dB"),
                      PC("maxErbProcessingThreshold", "Max ERB threshold", -15, 35, 30, 0.1F, ParamKind::Float, "dB"),
                      PC("maxDfProcessingThreshold", "Max DF threshold", -15, 35, 20, 0.1F, ParamKind::Float, "dB"),
                      PInt("minProcessingBuffer", "Min processing buffer", 0, 10, 0),
                      PC("postFilterBeta", "Post-filter beta", 0, 0.05F, 0.02F, 0.001F, ParamKind::Float, "")}) {
        ixLimit_ = indexOf("attenuationLimit");
        ixMinThres_ = indexOf("minProcessingThreshold");
        ixBeta_ = indexOf("postFilterBeta");
        ixMono_ = indexOf("monoProcessing");
    }

    const char* note() const override {
        return "Spectral noise reduction (DeepFilterNet neural model is not loaded).";
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        denoiser_.prepare(sampleRate, channels);
    }
    void reset() override { denoiser_.reset(); }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) {
            limit_ = value(ixLimit_);
            minThres_ = value(ixMinThres_);
            beta_ = value(ixBeta_);
            mono_ = valueBool(ixMono_);
        }
        DenoiseSettings s;
        s.alpha = std::clamp(limit_ / 10.0F, 0.5F, 10.0F);
        s.floor = 0.01F;
        s.releaseMs = 80.0F;
        s.postFilterBeta = beta_;
        s.vadEnforce = true;
        s.vadThresDb = minThres_;
        const int ch = mono_ ? 1 : std::min(channels, 2);
        denoiser_.process(audio, ch, frames, s);
    }

private:
    uint32_t ixLimit_, ixMinThres_, ixBeta_, ixMono_;
    float limit_ = 100.0F, minThres_ = -10.0F, beta_ = 0.02F;
    bool mono_ = false;
    StftDenoiser denoiser_;
};

// ---------------------------------------------------------------------------
// Echo canceller (WebRTC-style controls; envelope dereverberation + NS + AGC).
// ---------------------------------------------------------------------------
class EchoCanceller : public EffectBase {
public:
    EchoCanceller()
        : EffectBase(EffectInfo{"echo_canceller", "Echo canceller", "Noise Removal",
                                "Echo suppression with high-pass filter, noise suppression and AGC.", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PB("enableEchoCanceller", "Enable echo canceller", true),
                      PB("echoCancellerMobileMode", "Mobile mode", false),
                      PB("echoCancellerEnforceHighPass", "Enforce high-pass", true),
                      PB("enableNoiseSuppression", "Enable noise suppression", true),
                      PE("noiseSuppressionLevel", "Noise suppression level", kEchoNsLabels, 4, 1),
                      PB("enableHighPassFilter", "Enable high-pass filter", true),
                      PB("highPassFilterFullBand", "High-pass full band", true),
                      PB("enableAGC", "Enable AGC", true)}) {
        ixEcho_ = indexOf("enableEchoCanceller");
        ixNs_ = indexOf("enableNoiseSuppression");
        ixNsLevel_ = indexOf("noiseSuppressionLevel");
        ixHpf_ = indexOf("enableHighPassFilter");
        ixAgc_ = indexOf("enableAGC");
        ixMob_ = indexOf("echoCancellerMobileMode");
    }

    const char* note() const override {
        return "No far-end reference is available in a system effect; echo is suppressed via dereverberation.";
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        denoiser_.prepare(sampleRate, channels);
        for (int c = 0; c < 2; ++c) hpf_[c] = designBiquad(FilterShape::HighPass, sampleRate, 90.0, 0.7071, 0.0);
        reset();
    }
    void reset() override {
        denoiser_.reset();
        for (auto& h : hpf_) h.reset();
        agcGain_ = 1.0F;
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) {
            echo_ = valueBool(ixEcho_);
            ns_ = valueBool(ixNs_);
            nsLevel_ = valueInt(ixNsLevel_);
            hpfOn_ = valueBool(ixHpf_);
            agc_ = valueBool(ixAgc_);
            mobile_ = valueBool(ixMob_);
        }
        const int ch = std::min(channels, 2);
        if (hpfOn_) {
            for (int i = 0; i < frames; ++i) {
                for (int c = 0; c < ch; ++c) audio[c][i] = hpf_[c].process(audio[c][i]);
            }
        }
        if (echo_ || ns_) {
            DenoiseSettings s;
            s.alpha = ns_ ? (0.8F + 0.9F * static_cast<float>(nsLevel_)) : 0.5F;
            s.floor = 0.08F;
            s.releaseMs = 60.0F;
            s.dereverb = echo_;
            s.dereverbStrength = mobile_ ? 0.4F : 0.65F;
            denoiser_.process(audio, ch, frames, s);
        }
        if (agc_) {
            const float target = 0.125F;
            const float coef = 1.0F - std::exp(-1.0F / (0.12F * static_cast<float>(sr_)));
            for (int i = 0; i < frames; ++i) {
                float e = 0.0F;
                for (int c = 0; c < ch; ++c) e += audio[c][i] * audio[c][i];
                e /= static_cast<float>(ch);
                const float desired = std::clamp(target / (std::sqrt(e + 1e-9F) + 1e-4F), 0.25F, 4.0F);
                agcGain_ += coef * (desired - agcGain_);
                for (int c = 0; c < ch; ++c) audio[c][i] *= agcGain_;
            }
        }
    }

private:
    uint32_t ixEcho_, ixNs_, ixNsLevel_, ixHpf_, ixAgc_, ixMob_;
    bool echo_ = true, ns_ = true, hpfOn_ = true, agc_ = true, mobile_ = false;
    int nsLevel_ = 1;
    float agcGain_ = 1.0F;
    Biquad hpf_[2];
    StftDenoiser denoiser_;
};

// ---------------------------------------------------------------------------
// Voice suppressor: stereo spectral center/voice removal.
// ---------------------------------------------------------------------------
class VoiceSuppressor : public EffectBase {
public:
    static constexpr int kN = 1024;
    static constexpr int kH = 256;
    static constexpr int kBins = kN / 2 + 1;

    VoiceSuppressor()
        : EffectBase(EffectInfo{"voice_suppressor", "Voice suppressor", "Noise Removal",
                                "Suppresses the center-panned voice from a stereo mix.", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("freqStart", "Frequency start", 20, 22000, 20, 1, ParamKind::Float, "Hz", true),
                      PC("freqEnd", "Frequency end", 20, 22000, 22000, 1, ParamKind::Float, "Hz", true),
                      PC("correlation", "Correlation", 1, 100, 95, 0.1F, ParamKind::Float, "%"),
                      PC("phaseDifference", "Phase difference", 1, 180, 20, 0.1F, ParamKind::Float, "deg"),
                      PC("minKurtosis", "Min kurtosis", 0, 100, 1, 0.1F, ParamKind::Float, "%"),
                      PC("maxInstFreq", "Max inst. freq", 0, 100, 1, 0.1F, ParamKind::Float, "%"),
                      PB("invertedMode", "Inverted mode", false)}) {
        ixFreqStart_ = indexOf("freqStart");
        ixFreqEnd_ = indexOf("freqEnd");
        ixCorr_ = indexOf("correlation");
        ixPhase_ = indexOf("phaseDifference");
        ixInv_ = indexOf("invertedMode");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        win_.resize(kN);
        for (int i = 0; i < kN; ++i) {
            const float h = 0.5F - 0.5F * std::cos(2.0F * static_cast<float>(kPi) * i / kN);
            win_[static_cast<size_t>(i)] = std::sqrt(h);
        }
        for (int c = 0; c < 2; ++c) {
            inRing_[c].assign(kN, 0.0F);
            outAccum_[c].assign(2 * kN, 0.0F);
        }
        reset();
    }

    void reset() override {
        for (int c = 0; c < 2; ++c) {
            std::fill(inRing_[c].begin(), inRing_[c].end(), 0.0F);
            std::fill(outAccum_[c].begin(), outAccum_[c].end(), 0.0F);
        }
        time_ = 0;
        hopCount_ = 0;
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (channels < 2 || frames <= 0) return;
        if (takeDirty()) {
            fStart_ = value(ixFreqStart_);
            fEnd_ = value(ixFreqEnd_);
            corr_ = value(ixCorr_) / 100.0F;
            phaseDeg_ = value(ixPhase_);
            inverted_ = valueBool(ixInv_);
        }
        for (int i = 0; i < frames; ++i) {
            for (int c = 0; c < 2; ++c) {
                const size_t slot = static_cast<size_t>(time_ & (kN - 1));
                float out = 0.0F;
                if (time_ >= kN) {
                    const size_t idx = static_cast<size_t>((time_ - kN) & (2 * kN - 1));
                    out = outAccum_[c][idx];
                    outAccum_[c][idx] = 0.0F;
                }
                inRing_[c][slot] = audio[c][i];
                audio[c][i] = out;
            }
            ++time_;
            if (++hopCount_ >= kH) {
                hopCount_ = 0;
                processFrame();
            }
        }
    }

private:
    void processFrame() {
        const int64_t frameEnd = time_ - 1;
        if (frameEnd < kN - 1) return;
        std::vector<float> lRe(kN, 0.0F), lIm(kN, 0.0F), rRe(kN, 0.0F), rIm(kN, 0.0F);
        for (int i = 0; i < kN; ++i) {
            const int64_t t = frameEnd - kN + 1 + i;
            const size_t slot = static_cast<size_t>(t & (kN - 1));
            lRe[static_cast<size_t>(i)] = inRing_[0][slot] * win_[static_cast<size_t>(i)];
            rRe[static_cast<size_t>(i)] = inRing_[1][slot] * win_[static_cast<size_t>(i)];
        }
        fftInPlace(lRe, lIm, false);
        fftInPlace(rRe, rIm, false);
        for (int k = 0; k < kBins; ++k) {
            const float freq = static_cast<float>(k) * static_cast<float>(sr_) / kN;
            if (freq < fStart_ || freq > fEnd_) continue;
            const float lr = lRe[k], li = lIm[k], rr = rRe[k], ri = rIm[k];
            const float ml = std::sqrt(lr * lr + li * li);
            const float mr = std::sqrt(rr * rr + ri * ri);
            if (ml < 1e-7F || mr < 1e-7F) continue;
            const float dot = lr * rr + li * ri;
            const float coh = std::fabs(dot) / (ml * mr);
            const float phase = std::fabs(std::atan2(li, lr) - std::atan2(ri, rr));
            const float phaseDeg =
                std::min(phase, 2.0F * static_cast<float>(kPi) - phase) * 180.0F / static_cast<float>(kPi);
            const bool center = coh >= corr_ && phaseDeg <= phaseDeg_;
            float gain;
            if (inverted_) {
                gain = center ? 1.0F : 0.0F;
            } else {
                gain = center ? 0.0F : 1.0F;
            }
            lRe[k] *= gain;
            lIm[k] *= gain;
            rRe[k] *= gain;
            rIm[k] *= gain;
        }
        for (int k = 1; k < kN / 2; ++k) {
            lRe[kN - k] = lRe[k];
            lIm[kN - k] = -lIm[k];
            rRe[kN - k] = rRe[k];
            rIm[kN - k] = -rIm[k];
        }
        fftInPlace(lRe, lIm, true);
        fftInPlace(rRe, rIm, true);
        for (int i = 0; i < kN; ++i) {
            const int64_t idx = frameEnd - kN + 1 + i;
            if (idx < 0) continue;
            const size_t oi = static_cast<size_t>(idx & (2 * kN - 1));
            outAccum_[0][oi] += lRe[static_cast<size_t>(i)] * win_[static_cast<size_t>(i)] * 0.5F;
            outAccum_[1][oi] += rRe[static_cast<size_t>(i)] * win_[static_cast<size_t>(i)] * 0.5F;
        }
    }

    uint32_t ixFreqStart_, ixFreqEnd_, ixCorr_, ixPhase_, ixInv_;
    float fStart_ = 20.0F, fEnd_ = 22000.0F, corr_ = 0.95F, phaseDeg_ = 20.0F;
    bool inverted_ = false;
    int64_t time_ = 0;
    int hopCount_ = 0;
    std::vector<float> win_;
    std::vector<float> inRing_[2], outAccum_[2];
};

}  // namespace

std::unique_ptr<Effect> makeNoiseReduction() { return std::make_unique<NoiseReduction>(); }
std::unique_ptr<Effect> makeSpeechProcessor() { return std::make_unique<SpeechProcessor>(); }
std::unique_ptr<Effect> makeDeepNoiseRemover() { return std::make_unique<DeepNoiseRemover>(); }
std::unique_ptr<Effect> makeEchoCanceller() { return std::make_unique<EchoCanceller>(); }
std::unique_ptr<Effect> makeVoiceSuppressor() { return std::make_unique<VoiceSuppressor>(); }

}  // namespace ee
