import JSZip from 'jszip';
import { VstExportConfig } from '../types/pitch';

export interface GeneratedVstFile {
  path: string;
  language: 'cmake' | 'cpp' | 'markdown' | 'bash' | 'batch' | 'yaml';
  content: string;
}

function sanitizeIdentifier(raw: string): string {
  const cleaned = raw
    .normalize('NFD')
    .replace(/[\u0300-\u036f]/g, '')
    .replace(/đ/g, 'd')
    .replace(/Đ/g, 'D')
    .replace(/[^a-zA-Z0-9]/g, '');
  return cleaned.length > 0 ? cleaned : 'MeLuadyne';
}

const VST_VERSION_KEY = 'meluadyne_vst_export_version_v1';

export function loadSavedVstVersion(): string {
  try {
    const saved = localStorage.getItem(VST_VERSION_KEY);
    if (saved && /^\d+\.\d+\.\d+$/.test(saved)) return saved;
  } catch {
    // ignore storage errors
  }
  return '1.0.0';
}

export function incrementPatchVersion(version: string): string {
  const m = version.match(/^(\d+)\.(\d+)\.(\d+)$/);
  if (!m) return '1.0.1';
  const major = Number(m[1]);
  const minor = Number(m[2]);
  const patch = Number(m[3]) + 1;
  return `${major}.${minor}.${patch}`;
}

export function saveNextVstVersion(currentVersion: string): string {
  const next = incrementPatchVersion(currentVersion);
  try {
    localStorage.setItem(VST_VERSION_KEY, next);
  } catch {
    // ignore storage errors
  }
  return next;
}

function makeTimestampSlug(date = new Date()): string {
  const pad = (n: number) => String(n).padStart(2, '0');
  return `${date.getFullYear()}${pad(date.getMonth() + 1)}${pad(date.getDate())}-${pad(date.getHours())}${pad(date.getMinutes())}${pad(date.getSeconds())}`;
}

function sanitizeFourCC(raw: string, fallback: string): string {
  const cleaned = raw.replace(/[^a-zA-Z0-9]/g, '');
  if (cleaned.length >= 4) return cleaned.slice(0, 4);
  return (cleaned + fallback).slice(0, 4);
}

