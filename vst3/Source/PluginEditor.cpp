#include "PluginEditor.h"

namespace {
constexpr float kRulerWidth = 64.0f;
constexpr float kTopBarHeight = 40.0f;
constexpr float kTimeRulerHeight = 20.0f;
constexpr float kScrollBarHeight = 12.0f;
constexpr float kBottomStripHeight = 62.0f;
const char* kNoteNames[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
}

ToneBlobAudioProcessorEditor::ToneBlobAudioProcessorEditor(ToneBlobAudioProcessor& p)
    : AudioProcessorEditor(&p),
      AudioProcessorEditorARAExtension(&p),
      audioProcessor(p) {
    setResizable(true, true);
    setResizeLimits(700, 340, 1920, 1080);
    setSize(980, 440);

    auto setupKnob = [this](juce::Slider& s, const juce::String& suffix) {
        s.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 52, 18);
        s.setTextValueSuffix(suffix);
        s.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(0xffe06d24));
        s.setColour(juce::Slider::thumbColourId, juce::Colour(0xffea7c32));
        s.setColour(juce::Slider::rotarySliderOutlineColourId, juce::Colour(0xff9ea3ad));
        s.setColour(juce::Slider::textBoxTextColourId, juce::Colour(0xff1e222a));
        s.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour(0xfff1f3f6));
        s.setColour(juce::Slider::textBoxOutlineColourId, juce::Colour(0xff9aa0ab));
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

    auto setupBtn = [this](juce::TextButton& b) {
        b.setColour(juce::TextButton::buttonColourId, juce::Colour(0xffeceef2));
        b.setColour(juce::TextButton::textColourOffId, juce::Colour(0xff1d2129));
        addAndMakeVisible(b);
    };
    setupBtn(zoomOutBtn);
    setupBtn(zoomInBtn);
    setupBtn(fitBtn);
    setupBtn(resetNotesBtn);

    zoomOutBtn.onClick = [this] {
        viewSpanSec = std::clamp(viewSpanSec * 1.45, 2.0, 120.0);
        updateScrollBar();
        repaint();
    };
    zoomInBtn.onClick = [this] {
        viewSpanSec = std::clamp(viewSpanSec / 1.45, 1.5, 120.0);
        updateScrollBar();
        repaint();
    };
    fitBtn.onClick = [this] {
        fitViewToClip();
        repaint();
    };
    resetNotesBtn.onClick = [this] {
        if (auto* src = getPrimaryARASource()) {
            for (auto& b : src->detectedNotes) b.targetMidi = b.origMidi;
            repaint();
        }
    };

    hScrollBar.setAutoHide(false);
    hScrollBar.addListener(this);
    addAndMakeVisible(hScrollBar);

    centerAtt  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.apvts, "center", centerSlider);
    driftAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.apvts, "drift", driftSlider);
    formantAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.apvts, "formant", formantSlider);
    retuneAtt  = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.apvts, "retune", retuneSlider);
    mixAtt     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.apvts, "mix", mixSlider);
    keyAtt     = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(p.apvts, "key", keyBox);
    scaleAtt   = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(p.apvts, "scale", scaleBox);

    startTimerHz(20);
}

ToneBlobAudioProcessorEditor::~ToneBlobAudioProcessorEditor() {
    hScrollBar.removeListener(this);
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
        kTopBarHeight + kTimeRulerHeight,
        static_cast<float>(getWidth()) - kRulerWidth,
        static_cast<float>(getHeight()) - kTopBarHeight - kTimeRulerHeight - kScrollBarHeight - kBottomStripHeight
    );
}

void ToneBlobAudioProcessorEditor::scrollBarMoved(juce::ScrollBar*, double newRangeStart) {
    viewStartSec = std::max(0.0, newRangeStart);
    repaint();
}

void ToneBlobAudioProcessorEditor::updateScrollBar() noexcept {
    double totalSec = 10.0;
    if (auto* src = getPrimaryARASource()) {
        const double sr = std::max(8000.0, src->getSampleRate());
        totalSec = std::max(2.0, static_cast<double>(src->getSampleCount()) / sr);
    }
    viewSpanSec = std::clamp(viewSpanSec, 1.5, std::max(2.0, totalSec));
    viewStartSec = std::clamp(viewStartSec, 0.0, std::max(0.0, totalSec - viewSpanSec));
    hScrollBar.setRangeLimits(0.0, totalSec, juce::dontSendNotification);
    hScrollBar.setCurrentRange(viewStartSec, viewSpanSec, juce::dontSendNotification);
}

