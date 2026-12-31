// EasyEffects Android - effect registry (32 plugins listed in README.md).
#include <array>
#include <memory>
#include <string_view>

#include "ee/effect.h"
#include "effects/effects.h"

namespace ee {

namespace {

constexpr std::array<EffectInfo, 32> kInfos = {{
    {"autogain", "Autogain", "Dynamics",
     "Automatic gain control that targets a configured loudness with EBU R128 measurement.", "native"},
    {"autotune", "Autotune", "Pitch and Harmonizer",
     "Pitch correction to a musical scale.", "native"},
    {"bass_enhancer", "Bass enhancer", "Bass",
     "Adds harmonics to low frequencies so bass is audible on small transducers.", "native"},
    {"bass_loudness", "Bass loudness", "Bass",
     "Loudness-compensated low shelf boost.", "native"},
    {"compressor", "Compressor", "Dynamics",
     "Reduces dynamic range with configurable ratio, knee, attack and release.", "native"},
    {"convolver", "Convolver", "Spatial",
     "Applies an impulse response (cabinet, room, or equalization).", "native"},
    {"crossfeed", "Crossfeed", "Spatial",
     "Mixes channels for headphone listening (bs2b algorithm).", "native"},
    {"crosstalk_canceller", "Crosstalk canceller", "Spatial",
     "Cancels speaker crosstalk for stereo playback.", "native"},
    {"crusher", "Crusher", "Misc",
     "Bit depth and sample rate reduction for lo-fi effects.", "native"},
    {"crystalizer", "Crystalizer", "Misc",
     "Dynamic range expansion per band for bit-perfect loudness.", "native"},
    {"deesser", "De-esser", "Dynamics",
     "Compresses high frequencies to tame sibilance.", "native"},
    {"delay", "Delay", "Spatial",
     "Stereo delay with free and tempo-synced modes.", "native"},
    {"deep_noise_remover", "Deep noise remover", "Noise Removal",
     "DeepFilterNet-based speech noise reduction.", "native"},
    {"echo_canceller", "Echo canceller", "Noise Removal",
     "Acoustic echo cancellation (WebRTC-style).", "native"},
    {"equalizer", "Equalizer", "Equalizer",
     "32-band parametric equalizer with multiple filter types and channel splitting.", "native"},
    {"exciter", "Exciter", "Misc",
     "Harmonic excitation of high frequencies.", "native"},
    {"expander", "Expander", "Dynamics",
     "Increases dynamic range below a threshold.", "native"},
    {"filter", "Filter", "Equalizer",
     "Low-pass, high-pass, band-pass and band-reject filter with selectable slope.", "native"},
    {"gate", "Gate", "Dynamics",
     "Silences signals below a threshold.", "native"},
    {"harmonizer", "Harmonizer", "Pitch and Harmonizer",
     "Adds pitch-shifted harmonies.", "native"},
    {"level_meter", "Level meter", "Analysis",
     "Output peak/RMS/EBU R128 loudness meter.", "native"},
    {"limiter", "Limiter", "Dynamics",
     "Brickwall look-ahead limiter with threshold, ceiling and release.", "native"},
    {"loudness", "Loudness", "Dynamics",
     "Loudness-compensated volume adjustment (EBU R128 loudness goal).", "native"},
    {"maximizer", "Maximizer", "Dynamics",
     "Loudness maximizer with variable oversampling.", "native"},
    {"multiband_compressor", "Multiband compressor", "Dynamics",
     "Compression split over multiple frequency bands.", "native"},
    {"multiband_gate", "Multiband gate", "Dynamics",
     "Noise gating split over multiple frequency bands.", "native"},
    {"noise_reduction", "Noise reduction", "Noise Removal",
     "RNNoise speech noise reduction.", "native"},
    {"pitch_shift", "Pitch shift", "Pitch and Harmonizer",
     "Pitch shifting via SoundTouch.", "native"},
    {"reverb", "Reverberation", "Spatial",
     "Algorithmic reverb with room size, damping and wet control.", "native"},
    {"speech_processor", "Speech processor", "Noise Removal",
     "SpeexDSP-based speech enhancement.", "native"},
    {"stereo_tools", "Stereo tools", "Spatial",
     "Stereo width, balance, mid/side controls.", "native"},
    {"voice_suppressor", "Voice suppressor", "Noise Removal",
     "Suppresses the center-panned voice from the mix.", "native"},
}};

}  // namespace

std::span<const EffectInfo> allEffectInfos() { return kInfos; }

const EffectInfo* findEffectInfo(std::string_view id) {
    for (const auto& i : kInfos) {
        if (id == i.id) {
            return &i;
        }
    }
    return nullptr;
}

std::unique_ptr<Effect> createEffect(std::string_view id) {
    if (id == "equalizer") return makeEqualizer();
    if (id == "filter") return makeFilter();
    if (id == "compressor") return makeCompressor();
    if (id == "gate") return makeGate();
    if (id == "expander") return makeExpander();
    if (id == "limiter") return makeLimiter();
    if (id == "maximizer") return makeMaximizer();
    if (id == "loudness") return makeLoudness();
    if (id == "deesser") return makeDeesser();
    if (id == "multiband_compressor") return makeMultibandCompressor();
    if (id == "multiband_gate") return makeMultibandGate();
    if (id == "level_meter") return makeLevelMeter();
    if (id == "autogain") return makeAutogain();
    if (id == "bass_enhancer") return makeBassEnhancer();
    if (id == "bass_loudness") return makeBassLoudness();
    if (id == "exciter") return makeExciter();
    if (id == "crystalizer") return makeCrystalizer();
    if (id == "crusher") return makeCrusher();
    if (id == "delay") return makeDelay();
    if (id == "reverb") return makeReverb();
    if (id == "convolver") return makeConvolver();
    if (id == "crossfeed") return makeCrossfeed();
    if (id == "crosstalk_canceller") return makeCrosstalkCanceller();
    if (id == "stereo_tools") return makeStereoTools();
    if (id == "pitch_shift") return makePitchShift();
    if (id == "autotune") return makeAutotune();
    if (id == "harmonizer") return makeHarmonizer();
    if (id == "noise_reduction") return makeNoiseReduction();
    if (id == "deep_noise_remover") return makeDeepNoiseRemover();
    if (id == "speech_processor") return makeSpeechProcessor();
    if (id == "echo_canceller") return makeEchoCanceller();
    if (id == "voice_suppressor") return makeVoiceSuppressor();
    return nullptr;
}

bool effectImplemented(std::string_view id) { return createEffect(id) != nullptr; }

}  // namespace ee
