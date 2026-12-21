#include "PluginEditor.h"

namespace {
constexpr float kMenuBarH = 22.0f;
constexpr float kToolbarH = 42.0f;
constexpr float kTrackRailW = 144.0f;
constexpr float kColTuneW = 20.0f;
constexpr float kColKeyW = 66.0f;
constexpr float kColClefW = 24.0f;
constexpr float kRulerW = kColTuneW + kColKeyW + kColClefW;
constexpr float kTimeRulerH = 20.0f;
constexpr float kScrollBarH = 12.0f;
const char* kNoteNames[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

constexpr int kNumStripTools = 14;
const ToneBlobAudioProcessorEditor::ToolMode kStripOrder[kNumStripTools] = {
    ToneBlobAudioProcessorEditor::ToolMode::Main,
    ToneBlobAudioProcessorEditor::ToolMode::Pitch,
    ToneBlobAudioProcessorEditor::ToolMode::Modulation,
    ToneBlobAudioProcessorEditor::ToolMode::Drift,
    ToneBlobAudioProcessorEditor::ToolMode::Formant,
    ToneBlobAudioProcessorEditor::ToolMode::Amplitude,
    ToneBlobAudioProcessorEditor::ToolMode::Sibilant,
    ToneBlobAudioProcessorEditor::ToolMode::Timing,
    ToneBlobAudioProcessorEditor::ToolMode::Attack,
    ToneBlobAudioProcessorEditor::ToolMode::Split,
    ToneBlobAudioProcessorEditor::ToolMode::Fade,
    ToneBlobAudioProcessorEditor::ToolMode::Draw,
    ToneBlobAudioProcessorEditor::ToolMode::Pan,
    ToneBlobAudioProcessorEditor::ToolMode::Zoom
};

const int kPaletteRows = 3;
const int kPaletteCols = 6;
const int kPaletteCell = 36;
const int kPaletteGrid[kPaletteRows][kPaletteCols] = {
    { 0, 1, 4, 5, 7, 9 },
    { 12, 2, 11, 10, 8, -1 },
    { 13, 3, -1, 6, -1, -1 }
};
} // namespace

ToneBlobAudioProcessorEditor::ToneBlobAudioProcessorEditor(ToneBlobAudioProcessor& p)
    : AudioProcessorEditor(&p),
      AudioProcessorEditorARAExtension(&p),
      audioProcessor(p) {
    setWantsKeyboardFocus(true);
    setResizable(true, true);
    setResizeLimits(940, 360, 1920, 1080);
    setSize(1080, 480);

    const char* menuNames[5] = { "Settings", "Edit", "Algorithm", "Options", "Help" };
    for (int i = 0; i < 5; ++i) {
        menuBtns[i].setButtonText(menuNames[i]);
        menuBtns[i].setColour(juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
        menuBtns[i].setColour(juce::TextButton::textColourOffId, juce::Colour(0xff232730));
        menuBtns[i].onClick = [this, i] { openMenuPopup(i); };
        addAndMakeVisible(menuBtns[i]);
    }

    auto styleBtn = [this](juce::TextButton& b) {
        b.setColour(juce::TextButton::buttonColourId, juce::Colour(0xffe9ebef));
        b.setColour(juce::TextButton::textColourOffId, juce::Colour(0xff1e222a));
        addAndMakeVisible(b);
    };
    styleBtn(trackToggleBtn);
    styleBtn(pitchMacroBtn);
    styleBtn(levelMacroBtn);
    styleBtn(vibBtn);
    styleBtn(undoBtn);
    styleBtn(redoBtn);
    styleBtn(zoomOutBtn);
    styleBtn(zoomInBtn);
    styleBtn(fitBtn);

    trackToggleBtn.onClick = [this] { showTrackRail = !showTrackRail; resized(); repaint(); };
    pitchMacroBtn.onClick = [this] { openPitchMacroPopup(); };
    levelMacroBtn.onClick = [this] { openLevelMacroPopup(); };
    vibBtn.onClick = [this] { openVibratoPopup(); };
    undoBtn.onClick = [this] { undo(); };
    redoBtn.onClick = [this] { redo(); };
    zoomOutBtn.onClick = [this] { viewSpanSec = std::clamp(viewSpanSec * 1.45, 1.5, 120.0); updateScrollBar(); repaint(); };
    zoomInBtn.onClick  = [this] { viewSpanSec = std::clamp(viewSpanSec / 1.45, 1.5, 120.0); updateScrollBar(); repaint(); };
    fitBtn.onClick     = [this] { fitViewToClip(); repaint(); };

    keyBox.addItemList({"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"}, 1);
    scaleBox.addItemList({"Chromatic","Major","Minor","Pent Maj","Pent Min","Harm Min","Dorian"}, 1);
    addAndMakeVisible(keyBox);
    addAndMakeVisible(scaleBox);

    keyAtt   = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(p.apvts, "key", keyBox);
    scaleAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(p.apvts, "scale", scaleBox);

    hScrollBar.setAutoHide(false);
    hScrollBar.addListener(this);
    addAndMakeVisible(hScrollBar);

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
                if (!sources.empty()) return dynamic_cast<ToneBlobARAAudioSource*>(sources[0]);
            }
        }
    }
    return nullptr;
}

juce::Rectangle<float> ToneBlobAudioProcessorEditor::getEditorPlotBounds() const noexcept {
    const float railW = showTrackRail ? kTrackRailW : 0.0f;
    return juce::Rectangle<float>(
        railW + kRulerW,
        kMenuBarH + kToolbarH + kTimeRulerH,
        std::max(120.0f, static_cast<float>(getWidth()) - railW - kRulerW),
        std::max(80.0f, static_cast<float>(getHeight()) - kMenuBarH - kToolbarH - kTimeRulerH - kScrollBarH)
    );
}

juce::Rectangle<float> ToneBlobAudioProcessorEditor::getToolButtonRect(int index) const noexcept {
    const float startX = 224.0f;
    return juce::Rectangle<float>(startX + static_cast<float>(index) * 26.0f, kMenuBarH + 7.0f, 25.0f, 28.0f);
}

int ToneBlobAudioProcessorEditor::hitTestToolStrip(juce::Point<float> pt) const noexcept {
    for (int i = 0; i < kNumStripTools; ++i) {
        if (getToolButtonRect(i).contains(pt)) return i;
    }
    return -1;
}

juce::Rectangle<float> ToneBlobAudioProcessorEditor::getPaletteBounds() const noexcept {
    const float w = static_cast<float>(kPaletteCols * kPaletteCell);
    const float h = static_cast<float>(kPaletteRows * kPaletteCell);
    const float px = std::clamp(paletteOrigin.x - 18.0f, 8.0f, std::max(8.0f, static_cast<float>(getWidth()) - w - 8.0f));
    const float py = std::clamp(paletteOrigin.y - 18.0f, 8.0f, std::max(8.0f, static_cast<float>(getHeight()) - h - 8.0f));
    return { px, py, w, h };
}

ToneBlobAudioProcessorEditor::ToolMode ToneBlobAudioProcessorEditor::hitTestPalette(juce::Point<float> pt) const noexcept {
    const auto pb = getPaletteBounds();
    if (!pb.contains(pt)) return activeTool;
    const int c = std::clamp(static_cast<int>((pt.x - pb.getX()) / kPaletteCell), 0, kPaletteCols - 1);
    const int r = std::clamp(static_cast<int>((pt.y - pb.getY()) / kPaletteCell), 0, kPaletteRows - 1);
    const int id = kPaletteGrid[r][c];
    if (id >= 0 && id < kNumStripTools) return kStripOrder[id];
    return activeTool;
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
    viewSpanSec = std::min(totalSec, 7.5);
    viewStartSec = std::clamp(firstSec - 0.3, 0.0, std::max(0.0, totalSec - viewSpanSec));
    updateScrollBar();
}

