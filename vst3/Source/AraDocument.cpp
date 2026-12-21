#include "AraDocument.h"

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
            bool hasNoteOverride = false;
            float noteShift = 0.0f;
            if (auto* tbSrc = dynamic_cast<ToneBlobARAAudioSource*>(source)) {
                tbSrc->lastPlayheadSample.store(srcSamplePos, std::memory_order_relaxed);
                for (const auto& blob : tbSrc->detectedNotes) {
                    if (srcSamplePos >= blob.startSample && srcSamplePos <= blob.endSample) {
                        const float diff = blob.targetMidi - blob.origMidi;
                        if (std::abs(diff) > 0.01f) {
                            hasNoteOverride = true;
                            noteShift = diff;
                        }
                        break;
                    }
                }
            }
            pitchEngine.process(tempRegionBuffer.getWritePointer(0), count, currentParams, hasNoteOverride, noteShift);
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
                buffer.addFrom(ch, dstOffset, tempRegionBuffer, 0, 0, count);
            }
        }
    }

    return true;
}
