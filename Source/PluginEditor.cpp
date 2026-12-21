#include "PluginEditor.h"

FLRollAudioProcessorEditor::FLRollAudioProcessorEditor(FLRollAudioProcessor& p)
    : AudioProcessorEditor(&p),
      audioProcessor(p),
      pianoRoll(p),
      dragMidiBtn(p)
{
    setSize(1160, 720);
    setResizable(true, true);
    setResizeLimits(880, 520, 2400, 1400);

    addAndMakeVisible(pianoRoll);

    auto styleBtn = [](juce::TextButton& b, juce::Colour bg = juce::Colour(0xff38424a)) {
        b.setColour(juce::TextButton::buttonColourId, bg);
        b.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xffff9922));
        b.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffdce4ea));
        b.setColour(juce::TextButton::textColourOnId, juce::Colour(0xff14181c));
    };

    auto styleCombo = [](juce::ComboBox& c) {
        c.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff232a30));
        c.setColour(juce::ComboBox::textColourId, juce::Colour(0xffdce4ea));
        c.setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff161b1f));
        c.setColour(juce::ComboBox::arrowColourId, juce::Colour(0xff9aa8b3));
    };

    // Branding Header
    titleLabel.setText("PianoRoll FL by Rabiee Ahmad", juce::dontSendNotification);
    titleLabel.setFont(juce::Font(juce::FontOptions(15.0f, juce::Font::bold)));
    titleLabel.setColour(juce::Label::textColourId, juce::Colour(0xffffb347));
    addAndMakeVisible(titleLabel);

    hostedNameLabel.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::plain)));
    hostedNameLabel.setColour(juce::Label::textColourId, juce::Colour(0xffa3d9a5));
    hostedNameLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(hostedNameLabel);

    styleBtn(loadVstBtn, juce::Colour(0xff3e505e));
    styleBtn(showSynthBtn, juce::Colour(0xff38424a));
    styleBtn(unloadVstBtn, juce::Colour(0xff6b3535));
    addAndMakeVisible(loadVstBtn);
    addAndMakeVisible(showSynthBtn);
    addAndMakeVisible(unloadVstBtn);

    loadVstBtn.onClick = [this] {
        juce::File defaultVstDir("C:\\Program Files\\Common Files\\VST3");
        if (!defaultVstDir.exists())
            defaultVstDir = juce::File::getSpecialLocation(juce::File::userHomeDirectory);

        fileChooser = std::make_unique<juce::FileChooser>(
            "Select a VST3 Synth (.vst3)", defaultVstDir, "*.vst3");

        auto flags = juce::FileBrowserComponent::openMode
                   | juce::FileBrowserComponent::canSelectFiles
                   | juce::FileBrowserComponent::canSelectDirectories;

        fileChooser->launchAsync(flags, [this](const juce::FileChooser& fc) {
            auto chosen = fc.getResult();
            if (chosen.exists())
            {
                auto err = audioProcessor.loadHostedVST3(chosen);
                if (err.isNotEmpty())
                    juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::WarningIcon,
                                                           "Could Not Load VST3", err);
                updateHostedPluginLabel();
            }
        });
    };

    showSynthBtn.onClick = [this] {
        audioProcessor.toggleHostedPluginEditor();
    };

    unloadVstBtn.onClick = [this] {
        audioProcessor.unloadHostedVST3();
        updateHostedPluginLabel();
    };

    updateHostedPluginLabel();

    // Main Toolbar
    for (auto* b : { &drawBtn, &paintBtn, &sliceBtn, &selectBtn, &quantizeBtn, &strumBtn, &humanizeBtn, &undoBtn, &clearBtn })
    {
        styleBtn(*b);
        addAndMakeVisible(*b);
    }

    addAndMakeVisible(dragMidiBtn);

    drawBtn.onClick   = [this] { pianoRoll.toolMode = ToolMode::Draw; syncToolButtons(); };
    paintBtn.onClick  = [this] { pianoRoll.toolMode = ToolMode::Paint; syncToolButtons(); };
    sliceBtn.onClick  = [this] { pianoRoll.toolMode = ToolMode::Slice; syncToolButtons(); };
    selectBtn.onClick = [this] { pianoRoll.toolMode = ToolMode::Select; syncToolButtons(); };
    pianoRoll.onToolChanged = [this] { syncToolButtons(); };

    snapBox.addItem("1/4", 1);
    snapBox.addItem("1/8", 2);
    snapBox.addItem("1/16", 3);
    snapBox.addItem("1/32", 4);
    snapBox.addItem("1/12 (Tri)", 5);
    snapBox.addItem("None", 6);
    snapBox.setSelectedId(3, juce::dontSendNotification);
    snapBox.onChange = [this] {
        switch (snapBox.getSelectedId())
        {
            case 1: pianoRoll.snapBeats = 1.0; break;
            case 2: pianoRoll.snapBeats = 0.5; break;
            case 3: pianoRoll.snapBeats = 0.25; break;
            case 4: pianoRoll.snapBeats = 0.125; break;
            case 5: pianoRoll.snapBeats = 1.0 / 3.0; break;
            default: pianoRoll.snapBeats = 0.0; break;
        }
        pianoRoll.repaint();
    };
    styleCombo(snapBox);
    addAndMakeVisible(snapBox);

    chordBox.addItem("Note", 1);
    chordBox.addItem("Major", 2);
    chordBox.addItem("Minor", 3);
    chordBox.addItem("Maj7", 4);
    chordBox.addItem("Min7", 5);
    chordBox.addItem("Dom7", 6);
    chordBox.addItem("Sus2", 7);
    chordBox.addItem("Sus4", 8);
    chordBox.addItem("Add9", 9);
    chordBox.addItem("Power 5", 10);
    chordBox.setSelectedId(1, juce::dontSendNotification);
    chordBox.onChange = [this] {
        pianoRoll.chordStamp = static_cast<ChordStamp>(chordBox.getSelectedId() - 1);
    };
    styleCombo(chordBox);
    addAndMakeVisible(chordBox);

    const char* roots[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    for (int i = 0; i < 12; ++i) rootBox.addItem(roots[i], i + 1);
    rootBox.setSelectedId(audioProcessor.scaleRoot.load() + 1, juce::dontSendNotification);
    rootBox.onChange = [this] {
        audioProcessor.scaleRoot.store(rootBox.getSelectedId() - 1);
        pianoRoll.repaint();
    };
    styleCombo(rootBox);
    addAndMakeVisible(rootBox);

    scaleBox.addItem("Chromatic", 1);
    scaleBox.addItem("Major", 2);
    scaleBox.addItem("Natural Minor", 3);
    scaleBox.addItem("Harmonic Minor", 4);
    scaleBox.addItem("Dorian", 5);
    scaleBox.addItem("Phrygian", 6);
    scaleBox.addItem("Pentatonic Min", 7);
    scaleBox.setSelectedId(audioProcessor.scaleType.load() + 1, juce::dontSendNotification);
    scaleBox.onChange = [this] {
        audioProcessor.scaleType.store(scaleBox.getSelectedId() - 1);
        pianoRoll.repaint();
    };
    styleCombo(scaleBox);
    addAndMakeVisible(scaleBox);

    barsBox.addItem("1 Bar", 1);
    barsBox.addItem("2 Bars", 2);
    barsBox.addItem("4 Bars", 4);
    barsBox.addItem("8 Bars", 8);
    barsBox.addItem("16 Bars", 16);
    barsBox.setSelectedId(audioProcessor.loopBars.load(), juce::dontSendNotification);
    barsBox.onChange = [this] {
        audioProcessor.loopBars.store(barsBox.getSelectedId());
        pianoRoll.repaint();
    };
    styleCombo(barsBox);
    addAndMakeVisible(barsBox);

    scaleSnapToggle.setToggleState(audioProcessor.snapToScale.load(), juce::dontSendNotification);
    scaleSnapToggle.setColour(juce::ToggleButton::textColourId, juce::Colour(0xffdce4ea));
    scaleSnapToggle.onClick = [this] {
        audioProcessor.snapToScale.store(scaleSnapToggle.getToggleState());
    };
    addAndMakeVisible(scaleSnapToggle);

    ghostToggle.setToggleState(audioProcessor.showGhostNotes.load(), juce::dontSendNotification);
    ghostToggle.setColour(juce::ToggleButton::textColourId, juce::Colour(0xffdce4ea));
    ghostToggle.onClick = [this] {
        audioProcessor.showGhostNotes.store(ghostToggle.getToggleState());
        pianoRoll.repaint();
    };
    addAndMakeVisible(ghostToggle);

    quantizeBtn.onClick = [this] {
        audioProcessor.getModel().quantizeNotes(pianoRoll.snapBeats);
        audioProcessor.syncGhostNotes();
        pianoRoll.repaint();
    };

    strumBtn.onClick = [this] {
        audioProcessor.getModel().strumNotes(0.04);
        audioProcessor.syncGhostNotes();
        pianoRoll.repaint();
    };

    humanizeBtn.onClick = [this] {
        audioProcessor.getModel().humanizeVelocities(0.12f);
        audioProcessor.syncGhostNotes();
        pianoRoll.repaint();
    };

    undoBtn.onClick = [this] {
        audioProcessor.getModel().undo();
        audioProcessor.syncGhostNotes();
        pianoRoll.repaint();
    };

    clearBtn.onClick = [this] {
        audioProcessor.getModel().clearAll();
        audioProcessor.syncGhostNotes();
        pianoRoll.repaint();
    };

    syncToolButtons();
}

