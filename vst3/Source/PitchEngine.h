#pragma once
#include <vector>
#include <cmath>
#include <algorithm>
#include <cstdint>
#include <cstddef>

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

struct CurveNode {
    float t = 0.0f;       // Normalized time inside note [0..1]
    float offset = 0.0f;  // Semitone offset relative to targetMidi
};

struct NoteBlob {
    int64_t startSample = 0;
    int64_t endSample = 0;
    int64_t origStartSample = 0;
    int64_t origEndSample = 0;
    float origMidi = 60.0f;
    float targetMidi = 60.0f;
    float driftPct = 100.0f;
    float modulationPct = 100.0f;
    float formantShift = 0.0f;
    float gainDb = 0.0f;
    float transitionSmoothPct = 50.0f;
    bool isSibilant = false;

    // Synthesized tail vibrato
    bool vibEnabled = false;
    float vibDepthCents = 0.0f;
    float vibOnsetPct = 40.0f;
    float vibRateHz = 5.5f;
    float vibNaturalPct = 70.0f;

    // Vovious-style custom pitch curve nodes
    std::vector<CurveNode> customCurve;

    std::vector<float> contour;   // Normalized pitch delta (semitones) from origMidi across note
    std::vector<float> envPeaks;  // Normalized amplitude envelope [0..1] for organic blob shape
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
    void process(float* buffer, int numSamples, const PitchParams& params,
                 bool useOverrideShift = false, float overrideShiftSemitones = 0.0f,
                 float overrideFormant = 0.0f, float overrideGainDb = 0.0f);

    static std::vector<NoteBlob> analyzeOfflineClip(const float* samples, int64_t numSamples, double sampleRate);

    // Evaluates edited pitch (absolute MIDI) & shift (semitones) at normalized note time t [0..1]
    static float evaluateTailVibrato(const NoteBlob& b, float tNorm, double sampleRate) noexcept;
    static float evaluateCustomCurve(const std::vector<CurveNode>& curve, float tNorm, bool& hit) noexcept;
    static float evaluateDisplayedMidi(const NoteBlob& b, float tNorm, double sampleRate,
                                       const NoteBlob* prevNote = nullptr,
                                       const NoteBlob* nextNote = nullptr) noexcept;
    static float evaluateNoteShiftSemitones(const NoteBlob& b, float tNorm, double sampleRate,
                                            const NoteBlob* prevNote = nullptr,
                                            const NoteBlob* nextNote = nullptr) noexcept;

    float getDetectedMidi() const noexcept { return lastDetectedMidi; }
    float getTargetMidi() const noexcept { return lastTargetMidi; }
    const std::vector<float>& getHistoryCurve() const noexcept { return midiHistory; }

    static float snapToScale(float midi, int keyRoot, ScaleType scale);
    static bool isMidiInScale(int midi, int keyRoot, ScaleType scale) noexcept;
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