void ToneBlobAudioProcessorEditor::pushUndo() {
    auto* src = getPrimaryARASource();
    if (src == nullptr) return;
    undoStack.push_back(src->detectedNotes);
    if (undoStack.size() > 40) undoStack.erase(undoStack.begin());
    redoStack.clear();
}

void ToneBlobAudioProcessorEditor::undo() {
    auto* src = getPrimaryARASource();
    if (src == nullptr || undoStack.empty()) return;
    redoStack.push_back(src->detectedNotes);
    src->detectedNotes = undoStack.back();
    undoStack.pop_back();
    repaint();
}

void ToneBlobAudioProcessorEditor::redo() {
    auto* src = getPrimaryARASource();
    if (src == nullptr || redoStack.empty()) return;
    undoStack.push_back(src->detectedNotes);
    src->detectedNotes = redoStack.back();
    redoStack.pop_back();
    repaint();
}

void ToneBlobAudioProcessorEditor::openMenuPopup(int menuIndex) {
    juce::PopupMenu m;
    const auto params = audioProcessor.readPitchParams();
    if (menuIndex == 0) {
        m.addItem(1, "Toggle Track List", true, showTrackRail);
        m.addItem(2, "Fit View to Vocal");
    } else if (menuIndex == 1) {
        m.addItem(10, "Undo (Ctrl+Z)", !undoStack.empty());
        m.addItem(11, "Redo (Ctrl+Shift+Z)", !redoStack.empty());
        m.addSeparator();
        m.addItem(12, "Snap All Notes to Scale");
        m.addItem(13, "Flatten Drift & Vibrato (All)");
        m.addItem(14, "Reset All Notes to Original");
    } else if (menuIndex == 2) {
        m.addItem(20, "Melodic (Vocal)", true, true);
        m.addItem(21, "Percussive", true, false);
        m.addItem(22, "Universal", true, false);
    } else if (menuIndex == 3) {
        m.addItem(30, "Correct Pitch Macro...");
        m.addItem(31, "Note Leveling Macro...");
        m.addItem(32, "Tail Vibrato Generator...");
    } else {
        m.addItem(40, "Right-click hold+drag: Tool Palette", false);
        m.addItem(41, "Quick right-click: Main Pointer Tool", false);
        m.addItem(42, "Pitch tool: Yellow line softens transition", false);
        m.addItem(43, "Draw tool: Freehand Vovious pitch line", false);
    }
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&menuBtns[menuIndex]), [this, params](int res) {
        auto* src = getPrimaryARASource();
        if (res == 1) { showTrackRail = !showTrackRail; resized(); repaint(); }
        else if (res == 2) { fitViewToClip(); repaint(); }
        else if (res == 10) undo();
        else if (res == 11) redo();
        else if (res == 12 && src) {
            pushUndo();
            for (auto& b : src->detectedNotes)
                b.targetMidi = toneblob::OfflinePitchEngine::snapToScale(b.origMidi, params.keyRoot, params.scale);
            repaint();
        } else if (res == 13 && src) {
            pushUndo();
            for (auto& b : src->detectedNotes) { b.driftPct = 0.0f; b.modulationPct = 0.0f; }
            repaint();
        } else if (res == 14 && src) {
            pushUndo();
            for (auto& b : src->detectedNotes) {
                b.targetMidi = b.origMidi; b.driftPct = 100.0f; b.modulationPct = 100.0f;
                b.formantShift = 0.0f; b.gainDb = 0.0f; b.transitionSmoothPct = 50.0f;
                b.vibEnabled = false; b.customCurve.clear();
            }
            repaint();
        } else if (res == 30) openPitchMacroPopup();
        else if (res == 31) openLevelMacroPopup();
        else if (res == 32) openVibratoPopup();
    });
}

void ToneBlobAudioProcessorEditor::openPitchMacroPopup() {
    juce::PopupMenu m;
    m.addSectionHeader("Correct Pitch Macro");
    m.addItem(1, "Center 50% (Gentle)");
    m.addItem(2, "Center 85% (Natural)");
    m.addItem(3, "Center 100% (Hard Snap to Scale)");
    m.addSeparator();
    m.addItem(4, "Drift Smooth 50%");
    m.addItem(5, "Flatten Drift 0%");
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&pitchMacroBtn), [this](int res) {
        auto* src = getPrimaryARASource();
        if (!src || res == 0) return;
        const auto params = audioProcessor.readPitchParams();
        pushUndo();
        for (auto& b : src->detectedNotes) {
            if (b.isSibilant) continue;
            const float target = toneblob::OfflinePitchEngine::snapToScale(b.origMidi, params.keyRoot, params.scale);
            if (res == 1) b.targetMidi = b.origMidi + (target - b.origMidi) * 0.50f;
            else if (res == 2) b.targetMidi = b.origMidi + (target - b.origMidi) * 0.85f;
            else if (res == 3) b.targetMidi = target;
            else if (res == 4) b.driftPct = 50.0f;
            else if (res == 5) b.driftPct = 0.0f;
        }
        repaint();
    });
}

void ToneBlobAudioProcessorEditor::openLevelMacroPopup() {
    juce::PopupMenu m;
    m.addSectionHeader("Leveling Macro (Quiet Up / Loud Down)");
    m.addItem(1, "Boost Quiet +30% / Tame Loud -30%");
    m.addItem(2, "Boost Quiet +55% / Tame Loud -45%");
    m.addItem(3, "Boost Quiet +80% (Keep Loud)");
    m.addItem(4, "Tame Loud -60% (Keep Quiet)");
    m.addItem(5, "Reset All Gains (0 dB)");
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&levelMacroBtn), [this](int res) {
        auto* src = getPrimaryARASource();
        if (!src || res == 0 || src->detectedNotes.empty()) return;
        pushUndo();
        if (res == 5) {
            for (auto& b : src->detectedNotes) b.gainDb = 0.0f;
            repaint();
            return;
        }
        float qPct = 30.0f, lPct = 30.0f;
        if (res == 2) { qPct = 55.0f; lPct = 45.0f; }
        else if (res == 3) { qPct = 80.0f; lPct = 0.0f; }
        else if (res == 4) { qPct = 0.0f; lPct = 60.0f; }
        float avgAmp = 0.0f;
        int cnt = 0;
        for (const auto& b : src->detectedNotes) {
            if (!b.envPeaks.empty()) {
                float s = 0.0f; for (float p : b.envPeaks) s += p;
                avgAmp += s / static_cast<float>(b.envPeaks.size()); cnt++;
            }
        }
        avgAmp = cnt > 0 ? std::max(0.05f, avgAmp / static_cast<float>(cnt)) : 0.5f;
        for (auto& b : src->detectedNotes) {
            float noteAmp = avgAmp;
            if (!b.envPeaks.empty()) {
                float s = 0.0f; for (float p : b.envPeaks) s += p;
                noteAmp = std::max(0.05f, s / static_cast<float>(b.envPeaks.size()));
            }
            const float diffDb = 20.0f * std::log10(avgAmp / noteAmp);
            const float amt = diffDb > 0.0f ? (qPct / 100.0f) : (lPct / 100.0f);
            b.gainDb = std::clamp(diffDb * amt, -14.0f, 12.0f);
        }
        repaint();
    });
}