void ToneBlobAudioProcessorEditor::fitViewToClip() noexcept {
    auto* src = getPrimaryARASource();
    if (src == nullptr || src->detectedNotes.empty()) return;
    const double sr = std::max(8000.0, src->getSampleRate());
    const double totalSec = std::max(2.0, static_cast<double>(src->getSampleCount()) / sr);
    const double firstSec = static_cast<double>(src->detectedNotes.front().startSample) / sr;
    float lo = 120.0f, hi = 0.0f;
    for (const auto& b : src->detectedNotes) {
        lo = std::min(lo, b.origMidi);
        hi = std::max(hi, b.origMidi);
    }
    viewMinMidi = std::max(32.0f, std::floor(lo - 3.5f));
    viewMaxMidi = std::min(90.0f, std::ceil(hi + 3.5f));
    if (viewMaxMidi - viewMinMidi < 14.0f) {
        const float mid = 0.5f * (viewMinMidi + viewMaxMidi);
        viewMinMidi = mid - 7.0f;
        viewMaxMidi = mid + 7.0f;
    }
    // Always default to a comfortable ~7.5s window so blobs are wide, horizontal & readable!
    viewSpanSec = std::min(totalSec, 7.5);
    viewStartSec = std::clamp(firstSec - 0.3, 0.0, std::max(0.0, totalSec - viewSpanSec));
    updateScrollBar();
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
    double sr = 48000.0;
    if (auto* src = getPrimaryARASource()) {
        sr = std::max(8000.0, src->getSampleRate());
    }
    juce::ignoreUnused(totalSamples);
    const double sSec = static_cast<double>(b.startSample) / sr;
    const double eSec = static_cast<double>(b.endSample) / sr;
    const double span = std::max(0.5, viewSpanSec);
    const float x1 = plot.getX() + static_cast<float>(((sSec - viewStartSec) / span) * plot.getWidth());
    const float x2 = plot.getX() + static_cast<float>(((eSec - viewStartSec) / span) * plot.getWidth());
    const float laneH = plot.getHeight() / std::max(1.0f, maxMidi - minMidi);
    const float cy = juce::jmap(b.targetMidi, minMidi, maxMidi, plot.getBottom(), plot.getY());
    const float halfH = std::clamp(laneH * 0.88f, 9.0f, 22.0f);
    return juce::Rectangle<float>(x1, cy - halfH, std::max(10.0f, x2 - x1), halfH * 2.0f);
}

