// EasyEffects Android - effect chain, state JSON and metadata.
#include "ee/engine.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "ee/effect_base.h"
#include "effects/effects.h"
#include "json.hpp"

namespace ee {

namespace {
using json = nlohmann::json;

constexpr double kMinDb = -80.0;

inline float dbToLin(float db) { return db <= -80.0F ? 0.0F : std::pow(10.0F, db / 20.0F); }

const char* kindName(ParamKind kind) {
    switch (kind) {
        case ParamKind::Float: return "float";
        case ParamKind::Bool: return "bool";
        case ParamKind::Int: return "int";
        case ParamKind::Enum: return "enum";
    }
    return "float";
}

json paramToJson(const ParamDesc& d) {
    json j;
    j["key"] = d.key;
    j["label"] = d.label;
    j["unit"] = d.unit ? d.unit : "";
    j["kind"] = kindName(d.kind);
    j["min"] = d.min;
    j["max"] = d.max;
    j["def"] = d.def;
    j["step"] = d.step;
    j["logScale"] = d.logScale;
    if (d.kind == ParamKind::Enum && d.enumLabels) {
        j["enumLabels"] = json::array();
        for (int i = 0; i < d.enumCount; ++i) j["enumLabels"].push_back(d.enumLabels[i] ? d.enumLabels[i] : "");
    }
    return j;
}

}  // namespace

EffectSlot::EffectSlot(std::unique_ptr<Effect> fx) : fx_(std::move(fx)) {}

EffectSlot::~EffectSlot() = default;

const EffectInfo& EffectSlot::info() const { return fx_->info(); }

void EffectSlot::prepare(double sampleRate, int maxBlock, int channels) {
    fx_->prepare(sampleRate, maxBlock, channels);
    curInGain_ = 1.0F;
    curOutGain_ = 1.0F;
    wasActive_ = false;
}

void EffectSlot::reset() { fx_->reset(); }

void EffectSlot::process(float* const* audio, int channels, int frames) noexcept {
    if (!enabled_.load(std::memory_order_relaxed)) {
        wasActive_ = false;
        return;
    }
    if (frames <= 0 || channels <= 0) return;
    const bool active = wasActive_;
    if (!active) {
        curInGain_ = 0.0F;
        curOutGain_ = 0.0F;
        wasActive_ = true;
    }
    const float targetIn = dbToLin(inGainDb_.load(std::memory_order_relaxed));
    const float targetOut = dbToLin(outGainDb_.load(std::memory_order_relaxed));

    // Input gain ramp (pre-effect).
    const float inStep = (targetIn - curInGain_) / static_cast<float>(frames);
    float g = curInGain_;
    for (int i = 0; i < frames; ++i) {
        g += inStep;
        for (int ch = 0; ch < channels; ++ch) {
            const float x = audio[ch][i] * g;
            audio[ch][i] = std::isfinite(x) ? x : 0.0F;
        }
    }
    curInGain_ = targetIn;

    if (!bypass_.load(std::memory_order_relaxed)) {
        fx_->process(audio, channels, frames);
    }

    // Output gain ramp (post-effect).
    const float outStep = (targetOut - curOutGain_) / static_cast<float>(frames);
    g = curOutGain_;
    for (int i = 0; i < frames; ++i) {
        g += outStep;
        for (int ch = 0; ch < channels; ++ch) {
            const float x = audio[ch][i] * g;
            audio[ch][i] = std::isfinite(x) ? x : 0.0F;
        }
    }
    curOutGain_ = targetOut;
}

Engine::Engine() {
    for (auto info : allEffectInfos()) {
        auto fx = createEffect(info.id);
        if (fx) slots_.push_back(std::make_unique<EffectSlot>(std::move(fx)));
    }
    prepare(48000.0, 1024, 2);
}

void Engine::prepare(double sampleRate, int maxBlock, int channels) {
    sr_ = sampleRate > 1000.0 ? sampleRate : 48000.0;
    maxBlock_ = maxBlock > 0 ? maxBlock : 1024;
    channels_ = channels > 0 ? channels : 2;
    for (auto& s : slots_) s->prepare(sr_, maxBlock_, channels_);
}

void Engine::reset() {
    for (auto& s : slots_) s->reset();
}

void Engine::process(float* const* audio, int channels, int frames) noexcept {
    for (auto& s : slots_) s->process(audio, channels, frames);
}

EffectSlot* Engine::slot(std::string_view id) {
    for (auto& s : slots_) {
        if (id == s->info().id) return s.get();
    }
    return nullptr;
}

const EffectSlot* Engine::slot(std::string_view id) const {
    for (const auto& s : slots_) {
        if (id == s->info().id) return s.get();
    }
    return nullptr;
}

void Engine::moveSlot(std::string_view id, size_t toIndex) {
    auto it = std::find_if(slots_.begin(), slots_.end(), [&](const auto& s) { return id == s->info().id; });
    if (it == slots_.end()) return;
    auto moving = std::move(*it);
    slots_.erase(it);
    if (toIndex > slots_.size()) toIndex = slots_.size();
    slots_.insert(slots_.begin() + static_cast<std::ptrdiff_t>(toIndex), std::move(moving));
}

void Engine::setAllEnabled(bool enabled) {
    for (auto& s : slots_) s->setEnabled(enabled);
}

std::string Engine::stateToJson() const {
    json root;
    root["sampleRate"] = sr_;
    root["channels"] = channels_;
    root["order"] = json::array();
    root["effects"] = json::object();
    for (const auto& slot : slots_) {
        const auto& info = slot->info();
        root["order"].push_back(info.id);
        json e;
        e["enabled"] = slot->enabled();
        e["bypass"] = slot->bypass();
        e["inputGain"] = slot->inputGainDb();
        e["outputGain"] = slot->outputGainDb();
        e["params"] = json::object();
        const auto params = slot->effect().params();
        for (size_t i = 0; i < params.size(); ++i) {
            e["params"][params[i].key] = slot->effect().getParam(static_cast<uint32_t>(i));
        }
        e["texts"] = json::object();
        for (const char* name : slot->effect().textParamNames()) {
            e["texts"][name] = slot->effect().getTextParam(name);
        }
        root["effects"][info.id] = std::move(e);
    }
    return root.dump(2);
}

bool Engine::applyStateJson(std::string_view text, std::string* error) {
    try {
        json root = json::parse(text.begin(), text.end());
        if (!root.is_object()) {
            if (error) *error = "state is not a JSON object";
            return false;
        }
        if (root.contains("order") && root["order"].is_array()) {
            std::vector<std::string> order;
            for (const auto& v : root["order"]) {
                if (v.is_string()) order.push_back(v.get<std::string>());
            }
            // Reorder the existing slots according to the given list; unknown ids are ignored.
            std::vector<std::unique_ptr<EffectSlot>> reordered;
            for (const auto& id : order) {
                auto it = std::find_if(slots_.begin(), slots_.end(),
                                       [&](const auto& s) { return id == s->info().id; });
                if (it != slots_.end()) {
                    reordered.push_back(std::move(*it));
                    slots_.erase(it);
                }
            }
            for (auto& s : slots_) reordered.push_back(std::move(s));
            slots_ = std::move(reordered);
        }
        if (root.contains("effects") && root["effects"].is_object()) {
            for (auto& kv : root["effects"].items()) {
                EffectSlot* slot = this->slot(kv.key());
                if (!slot) continue;
                const json& e = kv.value();
                if (!e.is_object()) continue;
                if (e.contains("enabled") && e["enabled"].is_boolean()) slot->setEnabled(e["enabled"].get<bool>());
                if (e.contains("bypass") && e["bypass"].is_boolean()) slot->setBypass(e["bypass"].get<bool>());
                if (e.contains("inputGain") && e["inputGain"].is_number())
                    slot->setInputGainDb(e["inputGain"].get<float>());
                if (e.contains("outputGain") && e["outputGain"].is_number())
                    slot->setOutputGainDb(e["outputGain"].get<float>());
                if (e.contains("params") && e["params"].is_object()) {
                    const auto params = slot->effect().params();
                    for (auto& p : e["params"].items()) {
                        for (size_t i = 0; i < params.size(); ++i) {
                            if (p.key() == params[i].key) {
                                if (p.value().is_number()) {
                                    slot->effect().setParam(static_cast<uint32_t>(i), p.value().get<float>());
                                } else if (p.value().is_boolean()) {
                                    slot->effect().setParam(static_cast<uint32_t>(i),
                                                            p.value().get<bool>() ? 1.0F : 0.0F);
                                }
                                break;
                            }
                        }
                    }
                }
                if (e.contains("texts") && e["texts"].is_object()) {
                    for (auto& t : e["texts"].items()) {
                        if (t.value().is_string()) {
                            slot->effect().setTextParam(t.key(), t.value().get<std::string>());
                        }
                    }
                }
            }
        }
        return true;
    } catch (const std::exception& ex) {
        if (error) *error = ex.what();
        return false;
    }
}

std::string Engine::metadataJson() {
    json root;
    root["version"] = 1;
    root["effects"] = json::array();
    for (auto info : allEffectInfos()) {
        json e;
        e["id"] = info.id;
        e["name"] = info.name;
        e["category"] = info.category;
        e["description"] = info.description;
        e["backend"] = info.backend;
        auto fx = createEffect(info.id);
        e["implemented"] = static_cast<bool>(fx);
        e["params"] = json::array();
        e["textParams"] = json::array();
        e["meters"] = json::array();
        if (fx) {
            for (const auto& p : fx->params()) e["params"].push_back(paramToJson(p));
            for (const char* t : fx->textParamNames()) e["textParams"].push_back(t);
            for (int m = 0; m < fx->meterCount(); ++m) e["meters"].push_back(fx->meterName(m));
            if (fx->note()) e["note"] = fx->note();
        }
        root["effects"].push_back(std::move(e));
    }
    return root.dump(2);
}

std::string Engine::meterJson() const {
    json root;
    root["meters"] = json::object();
    for (const auto& slot : slots_) {
        const auto& fx = slot->effect();
        const int n = fx.meterCount();
        if (n <= 0) continue;
        json m = json::object();
        for (int i = 0; i < n; ++i) m[fx.meterName(i)] = fx.meter(i);
        root["meters"][slot->info().id] = std::move(m);
    }
    return root.dump();
}

}  // namespace ee
