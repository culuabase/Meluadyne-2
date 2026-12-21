#include "PluginEditor.h"

namespace {
constexpr float kRulerWidth = 66.0f;
constexpr float kTopBarHeight = 46.0f;
constexpr float kBottomStripHeight = 96.0f;
const char* kNoteNames[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
}

ToneBlobAudioProcessorEditor::ToneBlobAudioProcessorEditor(ToneBlobAudioProcessor& p)
    : AudioProcessorEditor(&p),
      AudioProcessorEditorARAExtension(&p),
      audioProcessor(p) {
    setResizable(true, true);
    setResizeLimits(680, 360, 1920, 1080);
    setSize(960, 460);

    auto setupKnob = [this](juce::Slider& s, const juce::String& suffix) {
        s.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 64, 16);
        s.setTextValueSuffix(suffix);
        s.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(0xffe06d24));
        s.setColour(juce::Slider::thumbColourId, juce::Colour(0xffea7c32));
        s.setColour(juce::Slider::rotarySliderOutlineColourId, juce::Colour(0xff9ea3ad));
        s.setColour(juce::Slider::textBoxTextColourId, juce::Colour(0xff1e222a));
        s.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour(0xffeef0f3));
        s.setColour(juce::Slider::textBoxOutlineColourId, juce::Colour(0xff9ca2ad));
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

    startTimerHz(24);
}

ToneBlobARAAudioSource* ToneBlobAudioProcessorEditor::getPrimaryARASource() const noexcept {
    if (!isARAEditorView()) return nullptr;
    if (auto* view = getARAEditorView()) {
        if (auto* dc = view->getDocumentController()) {
            if (auto* doc = dc->getDocument()) {
                const auto& sources = doc->getAudioSources();
                if (!sources.empty()) {
                    return dynamic_cast<ToneBlobARAAudioSource*>(sources[0]);
                }
            }
        }
    }
    return nullptr;
}

juce::Rectangle<float> ToneBlobAudioProcessorEditor::getEditorPlotBounds() const noexcept {
    return juce::Rectangle<float>(
        kRulerWidth,
        kTopBarHeight,
        static_cast<float>(getWidth()) - kRulerWidth,
        static_cast<float>(getHeight()) - kTopBarHeight - kBottomStripHeight
    );
}

bool ToneBlobAudioProcessorEditor::isMidiInCurrentScale(int midiNote, int keyRoot, toneblob::ScaleType scale) const noexcept {
    if (scale == toneblob::ScaleType::Chromatic) return true;
    const int pc = (((midiNote - keyRoot) % 12) + 12) % 12;
    switch (scale) {
        case toneblob::ScaleType::Major:           return pc==0||pc==2||pc==4||pc==5||pc==7||pc==9||pc==11;
        case toneblob::ScaleType::Minor:           return pc==0||pc==2||pc==3||pc==5||pc==7||pc==8||pc==10;
        case toneblob::ScaleType::PentatonicMajor: return pc==0||pc==2||pc==4||pc==7||pc==9;
        case toneblob::ScaleType::PentatonicMinor: return pc==0||pc==3||pc==5||pc==7||pc==10;
        case toneblob::ScaleType::HarmonicMinor:   return pc==0||pc==2||pc==3||pc==5||pc==7||pc==8||pc==11;
        case toneblob::ScaleType::Dorian:          return pc==0||pc==2||pc==3||pc==5||pc==7||pc==9||pc==10;
        default: return true;
    }
}

juce::Rectangle<float> ToneBlobAudioProcessorEditor::getBlobBounds(
    const toneblob::NoteBlob& b,
    double totalSamples,
    const juce::Rectangle<float>& plot,
    float minMidi,
    float maxMidi) const noexcept {
    const double safeTotal = std::max(1.0, totalSamples);
    const double viewSpan = safeTotal / static_cast<double>(std::max(1.0f, viewZoomX));
    const double viewStart = static_cast<double>(viewScrollX) * std::max(0.0, safeTotal - viewSpan);

    const float x1 = plot.getX() + static_cast<float>(((static_cast<double>(b.startSample) - viewStart) / viewSpan) * plot.getWidth());
    const float x2 = plot.getX() + static_cast<float>(((static_cast<double>(b.endSample) - viewStart) / viewSpan) * plot.getWidth());
    const float laneH = plot.getHeight() / std::max(1.0f, maxMidi - minMidi);
    const float cy = juce::jmap(b.targetMidi, minMidi, maxMidi, plot.getBottom(), plot.getY());
    const float halfH = std::clamp(laneH * 0.85f, 8.0f, 24.0f);
    return juce::Rectangle<float>(x1, cy - halfH, std::max(4.0f, x2 - x1), halfH * 2.0f);
}

