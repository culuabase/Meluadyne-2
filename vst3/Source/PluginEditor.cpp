#include "PluginEditor.h"

ToneBlobAudioProcessorEditor::ToneBlobAudioProcessorEditor(ToneBlobAudioProcessor& p)
    : AudioProcessorEditor(&p),
      AudioProcessorEditorARAExtension(&p),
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
    g.drawText("MeLửa-dyne (ARA2)", 20, 14, 340, 26, juce::Justification::left);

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

    // Render ARA2 detected Melodyne-style thermal gradient note blobs inside Cubase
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

    // Live Melodyne-style dark-crimson pitch curve with crisp pale halo
    const std::vector<float>* histPtr = &audioProcessor.pitchEngine.getHistoryCurve();
    if (auto* renderer = dynamic_cast<ToneBlobARAPlaybackRenderer*>(audioProcessor.getPlaybackRenderer())) {
        if (audioProcessor.isBoundToARA())
            histPtr = &renderer->pitchEngine.getHistoryCurve();
    }
    const auto& hist = *histPtr;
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
