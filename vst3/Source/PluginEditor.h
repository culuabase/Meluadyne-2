#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"

class ToneBlobAudioProcessorEditor : public juce::AudioProcessorEditor,
                                     public juce::AudioProcessorEditorARAExtension,
                                     private juce::Timer,
                                     private juce::ScrollBar::Listener {
public:
    enum class ToolMode : int {
        Main = 0,
        Pitch,
        Modulation,
        Drift,
        Formant,
        Amplitude,
        Sibilant,
        Timing,
        Attack,
        Split,
        Fade,
        Draw,
        Pan,
        Zoom
    };

    explicit ToneBlobAudioProcessorEditor(ToneBlobAudioProcessor&);
    ~ToneBlobAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed(const juce::KeyPress&) override;

private:
    void timerCallback() override { repaint(); }
    void scrollBarMoved(juce::ScrollBar*, double newRangeStart) override;
    void updateScrollBar() noexcept;
    void fitViewToClip() noexcept;
    void pushUndo();
    void undo();
    void redo();
    void openMenuPopup(int menuIndex);
    void openPitchMacroPopup();
    void openLevelMacroPopup();
    void openVibratoPopup();
    void drawToolIcon(juce::Graphics& g, ToolMode t, juce::Rectangle<float> r, juce::Colour col) const;
    void paintFloatingPalette(juce::Graphics& g) const;
    ToolMode hitTestPalette(juce::Point<float> pt) const noexcept;
    juce::Rectangle<float> getPaletteBounds() const noexcept;
    juce::Rectangle<float> getToolButtonRect(int index) const noexcept;
    int hitTestToolStrip(juce::Point<float> pt) const noexcept;
    int hitTestTransitionArc(juce::Point<float> pt, const std::vector<toneblob::NoteBlob>& notes,
                             const juce::Rectangle<float>& plot, double sr) const noexcept;

    ToneBlobARAAudioSource* getPrimaryARASource() const noexcept;
    juce::Rectangle<float> getEditorPlotBounds() const noexcept;
    juce::Rectangle<float> getBlobBounds(const toneblob::NoteBlob& b, double sr,
                                         const juce::Rectangle<float>& plot) const noexcept;

    ToneBlobAudioProcessor& audioProcessor;
    juce::ComboBox keyBox, scaleBox;
    juce::TextButton trackToggleBtn { "[]" }, pitchMacroBtn { "Pitch%" }, levelMacroBtn { "Level%" }, vibBtn { "Vib" };
    juce::TextButton undoBtn { "<" }, redoBtn { ">" }, zoomOutBtn { "-" }, zoomInBtn { "+" }, fitBtn { "Fit" };
    juce::TextButton menuBtns[5];
    juce::ScrollBar hScrollBar { false };

    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> keyAtt, scaleAtt;

    ToolMode activeTool = ToolMode::Main;
    bool showTrackRail = true;
    int selectedNoteIndex = -1;
    int hoveredNoteIndex = -1;
    int hoveredTransitionIndex = -1;
    int hoveredPaletteIndex = -1;

    // Right-click hold-drag-release palette
    bool paletteOpen = false;
    bool paletteDragged = false;
    juce::Point<float> paletteOrigin;
    juce::Point<float> paletteDownPos;

    // Active drag operation
    enum class DragKind { None, NotePitch, NoteMod, NoteDrift, NoteFormant, NoteAmp, NoteTiming, Transition, DrawCurve, Pan };
    DragKind dragKind = DragKind::None;
    int dragNoteIndex = -1;
    float dragStartY = 0.0f;
    float dragStartX = 0.0f;
    float dragInitVal = 0.0f;
    int64_t dragInitStartSample = 0;
    int64_t dragInitEndSample = 0;
    double dragInitViewStart = 0.0;
    std::vector<toneblob::CurveNode> drawStroke;

    // Viewport state
    double viewStartSec = 0.0;
    double viewSpanSec = 7.5;
    float viewMinMidi = 46.0f;
    float viewMaxMidi = 76.0f;
    bool autoFitted = false;

    // Undo / Redo snapshots
    std::vector<std::vector<toneblob::NoteBlob>> undoStack;
    std::vector<std::vector<toneblob::NoteBlob>> redoStack;

    // Persistent macro settings
    float macroPitchCenter = 85.0f;
    float macroDriftReduce = 35.0f;
    bool macroSnapScale = true;
    float macroQuietUpPct = 35.0f;
    float macroLoudDownPct = 35.0f;
    float vibDepthCents = 42.0f;
    float vibOnsetPct = 38.0f;
    float vibRateHz = 5.5f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ToneBlobAudioProcessorEditor)
};
