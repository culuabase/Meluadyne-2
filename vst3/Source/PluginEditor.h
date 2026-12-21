#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"

class ToneBlobAudioProcessorEditor : public juce::AudioProcessorEditor,
                                     public juce::AudioProcessorEditorARAExtension,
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