void FLRollAudioProcessorEditor::syncToolButtons()
{
    drawBtn.setToggleState(pianoRoll.toolMode == ToolMode::Draw, juce::dontSendNotification);
    paintBtn.setToggleState(pianoRoll.toolMode == ToolMode::Paint, juce::dontSendNotification);
    sliceBtn.setToggleState(pianoRoll.toolMode == ToolMode::Slice, juce::dontSendNotification);
    selectBtn.setToggleState(pianoRoll.toolMode == ToolMode::Select, juce::dontSendNotification);
}

void FLRollAudioProcessorEditor::updateHostedPluginLabel()
{
    bool loaded = audioProcessor.hasHostedPlugin();
    hostedNameLabel.setText(loaded ? ("Synth: " + audioProcessor.getHostedPluginName()) : "No Synth Loaded",
                            juce::dontSendNotification);
    showSynthBtn.setEnabled(loaded);
    unloadVstBtn.setEnabled(loaded);
}

void FLRollAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff2c343b));
    // Top branding header background
    g.setColour(juce::Colour(0xff1f262c));
    g.fillRect(0, 0, getWidth(), 34);
    g.setColour(juce::Colour(0xff14181c));
    g.drawHorizontalLine(34, 0.0f, static_cast<float>(getWidth()));
    g.drawHorizontalLine(76, 0.0f, static_cast<float>(getWidth()));
}

