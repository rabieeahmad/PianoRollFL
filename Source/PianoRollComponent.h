#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"
#include <cmath>
#include <algorithm>

class PianoRollComponent : public juce::Component,
                           private juce::Timer
{
public:
    explicit PianoRollComponent(FLRollAudioProcessor& p)
        : processor(p)
    {
        setWantsKeyboardFocus(true);
        startTimerHz(60);
    }

    ~PianoRollComponent() override
    {
        if (auditioningPitch >= 0)
            processor.stopAuditionNote(auditioningPitch);
    }

    // Settings controlled by toolbar
    ToolMode toolMode = ToolMode::Draw;
    ChordStamp chordStamp = ChordStamp::SingleNote;
    double snapBeats = 0.25; // 1/16 note default (0.25 beat)
    double defaultNoteLength = 0.5;

    std::function<void()> onToolChanged;

    void paint(juce::Graphics& g) override
    {
        auto bounds = getLocalBounds();
        g.fillAll(juce::Colour(0xff252d33));

        const int rulerH = rulerHeight;
        const int velH = velocityHeight;
        const int keyW = pianoKeyWidth;
        const int gridH = bounds.getHeight() - rulerH - velH;
        const int gridW = bounds.getWidth() - keyW;

        if (gridH <= 0 || gridW <= 0) return;

        juce::Rectangle<int> rulerArea(keyW, 0, gridW, rulerH);
        juce::Rectangle<int> keyArea(0, rulerH, keyW, gridH);
        juce::Rectangle<int> gridArea(keyW, rulerH, gridW, gridH);
        juce::Rectangle<int> velArea(keyW, rulerH + gridH, gridW, velH);
        juce::Rectangle<int> cornerTopLeft(0, 0, keyW, rulerH);
        juce::Rectangle<int> cornerBotLeft(0, rulerH + gridH, keyW, velH);

        drawGrid(g, gridArea);
        drawGhostNotes(g, gridArea);
        drawActiveNotes(g, gridArea);
        drawSliceLine(g, gridArea);
        drawSelectionBox(g, gridArea);
        drawPianoKeys(g, keyArea);
        drawRuler(g, rulerArea);
        drawVelocityLane(g, velArea);
        drawPlayhead(g, rulerArea, gridArea, velArea);

        // Top-left corner
        g.setColour(juce::Colour(0xff2b333a));
        g.fillRect(cornerTopLeft);
        g.setColour(juce::Colour(0xff1b2126));
        g.drawRect(cornerTopLeft);
        g.setColour(juce::Colour(0xff9aa8b3));
        g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        g.drawText("KEYS", cornerTopLeft, juce::Justification::centred);

        // Bottom-left velocity label
        g.setColour(juce::Colour(0xff2b333a));
        g.fillRect(cornerBotLeft);
        g.setColour(juce::Colour(0xff1b2126));
        g.drawRect(cornerBotLeft);
        g.setColour(juce::Colour(0xff9aa8b3));
        g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        g.drawText("VELOCITY", cornerBotLeft, juce::Justification::centred);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        auto bounds = getLocalBounds();
        const int rulerH = rulerHeight;
        const int velH = velocityHeight;
        const int keyW = pianoKeyWidth;
        const int gridH = bounds.getHeight() - rulerH - velH;

        auto pos = e.getPosition();

        // Middle-mouse pan anywhere
        if (e.mods.isMiddleButtonDown())
        {
            dragAction = DragAction::Pan;
            panStartScrollX = scrollX;
            panStartScrollY = scrollY;
            panStartMouse = pos;
            return;
        }

        // Piano key click -> live MIDI audition
        if (pos.x < keyW && pos.y >= rulerH && pos.y < rulerH + gridH)
        {
            int pitch = yToPitch(pos.y);
            if (pitch >= 0 && pitch <= 127)
            {
                auditioningPitch = pitch;
                processor.triggerAuditionNote(pitch, 0.85f);
                dragAction = DragAction::AuditionKey;
                repaint();
            }
            return;
        }

        // Velocity lane click
        if (pos.x >= keyW && pos.y >= rulerH + gridH)
        {
            processor.getModel().pushUndoState();
            dragAction = DragAction::Velocity;
            applyVelocityAt(pos.x, pos.y);
            repaint();
            return;
        }

        // Grid area
        if (pos.x >= keyW && pos.y >= rulerH && pos.y < rulerH + gridH)
        {
            // Right-click = FL Studio instant delete / erase
            if (e.mods.isRightButtonDown())
            {
                processor.getModel().pushUndoState();
                dragAction = DragAction::Erase;
                eraseNoteAt(pos);
                repaint();
                return;
            }

            // Ctrl + Left Drag OR Select tool = Box Select
            if (e.mods.isCommandDown() || toolMode == ToolMode::Select)
            {
                if (!e.mods.isShiftDown())
                    processor.getModel().selectAll(false);
                dragAction = DragAction::BoxSelect;
                selectionAnchor = pos;
                selectionRect = juce::Rectangle<int>(pos.x, pos.y, 1, 1);
                repaint();
                return;
            }

            // Slice tool
            if (toolMode == ToolMode::Slice)
            {
                dragAction = DragAction::Slice;
                sliceStart = pos;
                sliceEnd = pos;
                repaint();
                return;
            }

            // Check if clicking an existing note
            auto notes = processor.getModel().getNotesCopy();
            int hitIdx = findNoteIndexAt(notes, pos);

            if (hitIdx >= 0)
            {
                auto& hit = notes[static_cast<size_t>(hitIdx)];
                float rightEdgeX = beatToX(hit.startBeat + hit.lengthBeats);

                processor.getModel().pushUndoState();

                // Check if clicking right edge to resize
                if (std::abs(pos.x - rightEdgeX) <= 8.0f && !e.mods.isShiftDown())
                {
                    if (!hit.selected)
                    {
                        for (auto& n : notes) n.selected = false;
                        hit.selected = true;
                    }
                    processor.getModel().setNotes(notes, false);
                    dragAction = DragAction::ResizeNote;
                    dragStartBeat = xToBeat(pos.x);
                    dragNotesSnapshot = notes;
                    repaint();
                    return;
                }

                // Shift + Drag = Duplicate selected notes in place
                if (e.mods.isShiftDown())
                {
                    if (!hit.selected)
                    {
                        for (auto& n : notes) n.selected = false;
                        hit.selected = true;
                    }
                    std::vector<MidiNoteItem> duplicates;
                    for (auto& n : notes)
                    {
                        if (n.selected)
                        {
                            MidiNoteItem dup = n;
                            dup.id = 0;
                            dup.selected = true;
                            n.selected = false;
                            duplicates.push_back(dup);
                        }
                    }
                    notes.insert(notes.end(), duplicates.begin(), duplicates.end());
                    processor.getModel().setNotes(notes, false);
                    notes = processor.getModel().getNotesCopy();
                }
                else if (!hit.selected)
                {
                    for (auto& n : notes) n.selected = false;
                    hit.selected = true;
                    processor.getModel().setNotes(notes, false);
                }

                // Audition clicked note
                auditioningPitch = hit.pitch;
                processor.triggerAuditionNote(hit.pitch, hit.velocity);

                dragAction = DragAction::MoveNote;
                dragStartBeat = xToBeat(pos.x);
                dragStartPitch = yToPitch(pos.y);
                dragNotesSnapshot = notes;
                repaint();
                return;
            }

            // Clicked empty grid -> Place note (or Chord Stamp!)
            processor.getModel().pushUndoState();
            double rawBeat = xToBeat(pos.x);
            double beat = e.mods.isAltDown() ? std::max(0.0, rawBeat) : snapBeatFloor(rawBeat);
            int pitch = yToPitch(pos.y);
            if (processor.snapToScale.load())
                pitch = PianoRollModel::snapPitchToScale(pitch, processor.scaleRoot.load(),
                                                         static_cast<ScaleType>(processor.scaleType.load()));

            processor.getModel().selectAll(false);
            auto intervals = PianoRollModel::getChordIntervals(chordStamp);
            for (int iv : intervals)
            {
                int p = juce::jlimit(0, 127, pitch + iv);
                processor.getModel().addNote(p, beat, defaultNoteLength, 0.82f, true);
            }
            processor.syncGhostNotes();

            auditioningPitch = pitch;
            processor.triggerAuditionNote(pitch, 0.82f);

            if (toolMode == ToolMode::Paint)
            {
                dragAction = DragAction::Paint;
                lastPaintBeat = beat;
                lastPaintPitch = pitch;
            }
            else
            {
                dragAction = DragAction::MoveNote;
                dragStartBeat = rawBeat;
                dragStartPitch = pitch;
                dragNotesSnapshot = processor.getModel().getNotesCopy();
            }
            repaint();
        }
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        auto pos = e.getPosition();

        if (dragAction == DragAction::Pan)
        {
            scrollX = std::max(0.0, panStartScrollX - (pos.x - panStartMouse.x));
            scrollY = juce::jlimit(0.0, getMaxScrollY(), panStartScrollY - (pos.y - panStartMouse.y));
            repaint();
            return;
        }

        if (dragAction == DragAction::AuditionKey)
        {
            int pitch = yToPitch(pos.y);
            if (pitch != auditioningPitch && pitch >= 0 && pitch <= 127)
            {
                if (auditioningPitch >= 0) processor.stopAuditionNote(auditioningPitch);
                auditioningPitch = pitch;
                processor.triggerAuditionNote(pitch, 0.85f);
                repaint();
            }
            return;
        }

        if (dragAction == DragAction::Velocity)
        {
            applyVelocityAt(pos.x, pos.y);
            repaint();
            return;
        }

        if (dragAction == DragAction::Erase)
        {
            eraseNoteAt(pos);
            repaint();
            return;
        }

        if (dragAction == DragAction::BoxSelect)
        {
            selectionRect = juce::Rectangle<int>::leftTopRightBottom(
                std::min(selectionAnchor.x, pos.x),
                std::min(selectionAnchor.y, pos.y),
                std::max(selectionAnchor.x, pos.x),
                std::max(selectionAnchor.y, pos.y));

            auto notes = processor.getModel().getNotesCopy();
            for (auto& n : notes)
            {
                auto nr = getNoteRect(n).toNearestInt();
                n.selected = selectionRect.intersects(nr);
            }
            processor.getModel().setNotes(notes, false);
            repaint();
            return;
        }

        if (dragAction == DragAction::Slice)
        {
            sliceEnd = pos;
            repaint();
            return;
        }

        if (dragAction == DragAction::Paint)
        {
            double beat = e.mods.isAltDown() ? std::max(0.0, xToBeat(pos.x)) : snapBeatFloor(xToBeat(pos.x));
            int pitch = yToPitch(pos.y);
            if (processor.snapToScale.load())
                pitch = PianoRollModel::snapPitchToScale(pitch, processor.scaleRoot.load(),
                                                         static_cast<ScaleType>(processor.scaleType.load()));

            if (std::abs(beat - lastPaintBeat) >= (snapBeats * 0.9) || pitch != lastPaintPitch)
            {
                auto intervals = PianoRollModel::getChordIntervals(chordStamp);
                for (int iv : intervals)
                    processor.getModel().addNote(juce::jlimit(0, 127, pitch + iv), beat, defaultNoteLength, 0.82f, false);
                processor.syncGhostNotes();

                if (pitch != auditioningPitch)
                {
                    if (auditioningPitch >= 0) processor.stopAuditionNote(auditioningPitch);
                    auditioningPitch = pitch;
                    processor.triggerAuditionNote(pitch, 0.82f);
                }

                lastPaintBeat = beat;
                lastPaintPitch = pitch;
                repaint();
            }
            return;
        }

        if (dragAction == DragAction::MoveNote)
        {
            double curBeat = xToBeat(pos.x);
            int curPitch = yToPitch(pos.y);
            double dBeat = curBeat - dragStartBeat;
            if (!e.mods.isAltDown() && snapBeats > 0.0)
                dBeat = std::round(dBeat / snapBeats) * snapBeats;

            int dPitch = curPitch - dragStartPitch;

            auto updated = dragNotesSnapshot;
            int previewPitch = -1;
            for (auto& n : updated)
            {
                if (n.selected)
                {
                    n.startBeat = std::max(0.0, n.startBeat + dBeat);
                    int np = juce::jlimit(0, 127, n.pitch + dPitch);
                    if (processor.snapToScale.load())
                        np = PianoRollModel::snapPitchToScale(np, processor.scaleRoot.load(),
                                                              static_cast<ScaleType>(processor.scaleType.load()));
                    n.pitch = np;
                    if (previewPitch < 0) previewPitch = np;
                }
            }

            if (previewPitch >= 0 && previewPitch != auditioningPitch)
            {
                if (auditioningPitch >= 0) processor.stopAuditionNote(auditioningPitch);
                auditioningPitch = previewPitch;
                processor.triggerAuditionNote(previewPitch, 0.82f);
            }

            processor.getModel().setNotes(updated, false);
            processor.syncGhostNotes();
            repaint();
            return;
        }

        if (dragAction == DragAction::ResizeNote)
        {
            double curBeat = xToBeat(pos.x);
            double dBeat = curBeat - dragStartBeat;
            if (!e.mods.isAltDown() && snapBeats > 0.0)
                dBeat = std::round(dBeat / snapBeats) * snapBeats;

            auto updated = dragNotesSnapshot;
            for (auto& n : updated)
            {
                if (n.selected)
                {
                    n.lengthBeats = std::max(0.0625, n.lengthBeats + dBeat);
                    defaultNoteLength = n.lengthBeats;
                }
            }
            processor.getModel().setNotes(updated, false);
            processor.syncGhostNotes();
            repaint();
            return;
        }
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (auditioningPitch >= 0)
        {
            processor.stopAuditionNote(auditioningPitch);
            auditioningPitch = -1;
        }

        if (dragAction == DragAction::Slice)
        {
            performSlice();
        }

        dragAction = DragAction::None;
        selectionRect = {};
        repaint();
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        if (e.mods.isCommandDown())
        {
            // Horizontal Zoom (FL Studio Ctrl + Wheel)
            double factor = wheel.deltaY > 0 ? 1.15 : 0.87;
            pixelsPerBeat = juce::jlimit(28.0, 260.0, pixelsPerBeat * factor);
        }
        else if (e.mods.isAltDown())
        {
            // Vertical Zoom (FL Studio Alt + Wheel)
            double factor = wheel.deltaY > 0 ? 1.12 : 0.89;
            rowHeight = juce::jlimit(10.0, 34.0, rowHeight * factor);
        }
        else if (e.mods.isShiftDown())
        {
            // Horizontal Scroll
            scrollX = std::max(0.0, scrollX - wheel.deltaY * 90.0);
        }
        else
        {
            // Vertical Scroll
            scrollY = juce::jlimit(0.0, getMaxScrollY(), scrollY - wheel.deltaY * 70.0);
        }
        repaint();
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        auto mods = key.getModifiers();
        int code = key.getKeyCode();

        // Tool hotkeys (FL Studio exact keys!)
        if (!mods.isAnyModifierKeyDown())
        {
            if (code == 'P' || code == 'p') { toolMode = ToolMode::Draw; if (onToolChanged) onToolChanged(); repaint(); return true; }
            if (code == 'B' || code == 'b') { toolMode = ToolMode::Paint; if (onToolChanged) onToolChanged(); repaint(); return true; }
            if (code == 'C' || code == 'c') { toolMode = ToolMode::Slice; if (onToolChanged) onToolChanged(); repaint(); return true; }
            if (code == 'E' || code == 'e') { toolMode = ToolMode::Select; if (onToolChanged) onToolChanged(); repaint(); return true; }
            if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey)
            {
                processor.getModel().deleteSelected();
                processor.syncGhostNotes();
                repaint();
                return true;
            }
            if (code == juce::KeyPress::upKey)
            {
                processor.getModel().transposeSelected(1);
                processor.syncGhostNotes();
                repaint();
                return true;
            }
            if (code == juce::KeyPress::downKey)
            {
                processor.getModel().transposeSelected(-1);
                processor.syncGhostNotes();
                repaint();
                return true;
            }
        }

        if (mods.isCommandDown())
        {
            if (code == 'Z' || code == 'z')
            {
                processor.getModel().undo();
                processor.syncGhostNotes();
                repaint();
                return true;
            }
            if (code == 'A' || code == 'a')
            {
                processor.getModel().selectAll(true);
                repaint();
                return true;
            }
            if (code == 'D' || code == 'd')
            {
                processor.getModel().selectAll(false);
                repaint();
                return true;
            }
            if (code == 'B' || code == 'b')
            {
                processor.getModel().duplicateSelectionOrPattern(processor.loopBars.load() * 4.0);
                processor.syncGhostNotes();
                repaint();
                return true;
            }
            if (code == juce::KeyPress::upKey)
            {
                processor.getModel().transposeSelected(12);
                processor.syncGhostNotes();
                repaint();
                return true;
            }
            if (code == juce::KeyPress::downKey)
            {
                processor.getModel().transposeSelected(-12);
                processor.syncGhostNotes();
                repaint();
                return true;
            }
        }

        if (mods.isAltDown())
        {
            if (code == 'Q' || code == 'q')
            {
                processor.getModel().quantizeNotes(snapBeats);
                processor.syncGhostNotes();
                repaint();
                return true;
            }
            if (code == 'S' || code == 's')
            {
                processor.getModel().strumNotes(0.04);
                processor.syncGhostNotes();
                repaint();
                return true;
            }
            if (code == 'R' || code == 'r')
            {
                processor.getModel().humanizeVelocities(0.12f);
                processor.syncGhostNotes();
                repaint();
                return true;
            }
        }

        return false;
    }