void ToneBlobAudioProcessorEditor::openVibratoPopup() {
    juce::PopupMenu m;
    m.addSectionHeader("Tail Vibrato Generator");
    m.addItem(1, "Natural (38c / 42% / 5.4Hz)");
    m.addItem(2, "Ballad (54c / 32% / 5.1Hz)");
    m.addItem(3, "Pop (30c / 48% / 6.0Hz)");
    m.addItem(4, "R&B (68c / 26% / 6.4Hz)");
    m.addSeparator();
    m.addItem(5, "Disable Vibrato");
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&vibBtn), [this](int res) {
        auto* src = getPrimaryARASource();
        if (!src || res == 0) return;
        pushUndo();
        auto applyTo = [&](toneblob::NoteBlob& b) {
            if (b.isSibilant) return;
            if (res == 5) { b.vibEnabled = false; b.vibDepthCents = 0.0f; return; }
            b.vibEnabled = true;
            if (res == 1) { b.vibDepthCents = 38.0f; b.vibOnsetPct = 42.0f; b.vibRateHz = 5.4f; b.vibNaturalPct = 78.0f; }
            else if (res == 2) { b.vibDepthCents = 54.0f; b.vibOnsetPct = 32.0f; b.vibRateHz = 5.1f; b.vibNaturalPct = 85.0f; }
            else if (res == 3) { b.vibDepthCents = 30.0f; b.vibOnsetPct = 48.0f; b.vibRateHz = 6.0f; b.vibNaturalPct = 55.0f; }
            else if (res == 4) { b.vibDepthCents = 68.0f; b.vibOnsetPct = 26.0f; b.vibRateHz = 6.4f; b.vibNaturalPct = 70.0f; }
        };
        if (selectedNoteIndex >= 0 && static_cast<size_t>(selectedNoteIndex) < src->detectedNotes.size()) {
            applyTo(src->detectedNotes[static_cast<size_t>(selectedNoteIndex)]);
        } else {
            for (auto& b : src->detectedNotes) applyTo(b);
        }
        repaint();
    });
}

void ToneBlobAudioProcessorEditor::drawToolIcon(juce::Graphics& g, ToolMode t, juce::Rectangle<float> r, juce::Colour col) const {
    g.setColour(col);
    const float cx = r.getCentreX();
    const float cy = r.getCentreY();
    juce::Path p;
    switch (t) {
        case ToolMode::Main:
            p.startNewSubPath(cx - 4, cy - 6); p.lineTo(cx - 4, cy + 5); p.lineTo(cx - 1, cy + 2);
            p.lineTo(cx + 2, cy + 6); p.lineTo(cx + 4, cy + 5); p.lineTo(cx + 1, cy + 1); p.lineTo(cx + 5, cy + 1); p.closeSubPath();
            g.fillPath(p); return;
        case ToolMode::Pitch:
            g.drawEllipse(cx - 3.5f, cy - 2.0f, 7.0f, 4.0f, 1.3f);
            g.drawLine(cx, cy - 6.5f, cx, cy - 2.5f, 1.3f);
            g.drawLine(cx, cy + 2.5f, cx, cy + 6.5f, 1.3f);
            return;
        case ToolMode::Modulation:
            p.startNewSubPath(cx - 6, cy); p.quadraticTo(cx - 3, cy - 6, cx, cy); p.quadraticTo(cx + 3, cy + 6, cx + 6, cy);
            g.strokePath(p, juce::PathStrokeType(1.4f)); return;
        case ToolMode::Drift:
            g.drawLine(cx - 6, cy - 4.5f, cx + 6, cy - 4.5f, 1.3f);
            g.drawLine(cx - 6, cy + 4.5f, cx + 6, cy + 4.5f, 1.3f);
            g.drawLine(cx, cy - 4, cx, cy + 4, 1.3f); return;
        case ToolMode::Formant:
            p.startNewSubPath(cx - 5, cy + 4); p.lineTo(cx - 2, cy - 4); p.lineTo(cx + 2, cy - 4); p.lineTo(cx + 5, cy + 4); p.closeSubPath();
            g.strokePath(p, juce::PathStrokeType(1.3f)); return;
        case ToolMode::Amplitude:
            g.fillRect(cx - 5.5f, cy + 1, 2.5f, 4.5f); g.fillRect(cx - 1.2f, cy - 5, 2.5f, 10.5f); g.fillRect(cx + 3.0f, cy - 2, 2.5f, 7.5f); return;
        case ToolMode::Sibilant:
            for (int k = -4; k <= 4; k += 3) g.drawLine(cx + k - 2, cy + 4, cx + k + 2, cy - 4, 1.1f); return;
        case ToolMode::Timing:
            g.drawLine(cx - 6, cy, cx + 6, cy, 1.3f); g.fillEllipse(cx - 2, cy - 2, 4, 4); return;
        case ToolMode::Attack:
            p.startNewSubPath(cx - 4, cy - 5); p.lineTo(cx + 4, cy); p.lineTo(cx - 4, cy + 5); p.closeSubPath();
            g.fillPath(p); return;
        case ToolMode::Split:
            g.drawLine(cx, cy - 6, cx, cy + 6, 1.4f);
            g.drawLine(cx - 5, cy, cx - 2, cy, 1.2f); g.drawLine(cx + 2, cy, cx + 5, cy, 1.2f); return;
        case ToolMode::Fade:
            p.startNewSubPath(cx - 5, cy + 4); p.quadraticTo(cx, cy - 4, cx + 5, cy - 4);
            g.strokePath(p, juce::PathStrokeType(1.4f)); return;
        case ToolMode::Draw:
            g.drawLine(cx - 3.5f, cy + 2.5f, cx + 3.5f, cy - 2.5f, 1.3f);
            g.drawEllipse(cx - 6, cy + 0.5f, 4, 4, 1.2f); g.drawEllipse(cx + 2, cy - 4.5f, 4, 4, 1.2f); return;
        case ToolMode::Pan:
            g.drawRoundedRectangle(cx - 4.5f, cy - 3.5f, 9, 8, 2.5f, 1.3f); return;
        case ToolMode::Zoom:
            g.drawEllipse(cx - 5, cy - 5, 7, 7, 1.3f); g.drawLine(cx + 1, cy + 1, cx + 5.5f, cy + 5.5f, 1.5f); return;
    }
}

void ToneBlobAudioProcessorEditor::paintFloatingPalette(juce::Graphics& g) const {
    const auto pb = getPaletteBounds();
    g.setColour(juce::Colour(0x55000000));
    g.fillRect(pb.translated(2.0f, 3.0f));

    for (int r = 0; r < kPaletteRows; ++r) {
        for (int c = 0; c < kPaletteCols; ++c) {
            const int id = kPaletteGrid[r][c];
            if (id < 0) continue;
            const auto toolId = kStripOrder[id];
            const juce::Rectangle<float> cell(pb.getX() + static_cast<float>(c * kPaletteCell),
                                              pb.getY() + static_cast<float>(r * kPaletteCell),
                                              static_cast<float>(kPaletteCell),
                                              static_cast<float>(kPaletteCell));
            const bool isHov = (id == hoveredPaletteIndex);
            const bool isAct = (toolId == activeTool);
            g.setColour(isHov ? juce::Colour(0xff3c78d8) : isAct ? juce::Colour(0xffffffff) : juce::Colour(0xffe1e3e8));
            g.fillRect(cell);
            g.setColour(isAct ? juce::Colour(0xffe67e32) : juce::Colour(0xff6f7580));
            g.drawRect(cell, isAct ? 1.8f : 0.8f);
            drawToolIcon(g, toolId, cell, isHov ? juce::Colours::white : juce::Colour(0xff1b1e24));
        }
    }
}

