// EasyEffects Android - portable DSP effect interface.
// Part of the EasyEffects Android port, licensed under GPL-3.0-or-later.
#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ee {

enum class ParamKind : uint8_t { Float = 0, Bool = 1, Int = 2, Enum = 3 };

// Metadata for one user-facing parameter. `key` follows the upstream
// kcfg naming as closely as possible (camelCase, e.g. "inputGain").
struct ParamDesc {
    const char* key = "";
    const char* label = "";
    const char* unit = "";
    ParamKind kind = ParamKind::Float;
    float min = 0.0F;
    float max = 1.0F;
    float def = 0.0F;
    float step = 0.01F;
    const char* const* enumLabels = nullptr;
    uint8_t enumCount = 0;
    bool logScale = false;
};

struct EffectInfo {
    const char* id = "";          // stable machine id, e.g. "equalizer"
    const char* name = "";        // display name
    const char* category = "";    // "Equalizer", "Dynamics", ...
    const char* description = "";
    const char* backend = "native";
};

class Effect {
public:
    virtual ~Effect() = default;

    virtual const EffectInfo& info() const = 0;
    virtual std::span<const ParamDesc> params() const = 0;
    virtual void setParam(uint32_t id, float value) = 0;
    virtual float getParam(uint32_t id) const = 0;
    // Must be called before process(). Safe to call again on rate change.
    virtual void prepare(double sampleRate, int maxBlock, int channels) = 0;
    virtual void reset() = 0;
    // `audio[ch][frame]`. May be processed in place.
    virtual void process(float* const* audio, int channels, int frames) noexcept = 0;

    // Optional live meter readouts (level meter, gain reduction, ...).
    virtual int meterCount() const { return 0; }
    virtual const char* meterName(int) const { return ""; }
    virtual float meter(int) const { return 0.0F; }

    // Optional general note for the UI (e.g. "requires headset").
    virtual const char* note() const { return nullptr; }

    // Optional free-text parameters (file paths, model names, ...).
    virtual std::span<const char* const> textParamNames() const { return {}; }
    virtual void setTextParam(std::string_view name, std::string_view value) {
        (void)name;
        (void)value;
    }
    virtual std::string getTextParam(std::string_view name) const {
        (void)name;
        return {};
    }
};

// Registry of all 32 EasyEffects plugins, in the README order.
std::span<const EffectInfo> allEffectInfos();
const EffectInfo* findEffectInfo(std::string_view id);
// Returns nullptr for effects that are not yet ported.
std::unique_ptr<Effect> createEffect(std::string_view id);
bool effectImplemented(std::string_view id);

}  // namespace ee
