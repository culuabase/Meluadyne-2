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

float calcMedianInPlace(std::vector<float>& vals) noexcept {
    if (vals.empty()) return 0.0f;
    const size_t mid = vals.size() / 2;
    std::nth_element(vals.begin(), vals.begin() + static_cast<std::ptrdiff_t>(mid), vals.end());
    float m = vals[mid];
    if (vals.size() % 2 == 0) {
        std::nth_element(vals.begin(), vals.begin() + static_cast<std::ptrdiff_t>(mid - 1), vals.end());
        m = 0.5f * (m + vals[mid - 1]);
    }
    return m;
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
    const float fadeFrac = std::clamp(b.vibFadeInPct / 100.0f, 0.08f, 1.0f);
    const float rawIn = std::clamp(localT / fadeFrac, 0.0f, 1.0f);
    const float fadeEnv = 0.5f - 0.5f * std::cos(rawIn * kPi);
    const float rateMod = 1.0f + nat * 0.08f * (localT - 0.3f);
    const float phase = 2.0f * kPi * b.vibRateHz * elapsedSec * rateMod;
    const float tailDrop = (b.vibTailDropCents / 100.0f) * localT * localT;
    return (b.vibDepthCents / 100.0f) * fadeEnv * std::sin(phase) + tailDrop;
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

float OfflinePitchEngine::sampleSibilantMask(const NoteBlob& b, float tNorm) noexcept {
    if (b.isSibilant) return 1.0f;
    if (b.sibilantMask.empty()) return 0.0f;
    if (b.sibilantMask.size() == 1) return std::clamp(b.sibilantMask[0], 0.0f, 1.0f);
    const float ct = std::clamp(tNorm, 0.0f, 1.0f);
    const float pos = ct * static_cast<float>(b.sibilantMask.size() - 1);
    const size_t i0 = static_cast<size_t>(pos);
    const size_t i1 = std::min(b.sibilantMask.size() - 1, i0 + 1);
    const float frac = pos - static_cast<float>(i0);
    return std::clamp(b.sibilantMask[i0] * (1.0f - frac) + b.sibilantMask[i1] * frac, 0.0f, 1.0f);
}

float OfflinePitchEngine::evaluateDisplayedMidi(const NoteBlob& b, float tNorm, double sampleRate,
                                                  const NoteBlob* prevNote, const NoteBlob* nextNote) noexcept {
    const float ct = std::clamp(tNorm, 0.0f, 1.0f);
    const double sr = std::max(8000.0, sampleRate);

    float origDelta = 0.0f;
    float slowDrift = 0.0f;
    if (b.contour.size() >= 2) {
        const float pos = ct * static_cast<float>(b.contour.size() - 1);
        const size_t i0 = static_cast<size_t>(pos);
        const size_t i1 = std::min(b.contour.size() - 1, i0 + 1);
        const float frac = pos - static_cast<float>(i0);
        origDelta = b.contour[i0] * (1.0f - frac) + b.contour[i1] * frac;
        const int hw = std::clamp(static_cast<int>(b.contour.size() * 0.22f), 2, 36);
        const int lo = std::max(0, static_cast<int>(i0) - hw);
        const int hi = std::min(static_cast<int>(b.contour.size()) - 1, static_cast<int>(i0) + hw);
        float sum = 0.0f;
        for (int k = lo; k <= hi; ++k) sum += b.contour[static_cast<size_t>(k)];
        slowDrift = sum / static_cast<float>(hi - lo + 1);
    }

    float pitchOffset = slowDrift * (b.driftPct / 100.0f) + (origDelta - slowDrift) * (b.modulationPct / 100.0f);
    // Allow genuine vocal scoops, overshoots & wide vibrato swings to escape the note blob like Melodyne!
    pitchOffset = std::clamp(pitchOffset, -6.0f, 6.0f);

    bool curveHit = false;
    const float customOff = evaluateCustomCurve(b.customCurve, ct, curveHit);
    if (curveHit) {
        pitchOffset = std::clamp(customOff, -6.0f, 6.0f);
    } else {
        pitchOffset += evaluateTailVibrato(b, ct, sr);
    }

    // Optional manual transition smooth (default 0% = off, strictly bounded between adjacent note targets with zero overshoot)
    float finalMidi = b.targetMidi + pitchOffset;
    float glide = 0.0f;
    const bool hasPrev = prevNote != nullptr
        && (static_cast<double>(b.startSample - prevNote->endSample) / sr >= -0.05)
        && (static_cast<double>(b.startSample - prevNote->endSample) / sr <= 0.12)
        && std::abs(prevNote->targetMidi - b.targetMidi) <= 12.0f;
    const bool hasNext = nextNote != nullptr
        && (static_cast<double>(nextNote->startSample - b.endSample) / sr >= -0.05)
        && (static_cast<double>(nextNote->startSample - b.endSample) / sr <= 0.12)
        && std::abs(nextNote->targetMidi - b.targetMidi) <= 12.0f;

    if (hasPrev) {
        const float sm = std::clamp(b.transitionSmoothPct, 0.0f, 100.0f);
        if (sm > 1.0f) {
            const float maxSpan = hasNext ? 0.36f : 0.45f;
            const float span = std::min(maxSpan, 0.02f + (sm / 100.0f) * 0.28f);
            if (ct < span) {
                const float ease = 0.5f * (1.0f + std::cos((ct / span) * kPi));
                const float weight = (sm / 100.0f) * 0.5f;
                const float targetEnd = b.targetMidi + (prevNote->targetMidi - b.targetMidi) * weight;
                const float lo = std::min(b.targetMidi, prevNote->targetMidi);
                const float hi = std::max(b.targetMidi, prevNote->targetMidi);
                const float blended = b.targetMidi + (std::clamp(targetEnd, lo, hi) - b.targetMidi) * ease;
                glide += (blended - b.targetMidi);
            }
        }
    }
    if (hasNext) {
        const float sm = std::clamp(nextNote->transitionSmoothPct, 0.0f, 100.0f);
        if (sm > 1.0f) {
            const float maxSpan = hasPrev ? 0.36f : 0.45f;
            const float span = std::min(maxSpan, 0.02f + (sm / 100.0f) * 0.28f);
            if (ct > 1.0f - span) {
                const float ease = 0.5f * (1.0f + std::cos(((1.0f - ct) / span) * kPi));
                const float weight = (sm / 100.0f) * 0.5f;
                const float targetEnd = b.targetMidi + (nextNote->targetMidi - b.targetMidi) * weight;
                const float lo = std::min(b.targetMidi, nextNote->targetMidi);
                const float hi = std::max(b.targetMidi, nextNote->targetMidi);
                const float blended = b.targetMidi + (std::clamp(targetEnd, lo, hi) - b.targetMidi) * ease;
                glide += (blended - b.targetMidi);
            }
        }
    }

    if (glide != 0.0f) {
        // Blend smoothly without adding double-amplitude spikes over contour
        const float minBound = std::min(finalMidi, (hasPrev ? prevNote->targetMidi : finalMidi));
        const float maxBound = std::max(finalMidi, (hasPrev ? prevNote->targetMidi : finalMidi));
        const float minBound2 = std::min(minBound, (hasNext ? nextNote->targetMidi : minBound));
        const float maxBound2 = std::max(maxBound, (hasNext ? nextNote->targetMidi : maxBound));
        finalMidi = std::clamp(finalMidi + glide, minBound2, maxBound2);
    }
    return finalMidi;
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
    return std::clamp(desiredMidi - (b.origMidi + origDelta), -24.0f, 24.0f);
}

void OfflinePitchEngine::stitchConnectedNotes(std::vector<NoteBlob>& blobs, double sampleRate, bool syncOrigBounds) noexcept {
    if (blobs.size() < 2) return;
    const double sr = std::max(8000.0, sampleRate);
    std::sort(blobs.begin(), blobs.end(), [](const NoteBlob& a, const NoteBlob& b) {
        return a.startSample < b.startSample;
    });

    // Bridge only genuinely connected syllables (<= 90ms) so quiet pauses never stretch pitch cliffs
    constexpr double kBridgeGapSec = 0.09;
    for (size_t i = 0; i + 1 < blobs.size(); ++i) {
        auto& a = blobs[i];
        auto& b = blobs[i + 1];
        if (a.endSample <= a.startSample) a.endSample = a.startSample + 64;
        if (b.endSample <= b.startSample) b.endSample = b.startSample + 64;
        const double gapSec = static_cast<double>(b.startSample - a.endSample) / sr;
        if (gapSec <= kBridgeGapSec) {
            int64_t seam = a.endSample + (b.startSample - a.endSample) / 2;
            seam = std::clamp(seam, a.startSample + 64, std::max(a.startSample + 64, b.endSample - 64));
            a.endSample = seam;
            b.startSample = seam;
            if (syncOrigBounds) {
                a.origEndSample = seam;
                b.origStartSample = seam;
            }
        }
    }
}

void OfflinePitchEngine::evaluateClipCorrectionAt(const std::vector<NoteBlob>& notes, int64_t samplePos, double sampleRate,
                                                  float& outShift, float& outFormant, float& outGain) noexcept {
    outShift = 0.0f;
    outFormant = 0.0f;
    outGain = 0.0f;
    if (notes.empty()) return;

    const double sr = std::max(8000.0, sampleRate);
    constexpr double kPhraseBridgeSec = 0.42;
    constexpr double kSilenceTaperSec = 0.08;

    auto evalEdge = [&](size_t idx, float tNorm, float& s, float& f, float& g) noexcept {
        const auto& blob = notes[idx];
        const auto* prev = idx > 0 ? &notes[idx - 1] : nullptr;
        const auto* next = idx + 1 < notes.size() ? &notes[idx + 1] : nullptr;
        s = evaluateNoteShiftSemitones(blob, tNorm, sr, prev, next);
        f = blob.formantShift;
        float gainDb = blob.gainDb;
        // Melodyne 5 Sibilant Balance: keep unvoiced sibilants/breaths unshifted & apply independent sibilant gain!
        const float sibAmt = sampleSibilantMask(blob, tNorm);
        if (sibAmt > 0.001f) {
            s *= (1.0f - sibAmt);
            f *= (1.0f - sibAmt);
            gainDb += blob.sibilantGainDb * sibAmt;
        }
        const float durSec = static_cast<float>(std::max<int64_t>(1, blob.endSample - blob.startSample)) / static_cast<float>(sr);
        const float tSec = tNorm * durSec;
        // Apply Attack Speed shaping over first 45ms when user adjusts Attack tool
        if (std::abs(blob.attackPct - 100.0f) >= 6.0f && tSec < 0.045f) {
            const float u = std::clamp(tSec / 0.045f, 0.0f, 1.0f);
            const float env = 1.0f - u;
            gainDb += ((blob.attackPct - 100.0f) / 100.0f) * 6.0f * env * env;
        }
        // Apply Fade / Transition edge shaping when user extends Fade beyond default 20ms
        if (blob.transitionMs > 30.0f) {
            const float fadeSec = std::min(durSec * 0.35f, blob.transitionMs * 0.001f);
            if (fadeSec > 0.004f) {
                if (tSec < fadeSec) {
                    const float u = std::clamp(tSec / fadeSec, 0.0f, 1.0f);
                    gainDb -= (1.0f - u) * 7.5f;
                } else if (durSec - tSec < fadeSec) {
                    const float u = std::clamp((durSec - tSec) / fadeSec, 0.0f, 1.0f);
                    gainDb -= (1.0f - u) * 7.5f;
                }
            }
        }
        g = std::clamp(gainDb, -18.0f, 12.0f);
    };

    // Before first note: gentle fade-in ramp from 0 into first note's onset
    if (samplePos < notes.front().startSample) {
        const double distSec = static_cast<double>(notes.front().startSample - samplePos) / sr;
        if (distSec <= kSilenceTaperSec) {
            float s1, f1, g1;
            evalEdge(0, 0.0f, s1, f1, g1);
            const float w = 0.5f * (1.0f + std::cos(static_cast<float>(distSec / kSilenceTaperSec) * kPi));
            outShift = s1 * w;
            outFormant = f1 * w;
            outGain = g1 * w;
        }
        return;
    }

    for (size_t i = 0; i < notes.size(); ++i) {
        const auto& blob = notes[i];
        if (samplePos >= blob.startSample && samplePos <= blob.endSample) {
            const float span = static_cast<float>(std::max<int64_t>(1, blob.endSample - blob.startSample));
            const float tNorm = std::clamp(static_cast<float>(samplePos - blob.startSample) / span, 0.0f, 1.0f);
            evalEdge(i, tNorm, outShift, outFormant, outGain);
            return;
        }
        if (i + 1 < notes.size() && samplePos > blob.endSample && samplePos < notes[i + 1].startSample) {
            const int64_t gapSamples = std::max<int64_t>(1, notes[i + 1].startSample - blob.endSample);
            const double gapSec = static_cast<double>(gapSamples) / sr;
            if (gapSec <= kPhraseBridgeSec) {
                // Smooth cosine glide across phrase gap — never slams shift/formant/gain back to 0!
                float s0, f0, g0, s1, f1, g1;
                evalEdge(i, 1.0f, s0, f0, g0);
                evalEdge(i + 1, 0.0f, s1, f1, g1);
                const float u = std::clamp(static_cast<float>(samplePos - blob.endSample) / static_cast<float>(gapSamples), 0.0f, 1.0f);
                const float w = 0.5f - 0.5f * std::cos(u * kPi);
                outShift = s0 + (s1 - s0) * w;
                outFormant = f0 + (f1 - f0) * w;
                outGain = g0 + (g1 - g0) * w;
            } else {
                const double distPrev = static_cast<double>(samplePos - blob.endSample) / sr;
                const double distNext = static_cast<double>(notes[i + 1].startSample - samplePos) / sr;
                if (distPrev <= kSilenceTaperSec) {
                    float s0, f0, g0;
                    evalEdge(i, 1.0f, s0, f0, g0);
                    const float w = 0.5f * (1.0f + std::cos(static_cast<float>(distPrev / kSilenceTaperSec) * kPi));
                    outShift = s0 * w; outFormant = f0 * w; outGain = g0 * w;
                } else if (distNext <= kSilenceTaperSec) {
                    float s1, f1, g1;
                    evalEdge(i + 1, 0.0f, s1, f1, g1);
                    const float w = 0.5f * (1.0f + std::cos(static_cast<float>(distNext / kSilenceTaperSec) * kPi));
                    outShift = s1 * w; outFormant = f1 * w; outGain = g1 * w;
                }
            }
            return;
        }
    }

    // After last note: gentle fade-out taper back to 0
    const double tailSec = static_cast<double>(samplePos - notes.back().endSample) / sr;
    if (tailSec >= 0.0 && tailSec <= kSilenceTaperSec) {
        float s0, f0, g0;
        evalEdge(notes.size() - 1, 1.0f, s0, f0, g0);
        const float w = 0.5f * (1.0f + std::cos(static_cast<float>(tailSec / kSilenceTaperSec) * kPi));
        outShift = s0 * w;
        outFormant = f0 * w;
        outGain = g0 * w;
    }
}

float OfflinePitchEngine::detectYinLinear(const float* data, int windowSize, double sampleRate, std::vector<float>& cmndf) {
    const int minLag = std::max(2, static_cast<int>(sampleRate / 1050.0));
    const int maxLag = std::min(windowSize / 2 - 1, static_cast<int>(sampleRate / 72.0));
    if (maxLag <= minLag) return 0.0f;

    double sumSq = 0.0;
    for (int i = 0; i < windowSize; ++i) {
        const double v = static_cast<double>(data[i]);
        sumSq += v * v;
    }
    const double rms = std::sqrt(sumSq / static_cast<double>(windowSize));
    if (rms < 0.00004) return 0.0f;
    const float invRms = static_cast<float>(1.0 / rms);

    if (static_cast<int>(cmndf.size()) <= maxLag) cmndf.resize(static_cast<size_t>(maxLag + 1), 1.0f);
    cmndf[0] = 1.0f;
    float runningSum = 0.0f;
    const int corrWin = windowSize / 2;
    const int stride = (sampleRate > 64000.0) ? 4 : (sampleRate > 32000.0) ? 2 : 1;
    for (int tau = 1; tau <= maxLag; ++tau) {
        float sum = 0.0f;
        for (int i = 0; i < corrWin; i += stride) {
            const float d = (data[i] - data[i + tau]) * invRms;
            sum += d * d;
        }
        runningSum += sum;
        cmndf[static_cast<size_t>(tau)] = runningSum > 1e-12f
            ? (sum * static_cast<float>(tau)) / runningSum
            : 1.0f;
    }

    // Collect local minima and resolve harmonic octaves toward the strongest true fundamental
    float bestVal = 1.0f;
    int bestTau = -1;
    struct Peak { int tau; float val; };
    Peak peaks[16];
    int peakCount = 0;
    for (int tau = minLag + 1; tau < maxLag; ++tau) {
        const float v = cmndf[static_cast<size_t>(tau)];
        if (v < 0.36f && v <= cmndf[static_cast<size_t>(tau - 1)] && v <= cmndf[static_cast<size_t>(tau + 1)]) {
            if (v < bestVal) { bestVal = v; bestTau = tau; }
            if (peakCount < 16) peaks[peakCount++] = { tau, v };
            else if (v < peaks[peakCount - 1].val) peaks[peakCount - 1] = { tau, v };
        }
    }
    if (bestTau < 0) return 0.0f;

    int tauEst = bestTau;
    // Prefer lower-frequency fundamental if an integer multiple of bestTau (2x/3x) is nearly as deep
    for (int mult = 2; mult <= 3; ++mult) {
        const int subLag = bestTau * mult;
        if (subLag >= maxLag) break;
        for (int p = 0; p < peakCount; ++p) {
            if (std::abs(peaks[p].tau - subLag) <= std::max(3, static_cast<int>(subLag * 0.045f))
                && peaks[p].val < std::min(0.28f, bestVal * 1.65f + 0.04f)) {
                tauEst = peaks[p].tau;
            }
        }
    }

    float refined = static_cast<float>(tauEst);
    if (tauEst > 0 && tauEst < maxLag) {
        const float s0 = cmndf[static_cast<size_t>(tauEst - 1)];
        const float s1 = cmndf[static_cast<size_t>(tauEst)];
        const float s2 = cmndf[static_cast<size_t>(tauEst + 1)];
        const float denom = 2.0f * (2.0f * s1 - s2 - s0);
        if (std::abs(denom) > 1e-6f) refined += std::clamp((s2 - s0) / denom, -0.5f, 0.5f);
    }
    return refined > 0.0f ? static_cast<float>(sampleRate) / refined : 0.0f;
}

std::vector<NoteBlob> OfflinePitchEngine::analyzeOfflineClip(const float* samples, int64_t numSamples, double sampleRate) {
    std::vector<NoteBlob> blobs;
    if (samples == nullptr || numSamples < 2048 || sampleRate < 8000.0) return blobs;

    // 1. Pre-filtering strictly on analysis buffers (NEVER alters output audio!):
    //    - 60 Hz 1-pole HPF removes DC & mic rumble
    //    - 1350 Hz 2-pole Butterworth LPF removes sibilance, breath hiss & upper harmonics that cause +12st YIN spikes!
    const float hpR = std::exp(-2.0f * kPi * 60.0f / static_cast<float>(sampleRate));
    std::vector<float> hp(static_cast<size_t>(numSamples));
    float prevIn = samples[0];
    float prevOut = 0.0f;
    for (int64_t i = 0; i < numSamples; ++i) {
        const float x = std::isfinite(samples[i]) ? samples[i] : 0.0f;
        const float y = x - prevIn + hpR * prevOut;
        prevIn = x;
        prevOut = y;
        hp[static_cast<size_t>(i)] = y;
    }

    // 4-pole cascaded 1100 Hz Butterworth LPF (-24 dB/oct): crushes sibilance, breath pops & upper harmonics
    // that cause +12st YIN flips while preserving full singing fundamentals (72–1000 Hz)
    const float lpCutoff = std::min(1100.0f, static_cast<float>(sampleRate * 0.22));
    const float w0 = 2.0f * kPi * lpCutoff / static_cast<float>(sampleRate);
    const float cosW = std::cos(w0);
    const float alphaLP = std::sin(w0) / (2.0f * 0.70710678f);
    const float a0 = 1.0f + alphaLP;
    const float b0 = ((1.0f - cosW) * 0.5f) / a0;
    const float b1 = (1.0f - cosW) / a0;
    const float b2 = b0;
    const float a1 = (-2.0f * cosW) / a0;
    const float a2 = (1.0f - alphaLP) / a0;

    std::vector<float> clean(static_cast<size_t>(numSamples));
    float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;
    for (int64_t i = 0; i < numSamples; ++i) {
        const float x0 = hp[static_cast<size_t>(i)];
        const float y0 = b0 * x0 + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x0;
        y2 = y1; y1 = y0;
        clean[static_cast<size_t>(i)] = y0;
    }
    x1 = x2 = y1 = y2 = 0.0f;
    for (int64_t i = 0; i < numSamples; ++i) {
        const float x0 = clean[static_cast<size_t>(i)];
        const float y0 = b0 * x0 + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x0;
        y2 = y1; y1 = y0;
        clean[static_cast<size_t>(i)] = y0;
    }

    // 2-pole 2800 Hz Butterworth HPF strictly on analysis buffer for Melodyne 5 sibilant/breath detection
    const float hfCutoff = std::min(2800.0f, static_cast<float>(sampleRate * 0.34));
    const float hw0 = 2.0f * kPi * hfCutoff / static_cast<float>(sampleRate);
    const float hcosW = std::cos(hw0);
    const float hAlpha = std::sin(hw0) / (2.0f * 0.70710678f);
    const float ha0 = 1.0f + hAlpha;
    const float hb0 = ((1.0f + hcosW) * 0.5f) / ha0;
    const float hb1 = -(1.0f + hcosW) / ha0;
    const float hb2 = hb0;
    const float ha1 = (-2.0f * hcosW) / ha0;
    const float ha2 = (1.0f - hAlpha) / ha0;

    std::vector<float> hf(static_cast<size_t>(numSamples));
    float hx1 = 0.0f, hx2 = 0.0f, hy1 = 0.0f, hy2 = 0.0f;
    for (int64_t i = 0; i < numSamples; ++i) {
        const float x0 = hp[static_cast<size_t>(i)];
        const float y0 = hb0 * x0 + hb1 * hx1 + hb2 * hx2 - ha1 * hy1 - ha2 * hy2;
        hx2 = hx1; hx1 = x0;
        hy2 = hy1; hy1 = y0;
        hf[static_cast<size_t>(i)] = y0;
    }

    const int hop = std::max(64, static_cast<int>(sampleRate * 0.005)); // 5ms hop for crisp Melodyne micro-detail
    const int win = std::min(2400, std::max(1024, static_cast<int>(sampleRate * 0.040))); // 40ms covers >=2 periods down to 100Hz
    const int minLag = std::max(2, static_cast<int>(sampleRate / 1050.0));
    const int maxLag = std::min(win / 2 - 1, static_cast<int>(sampleRate / 72.0));
    const int corrWin = win / 2;
    const int stride = (sampleRate > 64000.0) ? 4 : (sampleRate > 32000.0) ? 2 : 1;

    static constexpr int kMaxCand = 4;
    struct PitchCand {
        float midi = 0.0f;
        float clarity = 0.0f; // 1 - cmndfVal in [0..1]
    };
    struct Frame {
        int64_t pos = 0;
        float midi = 0.0f;
        float clarity = 0.0f;
        float maxClarity = 0.0f; // deepest raw YIN clarity before Viterbi (for breath/sibilant classification)
        float rms = 0.0f;        // broadband HP-filtered RMS (for natural blob envelope)
        float lpRms = 0.0f;      // band-limited vocal RMS (for quiet SNR gating)
        float hfRms = 0.0f;      // >=2.8kHz RMS (for sibilant/breath detection)
        float zcr = 0.0f;
        int candCount = 0;
        PitchCand cands[kMaxCand];
    };

    std::vector<Frame> frames;
    frames.reserve(static_cast<size_t>(numSamples / hop + 1));
    std::vector<float> activeRms;
    activeRms.reserve(static_cast<size_t>(numSamples / hop + 1));
    float maxRms = 0.0f;

    for (int64_t pos = 0; pos + win < numSamples; pos += hop) {
        double sumSqHp = 0.0;
        double sumSqLp = 0.0;
        double sumSqHf = 0.0;
        int zc = 0;
        float prev = hp[static_cast<size_t>(pos)];
        for (int i = 0; i < win; ++i) {
            const float sh = hp[static_cast<size_t>(pos + i)];
            const float sl = clean[static_cast<size_t>(pos + i)];
            const float sf = hf[static_cast<size_t>(pos + i)];
            sumSqHp += static_cast<double>(sh) * static_cast<double>(sh);
            sumSqLp += static_cast<double>(sl) * static_cast<double>(sl);
            sumSqHf += static_cast<double>(sf) * static_cast<double>(sf);
            if ((sh >= 0.0f && prev < 0.0f) || (sh < 0.0f && prev >= 0.0f)) zc++;
            prev = sh;
        }
        const float rms = static_cast<float>(std::sqrt(sumSqHp / static_cast<double>(win)));
        const float lpRms = static_cast<float>(std::sqrt(sumSqLp / static_cast<double>(win)));
        const float hfRms = static_cast<float>(std::sqrt(sumSqHf / static_cast<double>(win)));
        if (rms > maxRms) maxRms = rms;
        if (lpRms > 0.00003f) activeRms.push_back(lpRms);
        Frame f;
        f.pos = pos;
        f.rms = rms;
        f.lpRms = lpRms;
        f.hfRms = hfRms;
        f.zcr = static_cast<float>(zc) / static_cast<float>(win);
        frames.push_back(f);
    }

    if (frames.empty()) return blobs;

    // 2. Sensitive adaptive vocal floor (down to ~ -86 dBFS) using band-limited vocal energy
    constexpr float kAbsMinRms = 0.00005f;
    float rmsThreshold = std::max(kAbsMinRms, maxRms * 0.0018f);
    if (activeRms.size() >= 12) {
        const size_t pIdx = activeRms.size() * 10 / 100;
        std::nth_element(activeRms.begin(), activeRms.begin() + static_cast<std::ptrdiff_t>(pIdx), activeRms.end());
        const float floorEst = activeRms[pIdx];
        rmsThreshold = std::clamp(floorEst * 0.25f, kAbsMinRms, std::max(kAbsMinRms, maxRms * 0.0055f));
    }
    const float hissGuardRms = std::max(0.003f, maxRms * 0.025f);
    const float startRms = rmsThreshold * 0.72f;
    const float sustainRms = rmsThreshold * 0.42f;

    // 3. Multi-candidate RMS-normalized YIN (pYIN-style: keeps up to 4 distinct harmonic dips per frame!)
    std::vector<float> cmndf(static_cast<size_t>(maxLag + 2), 1.0f);
    std::vector<float> winBuf(static_cast<size_t>(win), 0.0f);
    std::vector<float> regSamples;
    regSamples.reserve(frames.size());

    for (auto& f : frames) {
        const float gateRms = std::max(f.lpRms, f.rms * 0.65f);
        if (gateRms < sustainRms) continue;
        // Skip pure unvoiced hiss/sibilance/consonants on low-energy frames
        if (f.rms < hissGuardRms && f.zcr >= 0.23f) continue;
        if (f.lpRms < 0.00003f) continue;

        const float invRms = 1.0f / std::max(f.lpRms, 1e-7f);
        const float* src = clean.data() + f.pos;
        for (int i = 0; i < win; ++i) winBuf[static_cast<size_t>(i)] = src[i] * invRms;

        cmndf[0] = 1.0f;
        float runningSum = 0.0f;
        for (int tau = 1; tau <= maxLag; ++tau) {
            float sum = 0.0f;
            for (int i = 0; i < corrWin; i += stride) {
                const float d = winBuf[static_cast<size_t>(i)] - winBuf[static_cast<size_t>(i + tau)];
                sum += d * d;
            }
            runningSum += sum;
            cmndf[static_cast<size_t>(tau)] = runningSum > 1e-12f
                ? (sum * static_cast<float>(tau)) / runningSum
                : 1.0f;
        }

        const float maxDip = (f.rms < hissGuardRms) ? 0.36f : 0.40f;
        struct RawMin { float midi; float val; };
        RawMin mins[24];
        int minCount = 0;
        for (int tau = minLag + 1; tau < maxLag; ++tau) {
            const float v = cmndf[static_cast<size_t>(tau)];
            if (v < maxDip && v <= cmndf[static_cast<size_t>(tau - 1)] && v <= cmndf[static_cast<size_t>(tau + 1)]) {
                float refined = static_cast<float>(tau);
                const float s0 = cmndf[static_cast<size_t>(tau - 1)];
                const float s1 = v;
                const float s2 = cmndf[static_cast<size_t>(tau + 1)];
                const float denom = 2.0f * (2.0f * s1 - s2 - s0);
                if (std::abs(denom) > 1e-6f) refined += std::clamp((s2 - s0) / denom, -0.5f, 0.5f);
                if (refined > 0.0f) {
                    const float hz = static_cast<float>(sampleRate) / refined;
                    if (hz >= 72.0f && hz <= 1050.0f) {
                        const float m = freqToMidi(hz);
                        if (m >= 36.0f && m <= 88.0f) {
                            if (minCount < 24) mins[minCount++] = { m, v };
                            else if (v < mins[minCount - 1].val) mins[minCount - 1] = { m, v };
                        }
                    }
                }
            }
        }
        if (minCount == 0) continue;

        // Sort local minima by deepest valley (lowest cmndf value first)
        std::sort(mins, mins + minCount, [](const RawMin& a, const RawMin& b) { return a.val < b.val; });

        // Deduplicate candidates within ±0.45 semitone so all 4 slots hold distinct octaves/harmonics
        for (int k = 0; k < minCount && f.candCount < kMaxCand; ++k) {
            bool dup = false;
            for (int e = 0; e < f.candCount; ++e) {
                if (std::abs(f.cands[e].midi - mins[k].midi) < 0.45f) { dup = true; break; }
            }
            if (!dup) {
                f.cands[f.candCount].midi = mins[k].midi;
                f.cands[f.candCount].clarity = std::clamp(1.0f - mins[k].val, 0.0f, 1.0f);
                f.candCount++;
            }
        }
        if (f.candCount > 0) {
            f.maxClarity = f.cands[0].clarity;
            if (f.cands[0].clarity >= 0.84f && f.rms >= maxRms * 0.04f) {
                regSamples.push_back(f.cands[0].midi);
            }
        }
    }

    // Estimate the singer's natural vocal register to penalize +12st / -12st octave illusions
    const bool hasRegister = regSamples.size() >= 16;
    const float regMidi = hasRegister ? calcMedianInPlace(regSamples) : 56.0f;

    // 4. Viterbi DP over each active island to pick the globally smooth, octave-consistent fundamental!
    constexpr int kStates = kMaxCand + 1; // 0..kMaxCand-1 pitched, kMaxCand = unvoiced
    constexpr int kUnvoiced = kMaxCand;
    const size_t nFrames = frames.size();
    std::vector<float> dpPrev(kStates, 0.0f), dpCurr(kStates, 0.0f);
    std::vector<int> backPtr(nFrames * kStates, kUnvoiced);

    for (size_t i = 0; i < nFrames; ++i) {
        const auto& f = frames[i];
        const bool isQuiet = f.rms < hissGuardRms;
        const float unvoicedScore = isQuiet ? 1.30f : 1.12f;

        if (i == 0 || (f.candCount == 0 && frames[i - 1].candCount == 0)) {
            for (int s = 0; s < kStates; ++s) {
                if (s < f.candCount) {
                    const float regDist = hasRegister ? std::abs(f.cands[s].midi - regMidi) : 0.0f;
                    const float regPen = (regDist > 7.5f) ? (regDist - 7.5f) * 0.09f : 0.0f;
                    dpCurr[static_cast<size_t>(s)] = f.cands[s].clarity * 2.25f - regPen;
                } else {
                    dpCurr[static_cast<size_t>(s)] = (s == kUnvoiced) ? unvoicedScore : -1e9f;
                }
                backPtr[i * kStates + static_cast<size_t>(s)] = kUnvoiced;
            }
            dpPrev = dpCurr;
            continue;
        }

        const auto& pf = frames[i - 1];
        for (int s = 0; s < kStates; ++s) {
            float emit = -1e9f;
            if (s < f.candCount) {
                // Stronger penalty on jumping ~+12st above / -12st below the natural singing register
                float regPen = 0.0f;
                if (hasRegister && f.cands[s].midi - regMidi > 7.5f) regPen = (f.cands[s].midi - regMidi - 7.5f) * 0.10f;
                else if (hasRegister && regMidi - f.cands[s].midi > 9.0f) regPen = (regMidi - f.cands[s].midi - 9.0f) * 0.07f;
                // Prefer true lower fundamental when ~12st/19st below top harmonic dip and closer to register
                float lowBias = 0.0f;
                if (s > 0) {
                    const float drop = f.cands[0].midi - f.cands[s].midi;
                    const bool isSubHarm = (std::abs(drop - 12.0f) < 1.3f) || (std::abs(drop - 19.0f) < 1.4f);
                    const bool closerToReg = !hasRegister || (std::abs(f.cands[s].midi - regMidi) <= std::abs(f.cands[0].midi - regMidi) + 1.5f);
                    if (isSubHarm && closerToReg && f.cands[s].clarity >= f.cands[0].clarity - 0.18f) {
                        lowBias = 0.34f;
                    }
                }
                emit = f.cands[s].clarity * 2.25f + lowBias - regPen;
            } else if (s == kUnvoiced) {
                emit = unvoicedScore;
            } else {
                dpCurr[static_cast<size_t>(s)] = -1e9f;
                backPtr[i * kStates + static_cast<size_t>(s)] = kUnvoiced;
                continue;
            }

            float bestPrevScore = -1e18f;
            int bestPrevState = kUnvoiced;
            for (int p = 0; p < kStates; ++p) {
                if (p < kUnvoiced && p >= pf.candCount) continue;
                float trans = 0.0f;
                if (p < kUnvoiced && s < kUnvoiced) {
                    const float d = std::abs(f.cands[s].midi - pf.cands[p].midi);
                    if (d <= 0.65f) trans = 0.0f;
                    else if (d <= 2.0f) trans = 0.08f * (d - 0.65f);
                    else if (d <= 7.5f) trans = 0.11f + 0.14f * (d - 2.0f);
                    else trans = 1.15f + 0.22f * (d - 7.5f); // strongly resists ±12st harmonic flips
                } else if (p != s) {
                    trans = 0.28f; // hysteresis against rapid voiced/unvoiced chatter
                }
                const float candScore = dpPrev[static_cast<size_t>(p)] - trans + emit;
                if (candScore > bestPrevScore) {
                    bestPrevScore = candScore;
                    bestPrevState = p;
                }
            }
            dpCurr[static_cast<size_t>(s)] = bestPrevScore;
            backPtr[i * kStates + static_cast<size_t>(s)] = bestPrevState;
        }
        dpPrev = dpCurr;
    }

    // Backtrack optimal state path
    int bestEndState = kUnvoiced;
    float bestEndScore = -1e18f;
    for (int s = 0; s < kStates; ++s) {
        if (dpPrev[static_cast<size_t>(s)] > bestEndScore) {
            bestEndScore = dpPrev[static_cast<size_t>(s)];
            bestEndState = s;
        }
    }
    int curState = bestEndState;
    for (size_t i = nFrames; i-- > 0;) {
        if (curState >= 0 && curState < frames[i].candCount) {
            frames[i].midi = frames[i].cands[curState].midi;
            frames[i].clarity = frames[i].cands[curState].clarity;
        } else {
            frames[i].midi = 0.0f;
            frames[i].clarity = 0.0f;
        }
        curState = backPtr[i * kStates + static_cast<size_t>(std::clamp(curState, 0, kStates - 1))];
    }

    // 5. Pass 1: Wide ±4 octave-fold (12st/24st) + isolated jump repair
    std::vector<float> smoothMidi(nFrames, 0.0f);
    std::vector<float> nb;
    nb.reserve(13);
    for (size_t i = 0; i < nFrames; ++i) smoothMidi[i] = frames[i].midi;
    for (size_t i = 0; i < nFrames; ++i) {
        if (frames[i].midi <= 0.0f) continue;
        nb.clear();
        const int lo = std::max(0, static_cast<int>(i) - 6);
        const int hi = std::min(static_cast<int>(nFrames) - 1, static_cast<int>(i) + 6);
        for (int k = lo; k <= hi; ++k) {
            if (k == static_cast<int>(i)) continue;
            if (frames[static_cast<size_t>(k)].midi > 0.0f) nb.push_back(frames[static_cast<size_t>(k)].midi);
        }
        if (nb.size() >= 3) {
            const float med = calcMedianInPlace(nb);
            const float diff = frames[i].midi - med;
            if (diff > 20.5f && std::abs(diff - 24.0f) < 3.0f) smoothMidi[i] = frames[i].midi - 24.0f;
            else if (diff < -20.5f && std::abs(diff + 24.0f) < 3.0f) smoothMidi[i] = frames[i].midi + 24.0f;
            else if (diff > 8.5f && std::abs(diff - 12.0f) < 2.6f) smoothMidi[i] = frames[i].midi - 12.0f;
            else if (diff < -8.5f && std::abs(diff + 12.0f) < 2.6f) smoothMidi[i] = frames[i].midi + 12.0f;
            else if (std::abs(diff) > 4.5f) smoothMidi[i] = med;
        }
    }
    for (size_t i = 0; i < nFrames; ++i) frames[i].midi = smoothMidi[i];

    // 6. Pass 2: 5-tap outlier spike killer (removes sharp 1-2 frame spikes while keeping vibrato/scoops intact!)
    for (size_t i = 0; i < nFrames; ++i) {
        if (frames[i].midi <= 0.0f) continue;
        nb.clear();
        const int lo = std::max(0, static_cast<int>(i) - 2);
        const int hi = std::min(static_cast<int>(nFrames) - 1, static_cast<int>(i) + 2);
        for (int k = lo; k <= hi; ++k) {
            if (frames[static_cast<size_t>(k)].midi > 0.0f) nb.push_back(frames[static_cast<size_t>(k)].midi);
        }
        if (nb.size() >= 3) {
            const float med = calcMedianInPlace(nb);
            if (std::abs(frames[i].midi - med) > 1.6f) smoothMidi[i] = med;
        }
    }
    for (size_t i = 0; i < nFrames; ++i) frames[i].midi = smoothMidi[i];

    struct BlobMeta {
        float peakRms = 0.0f;
        float avgClarity = 0.0f;
    };
    std::vector<BlobMeta> metas;
    std::vector<Frame> current;
    int gapCount = 0;

    auto commit = [&]() {
        float segPeakRms = 0.0f;
        float claritySum = 0.0f;
        for (const auto& f : current) {
            segPeakRms = std::max(segPeakRms, f.rms);
            claritySum += f.clarity;
        }
        const float avgClarity = current.empty() ? 0.0f : (claritySum / static_cast<float>(current.size()));
        const size_t minSegFrames = (segPeakRms < maxRms * 0.015f) ? 7 : 5;
        if (current.size() >= minSegFrames && !(segPeakRms < maxRms * 0.03f && avgClarity < 0.60f)) {
            // Compute body median first so we can trim wild 1-3 frame edge spikes cleanly
            const size_t tStart = std::min(current.size() - 1, static_cast<size_t>(current.size() * 0.16f));
            const size_t tEnd = std::max(tStart + 1, static_cast<size_t>(current.size() * 0.86f));
            std::vector<float> stableMidis;
            stableMidis.reserve(tEnd - tStart);
            for (size_t i = tStart; i < tEnd; ++i) stableMidis.push_back(current[i].midi);
            const float bodyMed = calcMedianInPlace(stableMidis);

            size_t loIdx = 0;
            size_t hiIdx = current.size();
            int trim = 0;
            while (trim < 4 && hiIdx - loIdx > minSegFrames && std::abs(current[loIdx].midi - bodyMed) > 1.9f) {
                ++loIdx; ++trim;
            }
            trim = 0;
            while (trim < 4 && hiIdx - loIdx > minSegFrames && std::abs(current[hiIdx - 1].midi - bodyMed) > 1.9f) {
                --hiIdx; ++trim;
            }

            const size_t segLen = hiIdx - loIdx;
            if (segLen >= minSegFrames) {
                stableMidis.clear();
                const size_t s0 = loIdx + std::min(segLen - 1, static_cast<size_t>(segLen * 0.14f));
                const size_t s1 = loIdx + std::max(static_cast<size_t>(segLen * 0.14f) + 1, static_cast<size_t>(segLen * 0.88f));
                for (size_t i = s0; i < std::min(hiIdx, s1); ++i) stableMidis.push_back(current[i].midi);
                const float maxSegRms = std::max(0.00008f, segPeakRms);

                NoteBlob b;
                b.startSample = std::max<int64_t>(0, current[loIdx].pos);
                b.endSample = std::min<int64_t>(numSamples, current[hiIdx - 1].pos + win / 2);
                b.origStartSample = b.startSample;
                b.origEndSample = b.endSample;
                b.origMidi = calcMedianInPlace(stableMidis);
                b.targetMidi = b.origMidi;
                b.transitionSmoothPct = 0.0f;
                b.isSibilant = false;

                // High-resolution unclipped pitch contour (up to 240 pts/note, soft-capped ±4.8st)
                const size_t numPts = std::clamp<size_t>(segLen, 16, 240);
                const float durSec = static_cast<float>(std::max<int64_t>(1, b.endSample - b.startSample)) / static_cast<float>(sampleRate);
                const float dtSec = durSec / static_cast<float>(std::max<size_t>(1, numPts - 1));
                std::vector<float> rawContour(numPts, 0.0f);
                for (size_t i = 0; i < numPts; ++i) {
                    const size_t idx = loIdx + (i * (segLen - 1)) / std::max<size_t>(1, numPts - 1);
                    rawContour[i] = std::clamp(current[idx].midi - b.origMidi, -5.0f, 5.0f);
                }

                // 1) 7-tap median outlier killer (removes consonant pops & 1-3 frame glitches)
                std::vector<float> medContour(numPts, 0.0f);
                std::vector<float> win7;
                win7.reserve(7);
                for (size_t i = 0; i < numPts; ++i) {
                    win7.clear();
                    const int k0 = std::max(0, static_cast<int>(i) - 3);
                    const int k1 = std::min(static_cast<int>(numPts) - 1, static_cast<int>(i) + 3);
                    for (int k = k0; k <= k1; ++k) win7.push_back(rawContour[static_cast<size_t>(k)]);
                    const float m7 = calcMedianInPlace(win7);
                    medContour[i] = (std::abs(rawContour[i] - m7) > 0.95f) ? m7 : rawContour[i];
                }

                // 2) Edge spike suppression (prevents sharp plosive flicks right at note start/end)
                const size_t edgeN = std::clamp<size_t>(numPts / 6, 2, 7);
                const float leftRef = medContour[std::min(numPts - 1, edgeN)];
                const float rightRef = medContour[numPts > edgeN ? numPts - 1 - edgeN : 0];
                for (size_t i = 0; i < edgeN; ++i) {
                    const float diff = medContour[i] - leftRef;
                    if (std::abs(diff) > 1.6f) medContour[i] = leftRef + std::clamp(diff, -1.6f, 1.6f) * 0.65f;
                }
                for (size_t i = 0; i < edgeN; ++i) {
                    const size_t ri = numPts - 1 - i;
                    const float diff = medContour[ri] - rightRef;
                    if (std::abs(diff) > 1.6f) medContour[ri] = rightRef + std::clamp(diff, -1.6f, 1.6f) * 0.65f;
                }

                // 3) Time-calibrated Melodyne-style zero-phase Gaussian smoothing (sigma ~18ms):
                //    erases harsh high-frequency chatter while keeping natural vibrato (4.5-7Hz) & scoops silky!
                constexpr float kTargetSigmaSec = 0.018f;
                const float sigmaPts = kTargetSigmaSec / std::max(0.002f, dtSec);
                const int passes = std::clamp(static_cast<int>(std::round((sigmaPts * sigmaPts) / 0.44f)), 4, 22);
                std::vector<float> bufA = medContour;
                std::vector<float> bufB(numPts, 0.0f);
                for (int pass = 0; pass < passes; ++pass) {
                    for (size_t i = 0; i < numPts; ++i) {
                        const float p0 = bufA[i > 0 ? i - 1 : i];
                        const float p1 = bufA[i];
                        const float p2 = bufA[i + 1 < numPts ? i + 1 : i];
                        bufB[i] = 0.22f * p0 + 0.56f * p1 + 0.22f * p2;
                    }
                    bufA.swap(bufB);
                }

                // Soft-ceiling compression above ±3.2st (keeps natural scoops, kills brick-wall spikes)
                b.contour.resize(numPts, 0.0f);
                for (size_t i = 0; i < numPts; ++i) {
                    float v = bufA[i];
                    if (std::abs(v) > 3.2f) {
                        const float sgn = v >= 0.0f ? 1.0f : -1.0f;
                        v = sgn * (3.2f + 1.6f * std::tanh((std::abs(v) - 3.2f) / 1.6f));
                    }
                    b.contour[i] = std::clamp(v, -4.8f, 4.8f);
                }

                // Independent smooth amplitude envelope for clean organic Melodyne blob shape
                const size_t envPts = std::clamp<size_t>(segLen, 16, 72);
                std::vector<float> rawEnv(envPts, 0.5f);
                for (size_t i = 0; i < envPts; ++i) {
                    const size_t idx = loIdx + (i * (segLen - 1)) / std::max<size_t>(1, envPts - 1);
                    rawEnv[i] = std::clamp(current[idx].rms / maxSegRms, 0.14f, 1.0f);
                }
                b.envPeaks.resize(envPts, 0.5f);
                for (size_t i = 0; i < envPts; ++i) {
                    const float e0 = rawEnv[i > 0 ? i - 1 : i];
                    const float e1 = rawEnv[i];
                    const float e2 = rawEnv[i + 1 < envPts ? i + 1 : i];
                    b.envPeaks[i] = 0.22f * e0 + 0.56f * e1 + 0.22f * e2;
                }

                blobs.push_back(std::move(b));
                metas.push_back({ segPeakRms, avgClarity });
            }
        }
        current.clear();
        gapCount = 0;
    };

    std::vector<float> tail;
    tail.reserve(16);
    int jumpConfirm = 0;
    for (const auto& f : frames) {
        const float activeFloor = current.empty() ? startRms : sustainRms;
        const float gateRms = std::max(f.lpRms, f.rms * 0.65f);
        if (f.midi > 0.0f && gateRms >= activeFloor) {
            if (current.empty()) {
                current.push_back(f);
                gapCount = 0;
                jumpConfirm = 0;
            } else {
                tail.clear();
                const size_t tailCount = std::min<size_t>(14, current.size());
                for (size_t k = current.size() - tailCount; k < current.size(); ++k) tail.push_back(current[k].midi);
                const float recentMed = calcMedianInPlace(tail);
                if (std::abs(f.midi - recentMed) > 0.92f && current.size() >= 12) {
                    if (++jumpConfirm >= 4) {
                        // Pop the pending transition jump frames off the old note so it never develops a wild hook!
                        std::vector<Frame> carry;
                        const size_t popCount = std::min<size_t>(3, current.size());
                        for (size_t p = 0; p < popCount; ++p) {
                            if (std::abs(current.back().midi - recentMed) > 0.85f) {
                                carry.push_back(current.back());
                                current.pop_back();
                            } else {
                                break;
                            }
                        }
                        std::reverse(carry.begin(), carry.end());
                        commit();
                        current = std::move(carry);
                        current.push_back(f);
                        jumpConfirm = 0;
                    } else {
                        current.push_back(f);
                    }
                } else {
                    jumpConfirm = 0;
                    current.push_back(f);
                    gapCount = 0;
                }
            }
        } else if (!current.empty()) {
            if (++gapCount > 18) { jumpConfirm = 0; commit(); }
        }
    }
    commit();

    // 7. Post-segmentation octave-stub & ghost-artifact repair
    std::vector<NoteBlob> cleaned;
    cleaned.reserve(blobs.size());
    for (size_t i = 0; i < blobs.size(); ++i) {
        auto b = std::move(blobs[i]);
        const double durSec = static_cast<double>(b.endSample - b.startSample) / sampleRate;
        const bool hasPrev = !cleaned.empty() && static_cast<double>(b.startSample - cleaned.back().endSample) / sampleRate < 0.16;
        const bool hasNext = (i + 1 < blobs.size()) && static_cast<double>(blobs[i + 1].startSample - b.endSample) / sampleRate < 0.16;

        // Drop tiny isolated low-energy/low-clarity vocal fry or harmonic blips
        if (durSec < 0.095 && !hasPrev && !hasNext && (metas[i].avgClarity < 0.80f || metas[i].peakRms < maxRms * 0.08f)) {
            continue;
        }

        if (durSec < 0.18 && (hasPrev || hasNext)) {
            const float refMidi = (hasPrev && hasNext)
                ? 0.5f * (cleaned.back().origMidi + blobs[i + 1].origMidi)
                : (hasPrev ? cleaned.back().origMidi : blobs[i + 1].origMidi);
            const float diff = b.origMidi - refMidi;
            const double prevDur = hasPrev ? static_cast<double>(cleaned.back().endSample - cleaned.back().startSample) / sampleRate : 0.0;
            const double nextDur = hasNext ? static_cast<double>(blobs[i + 1].endSample - blobs[i + 1].startSample) / sampleRate : 0.0;
            const float neighborRms = std::max(
                hasPrev ? metas[i > 0 ? i - 1 : 0].peakRms : 0.0f,
                hasNext ? metas[i + 1].peakRms : 0.0f
            );
            if (diff > 9.0f && std::abs(diff - 12.0f) < 3.0f) {
                b.origMidi -= 12.0f;
                b.targetMidi -= 12.0f;
            } else if (diff < -9.0f && std::abs(diff + 12.0f) < 3.0f) {
                b.origMidi += 12.0f;
                b.targetMidi += 12.0f;
            } else if (durSec < 0.095 && std::abs(diff) > 5.0f && (prevDur >= 0.20 || nextDur >= 0.20)
                       && (metas[i].avgClarity < 0.84f || metas[i].peakRms < neighborRms * 0.45f)) {
                continue; // drop short consonant/fry stub attached to a sustained note
            } else if (durSec < 0.095 && hasPrev && hasNext && std::abs(diff) > 4.0f
                       && std::abs(cleaned.back().origMidi - blobs[i + 1].origMidi) > 4.0f
                       && (metas[i].avgClarity < 0.88f || metas[i].peakRms < neighborRms * 0.65f)) {
                continue; // drop tiny mid-leap harmonic transition blip (e.g. bar 63.4)
            } else if (durSec < 0.085 && std::abs(diff) > 7.0f && metas[i].avgClarity < 0.82f) {
                continue;
            }
        }
        cleaned.push_back(std::move(b));
    }

    blobs = std::move(cleaned);
    std::sort(blobs.begin(), blobs.end(), [](const NoteBlob& a, const NoteBlob& b) {
        return a.startSample < b.startSample;
    });

    // 8. Melodyne 5 Sibilant & Breath Detection:
    //    - Classify every 5ms frame using >=2.8kHz HF/LF energy ratio, ZCR, and YIN clarity
    //    - Attach contiguous leading (s/x/ch/t/h) & trailing sibilant wings right onto voiced note blobs
    //    - Keep standalone breaths/hiss islands as hatched unvoiced blobs (isSibilant = true)
    if (!frames.empty() && maxRms > 0.0001f) {
        const float sibFloorRms = std::max(0.00022f, maxRms * 0.0085f);
        const float breathFloorRms = std::max(0.00018f, maxRms * 0.0060f);

        std::vector<uint8_t> sibRaw(nFrames, 0);
        std::vector<uint8_t> voicedMask(nFrames, 0);
        for (const auto& b : blobs) {
            const size_t f0 = std::min(nFrames - 1, static_cast<size_t>(std::max<int64_t>(0, b.startSample) / hop));
            const size_t f1 = std::min(nFrames, static_cast<size_t>(std::max<int64_t>(0, b.endSample) / hop) + 1);
            for (size_t k = f0; k < f1; ++k) voicedMask[k] = 1;
        }

        for (size_t k = 0; k < nFrames; ++k) {
            if (voicedMask[k]) continue;
            const auto& f = frames[k];
            const float hfToLp = f.hfRms / std::max(f.lpRms, 1e-6f);
            const bool strongSib = (f.rms >= sibFloorRms)
                && (hfToLp >= 0.68f || f.zcr >= 0.17f)
                && (f.maxClarity < 0.72f);
            const bool softBreath = (f.rms >= breathFloorRms)
                && (f.hfRms >= f.rms * 0.22f)
                && (f.zcr >= 0.11f)
                && (f.maxClarity < 0.45f);
            if (strongSib || softBreath) sibRaw[k] = 1;
        }

        // Morphological close (fill 1-2 frame gaps) + open (drop 1-frame flickers)
        std::vector<uint8_t> sibFlag = sibRaw;
        for (size_t k = 1; k + 1 < nFrames; ++k) {
            if (!sibRaw[k] && !voicedMask[k] && sibRaw[k - 1] && sibRaw[k + 1]) sibFlag[k] = 1;
        }
        for (size_t k = 1; k + 1 < nFrames; ++k) {
            if (sibFlag[k] && !sibFlag[k - 1] && !sibFlag[k + 1]) sibFlag[k] = 0;
        }

        // Mark internal sibilant mask per voiced note + claim contiguous leading/trailing sibilant wings
        std::vector<uint8_t> claimed(nFrames, 0);
        for (size_t k = 0; k < nFrames; ++k) {
            if (voicedMask[k]) claimed[k] = 1;
        }

        struct Wing { size_t fStart = 0, fEnd = 0, vStart = 0, vEnd = 0; };
        std::vector<Wing> wings(blobs.size());
        for (size_t i = 0; i < blobs.size(); ++i) {
            const size_t v0 = std::min(nFrames - 1, static_cast<size_t>(std::max<int64_t>(0, blobs[i].startSample) / hop));
            const size_t v1 = std::min(nFrames, std::max(v0 + 1, static_cast<size_t>(std::max<int64_t>(0, blobs[i].endSample) / hop)));
            wings[i] = { v0, v1, v0, v1 };
        }

        // Walk outward left (<= 180ms) and right (<= 220ms), splitting shared gaps at midpoint
        for (size_t i = 0; i < blobs.size(); ++i) {
            const size_t leftLimit = (i > 0) ? (wings[i - 1].vEnd + wings[i].vStart) / 2 : 0;
            const size_t rightLimit = (i + 1 < blobs.size()) ? (wings[i].vEnd + wings[i + 1].vStart) / 2 : nFrames;

            size_t e0 = wings[i].vStart;
            int miss = 0;
            int step = 0;
            while (e0 > leftLimit && step < 36) {
                const size_t cand = e0 - 1;
                if (voicedMask[cand]) break;
                if (sibFlag[cand]) { e0 = cand; miss = 0; }
                else if (++miss > 2) break;
                ++step;
            }
            size_t e1 = wings[i].vEnd;
            miss = 0;
            step = 0;
            while (e1 < rightLimit && step < 44) {
                if (voicedMask[e1]) break;
                if (sibFlag[e1]) { ++e1; miss = 0; }
                else if (++miss > 2) break;
                ++step;
            }
            wings[i].fStart = e0;
            wings[i].fEnd = e1;
        }

        // Rebuild envPeaks, contour (holding edge pitch inside sibilant wings), and sibilantMask
        for (size_t i = 0; i < blobs.size(); ++i) {
            auto& b = blobs[i];
            const auto& wg = wings[i];
            const bool hasLead = (wg.vStart > wg.fStart + 1);
            const bool hasTrail = (wg.fEnd > wg.vEnd + 1);
            const size_t totalFrames = std::max<size_t>(1, wg.fEnd - wg.fStart);
            const size_t maskLen = std::clamp<size_t>(totalFrames, 16, 72);
            b.sibilantMask.assign(maskLen, 0.0f);

            // Detect internal unvoiced sibilant/breath frames swallowed at the edges of voiced notes
            // (matches Melodyne 5's leading 's/x/ch/h' purple-striped consonant attached right onto a sung vowel!)
            const auto isEdgeSibFrame = [&](size_t fk) noexcept -> bool {
                const auto& f = frames[fk];
                const float hfToLp = f.hfRms / std::max(f.lpRms, 1e-6f);
                const bool hiss = (f.rms >= sibFloorRms) && (hfToLp >= 0.62f || f.zcr >= 0.16f) && (f.maxClarity < 0.72f);
                const bool hfDom = (f.rms >= breathFloorRms) && (f.hfRms >= f.rms * 0.48f) && (f.maxClarity < 0.68f);
                return hiss || hfDom;
            };
            const size_t vLenFrames = wg.vEnd > wg.vStart ? (wg.vEnd - wg.vStart) : 0;
            const size_t maxEdgeScan = std::min<size_t>(28, (vLenFrames * 2) / 5);
            size_t intLeadEnd = wg.vStart;
            int intMiss = 0;
            for (size_t s = 0; s < maxEdgeScan; ++s) {
                const size_t fk = wg.vStart + s;
                if (fk >= nFrames) break;
                if (isEdgeSibFrame(fk)) { intLeadEnd = fk + 1; intMiss = 0; }
                else if (++intMiss > 1) break;
            }
            size_t intTrailStart = wg.vEnd;
            intMiss = 0;
            for (size_t s = 0; s < maxEdgeScan; ++s) {
                if (wg.vEnd <= s) break;
                const size_t fk = wg.vEnd - 1 - s;
                if (fk <= intLeadEnd) break;
                if (isEdgeSibFrame(fk)) { intTrailStart = fk; intMiss = 0; }
                else if (++intMiss > 1) break;
            }
            const bool hasIntLead = (intLeadEnd > wg.vStart + 1);
            const bool hasIntTrail = (intTrailStart + 1 < wg.vEnd);

            if (!hasLead && !hasTrail) {
                if (hasIntLead || hasIntTrail) {
                    const int64_t bSpan = std::max<int64_t>(1, b.endSample - b.startSample);
                    for (size_t m = 0; m < maskLen; ++m) {
                        const float u = maskLen > 1 ? static_cast<float>(m) / static_cast<float>(maskLen - 1) : 0.0f;
                        const int64_t samp = b.startSample + static_cast<int64_t>(u * static_cast<float>(bSpan));
                        const size_t fk = std::min(nFrames - 1, static_cast<size_t>(std::max<int64_t>(0, samp) / hop));
                        if ((hasIntLead && fk < intLeadEnd) || (hasIntTrail && fk >= intTrailStart)) {
                            b.sibilantMask[m] = 1.0f;
                        }
                    }
                }
                continue;
            }

            // Mark attached frames claimed
            for (size_t k = wg.fStart; k < wg.fEnd; ++k) claimed[k] = 1;

            const int64_t newStart = hasLead ? std::max<int64_t>(0, frames[wg.fStart].pos) : b.startSample;
            const int64_t newEnd = hasTrail ? std::min<int64_t>(numSamples, frames[std::min(nFrames - 1, wg.fEnd - 1)].pos + win / 2) : b.endSample;
            const int64_t vStartSamp = b.startSample;
            const int64_t vEndSamp = b.endSample;
            const int64_t newSpan = std::max<int64_t>(1, newEnd - newStart);
            const int64_t vSpan = std::max<int64_t>(1, vEndSamp - vStartSamp);

            float maxPeakRms = 0.00008f;
            for (size_t k = wg.fStart; k < wg.fEnd; ++k) maxPeakRms = std::max(maxPeakRms, frames[k].rms);

            std::vector<float> rawEnv(maskLen, 0.35f);
            for (size_t m = 0; m < maskLen; ++m) {
                const float u = maskLen > 1 ? static_cast<float>(m) / static_cast<float>(maskLen - 1) : 0.0f;
                const int64_t samp = newStart + static_cast<int64_t>(u * static_cast<float>(newSpan));
                const size_t fk = std::min(nFrames - 1, static_cast<size_t>(std::max<int64_t>(0, samp) / hop));
                rawEnv[m] = std::clamp(frames[fk].rms / maxPeakRms, 0.14f, 1.0f);
                const bool inWing = (samp < vStartSamp) || (samp > vEndSamp);
                const bool inIntEdge = (hasIntLead && fk >= wg.vStart && fk < intLeadEnd)
                    || (hasIntTrail && fk >= intTrailStart && fk < wg.vEnd);
                b.sibilantMask[m] = (inWing || inIntEdge) ? 1.0f : 0.0f;
            }
            b.envPeaks.resize(maskLen, 0.4f);
            for (size_t m = 0; m < maskLen; ++m) {
                const float e0 = rawEnv[m > 0 ? m - 1 : m];
                const float e1 = rawEnv[m];
                const float e2 = rawEnv[m + 1 < maskLen ? m + 1 : m];
                b.envPeaks[m] = 0.22f * e0 + 0.56f * e1 + 0.22f * e2;
            }

            // Remap existing voiced contour so red line stays anchored to exact vowel timestamps
            if (b.contour.size() >= 2) {
                const auto oldCont = b.contour;
                const size_t newContLen = std::clamp<size_t>(totalFrames, 16, 240);
                b.contour.resize(newContLen, 0.0f);
                for (size_t c = 0; c < newContLen; ++c) {
                    const float u = newContLen > 1 ? static_cast<float>(c) / static_cast<float>(newContLen - 1) : 0.0f;
                    const int64_t samp = newStart + static_cast<int64_t>(u * static_cast<float>(newSpan));
                    const float vu = std::clamp(static_cast<float>(samp - vStartSamp) / static_cast<float>(vSpan), 0.0f, 1.0f);
                    const float pos = vu * static_cast<float>(oldCont.size() - 1);
                    const size_t i0 = static_cast<size_t>(pos);
                    const size_t i1 = std::min(oldCont.size() - 1, i0 + 1);
                    const float frac = pos - static_cast<float>(i0);
                    b.contour[c] = oldCont[i0] * (1.0f - frac) + oldCont[i1] * frac;
                }
            }

            b.startSample = newStart;
            b.endSample = newEnd;
            b.origStartSample = newStart;
            b.origEndSample = newEnd;
        }

        // Emit standalone pure breath / sibilant islands (>= 50ms, <= 700ms) like Melodyne 5
        size_t k = 0;
        while (k < nFrames) {
            if (!sibFlag[k] || claimed[k]) { ++k; continue; }
            const size_t s0 = k;
            float islandPeak = 0.0f;
            while (k < nFrames && sibFlag[k] && !claimed[k]) {
                islandPeak = std::max(islandPeak, frames[k].rms);
                ++k;
            }
            const size_t len = k - s0;
            if (len >= 10 && len <= 140 && islandPeak >= breathFloorRms * 1.25f) {
                NoteBlob sb;
                sb.startSample = std::max<int64_t>(0, frames[s0].pos);
                sb.endSample = std::min<int64_t>(numSamples, frames[std::min(nFrames - 1, k - 1)].pos + win / 2);
                sb.origStartSample = sb.startSample;
                sb.origEndSample = sb.endSample;
                sb.isSibilant = true;
                sb.transitionSmoothPct = 0.0f;
                // Place standalone breath/sibilant cleanly near the closest sustained voiced note pitch lane
                float laneMidi = hasRegister ? regMidi : 58.0f;
                int64_t bestDist = static_cast<int64_t>(sampleRate * 30.0);
                for (const auto& vb : blobs) {
                    if (vb.isSibilant) continue;
                    const double vbDur = static_cast<double>(vb.endSample - vb.startSample) / sampleRate;
                    if (vbDur < 0.10) continue;
                    const int64_t d = std::min(std::abs(vb.startSample - sb.endSample), std::abs(sb.startSample - vb.endSample));
                    if (d < bestDist) { bestDist = d; laneMidi = vb.origMidi; }
                }
                if (bestDist == static_cast<int64_t>(sampleRate * 30.0)) {
                    for (const auto& vb : blobs) {
                        if (vb.isSibilant) continue;
                        const int64_t d = std::min(std::abs(vb.startSample - sb.endSample), std::abs(sb.startSample - vb.endSample));
                        if (d < bestDist) { bestDist = d; laneMidi = vb.origMidi; }
                    }
                }
                sb.origMidi = laneMidi;
                sb.targetMidi = laneMidi;
                const size_t eLen = std::clamp<size_t>(len, 16, 48);
                sb.envPeaks.resize(eLen, 0.32f);
                sb.sibilantMask.assign(eLen, 1.0f);
                sb.contour.assign(16, 0.0f);
                // Scale standalone breath height relative to phrase level so quiet hiss tails stay slim like Melodyne 5
                const float normRef = std::max(islandPeak, maxRms * 0.45f);
                for (size_t m = 0; m < eLen; ++m) {
                    const size_t idx = s0 + (m * (len - 1)) / std::max<size_t>(1, eLen - 1);
                    sb.envPeaks[m] = std::clamp(frames[idx].rms / std::max(0.00008f, normRef), 0.16f, 0.80f);
                }
                blobs.push_back(std::move(sb));
            }
        }
    }

    std::sort(blobs.begin(), blobs.end(), [](const NoteBlob& a, const NoteBlob& b) {
        return a.startSample < b.startSample;
    });
    stitchConnectedNotes(blobs, sampleRate, true);
    return blobs;
}

void OfflinePitchEngine::prepare(double sampleRate, int /*maxBlockSize*/) {
    sr = sampleRate > 8000.0 ? sampleRate : 44100.0;
    // Studio-grade 36ms Hann window with 87.5% overlap (hop = grain/8) + continuity-locked ±8.5ms WSOLA search:
    // eliminates comb-filter phase jumps, robotic warble, and modulation distortion on vocals!
    grainSize = static_cast<int>(std::clamp(sr * 0.036, 1024.0, 2048.0));
    grainSize = std::max(1024, (grainSize / 8) * 8);
    hopSize = std::max(128, grainSize / 8);
    const int maxAlignShift = std::min(static_cast<int>(sr * 0.0085), grainSize / 2);
    fixedCenterLag = grainSize + maxAlignShift + 64;
    fixedDryDelay = fixedCenterLag + grainSize / 2;
    ringSize = std::max(32768, fixedDryDelay + grainSize * 4);

    inputRing.assign(static_cast<size_t>(ringSize), 0.0f);
    outputRing.assign(static_cast<size_t>(ringSize), 0.0f);
    normRing.assign(static_cast<size_t>(ringSize), 0.0f);
    grainWindow.resize(static_cast<size_t>(grainSize));
    for (int i = 0; i < grainSize; ++i) {
        grainWindow[static_cast<size_t>(i)] = 0.5f * (1.0f - std::cos(2.0f * kPi * static_cast<float>(i) / static_cast<float>(grainSize - 1)));
    }
    midiHistory.assign(160, 0.0f);
    cmndfBuffer.assign(static_cast<size_t>(std::max(1024, grainSize * 2)), 1.0f);
    reset();
}

void OfflinePitchEngine::reset() {
    std::fill(inputRing.begin(), inputRing.end(), 0.0f);
    std::fill(outputRing.begin(), outputRing.end(), 0.0f);
    std::fill(normRing.begin(), normRing.end(), 0.0f);
    std::fill(midiHistory.begin(), midiHistory.end(), 0.0f);
    writePos = 0;
    hopCounter = 0;
    lastAlignedOff = 0;
    smoothedShiftSemitones = 0.0f;
    smoothedGainLin = 1.0f;
    smoothedWetMix = 0.0f;
    lastFormant = 999.0f;
    lastLpHz = 0.0f;
    lastDetectedMidi = 0.0f;
    lastTargetMidi = 0.0f;
    x1 = x2 = y1 = y2 = 0.0f;
    px1 = px2 = py1 = py2 = 0.0f;
    lx1 = lx2 = ly1 = ly2 = 0.0f;
}

float OfflinePitchEngine::sampleRingCubic(const float* ring, float index) const noexcept {
    // Fast branch-only wrap (avoids expensive std::fmod in WSOLA loop) + IEEE-754 bounds guard
    const float rSize = static_cast<float>(ringSize);
    float wrapped = index;
    while (wrapped < 0.0f) wrapped += rSize;
    while (wrapped >= rSize) wrapped -= rSize;
    int i1 = static_cast<int>(wrapped);
    if (i1 >= ringSize) i1 -= ringSize;
    if (i1 < 0) i1 = 0;
    const float t = std::clamp(wrapped - static_cast<float>(i1), 0.0f, 1.0f);
    const int i0 = (i1 == 0) ? (ringSize - 1) : (i1 - 1);
    const int i2 = (i1 + 1 == ringSize) ? 0 : (i1 + 1);
    const int i3 = (i2 + 1 == ringSize) ? 0 : (i2 + 1);

    const float v0 = ring[static_cast<size_t>(i0)];
    const float v1 = ring[static_cast<size_t>(i1)];
    const float v2 = ring[static_cast<size_t>(i2)];
    const float v3 = ring[static_cast<size_t>(i3)];

    const float c0 = v1;
    const float c1 = 0.5f * (v2 - v0);
    const float c2 = v0 - 2.5f * v1 + 2.0f * v2 - 0.5f * v3;
    const float c3 = 0.5f * (v3 - v0) + 1.5f * (v1 - v2);
    return ((c3 * t + c2) * t + c1) * t + c0;
}

int OfflinePitchEngine::findAlignedGrainOffset(int nominalCenter, int outBase, float pitchRatio, int maxShift, int preferredOff) const noexcept {
    // Continuity-biased phase-locked WSOLA alignment:
    // favors offsets near preferredOff so grains lock tightly to the same pitch period without ±2-period chorus jumps!
    if (maxShift <= 0) return 0;
    const int ovLen = std::min(384, grainSize / 2);
    const int ovStart = std::max(0, (grainSize / 2) - (hopSize / 2) - (ovLen / 2));
    const float halfG = static_cast<float>(grainSize) * 0.5f;
    const float invMaxShift = 1.0f / static_cast<float>(std::max(1, maxShift));

    auto scoreAt = [&](int off, int kStep, float& rawCorr) -> float {
        float dot = 0.0f, eA = 0.0f, eB = 0.0f;
        int validCount = 0;
        const float centerF = static_cast<float>(nominalCenter + off);
        for (int m = 0; m < ovLen; m += kStep) {
            const int k = ovStart + m;
            const int dst = (outBase + k) % ringSize;
            const float nrm = normRing[static_cast<size_t>(dst)];
            if (nrm < 0.25f) continue;
            const float prevSample = outputRing[static_cast<size_t>(dst)] / nrm;
            const float candSample = sampleRingCubic(
                inputRing.data(),
                centerF + (static_cast<float>(k) - halfG) * pitchRatio
            );
            dot += prevSample * candSample;
            eA += prevSample * prevSample;
            eB += candSample * candSample;
            ++validCount;
        }
        if (validCount < 8) { rawCorr = -1.0f; return -1.0f; }
        const float denom = std::sqrt(eA * eB);
        rawCorr = denom > 1.0e-8f ? dot / denom : -1.0f;
        // Gentle continuity penalty prevents random octave/double-period hops during vibrato or quiet tails
        const float distPref = static_cast<float>(std::abs(off - preferredOff)) * invMaxShift;
        const float distZero = static_cast<float>(std::abs(off)) * invMaxShift;
        return rawCorr - 0.08f * distPref - 0.03f * distZero;
    };

    int bestOff = std::clamp(preferredOff, -maxShift, maxShift);
    float bestScore = -2.0f;
    float bestRawCorr = -1.0f;
    for (int off = -maxShift; off <= maxShift; off += 4) {
        float rawC = -1.0f;
        const float sc = scoreAt(off, 4, rawC);
        if (sc > bestScore) {
            bestScore = sc;
            bestRawCorr = rawC;
            bestOff = off;
        }
    }
    if (bestRawCorr < -0.5f) return (preferredOff * 3) / 4; // ring still warming up — glide smoothly

    const int fLo = std::max(-maxShift, bestOff - 4);
    const int fHi = std::min(maxShift, bestOff + 4);
    for (int off = fLo; off <= fHi; ++off) {
        float rawC = -1.0f;
        const float sc = scoreAt(off, 2, rawC);
        if (sc > bestScore) {
            bestScore = sc;
            bestRawCorr = rawC;
            bestOff = off;
        }
    }
    // Smooth hysteresis when correlation dips during consonants/transitions (never hard-snap to 0!)
    return bestRawCorr >= 0.28f ? bestOff : (preferredOff * 3) / 4;
}

float OfflinePitchEngine::detectYin(const float* ring, int wIdx, int windowSize) {
    const int minLag = std::max(2, static_cast<int>(sr / 1000.0));
    const int maxLag = std::min(windowSize / 2 - 1, static_cast<int>(sr / 75.0));
    if (maxLag <= minLag) return 0.0f;
    if (maxLag >= static_cast<int>(cmndfBuffer.size())) return 0.0f;

    float runningSum = 0.0f;
    const int start = (wIdx - windowSize + ringSize) % ringSize;

    float sumSq = 0.0f;
    for (int i = 0; i < windowSize; i += 2) {
        const float s = ring[(start + i) % ringSize];
        sumSq += s * s;
    }
    if (std::sqrt(sumSq / (static_cast<float>(windowSize) * 0.5f)) < 0.01f) return 0.0f;

    cmndfBuffer[0] = 1.0f;
    for (int tau = 1; tau <= maxLag; ++tau) {
        float sum = 0.0f;
        for (int i = 0; i < windowSize - tau; i += 2) {
            const float a = ring[(start + i) % ringSize];
            const float b = ring[(start + i + tau) % ringSize];
            const float d = a - b;
            sum += d * d;
        }
        runningSum += sum;
        cmndfBuffer[static_cast<size_t>(tau)] = runningSum > 1e-12f ? (sum * static_cast<float>(tau)) / runningSum : 1.0f;
    }

    int tauEst = -1;
    for (int tau = minLag; tau <= maxLag; ++tau) {
        if (cmndfBuffer[static_cast<size_t>(tau)] < 0.16f) {
            while (tau + 1 <= maxLag && cmndfBuffer[static_cast<size_t>(tau + 1)] < cmndfBuffer[static_cast<size_t>(tau)]) ++tau;
            tauEst = tau;
            break;
        }
    }
    if (tauEst < 0) return 0.0f;

    float refined = static_cast<float>(tauEst);
    if (tauEst > 0 && tauEst < maxLag) {
        const float s0 = cmndfBuffer[static_cast<size_t>(tauEst - 1)];
        const float s1 = cmndfBuffer[static_cast<size_t>(tauEst)];
        const float s2 = cmndfBuffer[static_cast<size_t>(tauEst + 1)];
        const float denom = 2.0f * (2.0f * s1 - s2 - s0);
        if (std::abs(denom) > 1e-6f) refined += (s2 - s0) / denom;
    }
    return refined > 0.0f ? static_cast<float>(sr) / refined : 0.0f;
}

void OfflinePitchEngine::updateFormantFilter(float formantSemitones) {
    const float amt = std::clamp(formantSemitones / 12.0f, -1.0f, 1.0f);
    auto calcShelf = [&](float fc, float gainDb, float& ob0, float& ob1, float& ob2, float& oa1, float& oa2) {
        const float w0 = 2.0f * kPi * std::clamp(fc, 120.0f, static_cast<float>(sr) * 0.42f) / static_cast<float>(sr);
        const float A = std::pow(10.0f, gainDb / 40.0f);
        const float alpha = std::sin(w0) * 0.70710678f;
        const float cw = std::cos(w0);
        const float sqA = std::sqrt(A);
        const float a0 = (A + 1.0f) - (A - 1.0f) * cw + 2.0f * sqA * alpha;
        ob0 = (A * ((A + 1.0f) + (A - 1.0f) * cw + 2.0f * sqA * alpha)) / a0;
        ob1 = (-2.0f * A * ((A - 1.0f) + (A + 1.0f) * cw)) / a0;
        ob2 = (A * ((A + 1.0f) + (A - 1.0f) * cw - 2.0f * sqA * alpha)) / a0;
        oa1 = (2.0f * ((A - 1.0f) - (A + 1.0f) * cw)) / a0;
        oa2 = ((A + 1.0f) - (A - 1.0f) * cw - 2.0f * sqA * alpha) / a0;
    };
    // Dual-band vocal tract shelf matching Web renderer.ts for richer, natural tone
    calcShelf(amt >= 0.0f ? 1280.0f : 980.0f, amt * 6.8f, b0, b1, b2, a1, a2);
    calcShelf(amt >= 0.0f ? 2900.0f : 2400.0f, amt * 2.2f, pb0, pb1, pb2, pa1, pa2);
}

float OfflinePitchEngine::processFormantSample(float x) {
    const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1; x1 = x;
    y2 = y1; y1 = y;
    const float z = pb0 * y + pb1 * px1 + pb2 * px2 - pa1 * py1 - pa2 * py2;
    px2 = px1; px1 = y;
    py2 = py1; py1 = z;
    return z;
}

void OfflinePitchEngine::process(float* buffer, int numSamples, const PitchParams& params,
                                 bool useOverrideShift, float overrideShiftSemitones,
                                 float overrideFormant, float overrideGainDb) {
    if (buffer == nullptr || numSamples <= 0 || inputRing.empty()) return;

    // In ARA note-edit mode (useOverrideShift), curves already encode user transition smoothing;
    // use a tight 8ms anti-zipper filter so vibrato, bends & hard-tune feel crisp and exact.
    const double effSmoothMs = useOverrideShift ? std::min<double>(params.retuneMs, 8.0) : static_cast<double>(params.retuneMs);
    const float smoothAlpha = std::exp(-static_cast<float>(hopSize) / static_cast<float>(std::max(1.0, sr * effSmoothMs * 0.001)));
    const float targetGainLin = params.bypassed ? 1.0f : std::pow(10.0f, std::clamp(overrideGainDb, -18.0f, 12.0f) / 20.0f);
    const float targetFormant = params.bypassed ? 0.0f : (params.formantShift + overrideFormant);
    const bool needPitch = !params.bypassed && (
        (!useOverrideShift) ||
        (std::abs(overrideShiftSemitones) > 0.01f) ||
        (std::abs(smoothedShiftSemitones) > 0.02f) ||
        (std::abs(targetFormant) > 0.05f)
    );
    const float desiredWet = needPitch ? params.mix : 0.0f;
    const bool fastBypass = !needPitch && smoothedWetMix < 0.0005f && std::abs(smoothedShiftSemitones) < 0.005f;

    if (fastBypass) {
        // Output delay-matched dry sample so entering/exiting pitch shifting has ZERO time jump or stutter!
        for (int i = 0; i < numSamples; ++i) {
            const float inDry = buffer[i];
            inputRing[static_cast<size_t>(writePos)] = inDry;
            const float dryDelayed = inputRing[static_cast<size_t>((writePos - fixedDryDelay + ringSize) % ringSize)];
            outputRing[static_cast<size_t>(writePos)] = 0.0f;
            normRing[static_cast<size_t>(writePos)] = 0.0f;
            smoothedGainLin += (targetGainLin - smoothedGainLin) * 0.004f;
            smoothedWetMix = 0.0f;
            smoothedShiftSemitones = 0.0f;
            float out = dryDelayed * smoothedGainLin;
            if (!std::isfinite(out)) out = 0.0f;
            buffer[i] = std::clamp(out, -1.5f, 1.5f);
            writePos = (writePos + 1) % ringSize;
        }
        // Keep hopCounter primed so entering a shifted note fires the very first grain immediately with zero lag
        hopCounter = hopSize - 1;
        return;
    }

    for (int i = 0; i < numSamples; ++i) {
        const float inDry = buffer[i];
        inputRing[static_cast<size_t>(writePos)] = inDry;
        const float dryDelayed = inputRing[static_cast<size_t>((writePos - fixedDryDelay + ringSize) % ringSize)];

        if (++hopCounter >= hopSize) {
            hopCounter = 0;
            if (params.bypassed) {
                smoothedShiftSemitones *= 0.80f;
            } else if (useOverrideShift) {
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
                    smoothedShiftSemitones *= 0.92f;
                }
                midiHistory[static_cast<size_t>(historyPos)] = lastDetectedMidi;
                historyPos = (historyPos + 1) % static_cast<int>(midiHistory.size());
            }

            const float clampedShift = std::clamp(smoothedShiftSemitones, -24.0f, 24.0f);
            const float pitchRatio = std::pow(2.0f, clampedShift / 12.0f);
            const int maxAlignShift = std::min(static_cast<int>(sr * 0.0085), grainSize / 2);
            // Constant fixedCenterLag ensures wet grains stay sample-locked to dryDelayed at every pitchRatio!
            const int nominalCenter = (writePos - fixedCenterLag + ringSize) % ringSize;
            const int outBase = writePos;
            int alignedOff = 0;
            if (std::abs(clampedShift) >= 0.02f) {
                alignedOff = findAlignedGrainOffset(nominalCenter, outBase, pitchRatio, maxAlignShift, lastAlignedOff);
                lastAlignedOff = alignedOff;
            } else {
                lastAlignedOff = (lastAlignedOff * 3) / 4;
                alignedOff = lastAlignedOff;
            }
            const int srcCenter = (nominalCenter + alignedOff + ringSize) % ringSize;
            const float maxSafeAhead = static_cast<float>(std::max(0, fixedCenterLag - alignedOff - 8));
            const float minSafeBehind = -static_cast<float>(std::max(0, ringSize - fixedCenterLag + alignedOff - 64));
            const float halfG = static_cast<float>(grainSize) * 0.5f;

            for (int g = 0; g < grainSize; ++g) {
                const float srcOff = std::clamp((static_cast<float>(g) - halfG) * pitchRatio, minSafeBehind, maxSafeAhead);
                const float sample = sampleRingCubic(inputRing.data(), static_cast<float>(srcCenter) + srcOff);
                const float w = grainWindow[static_cast<size_t>(g)];
                const int dst = (outBase + g) % ringSize;
                outputRing[static_cast<size_t>(dst)] += sample * w;
                normRing[static_cast<size_t>(dst)] += w;
            }
        }

        const int readPos = writePos;
        const float nrm = normRing[static_cast<size_t>(readPos)];
        // Smooth crossfade when WOLA norm ramps up at note entry (87.5% Hann overlap -> sum(w) = 4.0)
        const float wetValid = std::clamp(nrm / 1.5f, 0.0f, 1.0f);
        float wet = wetValid > 0.0f
            ? (dryDelayed * (1.0f - wetValid) + (outputRing[static_cast<size_t>(readPos)] / std::max(nrm, 1.0e-4f)) * wetValid)
            : dryDelayed;
        outputRing[static_cast<size_t>(readPos)] = 0.0f;
        normRing[static_cast<size_t>(readPos)] = 0.0f;

        // Subtle vocal-tract auto-compensation only on larger shifts so mild tuning stays 100% transparent
        float autoComp = 0.0f;
        if (smoothedShiftSemitones < -4.5f) {
            autoComp = std::clamp((-smoothedShiftSemitones - 4.5f) * 0.30f, 0.0f, 4.0f);
        } else if (smoothedShiftSemitones > 4.0f) {
            autoComp = -std::clamp((smoothedShiftSemitones - 4.0f) * 0.22f, 0.0f, 2.8f);
        }
        const float totalFormant = targetFormant + autoComp;
        if (std::abs(totalFormant) > 0.05f) {
            if (std::abs(totalFormant - lastFormant) > 0.05f) {
                updateFormantFilter(totalFormant);
                lastFormant = totalFormant;
            }
            wet = processFormantSample(wet);
        } else {
            // Keep filter memory clean so re-entering a formant-shifted note never pops
            x1 = x2 = y1 = y2 = 0.0f;
            px1 = px2 = py1 = py2 = 0.0f;
            lastFormant = 999.0f;
        }

        // Smooth 2-pole Butterworth anti-aliasing low-pass for large shifts (>= 5 st)
        const float absShift = std::abs(smoothedShiftSemitones);
        if (absShift >= 5.0f) {
            const float targetFc = std::clamp(13500.0f - (absShift - 5.0f) * 320.0f, 8400.0f, 13500.0f);
            if (std::abs(targetFc - lastLpHz) > 80.0f) {
                const float w0 = 2.0f * kPi * std::min(targetFc, static_cast<float>(sr) * 0.44f) / static_cast<float>(sr);
                const float cw = std::cos(w0);
                const float alpha = std::sin(w0) * 0.70710678f;
                const float a0 = 1.0f + alpha;
                lb0 = ((1.0f - cw) * 0.5f) / a0;
                lb1 = (1.0f - cw) / a0;
                lb2 = lb0;
                la1 = (-2.0f * cw) / a0;
                la2 = (1.0f - alpha) / a0;
                lastLpHz = targetFc;
            }
            const float lpOut = lb0 * wet + lb1 * lx1 + lb2 * lx2 - la1 * ly1 - la2 * ly2;
            lx2 = lx1; lx1 = wet;
            ly2 = ly1; ly1 = lpOut;
            const float lpMix = std::clamp((absShift - 5.0f) / 3.0f, 0.0f, 1.0f);
            wet = wet * (1.0f - lpMix) + lpOut * lpMix;
        } else {
            lx1 = lx2 = wet;
            ly1 = ly2 = wet;
        }

        smoothedGainLin += (targetGainLin - smoothedGainLin) * 0.004f;
        smoothedWetMix += (desiredWet - smoothedWetMix) * 0.003f;

        float out = (dryDelayed * (1.0f - smoothedWetMix) + wet * smoothedWetMix) * smoothedGainLin;
        if (!std::isfinite(out)) out = 0.0f;
        // Soft-knee tanh ceiling limiter prevents digital crackle on boosted notes
        if (out > 0.94f) out = 0.94f + 0.06f * std::tanh((out - 0.94f) / 0.06f);
        else if (out < -0.94f) out = -0.94f + 0.06f * std::tanh((out + 0.94f) / 0.06f);
        buffer[i] = out;
        writePos = (writePos + 1) % ringSize;
    }
}