void FLRollAudioProcessorEditor::resized()
{
    auto area = getLocalBounds();

    // Row 1: Branding + VST3 Synth Host controls
    auto header = area.removeFromTop(34).reduced(8, 5);
    titleLabel.setBounds(header.removeFromLeft(280));
    unloadVstBtn.setBounds(header.removeFromRight(26)); header.removeFromRight(4);
    showSynthBtn.setBounds(header.removeFromRight(104)); header.removeFromRight(4);
    loadVstBtn.setBounds(header.removeFromRight(126)); header.removeFromRight(8);
    hostedNameLabel.setBounds(header);

    // Row 2: FL24 Toolbar
    auto toolbar = area.removeFromTop(42).reduced(6, 7);
    drawBtn.setBounds(toolbar.removeFromLeft(62)); toolbar.removeFromLeft(3);
    paintBtn.setBounds(toolbar.removeFromLeft(64)); toolbar.removeFromLeft(3);
    sliceBtn.setBounds(toolbar.removeFromLeft(60)); toolbar.removeFromLeft(3);
    selectBtn.setBounds(toolbar.removeFromLeft(66)); toolbar.removeFromLeft(8);

    snapBox.setBounds(toolbar.removeFromLeft(68)); toolbar.removeFromLeft(4);
    chordBox.setBounds(toolbar.removeFromLeft(74)); toolbar.removeFromLeft(4);
    rootBox.setBounds(toolbar.removeFromLeft(50)); toolbar.removeFromLeft(4);
    scaleBox.setBounds(toolbar.removeFromLeft(110)); toolbar.removeFromLeft(4);
    barsBox.setBounds(toolbar.removeFromLeft(68)); toolbar.removeFromLeft(6);

    scaleSnapToggle.setBounds(toolbar.removeFromLeft(86)); toolbar.removeFromLeft(4);
    ghostToggle.setBounds(toolbar.removeFromLeft(68)); toolbar.removeFromLeft(6);

    quantizeBtn.setBounds(toolbar.removeFromLeft(28)); toolbar.removeFromLeft(3);
    strumBtn.setBounds(toolbar.removeFromLeft(48)); toolbar.removeFromLeft(3);
    humanizeBtn.setBounds(toolbar.removeFromLeft(52)); toolbar.removeFromLeft(3);
    undoBtn.setBounds(toolbar.removeFromLeft(44)); toolbar.removeFromLeft(3);
    clearBtn.setBounds(toolbar.removeFromLeft(44));

    dragMidiBtn.setBounds(toolbar.removeFromRight(94));

    pianoRoll.setBounds(area);
}
