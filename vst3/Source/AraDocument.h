#pragma once
#include <atomic>
#include <JuceHeader.h>
#include "PitchEngine.h"

class ToneBlobARAAudioSource : public juce::ARAAudioSource {
public:
    using juce::ARAAudioSource::ARAAudioSource;

    std::vector<toneblob::NoteBlob> detectedNotes;
    bool isAnalyzed = false;
    std::atomic<int64_t> lastPlayheadSample { -1 };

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