juce::Rectangle<float> ToneBlobAudioProcessorEditor::getBlobBounds(
    const toneblob::NoteBlob& b, double sr, const juce::Rectangle<float>& plot) const noexcept {
    const double sSec = static_cast<double>(b.startSample) / std::max(8000.0, sr);
    const double eSec = static_cast<double>(b.endSample) / std::max(8000.0, sr);
    const double span = std::max(0.5, viewSpanSec);
    const float x1 = plot.getX() + static_cast<float>(((sSec - viewStartSec) / span) * plot.getWidth());
    const float x2 = plot.getX() + static_cast<float>(((eSec - viewStartSec) / span) * plot.getWidth());
    const float laneH = plot.getHeight() / std::max(1.0f, viewMaxMidi - viewMinMidi);
    const float cy = juce::jmap(b.targetMidi, viewMinMidi, viewMaxMidi, plot.getBottom(), plot.getY());
    const float halfH = std::clamp(laneH * 0.90f, 9.0f, 22.0f);
    return { x1, cy - halfH, std::max(10.0f, x2 - x1), halfH * 2.0f };
}

int ToneBlobAudioProcessorEditor::hitTestTransitionArc(juce::Point<float> pt,
                                                       const std::vector<toneblob::NoteBlob>& notes,
                                                       const juce::Rectangle<float>& plot, double sr) const noexcept {
    if (notes.size() < 2) return -1;
    for (size_t i = 0; i + 1 < notes.size(); ++i) {
        const auto& a = notes[i];
        const auto& b = notes[i + 1];
        if (static_cast<double>(b.startSample - a.endSample) / std::max(8000.0, sr) > 0.28) continue;
        const auto ra = getBlobBounds(a, sr, plot);
        const auto rb = getBlobBounds(b, sr, plot);
        const juce::Point<float> p0(ra.getRight() - 4.0f, ra.getCentreY());
        const juce::Point<float> p1(rb.getX() + 4.0f, rb.getCentreY());
        const juce::Rectangle<float> box(std::min(p0.x, p1.x) - 8.0f, std::min(p0.y, p1.y) - 10.0f,
                                         std::abs(p1.x - p0.x) + 16.0f, std::abs(p1.y - p0.y) + 20.0f);
        if (box.contains(pt)) return static_cast<int>(i + 1);
    }
    return -1;
}

