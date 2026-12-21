#include "PitchEngine.h"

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

bool OfflinePitchEngine::isMidiInScale(int midi, int keyRoot, ScaleType scale) noexcept {
    if (scale == ScaleType::Chromatic) return true;
    const int pc = (((midi - keyRoot) % 12) + 12) % 12;
    const auto& iv = getIntervals(scale);
    return std::find(iv.begin(), iv.end(), pc) != iv.end();
}

float OfflinePitchEngine::snapToScale(float midi, int keyRoot, ScaleType scale) {
    const int base = static_cast<int>(std::round(midi));
    if (scale == ScaleType::Chromatic) return static_cast<float>(base);
    int best = base;
    float bestDist = 999.0f;
    for (int d = -6; d <= 6; ++d) {
        const int cand = base + d;
        if (isMidiInScale(cand, keyRoot, scale)) {
            const float dist = std::abs(static_cast<float>(cand) - midi);
            if (dist < bestDist) {
                bestDist = dist;
                best = cand;
            }
        }
    }
    return static_cast<float>(best);
}

float OfflinePitchEngine::evaluateTailVibrato(const NoteBlob& b, float tNorm, double sampleRate) noexcept {
    if (!b.vibEnabled || b.vibDepthCents <= 0.1f) return 0.0f;
    const float onset = std::clamp(b.vibOnsetPct / 100.0f, 0.0f, 0.92f);
    if (tNorm <= onset) return 0.0f;
    const float span = std::max(0.05f, 1.0f - onset);
    const float localT = std::clamp((tNorm - onset) / span, 0.0f, 1.0f);
    const float durSec = std::max(0.12f, static_cast<float>(b.endSample - b.startSample) / static_cast<float>(std::max(8000.0, sampleRate)));
    const float elapsedSec = localT * span * durSec;
    const float nat = std::clamp(b.vibNaturalPct / 100.0f, 0.0f, 1.0f);
    const float fadeFrac = 0.42f;
    const float rawIn = std::clamp(localT / fadeFrac, 0.0f, 1.0f);
    const float fadeEnv = 0.5f - 0.5f * std::cos(rawIn * kPi);
    const float rateMod = 1.0f + nat * 0.08f * (localT - 0.3f);
    const float phase = 2.0f * kPi * b.vibRateHz * elapsedSec * rateMod;
    return (b.vibDepthCents / 100.0f) * fadeEnv * std::sin(phase);
}

float OfflinePitchEngine::evaluateCustomCurve(const std::vector<CurveNode>& curve, float tNorm, bool& hit) noexcept {
    hit = false;
    if (curve.size() < 2) return 0.0f;
    if (tNorm < curve.front().t || tNorm > curve.back().t) return 0.0f;
    hit = true;
    for (size_t i = 0; i + 1 < curve.size(); ++i) {
        const auto& a = curve[i];
        const auto& b = curve[i + 1];
        if (tNorm >= a.t && tNorm <= b.t) {
            const float u = (tNorm - a.t) / std::max(1e-5f, b.t - a.t);
            const float s = 0.5f - 0.5f * std::cos(u * kPi);
            return a.offset + (b.offset - a.offset) * s;
        }
    }
    return curve.back().offset;
}

float OfflinePitchEngine::evaluateDisplayedMidi(const NoteBlob& b, float tNorm, double sampleRate,
                                                  const NoteBlob* prevNote, const NoteBlob* nextNote) noexcept {
    const float ct = std::clamp(tNorm, 0.0f, 1.0f);
    float glide = 0.0f;
    const double sr = std::max(8000.0, sampleRate);
    if (prevNote != nullptr && static_cast<double>(b.startSample - prevNote->endSample) / sr <= 0.28) {
        const float sm = std::clamp(b.transitionSmoothPct, 0.0f, 100.0f);
        if (sm > 1.0f) {
            const float span = 0.04f + (sm / 100.0f) * 0.34f;
            if (ct < span) {
                const float ease = 0.5f * (1.0f + std::cos((ct / span) * kPi));
                glide += ((prevNote->targetMidi + b.targetMidi) * 0.5f - b.targetMidi) * ease;
            }
        }
    }
    if (nextNote != nullptr && static_cast<double>(nextNote->startSample - b.endSample) / sr <= 0.28) {
        const float sm = std::clamp(nextNote->transitionSmoothPct, 0.0f, 100.0f);
        if (sm > 1.0f) {
            const float span = 0.04f + (sm / 100.0f) * 0.34f;
            if (ct > 1.0f - span) {
                const float ease = 0.5f * (1.0f + std::cos(((1.0f - ct) / span) * kPi));
                glide += ((b.targetMidi + nextNote->targetMidi) * 0.5f - b.targetMidi) * ease;
            }
        }
    }

    bool curveHit = false;
    const float customOff = evaluateCustomCurve(b.customCurve, ct, curveHit);
    if (curveHit) return b.targetMidi + customOff + glide;

    float origDelta = 0.0f;
    float slowDrift = 0.0f;
    if (b.contour.size() >= 2) {
        const float pos = ct * static_cast<float>(b.contour.size() - 1);
        const size_t i0 = static_cast<size_t>(pos);
        const size_t i1 = std::min(b.contour.size() - 1, i0 + 1);
        const float frac = pos - static_cast<float>(i0);
        origDelta = b.contour[i0] * (1.0f - frac) + b.contour[i1] * frac;
        const int hw = std::max(2, static_cast<int>(b.contour.size() * 0.22f));
        const int lo = std::max(0, static_cast<int>(i0) - hw);
        const int hi = std::min(static_cast<int>(b.contour.size()) - 1, static_cast<int>(i0) + hw);
        float sum = 0.0f;
        for (int k = lo; k <= hi; ++k) sum += b.contour[static_cast<size_t>(k)];
        slowDrift = sum / static_cast<float>(hi - lo + 1);
    }
    const float fastMod = origDelta - slowDrift;
    const float tailVib = evaluateTailVibrato(b, ct, sr);
    return b.targetMidi + slowDrift * (b.driftPct / 100.0f) + fastMod * (b.modulationPct / 100.0f) + tailVib + glide;
}

