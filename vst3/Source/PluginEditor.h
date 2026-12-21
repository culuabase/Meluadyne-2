#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"

class ToneBlobAudioProcessorEditor : public juce::AudioProcessorEditor,
                                     public juce::AudioProcessorEditorARAExtension,
                                     private juce::Timer,
                                     private juce::ScrollBar::Listener {
public:
    explicit ToneBlobAudioProcessorEditor(ToneBlobAudioProcessor&);
    ~ToneBlobAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    void timerCallback() override { repaint(); }
    void scrollBarMoved(juce::ScrollBar*, double newRangeStart) override;
    void updateScrollBar() noexcept;
    void fitViewToClip() noexcept;

    ToneBlobARAAudioSource* getPrimaryARASource() const noexcept;
    juce::Rectangle<float> getEditorPlotBounds() const noexcept;
    juce::Rectangle<float> getBlobBounds(const toneblob::NoteBlob& b, double totalSamples,
                                         const juce::Rectangle<float>& plot,
                                         float minMidi, float maxMidi) const noexcept;
    bool isMidiInCurrentScale(int midiNote, int keyRoot, toneblob::ScaleType scale) const noexcept;

    ToneBlobAudioProcessor& audioProcessor;
    juce::Slider centerSlider, driftSlider, formantSlider, retuneSlider, mixSlider;
    juce::ComboBox keyBox, scaleBox;
    juce::TextButton zoomOutBtn { "-" }, zoomInBtn { "+" }, fitBtn { "Fit" }, resetNotesBtn { "Reset" };
    juce::ScrollBar hScrollBar { false };

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> centerAtt, driftAtt, formantAtt, retuneAtt, mixAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> keyAtt, scaleAtt;

    int selectedNoteIndex = -1;
    bool draggingNote = false;
    float dragStartMidi = 0.0f;
    float dragStartY = 0.0f;
    double viewStartSec = 0.0;
    double viewSpanSec = 8.0; // Default 8s view => wide, crisp Melodyne blobs!
    float viewMinMidi = 46.0f;
    float viewMaxMidi = 76.0f;
    bool autoFitted = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ToneBlobAudioProcessorEditor)
};