void ToneBlobAudioProcessorEditor::paint(juce::Graphics& g) {
    const auto params = audioProcessor.readPitchParams();
    g.fillAll(juce::Colour(0xffcfd2d8));

    // 1. Menu Bar
    g.setColour(juce::Colour(0xffdcdfe4));
    g.fillRect(0.0f, 0.0f, static_cast<float>(getWidth()), kMenuBarH);
    g.setColour(juce::Colour(0xffa7acb5));
    g.drawHorizontalLine(static_cast<int>(kMenuBarH) - 1, 0.0f, static_cast<float>(getWidth()));

    const juce::String brand = juce::String::fromUTF8("MeL\xe1\xbb\xad" "a-dyne ");
    g.setColour(juce::Colour(0xff1e222a));
    g.setFont(juce::Font(13.0f, juce::Font::bold));
    g.drawText(brand, getWidth() - 180, 2, 112, 18, juce::Justification::right);
    g.setColour(juce::Colour(0xffd9691e));
    g.setFont(juce::Font(12.5f, juce::Font::plain));
    g.drawText("studio", getWidth() - 68, 2, 58, 18, juce::Justification::left);

    // 2. Main Aluminum Toolbar
    juce::ColourGradient tbGrad(juce::Colour(0xffe7e9ee), 0.0f, kMenuBarH,
                                juce::Colour(0xffc9cdd4), 0.0f, kMenuBarH + kToolbarH, false);
    g.setGradientFill(tbGrad);
    g.fillRect(0.0f, kMenuBarH, static_cast<float>(getWidth()), kToolbarH);
    g.setColour(juce::Colour(0xff8e949f));
    g.drawHorizontalLine(static_cast<int>(kMenuBarH + kToolbarH) - 1, 0.0f, static_cast<float>(getWidth()));

    // Beveled 14-tool strip
    for (int i = 0; i < kNumStripTools; ++i) {
        const auto r = getToolButtonRect(i);
        const bool active = (kStripOrder[i] == activeTool);
        g.setColour(active ? juce::Colour(0xffffffff) : juce::Colour(0xffe1e4e9));
        g.fillRect(r);
        g.setColour(active ? juce::Colour(0xffe06d24) : juce::Colour(0xff8a909b));
        g.drawRect(r, active ? 1.6f : 0.8f);
        drawToolIcon(g, kStripOrder[i], r, active ? juce::Colour(0xff111317) : juce::Colour(0xff2c313b));
    }

    auto* src = getPrimaryARASource();
    if (src != nullptr && !src->isAnalyzed) src->analyzeFromHost();
    if (src != nullptr && !autoFitted && !src->detectedNotes.empty()) { fitViewToClip(); autoFitted = true; }
    const double sr = src ? std::max(8000.0, src->getSampleRate()) : 48000.0;

    // 3. Left Track List Rail (toggleable)
    const float railW = showTrackRail ? kTrackRailW : 0.0f;
    if (showTrackRail) {
        g.setColour(juce::Colour(0xffc9cdd4));
        g.fillRect(0.0f, kMenuBarH + kToolbarH, railW, static_cast<float>(getHeight()) - kMenuBarH - kToolbarH);
        const juce::Rectangle<float> card(4.0f, kMenuBarH + kToolbarH + 24.0f, railW - 8.0f, 38.0f);
        g.setColour(juce::Colour(0xffe3e5ea));
        g.fillRect(card);
        g.setColour(juce::Colour(0xff8e949f));
        g.drawRect(card, 0.8f);
        g.setColour(juce::Colour(0xff1e222a));
        g.setFont(juce::Font(11.5f, juce::Font::bold));
        g.drawText("VOCAL ARA", card.withTrimmedLeft(8.0f).withTrimmedRight(8.0f).withTrimmedTop(4.0f).withHeight(15.0f).toNearestInt(), juce::Justification::left);
        g.setColour(juce::Colour(0xff525966));
        g.setFont(juce::Font(10.0f, juce::Font::plain));
        const int nCount = src ? static_cast<int>(src->detectedNotes.size()) : 0;
        g.drawText(juce::String(nCount) + " notes", card.withTrimmedLeft(8.0f).withTrimmedRight(8.0f).withTrimmedTop(19.0f).withHeight(15.0f).toNearestInt(), juce::Justification::left);
        g.setColour(juce::Colour(0xff8e949f));
        g.drawVerticalLine(static_cast<int>(railW) - 1, kMenuBarH + kToolbarH, static_cast<float>(getHeight()));
    }

    const auto plot = getEditorPlotBounds();

    // 4. Time Ruler
    g.setColour(juce::Colour(0xffd7dae0));
    g.fillRect(railW, kMenuBarH + kToolbarH, static_cast<float>(getWidth()) - railW, kTimeRulerH);
    g.setColour(juce::Colour(0xff9aa0ab));
    g.drawHorizontalLine(static_cast<int>(plot.getY()) - 1, railW, static_cast<float>(getWidth()));

    g.setColour(juce::Colour(0xff3a404b));
    g.setFont(juce::Font(9.5f, juce::Font::bold));
    g.drawText("440", static_cast<int>(railW), static_cast<int>(kMenuBarH + kToolbarH), static_cast<int>(kColTuneW), static_cast<int>(kTimeRulerH), juce::Justification::centred);
    g.drawText("Key/Scale", static_cast<int>(railW + kColTuneW), static_cast<int>(kMenuBarH + kToolbarH), static_cast<int>(kColKeyW), static_cast<int>(kTimeRulerH), juce::Justification::centred);

    const double stepSec = viewSpanSec > 30.0 ? 5.0 : viewSpanSec > 14.0 ? 2.0 : viewSpanSec > 6.0 ? 1.0 : 0.5;
    const double firstTick = std::floor(viewStartSec / stepSec) * stepSec;
    g.setFont(juce::Font(10.0f, juce::Font::plain));
    for (double t = firstTick; t <= viewStartSec + viewSpanSec + stepSec; t += stepSec) {
        if (t < 0.0) continue;
        const float tx = plot.getX() + static_cast<float>(((t - viewStartSec) / viewSpanSec) * plot.getWidth());
        if (tx < plot.getX() || tx > plot.getRight()) continue;
        g.setColour(juce::Colour(0xff7f8693));
        g.drawVerticalLine(static_cast<int>(tx), kMenuBarH + kToolbarH + 10.0f, plot.getY());
        const int mins = static_cast<int>(t) / 60;
        const double secs = t - mins * 60;
        const juce::String lbl = juce::String(mins) + ":" + (secs < 10.0 ? "0" : "") + juce::String(secs, stepSec < 1.0 ? 1 : 0);
        g.setColour(juce::Colour(0xff2c313b));
        g.drawText(lbl, static_cast<int>(tx) + 3, static_cast<int>(kMenuBarH + kToolbarH) + 2, 42, 14, juce::Justification::left);
    }

    // 5. Main Silver-Gray Grid + 3-Column Left Ruler
    g.setColour(juce::Colour(0xffeaecf0));
    g.fillRect(plot);
    g.setColour(juce::Colour(0xffd7dae0));
    g.fillRect(railW, plot.getY(), kRulerW, plot.getHeight());

    const int loInt = static_cast<int>(std::floor(viewMinMidi));
    const int hiInt = static_cast<int>(std::ceil(viewMaxMidi));
    const float laneH = plot.getHeight() / std::max(1.0f, viewMaxMidi - viewMinMidi);
    for (int m = loInt; m <= hiInt; ++m) {
        const float yCenter = juce::jmap(static_cast<float>(m), viewMinMidi, viewMaxMidi, plot.getBottom(), plot.getY());
        const float yTop = yCenter - laneH * 0.5f;
        const int pc = ((m % 12) + 12) % 12;
        const bool isRoot = (pc == params.keyRoot);
        const bool inScale = toneblob::OfflinePitchEngine::isMidiInScale(m, params.keyRoot, params.scale);

        g.setColour(inScale ? (isRoot ? juce::Colour(0xfff5f6f9) : juce::Colour(0xffeceef2)) : juce::Colour(0xffdfe2e8));
        g.fillRect(plot.getX(), yTop, plot.getWidth(), laneH);
        g.setColour(juce::Colour(0xffcdd1d9));
        g.drawHorizontalLine(static_cast<int>(yTop), plot.getX(), plot.getRight());

        // Col 1: tuning tick
        g.setColour(juce::Colour(0xff8e949f));
        g.drawHorizontalLine(static_cast<int>(yCenter), railW + 4.0f, railW + kColTuneW - 4.0f);

        // Col 2: boxed Key/Scale row
        const juce::Rectangle<float> keyRect(railW + kColTuneW, yTop, kColKeyW, laneH);
        g.setColour(isRoot ? juce::Colour(0xffffffff) : (inScale ? juce::Colour(0xffe7e9ee) : juce::Colour(0xffd2d6de)));
        g.fillRect(keyRect);
        g.setColour(isRoot ? juce::Colour(0xff3f4654) : juce::Colour(0xffaeb4c0));
        g.drawRect(keyRect, isRoot ? 1.2f : 0.6f);
        if (laneH >= 8.5f) {
            g.setColour(isRoot ? juce::Colour(0xff111317) : juce::Colour(0xff4b515e));
            g.setFont(juce::Font(std::clamp(laneH * 0.72f, 8.5f, 10.5f), isRoot ? juce::Font::bold : juce::Font::plain));
            g.drawText(kNoteNames[pc], keyRect.toNearestInt(), juce::Justification::centred);
        }

        // Col 3: octave label
        if (pc == 0 && laneH >= 8.0f) {
            g.setColour(juce::Colour(0xff4b515e));
            g.setFont(juce::Font(9.5f, juce::Font::bold));
            g.drawText(juce::String(m / 12 - 1), static_cast<int>(railW + kColTuneW + kColKeyW), static_cast<int>(yTop), static_cast<int>(kColClefW), static_cast<int>(laneH), juce::Justification::centred);
        }
    }

    // 6. Plot Contents (clipped cleanly)
    g.saveState();
    g.reduceClipRegion(plot.toNearestInt());

    for (double t = firstTick; t <= viewStartSec + viewSpanSec + stepSec; t += stepSec) {
        if (t < 0.0) continue;
        const float tx = plot.getX() + static_cast<float>(((t - viewStartSec) / viewSpanSec) * plot.getWidth());
        g.setColour(juce::Colour(0x18000000));
        g.drawVerticalLine(static_cast<int>(tx), plot.getY(), plot.getBottom());
    }

    if (src != nullptr && !src->detectedNotes.empty()) {
        const auto& notes = src->detectedNotes;

        // Note Blobs (NO ghost outlines, NO floating note names/cents!)
        for (size_t i = 0; i < notes.size(); ++i) {
            const auto& b = notes[i];
            const auto rect = getBlobBounds(b, sr, plot);
            if (rect.getRight() < plot.getX() - 10.0f || rect.getX() > plot.getRight() + 10.0f) continue;

            const bool isSel = (static_cast<int>(i) == selectedNoteIndex);
            const bool isOut = !b.isSibilant && (params.scale != toneblob::ScaleType::Chromatic)
                && !toneblob::OfflinePitchEngine::isMidiInScale(static_cast<int>(std::round(b.targetMidi)), params.keyRoot, params.scale);
            const float cy = rect.getCentreY();
            const float gainScale = std::clamp(std::pow(10.0f, b.gainDb / 20.0f), 0.35f, 1.45f);
            const float maxHalf = rect.getHeight() * 0.5f * gainScale;

            juce::Path blob;
            const size_t nPts = std::max<size_t>(2, b.envPeaks.size());
            auto envAt = [&](size_t k) -> float {
                const float raw = b.envPeaks.empty() ? 0.85f : b.envPeaks[std::min(k, b.envPeaks.size() - 1)];
                const float t = nPts > 1 ? static_cast<float>(k) / static_cast<float>(nPts - 1) : 0.5f;
                const float taper = std::sin(juce::MathConstants<float>::pi * t);
                return maxHalf * std::clamp(raw * (0.42f + 0.58f * taper), 0.22f, 1.0f);
            };
            blob.startNewSubPath(rect.getX(), cy - envAt(0));
            for (size_t k = 1; k < nPts; ++k)
                blob.lineTo(rect.getX() + (static_cast<float>(k) / static_cast<float>(nPts - 1)) * rect.getWidth(), cy - envAt(k));
            for (int k = static_cast<int>(nPts) - 1; k >= 0; --k)
                blob.lineTo(rect.getX() + (static_cast<float>(k) / static_cast<float>(nPts - 1)) * rect.getWidth(), cy + envAt(static_cast<size_t>(k)));
            blob.closeSubPath();

            juce::ColourGradient grad(
                b.isSibilant ? juce::Colour(0xff808694) : isOut ? (isSel ? juce::Colour(0xff1e1b5e) : juce::Colour(0xff2a2f78)) : (isSel ? juce::Colour(0xff72084d) : juce::Colour(0xff8f135c)),
                rect.getX(), cy - maxHalf,
                b.isSibilant ? juce::Colour(0xff808694) : isOut ? (isSel ? juce::Colour(0xff1e1b5e) : juce::Colour(0xff2a2f78)) : (isSel ? juce::Colour(0xff72084d) : juce::Colour(0xff8f135c)),
                rect.getX(), cy + maxHalf, false);
            grad.addColour(0.24, b.isSibilant ? juce::Colour(0xffd0d5de) : isOut ? (isSel ? juce::Colour(0xff3137a8) : juce::Colour(0xff3c5ec2)) : (isSel ? juce::Colour(0xffb4125f) : juce::Colour(0xffcc2a5c)));
            grad.addColour(0.50, b.isSibilant ? juce::Colour(0xffe8ebf0) : isOut ? (isSel ? juce::Colour(0xff72d5ff) : juce::Colour(0xffe0f6ff)) : (isSel ? juce::Colour(0xfff06f3e) : juce::Colour(0xfffffadf)));
            grad.addColour(0.76, b.isSibilant ? juce::Colour(0xffd0d5de) : isOut ? (isSel ? juce::Colour(0xff3137a8) : juce::Colour(0xff3c5ec2)) : (isSel ? juce::Colour(0xffb4125f) : juce::Colour(0xffcc2a5c)));
            g.setGradientFill(grad);
            g.fillPath(blob);

            g.setColour(isOut ? (isSel ? juce::Colour(0xff0f172a) : juce::Colour(0xb81e3a8a)) : (isSel ? juce::Colour(0xff3b0711) : juce::Colour(0x706e0c3a)));
            g.strokePath(blob, juce::PathStrokeType(isSel ? 1.5f : 0.85f));
        }

        // Yellow Pitch Transition Arcs (ONLY visible in Pitch Tool!)
        if (activeTool == ToolMode::Pitch) {
            for (size_t i = 0; i + 1 < notes.size(); ++i) {
                const auto& a = notes[i];
                const auto& b = notes[i + 1];
                if (static_cast<double>(b.startSample - a.endSample) / sr > 0.28) continue;
                const auto ra = getBlobBounds(a, sr, plot);
                const auto rb = getBlobBounds(b, sr, plot);
                const float ax = ra.getRight() - 4.0f, ay = ra.getCentreY();
                const float bx = rb.getX() + 4.0f, by = rb.getCentreY();
                const float sm = std::clamp(b.transitionSmoothPct, 0.0f, 100.0f) / 100.0f;
                const float cx1 = ax + (bx - ax) * (0.5f - sm * 0.35f);
                const float cx2 = bx - (bx - ax) * (0.5f - sm * 0.35f);
                const bool hov = (hoveredTransitionIndex == static_cast<int>(i + 1));
                juce::Path arc;
                arc.startNewSubPath(ax, ay);
                arc.cubicTo(cx1, ay, cx2, by, bx, by);
                g.setColour(hov ? juce::Colour(0xebffc832) : juce::Colour(0x8cffa524));
                g.strokePath(arc, juce::PathStrokeType(hov ? 7.5f : 5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                g.setColour(hov ? juce::Colour(0xfffff9c4) : juce::Colour(0xffffea4a));
                g.strokePath(arc, juce::PathStrokeType(hov ? 2.5f : 1.9f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
        }

        // Dark-Crimson Pitch Curve with White Halo + Vovious White Custom Curve
        for (size_t i = 0; i < notes.size(); ++i) {
            const auto& b = notes[i];
            const auto rect = getBlobBounds(b, sr, plot);
            if (rect.getRight() < plot.getX() - 10.0f || rect.getX() > plot.getRight() + 10.0f) continue;
            const auto* prev = i > 0 ? &notes[i - 1] : nullptr;
            const auto* next = i + 1 < notes.size() ? &notes[i + 1] : nullptr;

            if (rect.getWidth() >= 14.0f) {
                juce::Path curve;
                const int steps = std::clamp(static_cast<int>(rect.getWidth() / 3.0f), 10, 48);
                for (int s = 0; s <= steps; ++s) {
                    const float t = static_cast<float>(s) / static_cast<float>(steps);
                    const float px = rect.getX() + t * rect.getWidth();
                    const float dispMidi = toneblob::OfflinePitchEngine::evaluateDisplayedMidi(b, t, sr, prev, next);
                    const float py = juce::jmap(dispMidi, viewMinMidi, viewMaxMidi, plot.getBottom(), plot.getY());
                    if (s == 0) curve.startNewSubPath(px, py);
                    else curve.lineTo(px, py);
                }
                g.setColour(juce::Colour(0xd0fffcf0));
                g.strokePath(curve, juce::PathStrokeType(2.8f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
                g.setColour(juce::Colour(0xff941404));
                g.strokePath(curve, juce::PathStrokeType(1.45f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
            }

            // Vovious-style white custom line & hollow circle nodes (○)
            if (b.customCurve.size() >= 2) {
                juce::Path wp;
                for (size_t k = 0; k < b.customCurve.size(); ++k) {
                    const float px = rect.getX() + b.customCurve[k].t * rect.getWidth();
                    const float py = juce::jmap(b.targetMidi + b.customCurve[k].offset, viewMinMidi, viewMaxMidi, plot.getBottom(), plot.getY());
                    if (k == 0) wp.startNewSubPath(px, py); else wp.lineTo(px, py);
                }
                g.setColour(juce::Colours::white);
                g.strokePath(wp, juce::PathStrokeType(2.0f));
                for (const auto& nd : b.customCurve) {
                    const float px = rect.getX() + nd.t * rect.getWidth();
                    const float py = juce::jmap(b.targetMidi + nd.offset, viewMinMidi, viewMaxMidi, plot.getBottom(), plot.getY());
                    g.setColour(juce::Colour(0xff262930)); g.fillEllipse(px - 4.0f, py - 4.0f, 8.0f, 8.0f);
                    g.setColour(juce::Colours::white); g.drawEllipse(px - 4.0f, py - 4.0f, 8.0f, 8.0f, 1.5f);
                }
            }
        }

        // Live freehand Draw preview stroke
        if (dragKind == DragKind::DrawCurve && dragNoteIndex >= 0 && static_cast<size_t>(dragNoteIndex) < notes.size() && drawStroke.size() >= 2) {
            const auto& b = notes[static_cast<size_t>(dragNoteIndex)];
            const auto rect = getBlobBounds(b, sr, plot);
            juce::Path wp;
            for (size_t k = 0; k < drawStroke.size(); ++k) {
                const float px = rect.getX() + drawStroke[k].t * rect.getWidth();
                const float py = juce::jmap(b.targetMidi + drawStroke[k].offset, viewMinMidi, viewMaxMidi, plot.getBottom(), plot.getY());
                if (k == 0) wp.startNewSubPath(px, py); else wp.lineTo(px, py);
            }
            g.setColour(juce::Colours::white);
            g.strokePath(wp, juce::PathStrokeType(2.2f));
        }

        // Live Cubase playhead cursor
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

    // Borders around ruler
    g.setColour(juce::Colour(0xff8e949f));
    g.drawVerticalLine(static_cast<int>(railW + kRulerW), plot.getY(), plot.getBottom());
    g.drawHorizontalLine(static_cast<int>(plot.getBottom()), railW, static_cast<float>(getWidth()));

    // 7. Right-click hold-drag-release Floating Tool Palette
    if (paletteOpen) paintFloatingPalette(g);
}

void ToneBlobAudioProcessorEditor::resized() {
    int mx = 6;
    for (int i = 0; i < 5; ++i) { menuBtns[i].setBounds(mx, 1, 66, static_cast<int>(kMenuBarH) - 2); mx += 66; }

    const int ty = static_cast<int>(kMenuBarH) + 8;
    trackToggleBtn.setBounds(8, ty, 30, 26);
    keyBox.setBounds(44, ty, 58, 26);
    scaleBox.setBounds(106, ty, 110, 26);

    const int rx = 224 + kNumStripTools * 26 + 10;
    pitchMacroBtn.setBounds(rx, ty, 54, 26);
    levelMacroBtn.setBounds(rx + 58, ty, 54, 26);
    vibBtn.setBounds(rx + 116, ty, 38, 26);

    const int endX = getWidth() - 10;
    fitBtn.setBounds(endX - 38, ty, 38, 26);
    zoomInBtn.setBounds(endX - 66, ty, 26, 26);
    zoomOutBtn.setBounds(endX - 94, ty, 26, 26);
    redoBtn.setBounds(endX - 124, ty, 26, 26);
    undoBtn.setBounds(endX - 152, ty, 26, 26);

    const auto plot = getEditorPlotBounds();
    hScrollBar.setBounds(static_cast<int>(plot.getX()), static_cast<int>(plot.getBottom()),
                         static_cast<int>(plot.getWidth()), static_cast<int>(kScrollBarH));
}

void ToneBlobAudioProcessorEditor::mouseMove(const juce::MouseEvent& e) {
    if (paletteOpen) return;
    auto* src = getPrimaryARASource();
    if (!src) return;
    const auto plot = getEditorPlotBounds();
    const double sr = std::max(8000.0, src->getSampleRate());
    if (activeTool == ToolMode::Pitch && plot.contains(e.position)) {
        hoveredTransitionIndex = hitTestTransitionArc(e.position, src->detectedNotes, plot, sr);
    } else {
        hoveredTransitionIndex = -1;
    }
    hoveredNoteIndex = -1;
    for (int i = static_cast<int>(src->detectedNotes.size()) - 1; i >= 0; --i) {
        if (getBlobBounds(src->detectedNotes[static_cast<size_t>(i)], sr, plot).expanded(2.0f, 4.0f).contains(e.position)) {
            hoveredNoteIndex = i; break;
        }
    }
}

void ToneBlobAudioProcessorEditor::mouseDown(const juce::MouseEvent& e) {
    // Toolbar icon click
    const int toolIdx = hitTestToolStrip(e.position);
    if (toolIdx >= 0 && !e.mods.isRightButtonDown()) {
        activeTool = kStripOrder[toolIdx];
        hoveredTransitionIndex = -1;
        repaint();
        return;
    }

    // Right-click opens hold-drag-release Floating Tool Palette immediately!
    if (e.mods.isRightButtonDown()) {
        paletteOpen = true;
        paletteDragged = false;
        paletteOrigin = e.position;
        paletteDownPos = e.position;
        hoveredPaletteIndex = -1;
        repaint();
        return;
    }

    auto* src = getPrimaryARASource();
    if (!src) return;
    const auto plot = getEditorPlotBounds();
    if (!plot.contains(e.position)) return;
    const double sr = std::max(8000.0, src->getSampleRate());

    if (activeTool == ToolMode::Zoom) {
        viewSpanSec = std::clamp(viewSpanSec * (e.mods.isAltDown() ? 1.35 : 0.74), 1.5, 120.0);
        updateScrollBar(); repaint(); return;
    }
    if (activeTool == ToolMode::Pan) {
        dragKind = DragKind::Pan; dragStartX = e.position.x; dragInitViewStart = viewStartSec; return;
    }

    // Pitch tool yellow transition arc drag
    if (activeTool == ToolMode::Pitch) {
        const int tIdx = hitTestTransitionArc(e.position, src->detectedNotes, plot, sr);
        if (tIdx >= 0) {
            pushUndo();
            dragKind = DragKind::Transition;
            dragNoteIndex = tIdx;
            dragStartY = e.position.y;
            dragInitVal = src->detectedNotes[static_cast<size_t>(tIdx)].transitionSmoothPct;
            return;
        }
    }

    // Note hit test
    selectedNoteIndex = -1;
    for (int i = static_cast<int>(src->detectedNotes.size()) - 1; i >= 0; --i) {
        auto& b = src->detectedNotes[static_cast<size_t>(i)];
        const auto rect = getBlobBounds(b, sr, plot);
        if (rect.expanded(3.0f, 5.0f).contains(e.position)) {
            selectedNoteIndex = i;
            dragNoteIndex = i;
            dragStartX = e.position.x;
            dragStartY = e.position.y;

            if (activeTool == ToolMode::Split) {
                const float frac = std::clamp((e.position.x - rect.getX()) / std::max(1.0f, rect.getWidth()), 0.15f, 0.85f);
                pushUndo();
                toneblob::NoteBlob right = b;
                const int64_t splitSample = b.startSample + static_cast<int64_t>(static_cast<double>(b.endSample - b.startSample) * frac);
                b.endSample = splitSample;
                right.startSample = splitSample;
                right.customCurve.clear();
                src->detectedNotes.insert(src->detectedNotes.begin() + i + 1, right);
                repaint();
                return;
            }
            if (activeTool == ToolMode::Draw) {
                pushUndo();
                dragKind = DragKind::DrawCurve;
                drawStroke.clear();
                const float t = std::clamp((e.position.x - rect.getX()) / std::max(1.0f, rect.getWidth()), 0.0f, 1.0f);
                const float mAt = juce::jmap(e.position.y, plot.getBottom(), plot.getY(), viewMinMidi, viewMaxMidi);
                drawStroke.push_back({ t, std::clamp(mAt - b.targetMidi, -4.0f, 4.0f) });
                repaint();
                return;
            }
            pushUndo();
            if (activeTool == ToolMode::Modulation) { dragKind = DragKind::NoteMod; dragInitVal = b.modulationPct; }
            else if (activeTool == ToolMode::Drift) { dragKind = DragKind::NoteDrift; dragInitVal = b.driftPct; }
            else if (activeTool == ToolMode::Formant) { dragKind = DragKind::NoteFormant; dragInitVal = b.formantShift; }
            else if (activeTool == ToolMode::Amplitude) { dragKind = DragKind::NoteAmp; dragInitVal = b.gainDb; }
            else if (activeTool == ToolMode::Timing) { dragKind = DragKind::NoteTiming; dragInitStartSample = b.startSample; dragInitEndSample = b.endSample; }
            else { dragKind = DragKind::NotePitch; dragInitVal = b.targetMidi; }
            repaint();
            return;
        }
    }
    repaint();
}

void ToneBlobAudioProcessorEditor::mouseDrag(const juce::MouseEvent& e) {
    if (paletteOpen) {
        if (e.position.getDistanceFrom(paletteDownPos) >= 5.0f) paletteDragged = true;
        const auto pb = getPaletteBounds();
        hoveredPaletteIndex = -1;
        if (pb.contains(e.position)) {
            const int c = std::clamp(static_cast<int>((e.position.x - pb.getX()) / kPaletteCell), 0, kPaletteCols - 1);
            const int r = std::clamp(static_cast<int>((e.position.y - pb.getY()) / kPaletteCell), 0, kPaletteRows - 1);
            hoveredPaletteIndex = kPaletteGrid[r][c];
        }
        repaint();
        return;
    }

    auto* src = getPrimaryARASource();
    if (!src || dragKind == DragKind::None) return;
    const auto plot = getEditorPlotBounds();
    const double sr = std::max(8000.0, src->getSampleRate());

    if (dragKind == DragKind::Pan) {
        const double dxSec = (static_cast<double>(dragStartX - e.position.x) / std::max(1.0, static_cast<double>(plot.getWidth()))) * viewSpanSec;
        viewStartSec = dragInitViewStart + dxSec;
        updateScrollBar(); repaint(); return;
    }
    if (dragNoteIndex < 0 || static_cast<size_t>(dragNoteIndex) >= src->detectedNotes.size()) return;
    auto& b = src->detectedNotes[static_cast<size_t>(dragNoteIndex)];
    const float dy = dragStartY - e.position.y;

    if (dragKind == DragKind::NotePitch) {
        const float pxPerSemi = plot.getHeight() / std::max(1.0f, viewMaxMidi - viewMinMidi);
        const float fine = e.mods.isShiftDown() ? 0.25f : 1.0f;
        float nextMidi = std::clamp(dragInitVal + (dy / std::max(4.0f, pxPerSemi)) * fine, 36.0f, 88.0f);
        if (!e.mods.isShiftDown() && !e.mods.isAltDown()) {
            const auto params = audioProcessor.readPitchParams();
            nextMidi = toneblob::OfflinePitchEngine::snapToScale(nextMidi, params.keyRoot, params.scale);
        }
        b.targetMidi = nextMidi;
    } else if (dragKind == DragKind::NoteMod) {
        b.modulationPct = std::clamp(dragInitVal + dy * 1.4f, 0.0f, 200.0f);
    } else if (dragKind == DragKind::NoteDrift) {
        b.driftPct = std::clamp(dragInitVal + dy * 1.4f, 0.0f, 200.0f);
    } else if (dragKind == DragKind::NoteFormant) {
        b.formantShift = std::clamp(dragInitVal + dy * 0.12f, -12.0f, 12.0f);
    } else if (dragKind == DragKind::NoteAmp) {
        b.gainDb = std::clamp(dragInitVal + dy * 0.18f, -18.0f, 12.0f);
    } else if (dragKind == DragKind::NoteTiming) {
        const double dSec = (static_cast<double>(e.position.x - dragStartX) / std::max(1.0, static_cast<double>(plot.getWidth()))) * viewSpanSec;
        const int64_t dSamp = static_cast<int64_t>(dSec * sr);
        b.startSample = std::max<int64_t>(0, dragInitStartSample + dSamp);
        b.endSample = std::max<int64_t>(b.startSample + 256, dragInitEndSample + dSamp);
    } else if (dragKind == DragKind::Transition) {
        b.transitionSmoothPct = std::clamp(dragInitVal + dy * 0.8f, 0.0f, 100.0f);
    } else if (dragKind == DragKind::DrawCurve) {
        const auto rect = getBlobBounds(b, sr, plot);
        const float t = std::clamp((e.position.x - rect.getX()) / std::max(1.0f, rect.getWidth()), 0.0f, 1.0f);
        const float mAt = juce::jmap(e.position.y, plot.getBottom(), plot.getY(), viewMinMidi, viewMaxMidi);
        drawStroke.push_back({ t, std::clamp(mAt - b.targetMidi, -4.0f, 4.0f) });
    }
    repaint();
}

void ToneBlobAudioProcessorEditor::mouseUp(const juce::MouseEvent& e) {
    if (paletteOpen) {
        if (paletteDragged) {
            activeTool = hitTestPalette(e.position);
        } else {
            // Quick single right-click (no drag) returns immediately to Main pointer tool!
            activeTool = ToolMode::Main;
        }
        paletteOpen = false;
        paletteDragged = false;
        hoveredPaletteIndex = -1;
        repaint();
        return;
    }

    if (dragKind == DragKind::DrawCurve && dragNoteIndex >= 0 && drawStroke.size() >= 2) {
        if (auto* src = getPrimaryARASource()) {
            if (static_cast<size_t>(dragNoteIndex) < src->detectedNotes.size()) {
                std::sort(drawStroke.begin(), drawStroke.end(), [](const auto& a, const auto& b) { return a.t < b.t; });
                std::vector<toneblob::CurveNode> kept;
                kept.push_back(drawStroke.front());
                for (size_t i = 1; i + 1 < drawStroke.size(); ++i) {
                    if (drawStroke[i].t - kept.back().t >= 0.045f) kept.push_back(drawStroke[i]);
                }
                if (drawStroke.back().t > kept.back().t + 0.01f) kept.push_back(drawStroke.back());
                src->detectedNotes[static_cast<size_t>(dragNoteIndex)].customCurve = std::move(kept);
            }
        }
        drawStroke.clear();
    }
    dragKind = DragKind::None;
    dragNoteIndex = -1;
    repaint();
}

void ToneBlobAudioProcessorEditor::mouseDoubleClick(const juce::MouseEvent& e) {
    auto* src = getPrimaryARASource();
    if (!src) return;
    const auto plot = getEditorPlotBounds();
    const double sr = std::max(8000.0, src->getSampleRate());
    const auto params = audioProcessor.readPitchParams();
    for (int i = static_cast<int>(src->detectedNotes.size()) - 1; i >= 0; --i) {
        auto& b = src->detectedNotes[static_cast<size_t>(i)];
        if (getBlobBounds(b, sr, plot).expanded(3.0f, 5.0f).contains(e.position)) {
            pushUndo();
            b.targetMidi = toneblob::OfflinePitchEngine::snapToScale(b.origMidi, params.keyRoot, params.scale);
            selectedNoteIndex = i;
            repaint();
            return;
        }
    }
}

void ToneBlobAudioProcessorEditor::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) {
    if (e.mods.isCommandDown() || e.mods.isCtrlDown()) {
        viewSpanSec = std::clamp(viewSpanSec * (wheel.deltaY > 0.0f ? 0.80 : 1.25), 1.5, 120.0);
    } else {
        viewStartSec += (std::abs(wheel.deltaX) > std::abs(wheel.deltaY) ? -wheel.deltaX : -wheel.deltaY) * viewSpanSec * 0.45;
    }
    updateScrollBar();
    repaint();
}

bool ToneBlobAudioProcessorEditor::keyPressed(const juce::KeyPress& key) {
    if (key.getModifiers().isCommandDown() || key.getModifiers().isCtrlDown()) {
        if (key.getKeyCode() == 'Z') {
            if (key.getModifiers().isShiftDown()) redo(); else undo();
            return true;
        }
    }
    const char c = static_cast<char>(key.getTextCharacter());
    if (c == '1') activeTool = ToolMode::Main;
    else if (c == '2') activeTool = ToolMode::Pitch;
    else if (c == '3') activeTool = ToolMode::Formant;
    else if (c == '4') activeTool = ToolMode::Amplitude;
    else if (c == '5') activeTool = ToolMode::Timing;
    else if (c == '6') activeTool = ToolMode::Split;
    else if (c == '7' || c == 'l' || c == 'L') activeTool = ToolMode::Draw;
    else return false;
    repaint();
    return true;
}
