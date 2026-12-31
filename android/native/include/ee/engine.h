// EasyEffects Android - effect chain and state (de)serialization.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ee/effect.h"

namespace ee {

class EffectSlot {
public:
    explicit EffectSlot(std::unique_ptr<Effect> fx);
    ~EffectSlot();

    const EffectInfo& info() const;
    Effect& effect() { return *fx_; }
    const Effect& effect() const { return *fx_; }

    void prepare(double sampleRate, int maxBlock, int channels);
    void reset();
    void process(float* const* audio, int channels, int frames) noexcept;

    void setEnabled(bool v) { enabled_.store(v, std::memory_order_relaxed); }
    bool enabled() const { return enabled_.load(std::memory_order_relaxed); }
    void setBypass(bool v) { bypass_.store(v, std::memory_order_relaxed); }
    bool bypass() const { return bypass_.load(std::memory_order_relaxed); }
    void setInputGainDb(float db) { inGainDb_.store(db, std::memory_order_relaxed); }
    float inputGainDb() const { return inGainDb_.load(std::memory_order_relaxed); }
    void setOutputGainDb(float db) { outGainDb_.store(db, std::memory_order_relaxed); }
    float outputGainDb() const { return outGainDb_.load(std::memory_order_relaxed); }

private:
    std::unique_ptr<Effect> fx_;
    std::atomic<bool> enabled_{false};
    std::atomic<bool> bypass_{false};
    std::atomic<float> inGainDb_{0.0F};
    std::atomic<float> outGainDb_{0.0F};
    float curInGain_ = 1.0F;
    float curOutGain_ = 1.0F;
    bool wasActive_ = false;
};

class Engine {
public:
    Engine();

    void prepare(double sampleRate, int maxBlock, int channels);
    void reset();
    // Effects are processed in slot order. Real-time safe (no allocation).
    void process(float* const* audio, int channels, int frames) noexcept;

    std::span<std::unique_ptr<EffectSlot>> slots() { return slots_; }
    std::span<const std::unique_ptr<EffectSlot>> slots() const { return slots_; }
    EffectSlot* slot(std::string_view id);
    const EffectSlot* slot(std::string_view id) const;

    // Move a slot so that it ends up at `toIndex` (clamped).
    void moveSlot(std::string_view id, size_t toIndex);
    // Disable everything and reset state. Parameters are kept.
    void setAllEnabled(bool enabled);

    // State JSON.
    std::string stateToJson() const;
    // Partial update: any omitted field is left untouched. Unknown ids/params
    // are ignored so that newer state files stay loadable.
    bool applyStateJson(std::string_view json, std::string* error = nullptr);

    // Full metadata for UI generation (all registry effects).
    static std::string metadataJson();
    // Live meter readouts (peak/rms/lufs), as JSON.
    std::string meterJson() const;

    double sampleRate() const { return sr_; }
    int channels() const { return channels_; }
    int maxBlock() const { return maxBlock_; }

private:
    std::vector<std::unique_ptr<EffectSlot>> slots_;
    double sr_ = 48000.0;
    int maxBlock_ = 0;
    int channels_ = 2;
};

}  // namespace ee
