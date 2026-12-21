#pragma once
#include <JuceHeader.h>
#include <vector>
#include <mutex>
#include <algorithm>
#include <cmath>
#include <random>
#include <map>

struct MidiNoteItem
{
    int id = 0;
    int pitch = 60;          // 0..127 (C4 = 60)
    double startBeat = 0.0;  // in quarter-note beats
    double lengthBeats = 1.0;
    float velocity = 0.8f;   // 0.0..1.0
    bool selected = false;
};

enum class ToolMode
{
    Draw = 0,
    Paint,
    Slice,
    Select
};

enum class ScaleType
{
    Chromatic = 0,
    Major,
    NaturalMinor,
    HarmonicMinor,
    Dorian,
    Phrygian,
    PentatonicMinor
};

enum class ChordStamp
{
    SingleNote = 0,
    Major,
    Minor,
    Maj7,
    Min7,
    Dom7,
    Sus2,
    Sus4,
    Add9,
    Power5
};

class GhostNoteBus
{
public:
    static GhostNoteBus& getInstance()
    {
        static GhostNoteBus instance;
        return instance;
    }

    void updateNotes(void* owner, const std::vector<MidiNoteItem>& notes)
    {
        std::lock_guard<std::mutex> lock(mtx);
        channelNotes[owner] = notes;
    }

    void removeOwner(void* owner)
    {
        std::lock_guard<std::mutex> lock(mtx);
        channelNotes.erase(owner);
    }

    std::vector<MidiNoteItem> getGhostNotesFor(void* owner)
    {
        std::lock_guard<std::mutex> lock(mtx);
        std::vector<MidiNoteItem> result;
        for (const auto& kv : channelNotes)
        {
            if (kv.first != owner)
                result.insert(result.end(), kv.second.begin(), kv.second.end());
        }
        return result;
    }

private:
    std::mutex mtx;
    std::map<void*, std::vector<MidiNoteItem>> channelNotes;
};

class PianoRollModel
{
public:
    PianoRollModel() = default;

    std::vector<MidiNoteItem> getNotesCopy() const
    {
        std::lock_guard<std::mutex> lock(mtx);
        return notes;
    }

    void setNotes(const std::vector<MidiNoteItem>& newNotes, bool pushUndo = true)
    {
        std::lock_guard<std::mutex> lock(mtx);
        if (pushUndo)
            saveUndoLocked();
        notes = newNotes;
        ensureUniqueIdsLocked();
    }

    void pushUndoState()
    {
        std::lock_guard<std::mutex> lock(mtx);
        saveUndoLocked();
    }

    bool undo()
    {
        std::lock_guard<std::mutex> lock(mtx);
        if (undoStack.empty())
            return false;
        notes = undoStack.back();
        undoStack.pop_back();
        return true;
    }

    int addNote(int pitch, double startBeat, double lengthBeats, float velocity = 0.8f, bool select = false)
    {
        std::lock_guard<std::mutex> lock(mtx);
        MidiNoteItem n;
        n.id = nextId++;
        n.pitch = juce::jlimit(0, 127, pitch);
        n.startBeat = std::max(0.0, startBeat);
        n.lengthBeats = std::max(0.0625, lengthBeats);
        n.velocity = juce::jlimit(0.05f, 1.0f, velocity);
        n.selected = select;
        notes.push_back(n);
        return n.id;
    }

    void removeNoteById(int id)
    {
        std::lock_guard<std::mutex> lock(mtx);
        notes.erase(std::remove_if(notes.begin(), notes.end(),
            [id](const MidiNoteItem& n) { return n.id == id; }), notes.end());
    }

    void deleteSelected()
    {
        std::lock_guard<std::mutex> lock(mtx);
        saveUndoLocked();
        notes.erase(std::remove_if(notes.begin(), notes.end(),
            [](const MidiNoteItem& n) { return n.selected; }), notes.end());
    }

    void clearAll()
    {
        std::lock_guard<std::mutex> lock(mtx);
        saveUndoLocked();
        notes.clear();
    }

    void selectAll(bool state)
    {
        std::lock_guard<std::mutex> lock(mtx);
        for (auto& n : notes)
            n.selected = state;
    }

    void transposeSelected(int semitones)
    {
        std::lock_guard<std::mutex> lock(mtx);
        saveUndoLocked();
        bool anySel = false;
        for (const auto& n : notes)
            if (n.selected) { anySel = true; break; }

        for (auto& n : notes)
            if (!anySel || n.selected)
                n.pitch = juce::jlimit(0, 127, n.pitch + semitones);
    }

    void quantizeNotes(double gridBeats)
    {
        if (gridBeats <= 0.0) return;
        std::lock_guard<std::mutex> lock(mtx);
        saveUndoLocked();
        bool anySel = false;
        for (const auto& n : notes)
            if (n.selected) { anySel = true; break; }

        for (auto& n : notes)
            if (!anySel || n.selected)
                n.startBeat = std::max(0.0, std::round(n.startBeat / gridBeats) * gridBeats);
    }

