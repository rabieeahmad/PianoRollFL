#include "PluginProcessor.h"
#include "PluginEditor.h"

FLRollAudioProcessor::FLRollAudioProcessor()
    : AudioProcessor(BusesProperties()
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    formatManager.addFormat(new juce::VST3PluginFormat());

    // Default starter C minor triad
    model.addNote(60, 0.0, 1.0, 0.82f);
    model.addNote(63, 0.0, 1.0, 0.78f);
    model.addNote(67, 0.0, 1.0, 0.80f);
    syncGhostNotes();
}

FLRollAudioProcessor::~FLRollAudioProcessor()
{
    unloadHostedVST3();
    GhostNoteBus::getInstance().removeOwner(this);
}

void FLRollAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    currentBlockSize = samplesPerBlock > 0 ? samplesPerBlock : 512;
    lastPpq = -1.0;
    wasPlaying = false;
    std::fill(std::begin(activeNotes), std::end(activeNotes), false);

    const juce::ScopedLock sl(hostedPluginLock);
    if (hostedPlugin != nullptr)
    {
        hostedPlugin->setPlayConfigDetails(0, getTotalNumOutputChannels(), currentSampleRate, currentBlockSize);
        hostedPlugin->prepareToPlay(currentSampleRate, currentBlockSize);
    }
}

void FLRollAudioProcessor::releaseResources()
{
    const juce::ScopedLock sl(hostedPluginLock);
    if (hostedPlugin != nullptr)
        hostedPlugin->releaseResources();
}

bool FLRollAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
        || layouts.getMainOutputChannelSet() == juce::AudioChannelSet::disabled();
}

void FLRollAudioProcessor::syncGhostNotes()
{
    GhostNoteBus::getInstance().updateNotes(this, model.getNotesCopy());
}

void FLRollAudioProcessor::triggerAuditionNote(int pitch, float velocity)
{
    std::lock_guard<std::mutex> lock(auditionMtx);
    auditionQueue.push_back({ juce::jlimit(0, 127, pitch), juce::jlimit(0.05f, 1.0f, velocity), true });
}

void FLRollAudioProcessor::stopAuditionNote(int pitch)
{
    std::lock_guard<std::mutex> lock(auditionMtx);
    auditionQueue.push_back({ juce::jlimit(0, 127, pitch), 0.0f, false });
}

juce::String FLRollAudioProcessor::loadHostedVST3(const juce::File& vst3File)
{
    if (!vst3File.exists())
        return "File does not exist.";

    juce::OwnedArray<juce::PluginDescription> descriptions;
    for (int i = 0; i < formatManager.getNumFormats(); ++i)
    {
        auto* fmt = formatManager.getFormat(i);
        if (fmt->fileMightContainThisPluginType(vst3File.getFullPathName()))
            fmt->findAllTypesForFile(descriptions, vst3File.getFullPathName());
    }

    if (descriptions.isEmpty())
        return "No valid VST3 instrument found in selected file/folder.";

    juce::String errorMsg;
    auto instance = formatManager.createPluginInstance(*descriptions[0], currentSampleRate, currentBlockSize, errorMsg);
    if (instance == nullptr)
        return errorMsg.isNotEmpty() ? errorMsg : "Failed to instantiate VST3 plugin.";

    instance->setPlayConfigDetails(0, getTotalNumOutputChannels(), currentSampleRate, currentBlockSize);
    instance->prepareToPlay(currentSampleRate, currentBlockSize);

    // Close existing editor window on message thread before swapping
    hostedWindow.reset();

    {
        const juce::ScopedLock sl(hostedPluginLock);
        hostedPlugin = std::move(instance);
        hostedPluginPath = vst3File.getFullPathName();
        hostedPluginName = descriptions[0]->name;
    }

    toggleHostedPluginEditor();
    return {};
}

void FLRollAudioProcessor::unloadHostedVST3()
{
    hostedWindow.reset();
    const juce::ScopedLock sl(hostedPluginLock);
    if (hostedPlugin != nullptr)
    {
        hostedPlugin->releaseResources();
        hostedPlugin.reset();
    }
    hostedPluginPath.clear();
    hostedPluginName = "No VST3 Loaded";
}

void FLRollAudioProcessor::toggleHostedPluginEditor()
{
    const juce::ScopedLock sl(hostedPluginLock);
    if (hostedPlugin == nullptr)
        return;

    if (hostedWindow != nullptr)
    {
        hostedWindow->setVisible(!hostedWindow->isVisible());
        if (hostedWindow->isVisible())
            hostedWindow->toFront(true);
        return;
    }

    if (auto* ed = hostedPlugin->createEditorIfNeeded())
        hostedWindow = std::make_unique<HostedPluginWindow>(hostedPluginName + " - PianoRoll FL", ed);
}

bool FLRollAudioProcessor::hasHostedPlugin() const
{
    const juce::ScopedLock sl(hostedPluginLock);
    return hostedPlugin != nullptr;
}

juce::String FLRollAudioProcessor::getHostedPluginName() const
{
    const juce::ScopedLock sl(hostedPluginLock);
    return hostedPluginName;
}

void FLRollAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    buffer.clear();

    // 1. Flush live UI audition notes (piano keys / note clicks)
    {
        std::lock_guard<std::mutex> lock(auditionMtx);
        for (const auto& ev : auditionQueue)
        {
            if (ev.isNoteOn)
                midiMessages.addEvent(juce::MidiMessage::noteOn(1, ev.pitch, ev.velocity), 0);
            else
                midiMessages.addEvent(juce::MidiMessage::noteOff(1, ev.pitch), 0);
        }
        auditionQueue.clear();
    }

    // 2. Host transport-synced MIDI playback
    if (auto* playHead = getPlayHead())
    {
        if (auto posOpt = playHead->getPosition(); posOpt.hasValue())
        {
            const auto& pos = *posOpt;
            bool playing = pos.getIsPlaying();
            isPlaying.store(playing);

            if (pos.getBpm().hasValue() && *pos.getBpm() > 0.0)
                currentBpm.store(*pos.getBpm());

            if (!playing)
            {
                if (wasPlaying)
                {
                    for (int p = 0; p < 128; ++p)
                    {
                        if (activeNotes[p])
                        {
                            midiMessages.addEvent(juce::MidiMessage::noteOff(1, p), 0);
                            activeNotes[p] = false;
                        }
                    }
                    wasPlaying = false;
                    lastPpq = -1.0;
                }
            }
            else
            {
                double bpm = currentBpm.load();
                double ppqStart = pos.getPpqPosition().hasValue() ? *pos.getPpqPosition() : 0.0;
                int numSamples = buffer.getNumSamples();
                double beatsPerSample = (bpm / 60.0) / currentSampleRate;
                double blockBeats = numSamples * beatsPerSample;
                double loopLength = static_cast<double>(std::max(1, loopBars.load())) * 4.0;

                auto wrapBeat = [loopLength](double b) {
                    double r = std::fmod(b, loopLength);
                    return r < 0.0 ? r + loopLength : r;
                };

                double wrappedStart = wrapBeat(ppqStart);
                double wrappedEnd = wrapBeat(ppqStart + blockBeats);
                currentPlayheadBeat.store(wrappedStart);

                auto notes = model.getNotesCopy();

                auto isInWindow = [&](double eventBeat) -> int {
                    if (wrappedEnd >= wrappedStart)
                    {
                        if (eventBeat >= wrappedStart && eventBeat < wrappedEnd)
                            return juce::jlimit(0, numSamples - 1, static_cast<int>((eventBeat - wrappedStart) / beatsPerSample));
                    }
                    else
                    {
                        if (eventBeat >= wrappedStart && eventBeat < loopLength)
                            return juce::jlimit(0, numSamples - 1, static_cast<int>((eventBeat - wrappedStart) / beatsPerSample));
                        if (eventBeat >= 0.0 && eventBeat < wrappedEnd)
                            return juce::jlimit(0, numSamples - 1, static_cast<int>(((loopLength - wrappedStart) + eventBeat) / beatsPerSample));
                    }
                    return -1;
                };

                for (const auto& n : notes)
                {
                    double noteOn = wrapBeat(n.startBeat);
                    double noteOff = wrapBeat(n.startBeat + n.lengthBeats);

                    int offSample = isInWindow(noteOff);
                    if (offSample >= 0)
                    {
                        midiMessages.addEvent(juce::MidiMessage::noteOff(1, n.pitch), offSample);
                        activeNotes[n.pitch] = false;
                    }

                    int onSample = isInWindow(noteOn);
                    if (onSample >= 0)
                    {
                        midiMessages.addEvent(juce::MidiMessage::noteOn(1, n.pitch, n.velocity), onSample);
                        activeNotes[n.pitch] = true;
                    }
                }

                wasPlaying = true;
                lastPpq = ppqStart;
            }
        }
    }

    // 3. Render audio through the hosted VST3 synth (if one is loaded!)
    const juce::ScopedTryLock sl(hostedPluginLock);
    if (sl.isLocked() && hostedPlugin != nullptr)
    {
        juce::MidiBuffer synthMidi(midiMessages);
        hostedPlugin->processBlock(buffer, synthMidi);
    }
}

void FLRollAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::ValueTree state("PianoRollFLState");
    state.setProperty("loopBars", loopBars.load(), nullptr);
    state.setProperty("scaleRoot", scaleRoot.load(), nullptr);
    state.setProperty("scaleType", scaleType.load(), nullptr);
    state.setProperty("snapToScale", snapToScale.load(), nullptr);
    state.setProperty("showGhostNotes", showGhostNotes.load(), nullptr);
    {
        const juce::ScopedLock sl(hostedPluginLock);
        state.setProperty("hostedPluginPath", hostedPluginPath, nullptr);
    }
    model.saveToValueTree(state);

    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void FLRollAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
    {
        auto state = juce::ValueTree::fromXml(*xml);
        if (state.isValid())
        {
            loopBars.store(static_cast<int>(state.getProperty("loopBars", 4)));
            scaleRoot.store(static_cast<int>(state.getProperty("scaleRoot", 0)));
            scaleType.store(static_cast<int>(state.getProperty("scaleType", static_cast<int>(ScaleType::NaturalMinor))));
            snapToScale.store(static_cast<bool>(state.getProperty("snapToScale", false)));
            showGhostNotes.store(static_cast<bool>(state.getProperty("showGhostNotes", true)));
            model.loadFromValueTree(state);
            syncGhostNotes();

            auto savedPath = state.getProperty("hostedPluginPath", "").toString();
            if (savedPath.isNotEmpty() && juce::File(savedPath).exists())
            {
                juce::MessageManager::callAsync([this, savedPath] {
                    loadHostedVST3(juce::File(savedPath));
                });
            }
        }
    }
}

juce::AudioProcessorEditor* FLRollAudioProcessor::createEditor()
{
    return new FLRollAudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new FLRollAudioProcessor();
}