void ToneBlobAudioProcessorEditor::paint(juce::Graphics& g) {
    const auto params = audioProcessor.readPitchParams();

    // Aluminum-silver Melodyne Studio frame background
    g.fillAll(juce::Colour(0xffcfd2d8));

    // Top aluminum toolbar gradient
    juce::ColourGradient topGrad(juce::Colour(0xffe5e7ec), 0.0f, 0.0f,
                                 juce::Colour(0xffc7cbd2), 0.0f, kTopBarHeight, false);
    g.setGradientFill(topGrad);
    g.fillRect(0.0f, 0.0f, static_cast<float>(getWidth()), kTopBarHeight);
    g.setColour(juce::Colour(0xff8e949f));
    g.drawHorizontalLine(static_cast<int>(kTopBarHeight) - 1, 0.0f, static_cast<float>(getWidth()));

    // Crisp UTF-8 title (pure ASCII escape bytes -> never garbles on Windows MSVC!)
    const juce::String appTitle = juce::String::fromUTF8("MeL\xe1\xbb\xad" "a-dyne (ARA2)");
    g.setColour(juce::Colour(0xff1e222a));
    g.setFont(juce::Font(17.0f, juce::Font::bold));
    g.drawText(appTitle, 14, 10, 260, 26, juce::Justification::left);

    const auto plot = getEditorPlotBounds();
    auto* src = getPrimaryARASource();
    if (src != nullptr && !src->isAnalyzed) {
        src->analyzeFromHost();
    }

    // Auto-fit vertical pitch range once notes are detected
    if (src != nullptr && !autoFitted && !src->detectedNotes.empty()) {
        float lo = 120.0f, hi = 0.0f;
        for (const auto& b : src->detectedNotes) {
            lo = std::min(lo, b.origMidi);
            hi = std::max(hi, b.origMidi);
        }
        viewMinMidi = std::max(32.0f, std::floor(lo - 4.0f));
        viewMaxMidi = std::min(92.0f, std::ceil(hi + 4.0f));
        if (viewMaxMidi - viewMinMidi < 14.0f) {
            const float mid = 0.5f * (viewMinMidi + viewMaxMidi);
            viewMinMidi = mid - 7.0f;
            viewMaxMidi = mid + 7.0f;
        }
        autoFitted = true;
    }

    // Main Melodyne light silver-gray canvas
    g.setColour(juce::Colour(0xffeaecf0));
    g.fillRect(plot);

    // Alternating pitch lanes + left boxed Key/Scale ruler
    const int loInt = static_cast<int>(std::floor(viewMinMidi));
    const int hiInt = static_cast<int>(std::ceil(viewMaxMidi));
    const float spanMidi = std::max(1.0f, viewMaxMidi - viewMinMidi);
    const float laneH = plot.getHeight() / spanMidi;

    g.setColour(juce::Colour(0xffd7dae0));
    g.fillRect(0.0f, plot.getY(), kRulerWidth, plot.getHeight());

    for (int m = loInt; m <= hiInt; ++m) {
        const float yCenter = juce::jmap(static_cast<float>(m), viewMinMidi, viewMaxMidi, plot.getBottom(), plot.getY());
        const float yTop = yCenter - laneH * 0.5f;
        const int pc = ((m % 12) + 12) % 12;
        const bool isRoot = (pc == params.keyRoot);
        const bool inScale = isMidiInCurrentScale(m, params.keyRoot, params.scale);

        // Alternating row tint
        if (inScale) {
            g.setColour(isRoot ? juce::Colour(0xfff4f5f8) : juce::Colour(0xffeceef2));
        } else {
            g.setColour(juce::Colour(0xffdfe2e8));
        }
        g.fillRect(plot.getX(), yTop, plot.getWidth(), laneH);

        g.setColour(juce::Colour(0xffcdd1d9));
        g.drawHorizontalLine(static_cast<int>(yTop), plot.getX(), plot.getRight());

        // Left Melodyne-style pitch key box
        const juce::Rectangle<float> keyBoxRect(2.0f, yTop, kRulerWidth - 4.0f, laneH);
        g.setColour(isRoot ? juce::Colour(0xffffffff) : (inScale ? juce::Colour(0xffe6e8ed) : juce::Colour(0xffd2d6de)));
        g.fillRect(keyBoxRect);
        g.setColour(isRoot ? juce::Colour(0xff4a5160) : juce::Colour(0xffadb3bf));
        g.drawRect(keyBoxRect, isRoot ? 1.2f : 0.6f);

        if (laneH >= 9.0f) {
            g.setColour(isRoot ? juce::Colour(0xff111317) : juce::Colour(0xff4b515e));
            g.setFont(juce::Font(std::clamp(laneH * 0.72f, 8.5f, 11.0f), isRoot ? juce::Font::bold : juce::Font::plain));
            juce::String lbl = juce::String(kNoteNames[pc]);
            if (pc == 0 || isRoot) lbl += juce::String(m / 12 - 1);
            g.drawText(lbl, keyBoxRect.toNearestInt(), juce::Justification::centred);
        }
    }

    // Clip to plot area for note blobs & pitch curves
    g.saveState();
    g.reduceClipRegion(plot.toNearestInt());

    // Draw organic Melodyne thermal blobs + dark-crimson pitch curve
    if (src != nullptr && !src->detectedNotes.empty()) {
        const double totalSamples = std::max(1.0, static_cast<double>(src->getSampleCount()));
        juce::Path curvePath;
        bool curveStarted = false;

        for (size_t idx = 0; idx < src->detectedNotes.size(); ++idx) {
            const auto& b = src->detectedNotes[idx];
            const auto rect = getBlobBounds(b, totalSamples, plot, viewMinMidi, viewMaxMidi);
            if (rect.getRight() < plot.getX() - 8.0f || rect.getX() > plot.getRight() + 8.0f) continue;

            const bool isSelected = (static_cast<int>(idx) == selectedNoteIndex);
            const bool isOutOfScale = (params.scale != toneblob::ScaleType::Chromatic)
                && !isMidiInCurrentScale(static_cast<int>(std::round(b.targetMidi)), params.keyRoot, params.scale);

            const float cy = rect.getCentreY();
            const float maxHalf = rect.getHeight() * 0.5f;

            // Build organic symmetric envelope blob path from envPeaks
            juce::Path blob;
            const size_t nPts = std::max<size_t>(2, b.envPeaks.size());
            const auto envAt = [&](size_t i) -> float {
                const float raw = b.envPeaks.empty() ? 0.85f : b.envPeaks[std::min(i, b.envPeaks.size() - 1)];
                const float t = nPts > 1 ? static_cast<float>(i) / static_cast<float>(nPts - 1) : 0.5f;
                const float taper = std::sin(juce::MathConstants<float>::pi * t);
                return maxHalf * std::max(0.18f, raw * (0.45f + 0.55f * taper));
            };

            blob.startNewSubPath(rect.getX(), cy - envAt(0));
            for (size_t i = 1; i < nPts; ++i) {
                const float px = rect.getX() + (static_cast<float>(i) / static_cast<float>(nPts - 1)) * rect.getWidth();
                blob.lineTo(px, cy - envAt(i));
            }
            for (int i = static_cast<int>(nPts) - 1; i >= 0; --i) {
                const float px = rect.getX() + (static_cast<float>(i) / static_cast<float>(nPts - 1)) * rect.getWidth();
                blob.lineTo(px, cy + envAt(static_cast<size_t>(i)));
            }
            blob.closeSubPath();

            // Thermal Melodyne gradient (indigo/blue-cyan if out of scale, classic yellow-orange-magenta if in scale!)
            juce::ColourGradient grad(
                isOutOfScale ? (isSelected ? juce::Colour(0xff1e1b5e) : juce::Colour(0xff2a2f78))
                             : (isSelected ? juce::Colour(0xff72084d) : juce::Colour(0xff8f135c)),
                rect.getX(), cy - maxHalf,
                isOutOfScale ? (isSelected ? juce::Colour(0xff1e1b5e) : juce::Colour(0xff2a2f78))
                             : (isSelected ? juce::Colour(0xff72084d) : juce::Colour(0xff8f135c)),
                rect.getX(), cy + maxHalf, false);
            grad.addColour(0.24, isOutOfScale ? (isSelected ? juce::Colour(0xff3137a8) : juce::Colour(0xff3c5ec2))
                                              : (isSelected ? juce::Colour(0xffb4125f) : juce::Colour(0xffcc2a5c)));
            grad.addColour(0.50, isOutOfScale ? (isSelected ? juce::Colour(0xff72d5ff) : juce::Colour(0xffe0f6ff))
                                              : (isSelected ? juce::Colour(0xfff06f3e) : juce::Colour(0xfffffadf)));
            grad.addColour(0.76, isOutOfScale ? (isSelected ? juce::Colour(0xff3137a8) : juce::Colour(0xff3c5ec2))
                                              : (isSelected ? juce::Colour(0xffb4125f) : juce::Colour(0xffcc2a5c)));
            g.setGradientFill(grad);
            g.fillPath(blob);

            g.setColour(isOutOfScale ? (isSelected ? juce::Colour(0xff0f172a) : juce::Colour(0xb81e3a8a))
                                     : (isSelected ? juce::Colour(0xff3b0711) : juce::Colour(0x706e0c3a)));
            g.strokePath(blob, juce::PathStrokeType(isSelected ? 1.5f : 0.85f));

            // Append dark-crimson pitch contour
            const size_t cPts = b.contour.size();
            if (cPts >= 2) {
                for (size_t i = 0; i < cPts; ++i) {
                    const float t = static_cast<float>(i) / static_cast<float>(cPts - 1);
                    const float px = rect.getX() + t * rect.getWidth();
                    const float midiAt = b.targetMidi + b.contour[i] * (b.modulationPct / 100.0f);
                    const float py = juce::jmap(midiAt, viewMinMidi, viewMaxMidi, plot.getBottom(), plot.getY());
                    if (i == 0) { curvePath.startNewSubPath(px, py); curveStarted = true; }
                    else curvePath.lineTo(px, py);
                }
            } else {
                if (!curveStarted) curveStarted = true;
                curvePath.startNewSubPath(rect.getX(), cy);
                curvePath.lineTo(rect.getRight(), cy);
            }
        }

        if (curveStarted) {
            g.setColour(juce::Colour(0xd4fffcf0));
            g.strokePath(curvePath, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour(juce::Colour(0xff941404));
            g.strokePath(curvePath, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
    } else {
        // Fallback live pitch curve when inserted as non-ARA FX
        const auto& hist = audioProcessor.pitchEngine.getHistoryCurve();
        juce::Path p;
        bool started = false;
        for (size_t i = 0; i < hist.size(); ++i) {
            const float midi = hist[i];
            if (midi < 36.0f) { started = false; continue; }
            const float x = plot.getX() + (static_cast<float>(i) / static_cast<float>(hist.size() - 1)) * plot.getWidth();
            const float y = juce::jmap(midi, viewMinMidi, viewMaxMidi, plot.getBottom(), plot.getY());
            if (!started) { p.startNewSubPath(x, y); started = true; }
            else p.lineTo(x, y);
        }
        g.setColour(juce::Colour(0xd0fffcf0));
        g.strokePath(p, juce::PathStrokeType(3.2f));
        g.setColour(juce::Colour(0xff941404));
        g.strokePath(p, juce::PathStrokeType(1.6f));
    }

    g.restoreState();

    // Crisp border between ruler/plot and bottom silver knob strip
    g.setColour(juce::Colour(0xff8e949f));
    g.drawVerticalLine(static_cast<int>(kRulerWidth), plot.getY(), plot.getBottom());
    g.drawHorizontalLine(static_cast<int>(plot.getBottom()), 0.0f, static_cast<float>(getWidth()));

    // Bottom aluminum control strip
    juce::ColourGradient botGrad(juce::Colour(0xffdcdfe5), 0.0f, plot.getBottom(),
                                 juce::Colour(0xffc1c5cd), 0.0f, static_cast<float>(getHeight()), false);
    g.setGradientFill(botGrad);
    g.fillRect(0.0f, plot.getBottom(), static_cast<float>(getWidth()), kBottomStripHeight);

    g.setColour(juce::Colour(0xff2c313b));
    g.setFont(juce::Font(11.0f, juce::Font::bold));
    const char* labels[] = { "Pitch Center", "Pitch Drift", "Formant", "Retune", "Dry / Wet" };
    const int knobY = getHeight() - static_cast<int>(kBottomStripHeight) + 2;
    const int startX = (getWidth() - 5 * 130) / 2;
    for (int i = 0; i < 5; ++i) {
        g.drawText(labels[i], startX + i * 130, knobY, 120, 14, juce::Justification::centred);
    }
}

void ToneBlobAudioProcessorEditor::resized() {
    keyBox.setBounds(getWidth() - 238, 10, 68, 25);
    scaleBox.setBounds(getWidth() - 160, 10, 146, 25);

    const int knobY = getHeight() - static_cast<int>(kBottomStripHeight) + 16;
    const int startX = (getWidth() - 5 * 130) / 2;
    centerSlider.setBounds(startX + 0 * 130, knobY, 120, 76);
    driftSlider.setBounds(startX + 1 * 130, knobY, 120, 76);
    formantSlider.setBounds(startX + 2 * 130, knobY, 120, 76);
    retuneSlider.setBounds(startX + 3 * 130, knobY, 120, 76);
    mixSlider.setBounds(startX + 4 * 130, knobY, 120, 76);
}

void ToneBlobAudioProcessorEditor::mouseDown(const juce::MouseEvent& e) {
    auto* src = getPrimaryARASource();
    if (src == nullptr || src->detectedNotes.empty()) return;
    const auto plot = getEditorPlotBounds();
    const double totalSamples = std::max(1.0, static_cast<double>(src->getSampleCount()));
    selectedNoteIndex = -1;
    draggingNote = false;

    for (int i = static_cast<int>(src->detectedNotes.size()) - 1; i >= 0; --i) {
        const auto rect = getBlobBounds(src->detectedNotes[static_cast<size_t>(i)], totalSamples, plot, viewMinMidi, viewMaxMidi);
        if (rect.expanded(2.0f, 4.0f).contains(e.position)) {
            selectedNoteIndex = i;
            draggingNote = true;
            dragStartMidi = src->detectedNotes[static_cast<size_t>(i)].targetMidi;
            dragStartY = e.position.y;
            repaint();
            return;
        }
    }
    repaint();
}

void ToneBlobAudioProcessorEditor::mouseDrag(const juce::MouseEvent& e) {
    if (!draggingNote || selectedNoteIndex < 0) return;
    auto* src = getPrimaryARASource();
    if (src == nullptr || static_cast<size_t>(selectedNoteIndex) >= src->detectedNotes.size()) return;
    const auto plot = getEditorPlotBounds();
    const float pxPerSemi = plot.getHeight() / std::max(1.0f, viewMaxMidi - viewMinMidi);
    const float deltaSemi = (dragStartY - e.position.y) / std::max(4.0f, pxPerSemi);
    const float fineScale = e.mods.isShiftDown() ? 0.25f : 1.0f;
    float nextMidi = std::clamp(dragStartMidi + deltaSemi * fineScale, 36.0f, 88.0f);
    if (!e.mods.isShiftDown() && !e.mods.isAltDown()) {
        const auto params = audioProcessor.readPitchParams();
        nextMidi = toneblob::OfflinePitchEngine::snapToScale(nextMidi, params.keyRoot, params.scale);
    }
    src->detectedNotes[static_cast<size_t>(selectedNoteIndex)].targetMidi = nextMidi;
    repaint();
}

void ToneBlobAudioProcessorEditor::mouseUp(const juce::MouseEvent&) {
    draggingNote = false;
}

void ToneBlobAudioProcessorEditor::mouseDoubleClick(const juce::MouseEvent& e) {
    auto* src = getPrimaryARASource();
    if (src == nullptr || src->detectedNotes.empty()) return;
    const auto plot = getEditorPlotBounds();
    const double totalSamples = std::max(1.0, static_cast<double>(src->getSampleCount()));
    const auto params = audioProcessor.readPitchParams();

    for (int i = static_cast<int>(src->detectedNotes.size()) - 1; i >= 0; --i) {
        auto& b = src->detectedNotes[static_cast<size_t>(i)];
        const auto rect = getBlobBounds(b, totalSamples, plot, viewMinMidi, viewMaxMidi);
        if (rect.expanded(2.0f, 4.0f).contains(e.position)) {
            b.targetMidi = toneblob::OfflinePitchEngine::snapToScale(b.origMidi, params.keyRoot, params.scale);
            selectedNoteIndex = i;
            repaint();
            return;
        }
    }
}

void ToneBlobAudioProcessorEditor::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) {
    if (e.mods.isCommandDown() || e.mods.isCtrlDown()) {
        const float factor = wheel.deltaY > 0.0f ? 1.22f : 0.82f;
        viewZoomX = std::clamp(viewZoomX * factor, 1.0f, 12.0f);
        repaint();
    } else {
        const float delta = (std::abs(wheel.deltaX) > std::abs(wheel.deltaY) ? -wheel.deltaX : -wheel.deltaY) * 0.25f;
        viewScrollX = std::clamp(viewScrollX + delta, 0.0f, 1.0f);
        repaint();
    }
}