export function generateJuceVstProjectFiles(config: VstExportConfig): GeneratedVstFile[] {
  const targetName = sanitizeIdentifier(config.pluginName);
  const mfgCode = sanitizeFourCC(config.manufacturerCode, 'TnBl');
  const plugCode = sanitizeFourCC(config.pluginCode, 'TbA1');
  const isAra = config.enableAra2;
  const factoryId = `com.${config.manufacturer.toLowerCase().replace(/[^a-z0-9]/g, '') || 'localaudio'}.${targetName.toLowerCase()}.arafactory.${config.version || '1.0.0'}`;
  const archiveId = `com.${config.manufacturer.toLowerCase().replace(/[^a-z0-9]/g, '') || 'localaudio'}.${targetName.toLowerCase()}.archive.1`;

  const cmake = `cmake_minimum_required(VERSION 3.22)
project(${targetName} VERSION ${config.version || '1.0.0'})

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# JUCE 7.0.12 (supports offline -DJUCE_DIR=/path/to/JUCE or FetchContent for GitHub Actions)
if(DEFINED JUCE_DIR AND EXISTS "\${JUCE_DIR}/CMakeLists.txt")
    add_subdirectory(\${JUCE_DIR} JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(
        JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 7.0.12
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(JUCE)
endif()
${
  isAra
    ? `
# Celemony ARA_SDK 2.2.0 (required for Cubase ARA2 Extension like Melodyne!)
if(DEFINED ARA_SDK_DIR AND EXISTS "\${ARA_SDK_DIR}/ARA_Library")
    juce_set_ara_sdk_path("\${ARA_SDK_DIR}")
else()
    include(FetchContent)
    FetchContent_Declare(
        ARA_SDK
        GIT_REPOSITORY https://github.com/Celemony/ARA_SDK.git
        GIT_TAG releases/2.2.0
        GIT_SHALLOW TRUE
    )
    FetchContent_GetProperties(ARA_SDK)
    if(NOT ara_sdk_POPULATED)
        FetchContent_Populate(ARA_SDK)
    endif()
    juce_set_ara_sdk_path("\${ara_sdk_SOURCE_DIR}")
endif()
`
    : ''
}
juce_add_plugin(${targetName}
    COMPANY_NAME "${config.manufacturer}"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT ${config.includeMidiOut ? 'TRUE' : 'FALSE'}
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE ${mfgCode}
    PLUGIN_CODE ${plugCode}
    FORMATS VST3
    VST3_CATEGORIES Fx PitchShift Vocal
    PRODUCT_NAME "${targetName}"${
      isAra
        ? `
    IS_ARA_EFFECT TRUE
    ARA_FACTORY_ID "${factoryId}"
    ARA_DOCUMENT_ARCHIVE_ID "${archiveId}"
    ARA_ANALYSIS_TYPES Notes TempoEntries BarSignatures KeySignatures
    ARA_TRANSFORMATION_FLAGS Timestretch TimestretchReflectingTempo`
        : ''
    }
)

juce_generate_juce_header(${targetName})

target_sources(${targetName}
    PRIVATE
        Source/PitchEngine.h
        Source/PitchEngine.cpp${
          isAra
            ? `
        Source/AraDocument.h
        Source/AraDocument.cpp`
            : ''
        }
        Source/PluginProcessor.h
        Source/PluginProcessor.cpp
        Source/PluginEditor.h
        Source/PluginEditor.cpp
)

target_compile_definitions(${targetName}
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_DISPLAY_SPLASH_SCREEN=0
)

target_compile_options(${targetName}
    PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/utf-8>
)

target_link_libraries(${targetName}
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
`;

  const pitchEngineH = `#pragma once
#include <vector>
#include <cmath>
#include <algorithm>
#include <cstdint>

namespace toneblob {

enum class ScaleType : int {
    Chromatic = 0,
    Major,
    Minor,
    PentatonicMajor,
    PentatonicMinor,
    HarmonicMinor,
    Dorian
};

struct NoteBlob {
    int64_t startSample = 0;
    int64_t endSample = 0;
    float origMidi = 60.0f;
    float targetMidi = 60.0f;
    float driftPct = 100.0f;
    float modulationPct = 100.0f;
    float formantShift = 0.0f;
    float gainDb = 0.0f;
};

struct PitchParams {
    int keyRoot = 0;            // 0 = C ... 11 = B
    ScaleType scale = ScaleType::Chromatic;
    float pitchCenter = 0.85f;  // 0..1 correction strength
    float pitchDrift = 0.65f;   // 0..1 drift smoothing
    float modulation = 1.0f;    // 0..2 vibrato scale
    float formantShift = 0.0f;  // -12..+12 semitones
    float retuneMs = 25.0f;     // smoothing speed in ms
    float mix = 1.0f;           // 0..1 dry/wet
};

class OfflinePitchEngine {
public:
    void prepare(double sampleRate, int maxBlockSize);
    void reset();
    void process(float* buffer, int numSamples, const PitchParams& params);

    // Offline full-clip analysis used by ARA2 AudioSource (Melodyne-style Audio Random Access!)
    static std::vector<NoteBlob> analyzeOfflineClip(const float* samples, int64_t numSamples, double sampleRate);

    float getDetectedMidi() const noexcept { return lastDetectedMidi; }
    float getTargetMidi() const noexcept { return lastTargetMidi; }
    const std::vector<float>& getHistoryCurve() const noexcept { return midiHistory; }

    static float snapToScale(float midi, int keyRoot, ScaleType scale);
    static float freqToMidi(float hz) noexcept;
    static float midiToFreq(float midi) noexcept;

private:
    float detectYin(const float* ring, int writeIdx, int windowSize);
    static float detectYinLinear(const float* data, int windowSize, double sampleRate);
    float sampleRingCubic(const float* ring, float index) const noexcept;
    int findAlignedGrainOffset(int nominalCenter, int outBase, float pitchRatio, int maxShift) const noexcept;
    void updateFormantFilter(float formantSemitones);
    float processFormantSample(float x);

    double sr = 44100.0;
    std::vector<float> inputRing;
    std::vector<float> outputRing;
    std::vector<float> normRing;
    std::vector<float> grainWindow;
    std::vector<float> midiHistory;

    int writePos = 0;
    int ringSize = 8192;
    int grainSize = 1024;
    int hopSize = 256;
    int hopCounter = 0;
    int historyPos = 0;

    float smoothedShiftSemitones = 0.0f;
    float lastDetectedMidi = 0.0f;
    float lastTargetMidi = 0.0f;

    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;
    float lpState = 0.0f;
};

} // namespace toneblob
`;

  const pitchEngineCpp = `#include "PitchEngine.h"

namespace toneblob {

namespace {
constexpr float kPi = 3.14159265358979323846f;

const std::vector<int>& getIntervals(ScaleType scale) {
    static const std::vector<int> kChromatic {0,1,2,3,4,5,6,7,8,9,10,11};
    static const std::vector<int> kMajor     {0,2,4,5,7,9,11};
    static const std::vector<int> kMinor     {0,2,3,5,7,8,10};
    static const std::vector<int> kPentMaj   {0,2,4,7,9};
    static const std::vector<int> kPentMin   {0,3,5,7,10};
    static const std::vector<int> kHarmMin   {0,2,3,5,7,8,11};
    static const std::vector<int> kDorian    {0,2,3,5,7,9,10};
    switch (scale) {
        case ScaleType::Major: return kMajor;
        case ScaleType::Minor: return kMinor;
        case ScaleType::PentatonicMajor: return kPentMaj;
        case ScaleType::PentatonicMinor: return kPentMin;
        case ScaleType::HarmonicMinor: return kHarmMin;
        case ScaleType::Dorian: return kDorian;
        default: return kChromatic;
    }
}
} // namespace

float OfflinePitchEngine::freqToMidi(float hz) noexcept {
    if (hz <= 1.0f) return 0.0f;
    return 69.0f + 12.0f * std::log2(hz / 440.0f);
}

float OfflinePitchEngine::midiToFreq(float midi) noexcept {
    return 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f);
}

float OfflinePitchEngine::snapToScale(float midi, int keyRoot, ScaleType scale) {
    const int base = static_cast<int>(std::round(midi));
    if (scale == ScaleType::Chromatic) return static_cast<float>(base);
    const auto& iv = getIntervals(scale);
    int best = base;
    float bestDist = 999.0f;
    for (int d = -6; d <= 6; ++d) {
        const int cand = base + d;
        const int pc = (((cand - keyRoot) % 12) + 12) % 12;
        if (std::find(iv.begin(), iv.end(), pc) != iv.end()) {
            const float dist = std::abs(static_cast<float>(cand) - midi);
            if (dist < bestDist) {
                bestDist = dist;
                best = cand;
            }
        }
    }
    return static_cast<float>(best);
}

float OfflinePitchEngine::detectYinLinear(const float* data, int windowSize, double sampleRate) {
    const int minLag = std::max(2, static_cast<int>(sampleRate / 1000.0));
    const int maxLag = std::min(windowSize / 2 - 1, static_cast<int>(sampleRate / 75.0));
    if (maxLag <= minLag) return 0.0f;

    float sumSq = 0.0f;
    for (int i = 0; i < windowSize; i += 2) sumSq += data[i] * data[i];
    if (std::sqrt(sumSq / (windowSize * 0.5f)) < 0.012f) return 0.0f;

    std::vector<float> cmndf(static_cast<size_t>(maxLag + 1), 1.0f);
    float runningSum = 0.0f;
    for (int tau = 1; tau <= maxLag; ++tau) {
        float sum = 0.0f;
        for (int i = 0; i < windowSize - tau; i += 2) {
            const float d = data[i] - data[i + tau];
            sum += d * d;
        }
        runningSum += sum;
        cmndf[static_cast<size_t>(tau)] = runningSum > 1e-12f ? (sum * tau) / runningSum : 1.0f;
    }

    int tauEst = -1;
    for (int tau = minLag; tau <= maxLag; ++tau) {
        if (cmndf[static_cast<size_t>(tau)] < 0.16f) {
            while (tau + 1 <= maxLag && cmndf[static_cast<size_t>(tau + 1)] < cmndf[static_cast<size_t>(tau)]) ++tau;
            tauEst = tau;
            break;
        }
    }
    if (tauEst < 0) return 0.0f;

    float refined = static_cast<float>(tauEst);
    if (tauEst > 0 && tauEst < maxLag) {
        const float s0 = cmndf[static_cast<size_t>(tauEst - 1)];
        const float s1 = cmndf[static_cast<size_t>(tauEst)];
        const float s2 = cmndf[static_cast<size_t>(tauEst + 1)];
        const float denom = 2.0f * (2.0f * s1 - s2 - s0);
        if (std::abs(denom) > 1e-6f) refined += (s2 - s0) / denom;
    }
    return refined > 0.0f ? static_cast<float>(sampleRate) / refined : 0.0f;
}

std::vector<NoteBlob> OfflinePitchEngine::analyzeOfflineClip(const float* samples, int64_t numSamples, double sampleRate) {
    std::vector<NoteBlob> blobs;
    if (samples == nullptr || numSamples < 2048 || sampleRate < 8000.0) return blobs;

    const int hop = std::max(128, static_cast<int>(sampleRate * 0.01));
    const int win = std::min(2048, static_cast<int>(sampleRate * 0.032));

    bool active = false;
    int64_t noteStart = 0;
    float midiSum = 0.0f;
    int frameCount = 0;
    int gapCount = 0;

    auto commit = [&](int64_t endPos) {
        if (active && frameCount >= 6) {
            NoteBlob b;
            b.startSample = noteStart;
            b.endSample = endPos;
            b.origMidi = midiSum / static_cast<float>(frameCount);
            b.targetMidi = b.origMidi;
            blobs.push_back(b);
        }
        active = false;
        midiSum = 0.0f;
        frameCount = 0;
        gapCount = 0;
    };

    for (int64_t pos = 0; pos + win < numSamples; pos += hop) {
        const float hz = detectYinLinear(samples + pos, win, sampleRate);
        if (hz >= 75.0f && hz <= 1050.0f) {
            const float m = freqToMidi(hz);
            if (!active) {
                active = true;
                noteStart = pos;
                midiSum = m;
                frameCount = 1;
                gapCount = 0;
            } else {
                const float avg = midiSum / static_cast<float>(frameCount);
                if (std::abs(m - avg) > 0.75f && frameCount >= 7) {
                    commit(pos);
                    active = true;
                    noteStart = pos;
                    midiSum = m;
                    frameCount = 1;
                } else {
                    midiSum += m;
                    frameCount++;
                    gapCount = 0;
                }
            }
        } else if (active) {
            if (++gapCount > 4) commit(pos);
        }
    }
    commit(numSamples);
    return blobs;
}

void OfflinePitchEngine::prepare(double sampleRate, int /*maxBlockSize*/) {
    sr = sampleRate > 8000.0 ? sampleRate : 44100.0;
    grainSize = static_cast<int>(std::clamp(sr * 0.044, 512.0, 2048.0));
    hopSize = std::max(128, grainSize / 4);
    ringSize = std::max(8192, grainSize * 6);

    inputRing.assign(static_cast<size_t>(ringSize), 0.0f);
    outputRing.assign(static_cast<size_t>(ringSize), 0.0f);
    normRing.assign(static_cast<size_t>(ringSize), 0.0f);
    grainWindow.resize(static_cast<size_t>(grainSize));
    for (int i = 0; i < grainSize; ++i) {
        grainWindow[static_cast<size_t>(i)] = 0.5f * (1.0f - std::cos(2.0f * kPi * i / (grainSize - 1)));
    }
    midiHistory.assign(160, 0.0f);
    reset();
}

void OfflinePitchEngine::reset() {
    std::fill(inputRing.begin(), inputRing.end(), 0.0f);
    std::fill(outputRing.begin(), outputRing.end(), 0.0f);
    std::fill(normRing.begin(), normRing.end(), 0.0f);
    std::fill(midiHistory.begin(), midiHistory.end(), 0.0f);
    writePos = 0;
    hopCounter = 0;
    smoothedShiftSemitones = 0.0f;
    lastDetectedMidi = 0.0f;
    lastTargetMidi = 0.0f;
    x1 = x2 = y1 = y2 = 0.0f;
    lpState = 0.0f;
}

float OfflinePitchEngine::sampleRingCubic(const float* ring, float index) const noexcept {
    while (index < 0.0f) index += static_cast<float>(ringSize);
    while (index >= static_cast<float>(ringSize)) index -= static_cast<float>(ringSize);
    const int i1 = static_cast<int>(index);
    const float t = index - static_cast<float>(i1);
    const int i0 = (i1 - 1 + ringSize) % ringSize;
    const int i2 = (i1 + 1) % ringSize;
    const int i3 = (i1 + 2) % ringSize;

    const float y0 = ring[static_cast<size_t>(i0)];
    const float y1 = ring[static_cast<size_t>(i1)];
    const float y2 = ring[static_cast<size_t>(i2)];
    const float y3 = ring[static_cast<size_t>(i3)];

    const float c0 = y1;
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + c0;
}

int OfflinePitchEngine::findAlignedGrainOffset(int nominalCenter, int outBase, float pitchRatio, int maxShift) const noexcept {
    const int ovLen = std::min(96, hopSize);
    const float halfG = grainSize * 0.5f;
    int bestOff = 0;
    float bestCorr = -1.0e9f;

    for (int off = -maxShift; off <= maxShift; off += 2) {
        float dot = 0.0f, eA = 0.0f, eB = 0.0f;
        for (int k = 0; k < ovLen; k += 2) {
            const int dst = (outBase + k) % ringSize;
            const float nrm = normRing[static_cast<size_t>(dst)];
            const float prevSample = nrm > 1.0e-4f ? outputRing[static_cast<size_t>(dst)] / nrm : 0.0f;
            const float candSample = sampleRingCubic(
                inputRing.data(),
                static_cast<float>(nominalCenter + off) + (static_cast<float>(k) - halfG) * pitchRatio
            );
            dot += prevSample * candSample;
            eA += prevSample * prevSample;
            eB += candSample * candSample;
        }
        const float denom = std::sqrt(eA * eB);
        const float corr = denom > 1.0e-9f ? dot / denom : 0.0f;
        if (corr > bestCorr) {
            bestCorr = corr;
            bestOff = off;
        }
    }
    return bestOff;
}

float OfflinePitchEngine::detectYin(const float* ring, int wIdx, int windowSize) {
    const int minLag = std::max(2, static_cast<int>(sr / 1000.0));
    const int maxLag = std::min(windowSize / 2 - 1, static_cast<int>(sr / 75.0));
    if (maxLag <= minLag) return 0.0f;

    std::vector<float> cmndf(static_cast<size_t>(maxLag + 1), 1.0f);
    float runningSum = 0.0f;
    const int start = (wIdx - windowSize + ringSize) % ringSize;

    float sumSq = 0.0f;
    for (int i = 0; i < windowSize; i += 2) {
        const float s = ring[(start + i) % ringSize];
        sumSq += s * s;
    }
    if (std::sqrt(sumSq / (windowSize * 0.5f)) < 0.01f) return 0.0f;

    for (int tau = 1; tau <= maxLag; ++tau) {
        float sum = 0.0f;
        for (int i = 0; i < windowSize - tau; i += 2) {
            const float a = ring[(start + i) % ringSize];
            const float b = ring[(start + i + tau) % ringSize];
            const float d = a - b;
            sum += d * d;
        }
        runningSum += sum;
        cmndf[static_cast<size_t>(tau)] = runningSum > 1e-12f ? (sum * tau) / runningSum : 1.0f;
    }

    int tauEst = -1;
    for (int tau = minLag; tau <= maxLag; ++tau) {
        if (cmndf[static_cast<size_t>(tau)] < 0.16f) {
            while (tau + 1 <= maxLag && cmndf[static_cast<size_t>(tau + 1)] < cmndf[static_cast<size_t>(tau)]) ++tau;
            tauEst = tau;
            break;
        }
    }
    if (tauEst < 0) return 0.0f;

    float refined = static_cast<float>(tauEst);
    if (tauEst > 0 && tauEst < maxLag) {
        const float s0 = cmndf[static_cast<size_t>(tauEst - 1)];
        const float s1 = cmndf[static_cast<size_t>(tauEst)];
        const float s2 = cmndf[static_cast<size_t>(tauEst + 1)];
        const float denom = 2.0f * (2.0f * s1 - s2 - s0);
        if (std::abs(denom) > 1e-6f) refined += (s2 - s0) / denom;
    }
    return refined > 0.0f ? static_cast<float>(sr) / refined : 0.0f;
}

void OfflinePitchEngine::updateFormantFilter(float formantSemitones) {
    const float amt = std::clamp(formantSemitones / 12.0f, -1.0f, 1.0f);
    const float fc = amt >= 0.0f ? 1150.0f : 950.0f;
    const float w0 = 2.0f * kPi * fc / static_cast<float>(sr);
    const float A = std::pow(10.0f, (amt * 5.5f) / 20.0f);
    const float alpha = std::sin(w0) * 0.70710678f;
    const float cw = std::cos(w0);
    const float sqA = std::sqrt(A);

    const float a0 = (A + 1.0f) - (A - 1.0f) * cw + 2.0f * sqA * alpha;
    b0 = (A * ((A + 1.0f) + (A - 1.0f) * cw + 2.0f * sqA * alpha)) / a0;
    b1 = (-2.0f * A * ((A - 1.0f) + (A + 1.0f) * cw)) / a0;
    b2 = (A * ((A + 1.0f) + (A - 1.0f) * cw - 2.0f * sqA * alpha)) / a0;
    a1 = (2.0f * ((A - 1.0f) - (A + 1.0f) * cw)) / a0;
    a2 = ((A + 1.0f) - (A - 1.0f) * cw - 2.0f * sqA * alpha) / a0;
}

float OfflinePitchEngine::processFormantSample(float x) {
    const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1; x1 = x;
    y2 = y1; y1 = y;
    return y;
}

void OfflinePitchEngine::process(float* buffer, int numSamples, const PitchParams& params) {
    updateFormantFilter(params.formantShift);
    const float smoothAlpha = std::exp(-static_cast<float>(hopSize) / static_cast<float>(std::max(1.0, sr * params.retuneMs * 0.001)));

    for (int i = 0; i < numSamples; ++i) {
        const float dry = buffer[i];
        inputRing[static_cast<size_t>(writePos)] = dry;

        if (++hopCounter >= hopSize) {
            hopCounter = 0;
            const float hz = detectYin(inputRing.data(), writePos, std::min(1536, grainSize * 2));
            if (hz >= 75.0f && hz <= 1050.0f) {
                const float detected = freqToMidi(hz);
                const float snapped = snapToScale(detected, params.keyRoot, params.scale);
                const float rawShift = (snapped - detected) * params.pitchCenter;
                const float targetShift = rawShift * (0.35f + 0.65f * (1.0f - params.pitchDrift * 0.5f));
                smoothedShiftSemitones = smoothAlpha * smoothedShiftSemitones + (1.0f - smoothAlpha) * targetShift;
                lastDetectedMidi = detected;
                lastTargetMidi = detected + smoothedShiftSemitones;
            } else {
                smoothedShiftSemitones *= 0.92f;
            }

            midiHistory[static_cast<size_t>(historyPos)] = lastDetectedMidi;
            historyPos = (historyPos + 1) % static_cast<int>(midiHistory.size());

            const float clampedShift = std::clamp(smoothedShiftSemitones, -24.0f, 24.0f);
            const float pitchRatio = std::pow(2.0f, clampedShift / 12.0f);
            const int nominalCenter = (writePos - grainSize + ringSize) % ringSize;
            const int outBase = (writePos + grainSize) % ringSize;
            const int maxAlignShift = std::min(static_cast<int>(sr * 0.008), hopSize);
            const int alignedOff = findAlignedGrainOffset(nominalCenter, outBase, pitchRatio, maxAlignShift);
            const int srcCenter = (nominalCenter + alignedOff + ringSize) % ringSize;

            for (int g = 0; g < grainSize; ++g) {
                const float srcOff = (static_cast<float>(g) - grainSize * 0.5f) * pitchRatio;
                const float sample = sampleRingCubic(inputRing.data(), static_cast<float>(srcCenter) + srcOff);
                const float w = grainWindow[static_cast<size_t>(g)];
                const int dst = (outBase + g) % ringSize;
                outputRing[static_cast<size_t>(dst)] += sample * w;
                normRing[static_cast<size_t>(dst)] += w;
            }
        }

        const int readPos = (writePos + 1) % ringSize;
        const float nrm = normRing[static_cast<size_t>(readPos)];
        float wet = nrm > 0.05f ? outputRing[static_cast<size_t>(readPos)] / nrm : outputRing[static_cast<size_t>(readPos)];
        outputRing[static_cast<size_t>(readPos)] = 0.0f;
        normRing[static_cast<size_t>(readPos)] = 0.0f;

        // Automatic subtle formant compensation on large downward shifts + user formant shift
        const float autoComp = smoothedShiftSemitones < -4.0f
            ? std::clamp((-smoothedShiftSemitones - 4.0f) * 0.35f, 0.0f, 4.5f)
            : 0.0f;
        if (std::abs(params.formantShift + autoComp) > 0.05f) {
            updateFormantFilter(params.formantShift + autoComp);
            wet = processFormantSample(wet);
        }

        // Gentle anti-grit smoothing when shifting far (>= 6 semitones)
        if (std::abs(smoothedShiftSemitones) >= 6.0f) {
            const float alpha = 0.72f;
            lpState = lpState + alpha * (wet - lpState);
            wet = lpState;
        }

        buffer[i] = dry * (1.0f - params.mix) + wet * params.mix;
        writePos = (writePos + 1) % ringSize;
    }
}

} // namespace toneblob
`;

  const araDocumentH = `#pragma once
#include <JuceHeader.h>
#include "PitchEngine.h"

class ToneBlobARAAudioSource : public juce::ARAAudioSource {
public:
    using juce::ARAAudioSource::ARAAudioSource;

    std::vector<toneblob::NoteBlob> detectedNotes;
    bool isAnalyzed = false;

    void analyzeFromHost();
};

class ToneBlobARAAudioModification : public juce::ARAAudioModification {
public:
    using juce::ARAAudioModification::ARAAudioModification;

    std::vector<toneblob::NoteBlob> editedNotes;
    void ensureSyncedWithSource();
};

class ToneBlobARAPlaybackRenderer : public juce::ARAPlaybackRenderer {
public:
    using juce::ARAPlaybackRenderer::ARAPlaybackRenderer;

    void prepareToPlay(double sampleRate,
                       int maximumSamplesPerBlock,
                       int numChannels,
                       juce::AudioProcessor::ProcessingPrecision precision,
                       AlwaysNonRealtime alwaysNonRealtime) override;

    void releaseResources() override;

    bool processBlock(juce::AudioBuffer<float>& buffer,
                      juce::AudioProcessor::Realtime realtime,
                      const juce::AudioPlayHead::PositionInfo& positionInfo) noexcept override;

    void setGlobalParams(const toneblob::PitchParams& p) noexcept { currentParams = p; }
    toneblob::OfflinePitchEngine pitchEngine;

private:
    double currentSampleRate = 44100.0;
    toneblob::PitchParams currentParams;
    juce::AudioBuffer<float> tempRegionBuffer;
};

class ToneBlobARADocumentController : public juce::ARADocumentControllerSpecialisation {
public:
    using juce::ARADocumentControllerSpecialisation::ARADocumentControllerSpecialisation;

    juce::ARAPlaybackRenderer* doCreatePlaybackRenderer() noexcept override {
        return new ToneBlobARAPlaybackRenderer(getDocumentController());
    }

    juce::ARAAudioSource* doCreateAudioSource(juce::ARADocument* document,
                                              ARA::ARAAudioSourceHostRef hostRef) noexcept override {
        return new ToneBlobARAAudioSource(document, hostRef);
    }

    juce::ARAAudioModification* doCreateAudioModification(
        juce::ARAAudioSource* audioSource,
        ARA::ARAAudioModificationHostRef hostRef,
        const juce::ARAAudioModification* optionalModificationToClone) noexcept override {
        auto* mod = new ToneBlobARAAudioModification(audioSource, hostRef, optionalModificationToClone);
        if (auto* srcMod = dynamic_cast<const ToneBlobARAAudioModification*>(optionalModificationToClone)) {
            mod->editedNotes = srcMod->editedNotes;
        }
        return mod;
    }

    bool doRestoreObjectsFromStream(juce::ARAInputStream&, const juce::ARARestoreObjectsFilter*) noexcept override {
        return true;
    }

    bool doStoreObjectsToStream(juce::ARAOutputStream&, const juce::ARAStoreObjectsFilter*) noexcept override {
        return true;
    }
};
`;

  const araDocumentCpp = `#include "AraDocument.h"

void ToneBlobARAAudioSource::analyzeFromHost() {
    if (isAnalyzed) return;
    const auto numSamples = getSampleCount();
    const auto sr = getSampleRate();
    if (numSamples <= 0 || sr <= 0.0) return;

    // Limit single analysis pass to first 120 seconds to keep UI responsive on huge stems
    const auto samplesToRead = static_cast<int>(std::min<int64_t>(numSamples, static_cast<int64_t>(sr * 120.0)));
    juce::ARAAudioSourceReader reader(this);
    juce::AudioBuffer<float> clipBuf(1, samplesToRead);
    if (reader.read(&clipBuf, 0, samplesToRead, 0, true, false)) {
        detectedNotes = toneblob::OfflinePitchEngine::analyzeOfflineClip(
            clipBuf.getReadPointer(0), samplesToRead, sr);
        isAnalyzed = true;
    }
}

void ToneBlobARAAudioModification::ensureSyncedWithSource() {
    if (!editedNotes.empty()) return;
    if (auto* src = dynamic_cast<ToneBlobARAAudioSource*>(getAudioSource())) {
        if (!src->isAnalyzed) src->analyzeFromHost();
        editedNotes = src->detectedNotes;
    }
}

void ToneBlobARAPlaybackRenderer::prepareToPlay(double sampleRate,
                                                int maximumSamplesPerBlock,
                                                int numChannels,
                                                juce::AudioProcessor::ProcessingPrecision /*precision*/,
                                                AlwaysNonRealtime /*alwaysNonRealtime*/) {
    currentSampleRate = sampleRate;
    pitchEngine.prepare(sampleRate, maximumSamplesPerBlock);
    tempRegionBuffer.setSize(std::max(1, numChannels), std::max(64, maximumSamplesPerBlock));
}

void ToneBlobARAPlaybackRenderer::releaseResources() {
    pitchEngine.reset();
    tempRegionBuffer.setSize(0, 0);
}

bool ToneBlobARAPlaybackRenderer::processBlock(juce::AudioBuffer<float>& buffer,
                                               juce::AudioProcessor::Realtime /*realtime*/,
                                               const juce::AudioPlayHead::PositionInfo& positionInfo) noexcept {
    const int numSamples = buffer.getNumSamples();
    buffer.clear();

    const auto timeInSamples = positionInfo.getTimeInSamples();
    if (!timeInSamples.hasValue()) return true;
    const int64_t blockStart = *timeInSamples;
    const int64_t blockEnd = blockStart + numSamples;

    for (auto* region : getPlaybackRegions()) {
        if (region == nullptr) continue;
        const auto regionRange = region->getSampleRange(currentSampleRate);
        const int64_t regStart = regionRange.getStart();
        const int64_t regEnd = regionRange.getEnd();

        if (regEnd <= blockStart || regStart >= blockEnd) continue;

        auto* mod = region->getAudioModification();
        if (mod == nullptr) continue;
        auto* source = mod->getAudioSource();
        if (source == nullptr) continue;

        const int64_t overlapStart = std::max(blockStart, regStart);
        const int64_t overlapEnd = std::min(blockEnd, regEnd);
        const int count = static_cast<int>(overlapEnd - overlapStart);
        if (count <= 0) continue;

        const int dstOffset = static_cast<int>(overlapStart - blockStart);
        const int64_t srcSamplePos = region->getStartInAudioModificationSamples() + (overlapStart - regStart);

        juce::ARAAudioSourceReader reader(source);
        tempRegionBuffer.setSize(std::max(1, buffer.getNumChannels()), count, false, false, true);
        tempRegionBuffer.clear();

        if (reader.read(&tempRegionBuffer, 0, count, srcSamplePos, true, buffer.getNumChannels() > 1)) {
            pitchEngine.process(tempRegionBuffer.getWritePointer(0), count, currentParams);
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
                buffer.addFrom(ch, dstOffset, tempRegionBuffer, 0, 0, count);
            }
        }
    }

    return true;
}
`;

  const processorH = `#pragma once
#include <JuceHeader.h>
#include "PitchEngine.h"${isAra ? '\n#include "AraDocument.h"' : ''}

class ToneBlobAudioProcessor : public juce::AudioProcessor${isAra ? ',\n                               public juce::AudioProcessorARAExtension' : ''} {
public:
    ToneBlobAudioProcessor();
    ~ToneBlobAudioProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return ${config.includeMidiOut ? 'true' : 'false'}; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.05; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    toneblob::PitchParams readPitchParams() const noexcept;

    juce::AudioProcessorValueTreeState apvts;
    toneblob::OfflinePitchEngine pitchEngine;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ToneBlobAudioProcessor)
};
`;

  const processorCpp = `#include "PluginProcessor.h"
#include "PluginEditor.h"

ToneBlobAudioProcessor::ToneBlobAudioProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "PARAMETERS", createParameterLayout()) {}

juce::AudioProcessorValueTreeState::ParameterLayout ToneBlobAudioProcessor::createParameterLayout() {
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    params.push_back(std::make_unique<juce::AudioParameterChoice>("key", "Key", juce::StringArray{"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"}, 0));
    params.push_back(std::make_unique<juce::AudioParameterChoice>("scale", "Scale", juce::StringArray{"Chromatic","Major","Minor","Pentatonic Maj","Pentatonic Min","Harmonic Min","Dorian"}, 1));
    params.push_back(std::make_unique<juce::AudioParameterFloat>("center", "Pitch Center", 0.0f, 100.0f, 85.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>("drift", "Pitch Drift", 0.0f, 100.0f, 65.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>("formant", "Formant Shift", -12.0f, 12.0f, 0.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>("retune", "Retune Speed (ms)", 5.0f, 120.0f, 25.0f));
    params.push_back(std::make_unique<juce::AudioParameterFloat>("mix", "Dry / Wet", 0.0f, 100.0f, 100.0f));
    return { params.begin(), params.end() };
}

toneblob::PitchParams ToneBlobAudioProcessor::readPitchParams() const noexcept {
    toneblob::PitchParams p;
    p.keyRoot = static_cast<int>(*apvts.getRawParameterValue("key"));
    p.scale = static_cast<toneblob::ScaleType>(static_cast<int>(*apvts.getRawParameterValue("scale")));
    p.pitchCenter = *apvts.getRawParameterValue("center") / 100.0f;
    p.pitchDrift = *apvts.getRawParameterValue("drift") / 100.0f;
    p.formantShift = *apvts.getRawParameterValue("formant");
    p.retuneMs = *apvts.getRawParameterValue("retune");
    p.mix = *apvts.getRawParameterValue("mix") / 100.0f;
    return p;
}

void ToneBlobAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    pitchEngine.prepare(sampleRate, samplesPerBlock);
${
  isAra
    ? `    prepareToPlayForARA(sampleRate, samplesPerBlock, getMainBusNumOutputChannels(), getProcessingPrecision());`
    : ''
}
}

void ToneBlobAudioProcessor::releaseResources() {
    pitchEngine.reset();
${isAra ? `    releaseResourcesForARA();` : ''}
}

bool ToneBlobAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::mono()
        || layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void ToneBlobAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) {
    juce::ScopedNoDenormals noDenormals;
    const auto params = readPitchParams();

${
  isAra
    ? `    if (auto* renderer = dynamic_cast<ToneBlobARAPlaybackRenderer*>(getPlaybackRenderer())) {
        renderer->setGlobalParams(params);
    }

    if (isBoundToARA()) {
        processBlockForARA(buffer,
                           isNonRealtime() ? juce::AudioProcessor::Realtime::no
                                           : juce::AudioProcessor::Realtime::yes,
                           getPlayHead());
        return;
    }
`
    : ''
}
    const int numSamples = buffer.getNumSamples();
    if (buffer.getNumChannels() > 0) {
        pitchEngine.process(buffer.getWritePointer(0), numSamples, params);
        for (int ch = 1; ch < buffer.getNumChannels(); ++ch) {
            buffer.copyFrom(ch, 0, buffer, 0, 0, numSamples);
        }
    }
}

juce::AudioProcessorEditor* ToneBlobAudioProcessor::createEditor() {
    return new ToneBlobAudioProcessorEditor(*this);
}

void ToneBlobAudioProcessor::getStateInformation(juce::MemoryBlock& destData) {
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    copyXmlToBinary(*xml, destData);
}

void ToneBlobAudioProcessor::setStateInformation(const void* data, int sizeInBytes) {
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName(apvts.state.getType())) {
        apvts.replaceState(juce::ValueTree::fromXml(*xmlState));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new ToneBlobAudioProcessor();
}
${
  isAra
    ? `
const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory() {
    return juce::ARADocumentControllerSpecialisation::createARAFactory<ToneBlobARADocumentController>();
}
`
    : ''
}`;

  const editorH = `#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"

class ToneBlobAudioProcessorEditor : public juce::AudioProcessorEditor${isAra ? ',\n                                     public juce::AudioProcessorEditorARAExtension' : ''},
                                     private juce::Timer {
public:
    explicit ToneBlobAudioProcessorEditor(ToneBlobAudioProcessor&);
    ~ToneBlobAudioProcessorEditor() override = default;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override { repaint(); }

    ToneBlobAudioProcessor& audioProcessor;
    juce::Slider centerSlider, driftSlider, formantSlider, retuneSlider, mixSlider;
    juce::ComboBox keyBox, scaleBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> centerAtt, driftAtt, formantAtt, retuneAtt, mixAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> keyAtt, scaleAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ToneBlobAudioProcessorEditor)
};
`;

  const editorCpp = `#include "PluginEditor.h"

ToneBlobAudioProcessorEditor::ToneBlobAudioProcessorEditor(ToneBlobAudioProcessor& p)
    : AudioProcessorEditor(&p)${isAra ? ',\n      AudioProcessorEditorARAExtension(&p)' : ''},
      audioProcessor(p) {
    setResizable(true, true);
    setResizeLimits(680, 380, 1920, 1080);
    setSize(820, 480);

    auto setupKnob = [this](juce::Slider& s, const juce::String& suffix) {
        s.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 72, 20);
        s.setTextValueSuffix(suffix);
        s.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(0xffe67e32));
        s.setColour(juce::Slider::thumbColourId, juce::Colour(0xfff09045));
        addAndMakeVisible(s);
    };

    setupKnob(centerSlider, "%");
    setupKnob(driftSlider, "%");
    setupKnob(formantSlider, " st");
    setupKnob(retuneSlider, " ms");
    setupKnob(mixSlider, "%");

    keyBox.addItemList({"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"}, 1);
    scaleBox.addItemList({"Chromatic","Major","Minor","Pent Maj","Pent Min","Harm Min","Dorian"}, 1);
    addAndMakeVisible(keyBox);
    addAndMakeVisible(scaleBox);

    centerAtt  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.apvts, "center", centerSlider);
    driftAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.apvts, "drift", driftSlider);
    formantAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.apvts, "formant", formantSlider);
    retuneAtt  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.apvts, "retune", retuneSlider);
    mixAtt     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.apvts, "mix", mixSlider);
    keyAtt     = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(p.apvts, "key", keyBox);
    scaleAtt   = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(p.apvts, "scale", scaleBox);

    startTimerHz(30);
}

void ToneBlobAudioProcessorEditor::paint(juce::Graphics& g) {
    g.fillAll(juce::Colour(0xff131417));

    g.setColour(juce::Colour(0xff1a1c21));
    g.fillRect(0, 0, getWidth(), 54);
    g.setColour(juce::Colour(0xff2a2e37));
    g.drawHorizontalLine(54, 0.0f, static_cast<float>(getWidth()));

    g.setColour(juce::Colours::white);
    g.setFont(18.0f);
    g.drawText("${config.pluginName}${isAra ? ' (ARA2)' : ''}", 20, 14, 340, 26, juce::Justification::left);

    const auto plot = juce::Rectangle<float>(20.0f, 74.0f, static_cast<float>(getWidth() - 40), static_cast<float>(getHeight() - 240));
    g.setColour(juce::Colour(0xfff5f6f8));
    g.fillRoundedRectangle(plot, 6.0f);
    g.setColour(juce::Colour(0xffc5c9d2));
    g.drawRoundedRectangle(plot, 6.0f, 1.0f);

    // Draw semitone guide lines
    g.setColour(juce::Colour(0x16000000));
    for (int i = 1; i < 8; ++i) {
        const float gy = plot.getY() + (plot.getHeight() * i / 8.0f);
        g.drawHorizontalLine(static_cast<int>(gy), plot.getX() + 1, plot.getRight() - 1);
    }

${
  isAra
    ? `    // Render ARA2 detected Melodyne-style thermal gradient note blobs inside Cubase
    if (isARAEditorView()) {
        if (auto* view = getARAEditorView()) {
            if (auto* dc = view->getDocumentController()) {
                if (auto* doc = dc->getDocument()) {
                    const auto& sources = doc->getAudioSources();
                    if (!sources.empty()) {
                        if (auto* src = dynamic_cast<ToneBlobARAAudioSource*>(sources[0])) {
                            src->analyzeFromHost();
                            const double total = std::max(1.0, static_cast<double>(src->getSampleCount()));
                            for (const auto& b : src->detectedNotes) {
                                const float x1 = plot.getX() + static_cast<float>((b.startSample / total) * plot.getWidth());
                                const float x2 = plot.getX() + static_cast<float>((b.endSample / total) * plot.getWidth());
                                const float y = juce::jmap(b.targetMidi, 42.0f, 82.0f, plot.getBottom() - 16.0f, plot.getY() + 16.0f);
                                const juce::Rectangle<float> blob(x1, y - 14.0f, std::max(10.0f, x2 - x1), 28.0f);
                                juce::ColourGradient grad(juce::Colour(0xff8f135c), blob.getX(), blob.getY(),
                                                          juce::Colour(0xff8f135c), blob.getX(), blob.getBottom(), false);
                                grad.addColour(0.28, juce::Colour(0xffee783d));
                                grad.addColour(0.50, juce::Colour(0xfffffadf));
                                grad.addColour(0.72, juce::Colour(0xffee783d));
                                g.setGradientFill(grad);
                                g.fillRoundedRectangle(blob, 11.0f);
                                g.setColour(juce::Colour(0x906e0c3a));
                                g.drawRoundedRectangle(blob, 11.0f, 1.0f);
                            }
                        }
                    }
                }
            }
        }
    }
`
    : ''
}
    // Live Melodyne-style dark-crimson pitch curve with crisp pale halo
    const std::vector<float>* histPtr = &audioProcessor.pitchEngine.getHistoryCurve();
${
  isAra
    ? `    if (auto* renderer = dynamic_cast<ToneBlobARAPlaybackRenderer*>(audioProcessor.getPlaybackRenderer())) {
        if (audioProcessor.isBoundToARA())
            histPtr = &renderer->pitchEngine.getHistoryCurve();
    }
`
    : ''
}    const auto& hist = *histPtr;
    juce::Path p;
    bool started = false;
    for (size_t i = 0; i < hist.size(); ++i) {
        const float midi = hist[i];
        if (midi < 36.0f) { started = false; continue; }
        const float x = plot.getX() + (static_cast<float>(i) / static_cast<float>(hist.size() - 1)) * plot.getWidth();
        const float y = juce::jmap(midi, 42.0f, 82.0f, plot.getBottom() - 12.0f, plot.getY() + 12.0f);
        if (!started) { p.startNewSubPath(x, y); started = true; }
        else p.lineTo(x, y);
    }
    g.setColour(juce::Colour(0xd0fffcf0));
    g.strokePath(p, juce::PathStrokeType(3.4f));
    g.setColour(juce::Colour(0xff941404));
    g.strokePath(p, juce::PathStrokeType(1.7f));

    g.setColour(juce::Colour(0xff9aa1b0));
    g.setFont(12.0f);
    const char* labels[] = { "Pitch Center", "Pitch Drift", "Formant", "Retune", "Dry / Wet" };
    const int knobY = getHeight() - 148;
    const int startX = (getWidth() - 5 * 136) / 2;
    for (int i = 0; i < 5; ++i) {
        g.drawText(labels[i], startX + i * 136, knobY, 120, 20, juce::Justification::centred);
    }
}

void ToneBlobAudioProcessorEditor::resized() {
    keyBox.setBounds(getWidth() - 250, 14, 72, 26);
    scaleBox.setBounds(getWidth() - 168, 14, 148, 26);

    const int knobY = getHeight() - 124;
    const int startX = (getWidth() - 5 * 136) / 2;
    centerSlider.setBounds(startX + 0 * 136, knobY, 120, 110);
    driftSlider.setBounds(startX + 1 * 136, knobY, 120, 110);
    formantSlider.setBounds(startX + 2 * 136, knobY, 120, 110);
    retuneSlider.setBounds(startX + 3 * 136, knobY, 120, 110);
    mixSlider.setBounds(startX + 4 * 136, knobY, 120, 110);
}
`;

  const githubWorkflow = `name: Build ${config.pluginName} (${isAra ? 'ARA2 ' : ''}VST3 for Cubase)

on:
  push:
    branches: [ main, master ]
    tags: [ 'v*' ]
  workflow_dispatch:

jobs:
  build:
    name: Build \${{ matrix.os_label }}
    runs-on: \${{ matrix.os }}
    strategy:
      fail-fast: false
      matrix:
        include:
          - os: windows-2022
            os_label: Windows_x64
            generator_flag: ""
            extra_cmake: -A x64
            vst3_glob: build/${targetName}_artefacts/Release/VST3/*.vst3
          - os: macos-latest
            os_label: macOS_Universal
            generator_flag: -G Xcode
            extra_cmake: -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
            vst3_glob: build/${targetName}_artefacts/Release/VST3/*.vst3

    steps:
      - name: Checkout repository
        uses: actions/checkout@v4

      - name: Configure CMake (${isAra ? 'JUCE 7.0.12 + ARA_SDK 2.2.0' : 'JUCE 7.0.12'})
        run: |
          cmake -B build \${{ matrix.generator_flag }} \${{ matrix.extra_cmake }} -DCMAKE_BUILD_TYPE=Release

      - name: Build VST3 (Release)
        run: |
          cmake --build build --config Release --parallel

      - name: Package VST3 artifact
        shell: bash
        run: |
          mkdir -p dist
          cp -r \${{ matrix.vst3_glob }} dist/
          ls -la dist/

      - name: Upload \${{ matrix.os_label }} VST3
        uses: actions/upload-artifact@v4
        with:
          name: ${targetName}_v${config.version || '1.0.0'}_${isAra ? 'ARA2_' : ''}VST3_\${{ matrix.os_label }}
          path: dist/
          retention-days: 30
`;

  const winBat = `@echo off
echo === Building ${config.pluginName} (${isAra ? 'ARA2 ' : ''}VST3 for Cubase) ===
cmake -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
echo Done! Copy thu muc .vst3 trong build\\${targetName}_artefacts\\Release\\VST3 vao C:\\Program Files\\Common Files\\VST3
pause
`;

  const macSh = `#!/usr/bin/env bash
set -e
echo "=== Building ${config.pluginName} (${isAra ? 'ARA2 ' : ''}VST3 for Cubase macOS) ==="
cmake -B build -G Xcode -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
cmake --build build --config Release -j
echo "Done! Copy .vst3 trong build/${targetName}_artefacts/Release/VST3 vao ~/Library/Audio/Plug-Ins/VST3"
`;

  const readme = `# Hướng dẫn build ${config.pluginName} (${isAra ? 'ARA2 ' : ''}VST3 cho Cubase) trên GitHub

Bạn **KHÔNG cần cài Visual Studio 2022 hay Xcode** trên máy tính! File \`.github/workflows/build-ara-vst3.yml\` đã được cấu hình sẵn để **GitHub Actions tự động biên dịch ra file \`.vst3\` cho cả Windows lẫn macOS miễn phí**.

## Các bước build trên GitHub (chỉ mất ~5 phút)

### Bước 1: Tạo Repository mới trên GitHub
1. Vào [github.com/new](https://github.com/new).
2. Đặt tên repo (ví dụ: \`toneblob-ara-vst3\`), chọn **Public** (hoặc Private), bấm **Create repository**.

### Bước 2: Giải nén file ZIP và đẩy code lên GitHub
Mở Terminal / CMD ngay bên trong thư mục vừa giải nén và chạy:

\`\`\`bash
git init
git add .
git commit -m "Initial ${isAra ? 'ARA2 ' : ''}VST3 project"
git branch -M main
git remote add origin https://github.com/TEN_USER_CUA_BAN/toneblob-ara-vst3.git
git push -u origin main
\`\`\`

*(Lưu ý: đảm bảo thư mục ẩn \`.github/workflows/build-ara-vst3.yml\` cũng được push lên repo!)*

### Bước 3: Tải file \`.vst3\` đã build xong
1. Mở repo trên GitHub → chuyển sang tab **Actions**.
2. Bạn sẽ thấy workflow **Build ${config.pluginName}** đang tự chạy song song cho **Windows_x64** và **macOS_Universal** (mất khoảng 5–10 phút).
3. Khi hiện dấu tích xanh, bấm vào lần chạy đó → cuộn xuống mục **Artifacts**.
4. Tải về file \`${targetName}_v${config.version || '1.0.0'}_${isAra ? 'ARA2_' : ''}VST3_Windows_x64.zip\` (hoặc bản macOS).

### Bước 4: Cài vào Cubase & dùng chế độ ${isAra ? 'ARA2 (như Melodyne)' : 'VST3'}
1. Giải nén thư mục \`${config.pluginName}.vst3\` vừa tải:
   - **Windows**: Copy vào \`C:\\Program Files\\Common Files\\VST3\\\`
   - **macOS**: Copy vào \`~/Library/Audio/Plug-Ins/VST3/\`
2. Mở **Cubase** (12 / 13 / 14) → **Studio → VST Plug-in Manager → Rescan**.
${
  isAra
    ? `3. Chọn 1 đoạn Audio Event vocal trong Cubase → vào menu **Audio → Extensions → ${config.pluginName}**!
   Plugin sẽ tự mở ở **Lower Zone** dưới dạng **ARA2 Extension** giống hệt Melodyne (chỉnh trực tiếp không cần thu lại realtime).`
    : `3. Mở Insert FX của track vocal và chọn **${config.pluginName}**.`
}

## Chạy lại build thủ công
Trong GitHub → tab **Actions** → chọn workflow → bấm **Run workflow** bất kỳ lúc nào sau khi bạn chỉnh sửa code C++ trong \`Source/\`.
`;

  const files: GeneratedVstFile[] = [
    { path: 'README_GITHUB_BUILD.md', language: 'markdown', content: readme },
  ];

  if (config.includeGithubWorkflow) {
    files.push({ path: '.github/workflows/build-ara-vst3.yml', language: 'yaml', content: githubWorkflow });
  }

  files.push(
    { path: 'CMakeLists.txt', language: 'cmake', content: cmake },
    { path: 'Source/PitchEngine.h', language: 'cpp', content: pitchEngineH },
    { path: 'Source/PitchEngine.cpp', language: 'cpp', content: pitchEngineCpp }
  );

  if (isAra) {
    files.push(
      { path: 'Source/AraDocument.h', language: 'cpp', content: araDocumentH },
      { path: 'Source/AraDocument.cpp', language: 'cpp', content: araDocumentCpp }
    );
  }

  files.push(
    { path: 'Source/PluginProcessor.h', language: 'cpp', content: processorH },
    { path: 'Source/PluginProcessor.cpp', language: 'cpp', content: processorCpp },
    { path: 'Source/PluginEditor.h', language: 'cpp', content: editorH },
    { path: 'Source/PluginEditor.cpp', language: 'cpp', content: editorCpp },
    { path: 'build_windows.bat', language: 'batch', content: winBat },
    { path: 'build_macos.sh', language: 'bash', content: macSh }
  );

  return files;
}