float OfflinePitchEngine::evaluateNoteShiftSemitones(const NoteBlob& b, float tNorm, double sampleRate,
                                                     const NoteBlob* prevNote, const NoteBlob* nextNote) noexcept {
    if (b.isSibilant) return 0.0f;
    const float ct = std::clamp(tNorm, 0.0f, 1.0f);
    float origDelta = 0.0f;
    if (b.contour.size() >= 2) {
        const float pos = ct * static_cast<float>(b.contour.size() - 1);
        const size_t i0 = static_cast<size_t>(pos);
        const size_t i1 = std::min(b.contour.size() - 1, i0 + 1);
        const float frac = pos - static_cast<float>(i0);
        origDelta = b.contour[i0] * (1.0f - frac) + b.contour[i1] * frac;
    }
    const float desiredMidi = evaluateDisplayedMidi(b, ct, sampleRate, prevNote, nextNote);
    return desiredMidi - (b.origMidi + origDelta);
}

float OfflinePitchEngine::detectYinLinear(const float* data, int windowSize, double sampleRate) {
    const int minLag = std::max(2, static_cast<int>(sampleRate / 1000.0));
    const int maxLag = std::min(windowSize / 2 - 1, static_cast<int>(sampleRate / 75.0));
    if (maxLag <= minLag) return 0.0f;

    float sumSq = 0.0f;
    for (int i = 0; i < windowSize; i += 2) sumSq += data[i] * data[i];
    if (std::sqrt(sumSq / (static_cast<float>(windowSize) * 0.5f)) < 0.012f) return 0.0f;

    std::vector<float> cmndf(static_cast<size_t>(maxLag + 1), 1.0f);
    float runningSum = 0.0f;
    for (int tau = 1; tau <= maxLag; ++tau) {
        float sum = 0.0f;
        for (int i = 0; i < windowSize - tau; i += 2) {
            const float d = data[i] - data[i + tau];
            sum += d * d;
        }
        runningSum += sum;
        cmndf[static_cast<size_t>(tau)] = runningSum > 1e-12f ? (sum * static_cast<float>(tau)) / runningSum : 1.0f;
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

    struct Frame {
        int64_t pos = 0;
        float midi = 0.0f;
        float rms = 0.0f;
        float zcr = 0.0f;
    };

    auto calcMedian = [](std::vector<float>& vals) -> float {
        if (vals.empty()) return 0.0f;
        const size_t mid = vals.size() / 2;
        std::nth_element(vals.begin(), vals.begin() + static_cast<std::ptrdiff_t>(mid), vals.end());
        float m = vals[mid];
        if (vals.size() % 2 == 0) {
            std::nth_element(vals.begin(), vals.begin() + static_cast<std::ptrdiff_t>(mid - 1), vals.end());
            m = 0.5f * (m + vals[mid - 1]);
        }
        return m;
    };

    std::vector<Frame> frames;
    frames.reserve(static_cast<size_t>(numSamples / hop + 1));
    float maxRms = 0.0f;

    for (int64_t pos = 0; pos + win < numSamples; pos += hop) {
        float sumSq = 0.0f;
        int zc = 0;
        float prev = samples[pos];
        for (int i = 0; i < win; i += 2) {
            const float s = samples[pos + i];
            sumSq += s * s;
            if ((s >= 0.0f && prev < 0.0f) || (s < 0.0f && prev >= 0.0f)) zc++;
            prev = s;
        }
        const float rms = std::sqrt(sumSq / (static_cast<float>(win) * 0.5f));
        if (rms > maxRms) maxRms = rms;
        frames.push_back({ pos, 0.0f, rms, static_cast<float>(zc) / (static_cast<float>(win) * 0.5f) });
    }

    const float rmsThreshold = std::max(0.012f, maxRms * 0.11f);
    for (auto& f : frames) {
        if (f.rms < rmsThreshold) continue;
        const float hz = detectYinLinear(samples + f.pos, win, sampleRate);
        if (hz >= 75.0f && hz <= 1050.0f) {
            const float m = freqToMidi(hz);
            if (m >= 36.0f && m <= 88.0f) f.midi = m;
        }
    }

    // 5-frame median filter removes octave glitches
    std::vector<float> smoothMidi(frames.size(), 0.0f);
    for (size_t i = 0; i < frames.size(); ++i) smoothMidi[i] = frames[i].midi;
    for (size_t i = 2; i + 2 < frames.size(); ++i) {
        if (frames[i].midi <= 0.0f) continue;
        std::vector<float> nb;
        for (int k = -2; k <= 2; ++k) {
            const float vm = frames[static_cast<size_t>(static_cast<int>(i) + k)].midi;
            if (vm > 0.0f) nb.push_back(vm);
        }
        if (nb.size() >= 3) {
            const float med = calcMedian(nb);
            if (std::abs(frames[i].midi - med) > 4.0f) smoothMidi[i] = med;
        }
    }
    for (size_t i = 0; i < frames.size(); ++i) frames[i].midi = smoothMidi[i];

    std::vector<Frame> current;
    int gapCount = 0;

    auto commit = [&]() {
        if (current.size() >= 10) {
            const size_t tStart = std::min(current.size() - 1, static_cast<size_t>(current.size() * 0.14f));
            const size_t tEnd = std::max(tStart + 1, static_cast<size_t>(current.size() * 0.88f));
            std::vector<float> stableMidis;
            float maxSegRms = 0.001f;
            float zcrSum = 0.0f;
            for (size_t i = tStart; i < tEnd; ++i) stableMidis.push_back(current[i].midi);
            for (const auto& f : current) {
                maxSegRms = std::max(maxSegRms, f.rms);
                zcrSum += f.zcr;
            }

            NoteBlob b;
            b.startSample = std::max<int64_t>(0, current.front().pos);
            b.endSample = std::min<int64_t>(numSamples, current.back().pos + win / 2);
            b.origStartSample = b.startSample;
            b.origEndSample = b.endSample;
            b.origMidi = calcMedian(stableMidis);
            b.targetMidi = b.origMidi;
            b.isSibilant = (zcrSum / static_cast<float>(current.size())) > 0.18f;

            const size_t numPts = std::clamp<size_t>(current.size(), 10, 48);
            std::vector<float> rawContour(numPts, 0.0f);
            b.envPeaks.reserve(numPts);
            for (size_t i = 0; i < numPts; ++i) {
                const size_t idx = (i * (current.size() - 1)) / std::max<size_t>(1, numPts - 1);
                rawContour[i] = std::clamp(current[idx].midi - b.origMidi, -1.6f, 1.6f);
                b.envPeaks.push_back(std::clamp(current[idx].rms / maxSegRms, 0.18f, 1.0f));
            }
            b.contour.resize(numPts, 0.0f);
            for (size_t i = 0; i < numPts; ++i) {
                const float p0 = rawContour[i > 0 ? i - 1 : i];
                const float p1 = rawContour[i];
                const float p2 = rawContour[i + 1 < numPts ? i + 1 : i];
                b.contour[i] = 0.25f * p0 + 0.50f * p1 + 0.25f * p2;
            }
            blobs.push_back(std::move(b));
        }
        current.clear();
        gapCount = 0;
    };

    for (const auto& f : frames) {
        if (f.midi > 0.0f && f.rms >= rmsThreshold) {
            if (current.empty()) {
                current.push_back(f);
                gapCount = 0;
            } else {
                const size_t tailCount = std::min<size_t>(9, current.size());
                std::vector<float> tail;
                tail.reserve(tailCount);
                for (size_t k = current.size() - tailCount; k < current.size(); ++k) tail.push_back(current[k].midi);
                const float recentMed = calcMedian(tail);
                if (std::abs(f.midi - recentMed) > 1.30f && current.size() >= 10) {
                    commit();
                    current.push_back(f);
                } else {
                    current.push_back(f);
                    gapCount = 0;
                }
            }
        } else if (!current.empty()) {
            if (++gapCount > 7) commit();
        }
    }
    commit();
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
        grainWindow[static_cast<size_t>(i)] = 0.5f * (1.0f - std::cos(2.0f * kPi * static_cast<float>(i) / static_cast<float>(grainSize - 1)));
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
    const float halfG = static_cast<float>(grainSize) * 0.5f;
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
    if (std::sqrt(sumSq / (static_cast<float>(windowSize) * 0.5f)) < 0.01f) return 0.0f;

    for (int tau = 1; tau <= maxLag; ++tau) {
        float sum = 0.0f;
        for (int i = 0; i < windowSize - tau; i += 2) {
            const float a = ring[(start + i) % ringSize];
            const float b = ring[(start + i + tau) % ringSize];
            const float d = a - b;
            sum += d * d;
        }
        runningSum += sum;
        cmndf[static_cast<size_t>(tau)] = runningSum > 1e-12f ? (sum * static_cast<float>(tau)) / runningSum : 1.0f;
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

void OfflinePitchEngine::process(float* buffer, int numSamples, const PitchParams& params,
                                 bool useOverrideShift, float overrideShiftSemitones,
                                 float overrideFormant, float overrideGainDb) {
    float lastFormant = 999.0f;
    const float smoothAlpha = std::exp(-static_cast<float>(hopSize) / static_cast<float>(std::max(1.0, sr * params.retuneMs * 0.001)));
    const float gainLin = std::pow(10.0f, std::clamp(overrideGainDb, -18.0f, 12.0f) / 20.0f);

    for (int i = 0; i < numSamples; ++i) {
        const float dry = buffer[i];
        inputRing[static_cast<size_t>(writePos)] = dry;

        if (++hopCounter >= hopSize) {
            hopCounter = 0;
            if (useOverrideShift) {
                const float targetShift = std::clamp(overrideShiftSemitones, -24.0f, 24.0f);
                smoothedShiftSemitones = smoothAlpha * smoothedShiftSemitones + (1.0f - smoothAlpha) * targetShift;
            } else {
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
                    smoothedShiftSemitones *= 0.90f;
                }
                midiHistory[static_cast<size_t>(historyPos)] = lastDetectedMidi;
                historyPos = (historyPos + 1) % static_cast<int>(midiHistory.size());
            }

            const float clampedShift = std::clamp(smoothedShiftSemitones, -24.0f, 24.0f);
            const float pitchRatio = std::pow(2.0f, clampedShift / 12.0f);
            const int maxAlignShift = std::min(static_cast<int>(sr * 0.008), hopSize);
            const int causalMargin = static_cast<int>(static_cast<float>(grainSize) * 0.5f * std::max(1.0f, pitchRatio)) + maxAlignShift + 4;
            const int nominalCenter = (writePos - std::min(causalMargin, ringSize / 2) + ringSize) % ringSize;
            const int outBase = writePos;
            const int alignedOff = findAlignedGrainOffset(nominalCenter, outBase, pitchRatio, maxAlignShift);
            const int srcCenter = (nominalCenter + alignedOff + ringSize) % ringSize;

            for (int g = 0; g < grainSize; ++g) {
                const float srcOff = (static_cast<float>(g) - static_cast<float>(grainSize) * 0.5f) * pitchRatio;
                const float sample = sampleRingCubic(inputRing.data(), static_cast<float>(srcCenter) + srcOff);
                const float w = grainWindow[static_cast<size_t>(g)];
                const int dst = (outBase + g) % ringSize;
                outputRing[static_cast<size_t>(dst)] += sample * w;
                normRing[static_cast<size_t>(dst)] += w;
            }
        }

        const int readPos = writePos;
        const float nrm = normRing[static_cast<size_t>(readPos)];
        float wet = nrm > 0.08f ? outputRing[static_cast<size_t>(readPos)] / nrm : dry;
        outputRing[static_cast<size_t>(readPos)] = 0.0f;
        normRing[static_cast<size_t>(readPos)] = 0.0f;

        const float autoComp = smoothedShiftSemitones < -4.0f
            ? std::clamp((-smoothedShiftSemitones - 4.0f) * 0.35f, 0.0f, 4.5f)
            : 0.0f;
        const float totalFormant = params.formantShift + overrideFormant + autoComp;
        if (std::abs(totalFormant) > 0.05f) {
            if (std::abs(totalFormant - lastFormant) > 0.05f) {
                updateFormantFilter(totalFormant);
                lastFormant = totalFormant;
            }
            wet = processFormantSample(wet);
        }

        if (std::abs(smoothedShiftSemitones) >= 6.0f) {
            const float alpha = 0.72f;
            lpState = lpState + alpha * (wet - lpState);
            wet = lpState;
        }

        buffer[i] = (dry * (1.0f - params.mix) + wet * params.mix) * gainLin;
        writePos = (writePos + 1) % ringSize;
    }
}

} // namespace toneblob