private:
    void timerCallback() override
    {
        if (processor.isPlaying.load())
            repaint();
    }

    enum class DragAction { None, Pan, AuditionKey, Velocity, Erase, BoxSelect, Slice, Paint, MoveNote, ResizeNote };

    FLRollAudioProcessor& processor;

    static constexpr int rulerHeight = 24;
    static constexpr int velocityHeight = 82;
    static constexpr int pianoKeyWidth = 64;
    static constexpr int minPitch = 12;  // C0
    static constexpr int maxPitch = 120; // C9

    double pixelsPerBeat = 76.0;
    double rowHeight = 16.0;
    double scrollX = 0.0;
    double scrollY = 58.0 * 16.0; // Start centered around C4-C5

    DragAction dragAction = DragAction::None;
    int auditioningPitch = -1;
    double panStartScrollX = 0.0, panStartScrollY = 0.0;
    juce::Point<int> panStartMouse;

    double dragStartBeat = 0.0;
    int dragStartPitch = 60;
    std::vector<MidiNoteItem> dragNotesSnapshot;

    double lastPaintBeat = -1.0;
    int lastPaintPitch = -1;

    juce::Point<int> selectionAnchor;
    juce::Rectangle<int> selectionRect;

    juce::Point<int> sliceStart, sliceEnd;

    double getMaxScrollY() const
    {
        int totalRows = (maxPitch - minPitch + 1);
        double gridH = std::max(100.0, static_cast<double>(getHeight() - rulerHeight - velocityHeight));
        return std::max(0.0, totalRows * rowHeight - gridH);
    }

    float beatToX(double beat) const
    {
        return static_cast<float>(pianoKeyWidth + beat * pixelsPerBeat - scrollX);
    }

    double xToBeat(int x) const
    {
        return std::max(0.0, (static_cast<double>(x - pianoKeyWidth) + scrollX) / pixelsPerBeat);
    }

    float pitchToY(int pitch) const
    {
        return static_cast<float>(rulerHeight + (maxPitch - pitch) * rowHeight - scrollY);
    }

    int yToPitch(int y) const
    {
        int row = static_cast<int>(std::floor((static_cast<double>(y - rulerHeight) + scrollY) / rowHeight));
        return juce::jlimit(minPitch, maxPitch, maxPitch - row);
    }

    double snapBeatFloor(double beat) const
    {
        if (snapBeats <= 0.0) return std::max(0.0, beat);
        return std::max(0.0, std::floor(beat / snapBeats) * snapBeats);
    }

    juce::Rectangle<float> getNoteRect(const MidiNoteItem& n) const
    {
        float x = beatToX(n.startBeat);
        float y = pitchToY(n.pitch);
        float w = std::max(4.0f, static_cast<float>(n.lengthBeats * pixelsPerBeat));
        return { x, y + 1.0f, w, static_cast<float>(rowHeight) - 2.0f };
    }

    int findNoteIndexAt(const std::vector<MidiNoteItem>& notes, juce::Point<int> pos) const
    {
        for (int i = static_cast<int>(notes.size()) - 1; i >= 0; --i)
        {
            if (getNoteRect(notes[static_cast<size_t>(i)]).contains(pos.toFloat()))
                return i;
        }
        return -1;
    }

    void eraseNoteAt(juce::Point<int> pos)
    {
        auto notes = processor.getModel().getNotesCopy();
        int idx = findNoteIndexAt(notes, pos);
        if (idx >= 0)
        {
            processor.getModel().removeNoteById(notes[static_cast<size_t>(idx)].id);
            processor.syncGhostNotes();
        }
    }

    void applyVelocityAt(int x, int y)
    {
        auto bounds = getLocalBounds();
        int velTop = bounds.getHeight() - velocityHeight;
        float norm = 1.0f - juce::jlimit(0.0f, 1.0f, static_cast<float>(y - velTop - 8) / static_cast<float>(velocityHeight - 16));
        norm = juce::jlimit(0.08f, 1.0f, norm);

        double beat = xToBeat(x);
        double tolerance = 14.0 / pixelsPerBeat;

        auto notes = processor.getModel().getNotesCopy();
        bool changed = false;
        for (auto& n : notes)
        {
            if (std::abs(n.startBeat - beat) <= tolerance)
            {
                n.velocity = norm;
                changed = true;
            }
        }
        if (changed)
        {
            processor.getModel().setNotes(notes, false);
            processor.syncGhostNotes();
        }
    }

    void performSlice()
    {
        double cutBeat = snapBeatFloor(xToBeat(sliceStart.x));
        if (cutBeat <= 0.0) return;

        int minY = std::min(sliceStart.y, sliceEnd.y);
        int maxY = std::max(sliceStart.y, sliceEnd.y);

        auto notes = processor.getModel().getNotesCopy();
        std::vector<MidiNoteItem> result;
        bool slicedAny = false;

        for (const auto& n : notes)
        {
            float ny = pitchToY(n.pitch) + static_cast<float>(rowHeight) * 0.5f;
            if (ny >= minY && ny <= maxY && cutBeat > n.startBeat + 0.05 && cutBeat < n.startBeat + n.lengthBeats - 0.05)
            {
                MidiNoteItem left = n;
                left.lengthBeats = cutBeat - n.startBeat;

                MidiNoteItem right = n;
                right.id = 0;
                right.startBeat = cutBeat;
                right.lengthBeats = (n.startBeat + n.lengthBeats) - cutBeat;

                result.push_back(left);
                result.push_back(right);
                slicedAny = true;
            }
            else
            {
                result.push_back(n);
            }
        }

        if (slicedAny)
        {
            processor.getModel().setNotes(result, true);
            processor.syncGhostNotes();
        }
    }

    void drawGrid(juce::Graphics& g, juce::Rectangle<int> area)
    {
        g.saveState();
        g.reduceClipRegion(area);

        int root = processor.scaleRoot.load();
        auto scale = static_cast<ScaleType>(processor.scaleType.load());

        // Horizontal pitch rows (FL Studio 24 slate blue-grey scale highlighting)
        for (int p = minPitch; p <= maxPitch; ++p)
        {
            float y = pitchToY(p);
            if (y + rowHeight < area.getY() || y > area.getBottom()) continue;

            bool inScale = PianoRollModel::isPitchInScale(p, root, scale);
            bool isC = (p % 12 == 0);

            juce::Colour rowCol = inScale ? juce::Colour(0xff34444e) : juce::Colour(0xff2b3840);
            if (isC) rowCol = rowCol.brighter(0.06f);

            g.setColour(rowCol);
            g.fillRect(static_cast<float>(area.getX()), y, static_cast<float>(area.getWidth()), static_cast<float>(rowHeight));

            // Subtle horizontal row divider
            g.setColour(isC ? juce::Colour(0xff1e272d) : juce::Colour(0xff253139));
            g.drawHorizontalLine(static_cast<int>(y + rowHeight), static_cast<float>(area.getX()), static_cast<float>(area.getRight()));
        }

        // Vertical grid lines (bars, beats, subdivisions)
        int totalBars = std::max(processor.loopBars.load(), 8);
        double totalBeats = totalBars * 4.0;
        double step = snapBeats > 0.0 ? snapBeats : 0.25;

        for (double b = 0.0; b <= totalBeats; b += step)
        {
            float x = beatToX(b);
            if (x < area.getX() || x > area.getRight()) continue;

            bool isBar = std::abs(std::fmod(b, 4.0)) < 0.001;
            bool isBeat = std::abs(std::fmod(b, 1.0)) < 0.001;

            if (isBar)
                g.setColour(juce::Colour(0xff171f24));
            else if (isBeat)
                g.setColour(juce::Colour(0xff212c33));
            else
                g.setColour(juce::Colour(0xff2c3a43));

            g.drawVerticalLine(static_cast<int>(x), static_cast<float>(area.getY()), static_cast<float>(area.getBottom()));
        }

        // Loop end boundary line
        float loopEndX = beatToX(processor.loopBars.load() * 4.0);
        if (loopEndX >= area.getX() && loopEndX <= area.getRight())
        {
            g.setColour(juce::Colour(0x88ff9922));
            g.drawVerticalLine(static_cast<int>(loopEndX), static_cast<float>(area.getY()), static_cast<float>(area.getBottom()));
        }

        g.restoreState();
    }

    void drawGhostNotes(juce::Graphics& g, juce::Rectangle<int> area)
    {
        if (!processor.showGhostNotes.load()) return;

        g.saveState();
        g.reduceClipRegion(area);

        auto ghosts = GhostNoteBus::getInstance().getGhostNotesFor(&processor);
        for (const auto& n : ghosts)
        {
            auto r = getNoteRect(n);
            if (!r.intersects(area.toFloat())) continue;

            g.setColour(juce::Colour(0x66708594));
            g.fillRoundedRectangle(r, 2.5f);
            g.setColour(juce::Colour(0x55222a30));
            g.drawRoundedRectangle(r, 2.5f, 1.0f);
        }
        g.restoreState();
    }

    void drawActiveNotes(juce::Graphics& g, juce::Rectangle<int> area)
    {
        g.saveState();
        g.reduceClipRegion(area);

        auto notes = processor.getModel().getNotesCopy();
        g.setFont(juce::Font(juce::FontOptions(std::min(11.0f, static_cast<float>(rowHeight) - 3.0f), juce::Font::bold)));

        for (const auto& n : notes)
        {
            auto r = getNoteRect(n);
            if (!r.intersects(area.toFloat())) continue;

            // FL Studio 24 signature mint-green (unselected) & coral-red (selected)
            juce::Colour baseFill = n.selected ? juce::Colour(0xffe06c65) : juce::Colour(0xffa3d9a5);
            juce::Colour topHighlight = n.selected ? juce::Colour(0xfff59c96) : juce::Colour(0xffcbf2cd);
            juce::Colour borderCol = n.selected ? juce::Colour(0xff7d2b26) : juce::Colour(0xff3f6b42);
            juce::Colour textCol = n.selected ? juce::Colour(0xff381210) : juce::Colour(0xff1e3820);

            // Subtle velocity shading
            baseFill = baseFill.withMultipliedBrightness(0.75f + 0.30f * n.velocity);

            g.setColour(baseFill);
            g.fillRoundedRectangle(r, 2.5f);

            // Top bevel highlight
            g.setColour(topHighlight);
            g.fillRect(r.getX() + 1.0f, r.getY() + 1.0f, std::max(0.0f, r.getWidth() - 2.0f), 2.0f);

            // Crisp border
            g.setColour(borderCol);
            g.drawRoundedRectangle(r, 2.5f, 1.0f);

            // Note name inside note (FL Studio 24 style)
            if (r.getWidth() >= 24.0f && rowHeight >= 12.0)
            {
                g.setColour(textCol);
                g.drawText(PianoRollModel::getNoteName(n.pitch),
                           r.reduced(3.0f, 0.0f).toNearestInt(),
                           juce::Justification::centredLeft, false);
            }
        }
        g.restoreState();
    }

    void drawSliceLine(juce::Graphics& g, juce::Rectangle<int> area)
    {
        if (dragAction != DragAction::Slice) return;
        g.saveState();
        g.reduceClipRegion(area);
        g.setColour(juce::Colour(0xffff5544));
        g.drawLine(static_cast<float>(sliceStart.x), static_cast<float>(sliceStart.y),
                   static_cast<float>(sliceEnd.x), static_cast<float>(sliceEnd.y), 2.0f);
        g.restoreState();
    }

    void drawSelectionBox(juce::Graphics& g, juce::Rectangle<int> area)
    {
        if (dragAction != DragAction::BoxSelect || selectionRect.isEmpty()) return;
        g.saveState();
        g.reduceClipRegion(area);
        g.setColour(juce::Colour(0x33e06c65));
        g.fillRect(selectionRect);
        g.setColour(juce::Colour(0xffe06c65));
        g.drawRect(selectionRect, 1);
        g.restoreState();
    }

    void drawPianoKeys(juce::Graphics& g, juce::Rectangle<int> area)
    {
        g.saveState();
        g.reduceClipRegion(area);

        for (int p = minPitch; p <= maxPitch; ++p)
        {
            float y = pitchToY(p);
            if (y + rowHeight < area.getY() || y > area.getBottom()) continue;

            bool black = PianoRollModel::isBlackKey(p);
            bool active = (p == auditioningPitch);

            juce::Rectangle<float> keyRect(static_cast<float>(area.getX()), y,
                                           static_cast<float>(area.getWidth()), static_cast<float>(rowHeight));

            if (black)
            {
                g.setColour(active ? juce::Colour(0xffff9922) : juce::Colour(0xff23272b));
                g.fillRect(keyRect);
                g.setColour(juce::Colour(0xff14171a));
                g.drawRect(keyRect, 1.0f);
            }
            else
            {
                g.setColour(active ? juce::Colour(0xffffb347) : juce::Colour(0xffe3e6e9));
                g.fillRect(keyRect);
                g.setColour(juce::Colour(0xff9aa3ab));
                g.drawHorizontalLine(static_cast<int>(y + rowHeight), keyRect.getX(), keyRect.getRight());
            }

            if (p % 12 == 0)
            {
                g.setColour(active ? juce::Colours::black : juce::Colour(0xff333c44));
                g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
                g.drawText(PianoRollModel::getNoteName(p),
                           keyRect.reduced(4.0f, 0.0f).toNearestInt(),
                           juce::Justification::centredRight, false);
            }
        }
        g.restoreState();
    }

    void drawRuler(juce::Graphics& g, juce::Rectangle<int> area)
    {
        g.saveState();
        g.reduceClipRegion(area);

        g.setColour(juce::Colour(0xff262e34));
        g.fillRect(area);

        int totalBars = std::max(processor.loopBars.load(), 8);
        g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));

        for (int bar = 0; bar <= totalBars; ++bar)
        {
            float x = beatToX(bar * 4.0);
            if (x < area.getX() - 40 || x > area.getRight()) continue;

            g.setColour(juce::Colour(0xff151a1e));
            g.drawVerticalLine(static_cast<int>(x), static_cast<float>(area.getY()), static_cast<float>(area.getBottom()));

            g.setColour(bar < processor.loopBars.load() ? juce::Colour(0xffd0dae2) : juce::Colour(0xff6b7882));
            g.drawText(juce::String(bar + 1), static_cast<int>(x) + 4, area.getY(), 30, area.getHeight(), juce::Justification::centredLeft);
        }

        g.setColour(juce::Colour(0xff151a1e));
        g.drawHorizontalLine(area.getBottom() - 1, static_cast<float>(area.getX()), static_cast<float>(area.getRight()));
        g.restoreState();
    }

    void drawVelocityLane(juce::Graphics& g, juce::Rectangle<int> area)
    {
        g.saveState();
        g.reduceClipRegion(area);

        g.setColour(juce::Colour(0xff222a30));
        g.fillRect(area);

        // Horizontal reference lines
        g.setColour(juce::Colour(0xff2c363e));
        g.drawHorizontalLine(area.getY() + area.getHeight() / 2, static_cast<float>(area.getX()), static_cast<float>(area.getRight()));
        g.setColour(juce::Colour(0xff151a1e));
        g.drawHorizontalLine(area.getY(), static_cast<float>(area.getX()), static_cast<float>(area.getRight()));

        auto notes = processor.getModel().getNotesCopy();
        for (const auto& n : notes)
        {
            float x = beatToX(n.startBeat) + 2.0f;
            if (x < area.getX() || x > area.getRight()) continue;

            float h = n.velocity * static_cast<float>(area.getHeight() - 16);
            float yTop = static_cast<float>(area.getBottom() - 6) - h;

            juce::Colour stalkCol = n.selected ? juce::Colour(0xffe06c65) : juce::Colour(0xffa3d9a5);
            g.setColour(stalkCol);
            g.drawLine(x, static_cast<float>(area.getBottom() - 6), x, yTop, 2.0f);
            g.fillEllipse(x - 3.5f, yTop - 3.5f, 7.0f, 7.0f);
        }

        g.restoreState();
    }

    void drawPlayhead(juce::Graphics& g, juce::Rectangle<int> rulerArea, juce::Rectangle<int> gridArea, juce::Rectangle<int> velArea)
    {
        float px = beatToX(processor.currentPlayheadBeat.load());
        if (px < gridArea.getX() || px > gridArea.getRight()) return;

        // FL Studio bright orange playhead
        g.setColour(juce::Colour(0xffff9922));
        g.drawVerticalLine(static_cast<int>(px), static_cast<float>(rulerArea.getY()), static_cast<float>(velArea.getBottom()));

        juce::Path tri;
        tri.addTriangle(px - 6.0f, static_cast<float>(rulerArea.getY()),
                        px + 6.0f, static_cast<float>(rulerArea.getY()),
                        px, static_cast<float>(rulerArea.getY() + 9));
        g.fillPath(tri);
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PianoRollComponent)
};