export async function downloadJuceVstZip(config: VstExportConfig): Promise<{ zipName: string; exportedVersion: string; nextVersion: string }> {
  const exportedVersion = config.version || '1.0.0';
  const files = generateJuceVstProjectFiles({ ...config, version: exportedVersion });
  const zip = new JSZip();
  const baseName = sanitizeIdentifier(config.pluginName);
  const stamp = makeTimestampSlug();
  const folderName = `${baseName}_v${exportedVersion}_${stamp}`;
  const root = zip.folder(folderName);
  if (!root) {
    return { zipName: `${folderName}.zip`, exportedVersion, nextVersion: saveNextVstVersion(exportedVersion) };
  }

  for (const file of files) {
    root.file(file.path, file.content);
  }

  const blob = await zip.generateAsync({ type: 'blob' });
  const url = URL.createObjectURL(blob);
  const zipName = `${folderName}_${config.enableAra2 ? 'ARA2_' : ''}VST3_GitHub.zip`;
  const a = document.createElement('a');
  a.href = url;
  a.download = zipName;
  document.body.appendChild(a);
  a.click();
  document.body.removeChild(a);
  setTimeout(() => URL.revokeObjectURL(url), 1000);

  const nextVersion = saveNextVstVersion(exportedVersion);
  return { zipName, exportedVersion, nextVersion };
}
