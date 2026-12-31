// EasyEffects Android - factory declarations for all 32 effects.
#pragma once

#include <memory>

#include "ee/effect.h"

namespace ee {

std::unique_ptr<Effect> makeAutogain();
std::unique_ptr<Effect> makeAutotune();
std::unique_ptr<Effect> makeBassEnhancer();
std::unique_ptr<Effect> makeBassLoudness();
std::unique_ptr<Effect> makeCompressor();
std::unique_ptr<Effect> makeConvolver();
std::unique_ptr<Effect> makeCrossfeed();
std::unique_ptr<Effect> makeCrosstalkCanceller();
std::unique_ptr<Effect> makeCrusher();
std::unique_ptr<Effect> makeCrystalizer();
std::unique_ptr<Effect> makeDeesser();
std::unique_ptr<Effect> makeDelay();
std::unique_ptr<Effect> makeDeepNoiseRemover();
std::unique_ptr<Effect> makeEchoCanceller();
std::unique_ptr<Effect> makeEqualizer();
std::unique_ptr<Effect> makeExciter();
std::unique_ptr<Effect> makeExpander();
std::unique_ptr<Effect> makeFilter();
std::unique_ptr<Effect> makeGate();
std::unique_ptr<Effect> makeHarmonizer();
std::unique_ptr<Effect> makeLevelMeter();
std::unique_ptr<Effect> makeLimiter();
std::unique_ptr<Effect> makeLoudness();
std::unique_ptr<Effect> makeMaximizer();
std::unique_ptr<Effect> makeMultibandCompressor();
std::unique_ptr<Effect> makeMultibandGate();
std::unique_ptr<Effect> makeNoiseReduction();
std::unique_ptr<Effect> makePitchShift();
std::unique_ptr<Effect> makeReverb();
std::unique_ptr<Effect> makeSpeechProcessor();
std::unique_ptr<Effect> makeStereoTools();
std::unique_ptr<Effect> makeVoiceSuppressor();

}  // namespace ee