    void strumNotes(double offsetPerNote = 0.04)
    {
        std::lock_guard<std::mutex> lock(mtx);
        saveUndoLocked();
        bool anySel = false;
        for (const auto& n : notes)
            if (n.selected) { anySel = true; break; }

        std::vector<size_t> indices;
        for (size_t i = 0; i < notes.size(); ++i)
            if (!anySel || notes[i].selected)
                indices.push_back(i);

        std::sort(indices.begin(), indices.end(), [&](size_t a, size_t b) {
            if (std::abs(notes[a].startBeat - notes[b].startBeat) > 0.05)
                return notes[a].startBeat < notes[b].startBeat;
            return notes[a].pitch < notes[b].pitch;
        });

        double groupStart = -10.0;
        int chordIndex = 0;
        for (size_t idx : indices)
        {
            if (std::abs(notes[idx].startBeat - groupStart) > 0.05)
            {
                groupStart = notes[idx].startBeat;
                chordIndex = 0;
            }
            else
            {
                chordIndex++;
                double shift = chordIndex * offsetPerNote;
                notes[idx].startBeat += shift;
                notes[idx].lengthBeats = std::max(0.0625, notes[idx].lengthBeats - shift);
            }
        }
    }

    void humanizeVelocities(float amount = 0.12f)
    {
        std::lock_guard<std::mutex> lock(mtx);
        saveUndoLocked();
        bool anySel = false;
        for (const auto& n : notes)
            if (n.selected) { anySel = true; break; }

        std::mt19937 rng(static_cast<unsigned int>(juce::Time::getMillisecondCounter()));
        std::uniform_real_distribution<float> dist(-amount, amount);
        for (auto& n : notes)
            if (!anySel || n.selected)
                n.velocity = juce::jlimit(0.15f, 1.0f, n.velocity + dist(rng));
    }

    void duplicateSelectionOrPattern(double loopBeats)
    {
        std::lock_guard<std::mutex> lock(mtx);
        if (notes.empty()) return;
        saveUndoLocked();

        std::vector<MidiNoteItem> toCopy;
        double minBeat = 1e9, maxBeat = 0.0;
        for (const auto& n : notes)
        {
            if (n.selected)
            {
                toCopy.push_back(n);
                minBeat = std::min(minBeat, n.startBeat);
                maxBeat = std::max(maxBeat, n.startBeat + n.lengthBeats);
            }
        }

        if (toCopy.empty())
        {
            for (const auto& n : notes)
            {
                toCopy.push_back(n);
                minBeat = std::min(minBeat, n.startBeat);
                maxBeat = std::max(maxBeat, n.startBeat + n.lengthBeats);
            }
        }

        double span = std::max(1.0, std::ceil(maxBeat - minBeat));
        for (auto& n : notes) n.selected = false;

        for (auto n : toCopy)
        {
            n.id = nextId++;
            n.startBeat += span;
            n.selected = true;
            if (n.startBeat < loopBeats * 2.0)
                notes.push_back(n);
        }
    }

    static std::vector<int> getChordIntervals(ChordStamp stamp)
    {
        switch (stamp)
        {
            case ChordStamp::Major:  return { 0, 4, 7 };
            case ChordStamp::Minor:  return { 0, 3, 7 };
            case ChordStamp::Maj7:   return { 0, 4, 7, 11 };
            case ChordStamp::Min7:   return { 0, 3, 7, 10 };
            case ChordStamp::Dom7:   return { 0, 4, 7, 10 };
            case ChordStamp::Sus2:   return { 0, 2, 7 };
            case ChordStamp::Sus4:   return { 0, 5, 7 };
            case ChordStamp::Add9:   return { 0, 4, 7, 14 };
            case ChordStamp::Power5: return { 0, 7, 12 };
            case ChordStamp::SingleNote:
            default:                 return { 0 };
        }
    }

    static bool isPitchInScale(int pitch, int root, ScaleType scale)
    {
        if (scale == ScaleType::Chromatic) return true;
        int deg = ((pitch - root) % 12 + 12) % 12;
        switch (scale)
        {
            case ScaleType::Major:           return deg == 0 || deg == 2 || deg == 4 || deg == 5 || deg == 7 || deg == 9 || deg == 11;
            case ScaleType::NaturalMinor:    return deg == 0 || deg == 2 || deg == 3 || deg == 5 || deg == 7 || deg == 8 || deg == 10;
            case ScaleType::HarmonicMinor:   return deg == 0 || deg == 2 || deg == 3 || deg == 5 || deg == 7 || deg == 8 || deg == 11;
            case ScaleType::Dorian:          return deg == 0 || deg == 2 || deg == 3 || deg == 5 || deg == 7 || deg == 9 || deg == 10;
            case ScaleType::Phrygian:        return deg == 0 || deg == 1 || deg == 3 || deg == 5 || deg == 7 || deg == 8 || deg == 10;
            case ScaleType::PentatonicMinor: return deg == 0 || deg == 3 || deg == 5 || deg == 7 || deg == 10;
            default: return true;
        }
    }

