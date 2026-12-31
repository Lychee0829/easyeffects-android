// EasyEffects Android - common parameter plumbing for effects.
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "ee/effect.h"

namespace ee {

class EffectBase : public Effect {
public:
    EffectBase(EffectInfo info, std::vector<ParamDesc> params)
        : info_(info), params_(std::move(params)) {
        values_ = std::make_unique<std::atomic<float>[]>(params_.size());
        for (std::size_t i = 0; i < params_.size(); ++i) {
            values_[i].store(params_[i].def, std::memory_order_relaxed);
        }
    }

    const EffectInfo& info() const override { return info_; }
    std::span<const ParamDesc> params() const override { return params_; }

    void setParam(uint32_t id, float value) override {
        if (id >= params_.size() || !std::isfinite(value)) {
            return;
        }
        const auto& d = params_[id];
        if (d.kind == ParamKind::Bool) {
            value = value >= 0.5F ? 1.0F : 0.0F;
        } else if (d.kind == ParamKind::Enum || d.kind == ParamKind::Int) {
            value = std::round(value);
        }
        if (value < d.min) value = d.min;
        if (value > d.max) value = d.max;
        const auto old = values_[id].load(std::memory_order_relaxed);
        if (old != value) {
            values_[id].store(value, std::memory_order_relaxed);
            dirty_.store(true, std::memory_order_release);
        }
    }

    float getParam(uint32_t id) const override {
        if (id >= params_.size()) {
            return 0.0F;
        }
        return values_[id].load(std::memory_order_relaxed);
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        sr_ = sampleRate > 1000.0 ? sampleRate : 48000.0;
        maxBlock_ = maxBlock;
        channels_ = channels > 0 ? channels : 2;
        dirty_.store(true, std::memory_order_release);
        reset();
    }

protected:
    // Returns the index of a parameter key; throws on typos (configuration bug).
    uint32_t indexOf(std::string_view key) const {
        for (std::size_t i = 0; i < params_.size(); ++i) {
            if (key == params_[i].key) {
                return static_cast<uint32_t>(i);
            }
        }
        throw std::logic_error("unknown parameter " + std::string(key));
    }

    float value(uint32_t id) const {
        return values_[id].load(std::memory_order_relaxed);
    }
    bool valueBool(uint32_t id) const { return value(id) >= 0.5F; }
    int valueInt(uint32_t id) const { return static_cast<int>(std::lround(value(id))); }
    bool takeDirty() { return dirty_.exchange(false, std::memory_order_acq_rel); }

    double sr_ = 48000.0;
    int maxBlock_ = 0;
    int channels_ = 2;
    std::atomic<bool> dirty_{true};

private:
    EffectInfo info_;
    std::vector<ParamDesc> params_;
    std::unique_ptr<std::atomic<float>[]> values_;
};

}  // namespace ee