void OfflinePitchEngine::detectKeyAndScale(const std::vector<NoteBlob>& blobs, int& outKeyRoot, ScaleType& outScale) noexcept {
    outKeyRoot = 0;
    outScale = ScaleType::Major;

    float weights[12] = {};
    float totalWeight = 0.0f;
    for (const auto& b : blobs) {
        if (b.isSibilant) continue;
        const float dur = std::max(0.01f, static_cast<float>(std::max<int64_t>(0, b.endSample - b.startSample)) / 44100.0f);
        const int rounded = static_cast<int>(std::round(b.origMidi));
        const int pc = ((rounded % 12) + 12) % 12;
        weights[pc] += dur;
        totalWeight += dur;
    }
    if (totalWeight <= 0.001f) return;

    static constexpr float kMajor[12]   = { 6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f, 2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f };
    static constexpr float kMinor[12]   = { 6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f, 2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f };
    static constexpr float kHarmMin[12] = { 6.33f, 2.60f, 3.50f, 5.35f, 2.40f, 3.55f, 2.40f, 4.90f, 4.00f, 2.30f, 2.20f, 3.95f };
    static constexpr float kDorian[12]  = { 6.10f, 2.40f, 3.60f, 5.10f, 2.40f, 3.70f, 2.50f, 4.80f, 2.60f, 4.20f, 3.40f, 2.50f };

    struct Candidate { ScaleType scale; const float* profile; };
    const Candidate candidates[4] = {
        { ScaleType::Major, kMajor },
        { ScaleType::Minor, kMinor },
        { ScaleType::HarmonicMinor, kHarmMin },
        { ScaleType::Dorian, kDorian }
    };

    float wMean = 0.0f;
    for (int i = 0; i < 12; ++i) wMean += weights[i];
    wMean /= 12.0f;

    float bestScore = -1e9f;
    for (const auto& cand : candidates) {
        float pMean = 0.0f;
        for (int i = 0; i < 12; ++i) pMean += cand.profile[i];
        pMean /= 12.0f;

        for (int root = 0; root < 12; ++root) {
            float num = 0.0f, dW = 0.0f, dP = 0.0f;
            for (int pc = 0; pc < 12; ++pc) {
                const float dw = weights[pc] - wMean;
                const float dp = cand.profile[(pc - root + 12) % 12] - pMean;
                num += dw * dp;
                dW += dw * dw;
                dP += dp * dp;
            }
            const float denom = std::sqrt(dW * dP);
            const float score = denom > 1e-6f ? (num / denom) : 0.0f;
            if (score > bestScore) {
                bestScore = score;
                outKeyRoot = root;
                outScale = cand.scale;
            }
        }
    }
}

} // namespace toneblob
