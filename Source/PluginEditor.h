#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "PianoRollComponent.h"

// Custom Component (NOT TextButton) so OS Drag-and-Drop to Ableton/FL works reliably on Windows
class DragMidiHandle : public juce::Component
{
public:
    explicit DragMidiHandle(FLRollAudioProcessor& p) : processor(p)
    {
        setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    }

    void paint(juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour(isHovered ? juce::Colour(0xff5b9460) : juce::Colour(0xff4a7a4e));
        g.fillRoundedRectangle(r, 3.0f);
        g.setColour(juce::Colour(0xff233d25));
        g.drawRoundedRectangle(r.reduced(0.5f), 3.0f, 1.0f);

        g.setColour(juce::Colours::white);
        g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        g.drawText("Drag MIDI ->", getLocalBounds(), juce::Justification::centred);
    }

    void mouseEnter(const juce::MouseEvent&) override { isHovered = true; repaint(); }
    void mouseExit(const juce::MouseEvent&) override { isHovered = false; repaint(); }

    void mouseDown(const juce::MouseEvent&) override
    {
        dragStarted = false;
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (!dragStarted && e.getDistanceFromDragStart() > 4)
        {
            dragStarted = true;
            auto file = processor.getModel().exportToTempMidiFile(processor.currentBpm.load());
            if (file.existsAsFile())
            {
                juce::DragAndDropContainer::performExternalDragDropOfFiles({ file.getFullPathName() }, false);
            }
        }
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        dragStarted = false;
    }

private:
    FLRollAudioProcessor& processor;
    bool dragStarted = false;
    bool isHovered = false;
};

class FLRollAudioProcessorEditor : public juce::AudioProcessorEditor,
                                   public juce::DragAndDropContainer
{
public:
    explicit FLRollAudioProcessorEditor(FLRollAudioProcessor&);
    ~FLRollAudioProcessorEditor() override = default;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void syncToolButtons();
    void updateHostedPluginLabel();

    FLRollAudioProcessor& audioProcessor;
    PianoRollComponent pianoRoll;

    // Top Branding + VST3 Host bar
    juce::Label titleLabel;
    juce::TextButton loadVstBtn { "Load VST3 Synth..." };
    juce::TextButton showSynthBtn { "Show Synth UI" };
    juce::TextButton unloadVstBtn { "X" };
    juce::Label hostedNameLabel;
    std::unique_ptr<juce::FileChooser> fileChooser;

    // Main FL24 Toolbar
    juce::TextButton drawBtn { "Draw (P)" };
    juce::TextButton paintBtn { "Paint (B)" };
    juce::TextButton sliceBtn { "Slice (C)" };
    juce::TextButton selectBtn { "Select (E)" };

    juce::ComboBox snapBox;
    juce::ComboBox chordBox;
    juce::ComboBox rootBox;
    juce::ComboBox scaleBox;
    juce::ComboBox barsBox;

    juce::ToggleButton scaleSnapToggle { "Scale Snap" };
    juce::ToggleButton ghostToggle { "Ghosts" };

    juce::TextButton quantizeBtn { "Q" };
    juce::TextButton strumBtn { "Strum" };
    juce::TextButton humanizeBtn { "Human" };
    juce::TextButton undoBtn { "Undo" };
    juce::TextButton clearBtn { "Clear" };

    DragMidiHandle dragMidiBtn;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FLRollAudioProcessorEditor)
};
