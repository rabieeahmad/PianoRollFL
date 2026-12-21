#pragma once
#include <JuceHeader.h>
#include "PianoRollModel.h"
#include <atomic>
#include <mutex>
#include <vector>

class HostedPluginWindow : public juce::DocumentWindow
{
public:
    HostedPluginWindow(const juce::String& name, juce::AudioProcessorEditor* editor)
        : DocumentWindow(name, juce::Colour(0xff232a30), DocumentWindow::closeButton | DocumentWindow::minimiseButton)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(editor, true);
        setResizable(editor->isResizable(), false);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
    }

    void closeButtonPressed() override
    {
        setVisible(false);
    }
};

class FLRollAudioProcessor : public juce::AudioProcessor
{
public:
    FLRollAudioProcessor();
    ~FLRollAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "PianoRoll FL by Rabiee Ahmad"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    PianoRollModel& getModel() { return model; }
    void syncGhostNotes();

    // Live MIDI audition from piano keys / note clicks
    void triggerAuditionNote(int pitch, float velocity = 0.8f);
    void stopAuditionNote(int pitch);

    // Internal VST3 Hosting
    juce::String loadHostedVST3(const juce::File& vst3File);
    void unloadHostedVST3();
    void toggleHostedPluginEditor();
    bool hasHostedPlugin() const;
    juce::String getHostedPluginName() const;

    std::atomic<double> currentPlayheadBeat { 0.0 };
    std::atomic<double> currentBpm { 120.0 };
    std::atomic<bool> isPlaying { false };
    std::atomic<int> loopBars { 4 };

    std::atomic<int> scaleRoot { 0 };
    std::atomic<int> scaleType { static_cast<int>(ScaleType::NaturalMinor) };
    std::atomic<bool> snapToScale { false };
    std::atomic<bool> showGhostNotes { true };

private:
    PianoRollModel model;
    double currentSampleRate = 44100.0;
    int currentBlockSize = 512;
    double lastPpq = -1.0;
    bool wasPlaying = false;
    bool activeNotes[128] = { false };

    struct AuditionEvent
    {
        int pitch;
        float velocity;
        bool isNoteOn;
    };
    std::mutex auditionMtx;
    std::vector<AuditionEvent> auditionQueue;

    // Hosted VST3 state
    juce::AudioPluginFormatManager formatManager;
    mutable juce::CriticalSection hostedPluginLock;
    std::unique_ptr<juce::AudioPluginInstance> hostedPlugin;
    std::unique_ptr<HostedPluginWindow> hostedWindow;
    juce::String hostedPluginPath;
    juce::String hostedPluginName { "No VST3 Loaded" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FLRollAudioProcessor)
};
