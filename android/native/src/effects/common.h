// Shared parameter-description helpers for effect implementations.
#pragma once

#include <cstdint>

#include "ee/effect.h"

namespace ee::fx {

inline ParamDesc PC(const char* key, const char* label, float min, float max, float def, float step = 0.01F,
                    ParamKind kind = ParamKind::Float, const char* unit = "", bool logScale = false) {
    return ParamDesc{key, label, unit, kind, min, max, def, step, nullptr, 0, logScale};
}

inline ParamDesc PB(const char* key, const char* label, bool def) {
    return ParamDesc{key, label, "", ParamKind::Bool, 0.0F, 1.0F, def ? 1.0F : 0.0F, 1.0F, nullptr, 0, false};
}

inline ParamDesc PE(const char* key, const char* label, const char* const* labels, uint8_t count,
                    int def = 0) {
    return ParamDesc{key, label, "", ParamKind::Enum, 0.0F, static_cast<float>(count - 1),
                     static_cast<float>(def), 1.0F, labels, count, false};
}

inline ParamDesc PInt(const char* key, const char* label, int min, int max, int def) {
    return ParamDesc{key, label, "", ParamKind::Int, static_cast<float>(min), static_cast<float>(max),
                     static_cast<float>(def), 1.0F, nullptr, 0, false};
}

}  // namespace ee::fx