void ToneBlobAudioProcessorEditor::paint(juce::Graphics& g) {
    const auto params = audioProcessor.readPitchParams();

    // Aluminum-silver Melodyne Studio frame
    g.fillAll(juce::Colour(0xffcfd2d8));

    // Top toolbar
    juce::ColourGradient topGrad(juce::Colour(0xffe6e8ed), 0.0f, 0.0f,
                                 juce::Colour(0xffc9cdd4), 0.0f, kTopBarHeight, false);
    g.setGradientFill(topGrad);
    g.fillRect(0.0f, 0.0f, static_cast<float>(getWidth()), kTopBarHeight);
    g.setColour(juce::Colour(0xff8e949f));
    g.drawHorizontalLine(static_cast<int>(kTopBarHeight) - 1, 0.0f, static_cast<float>(getWidth()));

    const juce::String appTitle = juce::String::fromUTF8("MeL\xe1\xbb\xad" "a-dyne (ARA2)");
    g.setColour(juce::Colour(0xff1e222a));
    g.setFont(juce::Font(15.5f, juce::Font::bold));
    g.drawText(appTitle, 12, 8, 220, 24, juce::Justification::left);

    const auto plot = getEditorPlotBounds();
    auto* src = getPrimaryARASource();
    if (src != nullptr && !src->isAnalyzed) {
        src->analyzeFromHost();
    }
    if (src != nullptr && !autoFitted && !src->detectedNotes.empty()) {
        fitViewToClip();
        autoFitted = true;
    }

    // Time ruler strip
    const juce::Rectangle<float> timeRuler(plot.getX(), kTopBarHeight, plot.getWidth(), kTimeRulerHeight);
    g.setColour(juce::Colour(0xffd6d9df));
    g.fillRect(0.0f, kTopBarHeight, static_cast<float>(getWidth()), kTimeRulerHeight);
    g.setColour(juce::Colour(0xff9aa0ab));
    g.drawHorizontalLine(static_cast<int>(plot.getY()) - 1, 0.0f, static_cast<float>(getWidth()));

    const double stepSec = viewSpanSec > 30.0 ? 5.0 : viewSpanSec > 14.0 ? 2.0 : viewSpanSec > 6.0 ? 1.0 : 0.5;
    const double firstTick = std::floor(viewStartSec / stepSec) * stepSec;
    g.setFont(juce::Font(10.0f, juce::Font::plain));
    for (double t = firstTick; t <= viewStartSec + viewSpanSec + stepSec; t += stepSec) {
        if (t < 0.0) continue;
        const float tx = plot.getX() + static_cast<float>(((t - viewStartSec) / viewSpanSec) * plot.getWidth());
        if (tx < plot.getX() || tx > plot.getRight()) continue;
        g.setColour(juce::Colour(0xff7f8693));
        g.drawVerticalLine(static_cast<int>(tx), timeRuler.getY() + 10.0f, timeRuler.getBottom());
        const int mins = static_cast<int>(t) / 60;
        const double secs = t - mins * 60;
        const juce::String lbl = juce::String(mins) + ":" + (secs < 10.0 ? "0" : "") + juce::String(secs, stepSec < 1.0 ? 1 : 0);
        g.setColour(juce::Colour(0xff373d47));
        g.drawText(lbl, static_cast<int>(tx) + 3, static_cast<int>(timeRuler.getY()) + 2, 44, 14, juce::Justification::left);
    }

    // Main light silver-gray canvas
    g.setColour(juce::Colour(0xffeaecf0));
    g.fillRect(plot);

    // Pitch lanes + left Key/Scale ruler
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

        g.setColour(inScale ? (isRoot ? juce::Colour(0xfff5f6f9) : juce::Colour(0xffeceef2))
                            : juce::Colour(0xffdfe2e8));
        g.fillRect(plot.getX(), yTop, plot.getWidth(), laneH);

        g.setColour(juce::Colour(0xffcdd1d9));
        g.drawHorizontalLine(static_cast<int>(yTop), plot.getX(), plot.getRight());

        const juce::Rectangle<float> keyRect(2.0f, yTop, kRulerWidth - 4.0f, laneH);
        g.setColour(isRoot ? juce::Colour(0xffffffff) : (inScale ? juce::Colour(0xffe7e9ee) : juce::Colour(0xffd2d6de)));
        g.fillRect(keyRect);
        g.setColour(isRoot ? juce::Colour(0xff4a5160) : juce::Colour(0xffaeb4c0));
        g.drawRect(keyRect, isRoot ? 1.2f : 0.6f);

        if (laneH >= 8.5f) {
            g.setColour(isRoot ? juce::Colour(0xff111317) : juce::Colour(0xff4b515e));
            g.setFont(juce::Font(std::clamp(laneH * 0.72f, 8.5f, 11.0f), isRoot ? juce::Font::bold : juce::Font::plain));
            juce::String lbl = juce::String(kNoteNames[pc]);
            if (pc == 0 || isRoot) lbl += juce::String(m / 12 - 1);
            g.drawText(lbl, keyRect.toNearestInt(), juce::Justification::centred);
        }
    }

    // Vertical grid lines matching time ruler ticks
    g.saveState();
    g.reduceClipRegion(plot.toNearestInt());
    for (double t = firstTick; t <= viewStartSec + viewSpanSec + stepSec; t += stepSec) {
        if (t < 0.0) continue;
        const float tx = plot.getX() + static_cast<float>(((t - viewStartSec) / viewSpanSec) * plot.getWidth());
        g.setColour(juce::Colour(0x18000000));
        g.drawVerticalLine(static_cast<int>(tx), plot.getY(), plot.getBottom());
    }

    // Draw organic Melodyne blobs + clean per-note crimson pitch curve (no wild overshoot loops!)
    if (src != nullptr && !src->detectedNotes.empty()) {
        const double totalSamples = std::max(1.0, static_cast<double>(src->getSampleCount()));
        const double sr = std::max(8000.0, src->getSampleRate());

        for (size_t idx = 0; idx < src->detectedNotes.size(); ++idx) {
            const auto& b = src->detectedNotes[idx];
            const auto rect = getBlobBounds(b, totalSamples, plot, viewMinMidi, viewMaxMidi);
            if (rect.getRight() < plot.getX() - 10.0f || rect.getX() > plot.getRight() + 10.0f) continue;

            const bool isSelected = (static_cast<int>(idx) == selectedNoteIndex);
            const bool isOutOfScale = (params.scale != toneblob::ScaleType::Chromatic)
                && !isMidiInCurrentScale(static_cast<int>(std::round(b.targetMidi)), params.keyRoot, params.scale);

            const float cy = rect.getCentreY();
            const float maxHalf = rect.getHeight() * 0.5f;

            // Smooth tapered organic blob envelope
            juce::Path blob;
            const size_t nPts = std::max<size_t>(2, b.envPeaks.size());
            const auto envAt = [&](size_t i) -> float {
                const float raw = b.envPeaks.empty() ? 0.85f : b.envPeaks[std::min(i, b.envPeaks.size() - 1)];
                const float t = nPts > 1 ? static_cast<float>(i) / static_cast<float>(nPts - 1) : 0.5f;
                const float taper = std::sin(juce::MathConstants<float>::pi * t);
                return maxHalf * std::clamp(raw * (0.42f + 0.58f * taper), 0.22f, 1.0f);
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

            // Clean per-note dark-crimson pitch line (NO curved overshoot loops!)
            if (rect.getWidth() >= 14.0f) {
                juce::Path curve;
                const size_t cPts = b.contour.size();
                if (cPts >= 2) {
                    for (size_t i = 0; i < cPts; ++i) {
                        const float t = static_cast<float>(i) / static_cast<float>(cPts - 1);
                        const float px = rect.getX() + t * rect.getWidth();
                        const float midiAt = b.targetMidi + b.contour[i] * (b.modulationPct / 100.0f);
                        const float py = juce::jmap(midiAt, viewMinMidi, viewMaxMidi, plot.getBottom(), plot.getY());
                        if (i == 0) curve.startNewSubPath(px, py);
                        else curve.lineTo(px, py);
                    }
                } else {
                    curve.startNewSubPath(rect.getX(), cy);
                    curve.lineTo(rect.getRight(), cy);
                }
                g.setColour(juce::Colour(0xc8fffcf0));
                g.strokePath(curve, juce::PathStrokeType(2.8f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
                g.setColour(juce::Colour(0xff941404));
                g.strokePath(curve, juce::PathStrokeType(1.45f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
            }
        }

        // Live Cubase playhead cursor line
        const int64_t phSample = src->lastPlayheadSample.load(std::memory_order_relaxed);
        if (phSample >= 0) {
            const double phSec = static_cast<double>(phSample) / sr;
            const float phX = plot.getX() + static_cast<float>(((phSec - viewStartSec) / viewSpanSec) * plot.getWidth());
            if (phX >= plot.getX() && phX <= plot.getRight()) {
                g.setColour(juce::Colour(0xffea6d1e));
                g.drawVerticalLine(static_cast<int>(phX), plot.getY(), plot.getBottom());
            }
        }
    }

    g.restoreState();

    // Borders
    g.setColour(juce::Colour(0xff8e949f));
    g.drawVerticalLine(static_cast<int>(kRulerWidth), plot.getY(), plot.getBottom());
    g.drawHorizontalLine(static_cast<int>(plot.getBottom()), 0.0f, static_cast<float>(getWidth()));

    // Compact aluminum bottom bar
    const float botTop = plot.getBottom() + kScrollBarHeight;
    juce::ColourGradient botGrad(juce::Colour(0xffdcdfe5), 0.0f, botTop,
                                 juce::Colour(0xffc1c5cd), 0.0f, static_cast<float>(getHeight()), false);
    g.setGradientFill(botGrad);
    g.fillRect(0.0f, botTop, static_cast<float>(getWidth()), kBottomStripHeight);
    g.setColour(juce::Colour(0xff8e949f));
    g.drawHorizontalLine(static_cast<int>(botTop), 0.0f, static_cast<float>(getWidth()));

    g.setColour(juce::Colour(0xff2c313b));
    g.setFont(juce::Font(10.5f, juce::Font::bold));
    const char* labels[] = { "Pitch Center", "Pitch Drift", "Formant", "Retune", "Dry / Wet" };
    const int itemW = 152;
    const int startX = std::max(10, (getWidth() - 5 * itemW) / 2);
    for (int i = 0; i < 5; ++i) {
        g.drawText(labels[i], startX + i * itemW, static_cast<int>(botTop) + 3, itemW - 8, 13, juce::Justification::centredLeft);
    }
}

void ToneBlobAudioProcessorEditor::resized() {
    zoomOutBtn.setBounds(230, 9, 28, 22);
    zoomInBtn.setBounds(262, 9, 28, 22);
    fitBtn.setBounds(296, 9, 42, 22);
    resetNotesBtn.setBounds(344, 9, 54, 22);

    keyBox.setBounds(getWidth() - 232, 8, 66, 24);
    scaleBox.setBounds(getWidth() - 158, 8, 146, 24);

    const auto plot = getEditorPlotBounds();
    hScrollBar.setBounds(static_cast<int>(plot.getX()), static_cast<int>(plot.getBottom()),
                         static_cast<int>(plot.getWidth()), static_cast<int>(kScrollBarHeight));

    const int botTop = static_cast<int>(plot.getBottom() + kScrollBarHeight);
    const int itemW = 152;
    const int startX = std::max(10, (getWidth() - 5 * itemW) / 2);
    centerSlider.setBounds(startX + 0 * itemW, botTop + 16, 136, 40);
    driftSlider.setBounds(startX + 1 * itemW, botTop + 16, 136, 40);
    formantSlider.setBounds(startX + 2 * itemW, botTop + 16, 136, 40);
    retuneSlider.setBounds(startX + 3 * itemW, botTop + 16, 136, 40);
    mixSlider.setBounds(startX + 4 * itemW, botTop + 16, 136, 40);
}

void ToneBlobAudioProcessorEditor::mouseDown(const juce::MouseEvent& e) {
    auto* src = getPrimaryARASource();
    if (src == nullptr || src->detectedNotes.empty()) return;
    const auto plot = getEditorPlotBounds();
    if (!plot.contains(e.position)) return;
    const double totalSamples = std::max(1.0, static_cast<double>(src->getSampleCount()));
    selectedNoteIndex = -1;
    draggingNote = false;

    for (int i = static_cast<int>(src->detectedNotes.size()) - 1; i >= 0; --i) {
        auto& b = src->detectedNotes[static_cast<size_t>(i)];
        const auto rect = getBlobBounds(b, totalSamples, plot, viewMinMidi, viewMaxMidi);
        if (rect.expanded(3.0f, 5.0f).contains(e.position)) {
            if (e.mods.isRightButtonDown()) {
                // Right-click note restores original pitch immediately
                b.targetMidi = b.origMidi;
                selectedNoteIndex = i;
                repaint();
                return;
            }
            selectedNoteIndex = i;
            draggingNote = true;
            dragStartMidi = b.targetMidi;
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
        if (rect.expanded(3.0f, 5.0f).contains(e.position)) {
            b.targetMidi = toneblob::OfflinePitchEngine::snapToScale(b.origMidi, params.keyRoot, params.scale);
            selectedNoteIndex = i;
            repaint();
            return;
        }
    }
}

void ToneBlobAudioProcessorEditor::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) {
    if (e.mods.isCommandDown() || e.mods.isCtrlDown()) {
        const float factor = wheel.deltaY > 0.0f ? 0.80f : 1.25f;
        viewSpanSec = std::clamp(viewSpanSec * factor, 1.5, 120.0);
    } else {
        const double deltaSec = (std::abs(wheel.deltaX) > std::abs(wheel.deltaY) ? -wheel.deltaX : -wheel.deltaY) * viewSpanSec * 0.45;
        viewStartSec += deltaSec;
    }
    updateScrollBar();
    repaint();
}