    static int snapPitchToScale(int pitch, int root, ScaleType scale)
    {
        if (isPitchInScale(pitch, root, scale)) return pitch;
        if (pitch > 0 && isPitchInScale(pitch - 1, root, scale)) return pitch - 1;
        if (pitch < 127 && isPitchInScale(pitch + 1, root, scale)) return pitch + 1;
        return pitch;
    }

    static juce::String getNoteName(int pitch)
    {
        static const char* names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        int octave = (pitch / 12) - 1;
        return juce::String(names[pitch % 12]) + juce::String(octave);
    }

    static bool isBlackKey(int pitch)
    {
        int n = pitch % 12;
        return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
    }

    // Improved MIDI export: includes Tempo & Time Signature meta events + unique filename so DAWs always accept drops
    juce::File exportToTempMidiFile(double bpm = 120.0) const
    {
        auto copy = getNotesCopy();
        juce::MidiFile midiFile;
        const int tpqn = 480;
        midiFile.setTicksPerQuarterNote(tpqn);

        juce::MidiMessageSequence seq;
        int microsecPerQuarter = static_cast<int>(60000000.0 / std::max(20.0, bpm));
        seq.addEvent(juce::MidiMessage::tempoMetaEvent(microsecPerQuarter), 0.0);
        seq.addEvent(juce::MidiMessage::timeSignatureMetaEvent(4, 4), 0.0);

        double maxTick = tpqn * 4.0;
        for (const auto& n : copy)
        {
            double onTick = n.startBeat * tpqn;
            double offTick = (n.startBeat + n.lengthBeats) * tpqn;
            maxTick = std::max(maxTick, offTick);
            seq.addEvent(juce::MidiMessage::noteOn(1, n.pitch, n.velocity), onTick);
            seq.addEvent(juce::MidiMessage::noteOff(1, n.pitch), offTick);
        }
        seq.addEvent(juce::MidiMessage::endOfTrack(), maxTick + 10.0);
        seq.sort();
        seq.updateMatchedPairs();
        midiFile.addTrack(seq);

        auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("PianoRollFL_Exports");
        dir.createDirectory();
        auto tempFile = dir.getChildFile("PianoRollFL_" + juce::String(juce::Time::currentTimeMillis()) + ".mid");

        if (auto out = tempFile.createOutputStream())
        {
            midiFile.writeTo(*out, 0); // Format 0 (single-track) is most universally accepted by Ableton & FL Studio
            out->flush();
        }

        return tempFile;
    }

    void saveToValueTree(juce::ValueTree& parent) const
    {
        std::lock_guard<std::mutex> lock(mtx);
        juce::ValueTree notesTree("Notes");
        for (const auto& n : notes)
        {
            juce::ValueTree nt("N");
            nt.setProperty("p", n.pitch, nullptr);
            nt.setProperty("s", n.startBeat, nullptr);
            nt.setProperty("l", n.lengthBeats, nullptr);
            nt.setProperty("v", n.velocity, nullptr);
            notesTree.addChild(nt, -1, nullptr);
        }
        parent.addChild(notesTree, -1, nullptr);
    }

    void loadFromValueTree(const juce::ValueTree& parent)
    {
        std::lock_guard<std::mutex> lock(mtx);
        notes.clear();
        auto notesTree = parent.getChildWithName("Notes");
        if (notesTree.isValid())
        {
            for (int i = 0; i < notesTree.getNumChildren(); ++i)
            {
                auto nt = notesTree.getChild(i);
                MidiNoteItem n;
                n.id = nextId++;
                n.pitch = static_cast<int>(nt.getProperty("p", 60));
                n.startBeat = static_cast<double>(nt.getProperty("s", 0.0));
                n.lengthBeats = static_cast<double>(nt.getProperty("l", 1.0));
                n.velocity = static_cast<float>(nt.getProperty("v", 0.8f));
                notes.push_back(n);
            }
        }
    }

private:
    void saveUndoLocked()
    {
        undoStack.push_back(notes);
        if (undoStack.size() > 60)
            undoStack.erase(undoStack.begin());
    }

    void ensureUniqueIdsLocked()
    {
        for (auto& n : notes)
            if (n.id <= 0)
                n.id = nextId++;
    }

    mutable std::mutex mtx;
    std::vector<MidiNoteItem> notes;
    std::vector<std::vector<MidiNoteItem>> undoStack;
    int nextId = 1;
};
