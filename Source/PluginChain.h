#pragma once
#include <JuceHeader.h>

// An ordered list of insert slots (5 by default, more can be added). The audio thread
// processes it with a try-lock; the message thread edits it under the same lock.
class PluginChain
{
public:
    static constexpr int defaultSlots = 5;

    struct Slot
    {
        std::unique_ptr<juce::AudioPluginInstance> plugin;
        std::atomic<bool> bypass { false };
        juce::AudioBuffer<float> scratch;
    };

    PluginChain() { for (int i = 0; i < defaultSlots; ++i) slots.push_back (std::make_unique<Slot>()); }

    int size() const { return (int) slots.size(); }
    Slot& slot (int i) { return *slots[(size_t) i]; }

    void addSlot()
    {
        auto s = std::make_unique<Slot>();
        const juce::ScopedLock sl (lock);
        slots.push_back (std::move (s));
    }
    // returns the removed plugin so it can be deleted outside the lock (after its window closed)
    std::unique_ptr<juce::AudioPluginInstance> removeSlot (int i)
    {
        std::unique_ptr<Slot> gone;
        {
            const juce::ScopedLock sl (lock);
            if (i < 0 || i >= size()) return {};
            gone = std::move (slots[(size_t) i]);
            slots.erase (slots.begin() + i);
            while (size() < defaultSlots) slots.push_back (std::make_unique<Slot>());
        }
        return std::move (gone->plugin);
    }
    std::unique_ptr<juce::AudioPluginInstance> setPlugin (int i, std::unique_ptr<juce::AudioPluginInstance> p)
    {
        if (p != nullptr) configure (*p);
        juce::AudioBuffer<float> scratch;
        if (p != nullptr) scratch.setSize (scratchChannels (*p), juce::jmax (blockSize, 4096));
        const juce::ScopedLock sl (lock);
        auto& s = slot (i);
        std::swap (s.plugin, p);
        std::swap (s.scratch, scratch);
        s.bypass = false;
        return p;
    }
    void move (int from, int to)
    {
        const juce::ScopedLock sl (lock);
        if (from < 0 || to < 0 || from >= size() || to >= size()) return;
        std::swap (slots[(size_t) from], slots[(size_t) to]);
    }

    void prepare (double sr, int block)
    {
        const juce::ScopedLock sl (lock);
        sampleRate = sr; blockSize = block;
        for (auto& s : slots)
            if (s->plugin != nullptr)
            {
                s->plugin->releaseResources();
                configure (*s->plugin);
                s->scratch.setSize (scratchChannels (*s->plugin), juce::jmax (block, 4096));
            }
    }

    void releaseAll()
    {
        const juce::ScopedLock sl (lock);
        for (auto& s : slots) if (s->plugin != nullptr) s->plugin->releaseResources();
    }

    // audio thread; buffer is stereo
    void process (juce::AudioBuffer<float>& io, int n)
    {
        const juce::ScopedTryLock tl (lock);
        if (! tl.isLocked()) return;
        for (auto& sp : slots)
        {
            auto& s = *sp;
            if (s.plugin == nullptr || s.bypass.load()) continue;
            auto& p = *s.plugin;
            if (n > s.scratch.getNumSamples()) continue;
            juce::AudioBuffer<float> b (s.scratch.getArrayOfWritePointers(), s.scratch.getNumChannels(), n);
            b.clear();
            const int ins = p.getTotalNumInputChannels(), outs = p.getTotalNumOutputChannels();
            if (ins == 1)
            {
                b.copyFrom (0, 0, io.getReadPointer (0), n, 0.5f);
                b.addFrom (0, 0, io, 1, 0, n, 0.5f);
            }
            else for (int c = 0; c < juce::jmin (ins, 2); ++c) b.copyFrom (c, 0, io, c, 0, n);

            midi.clear();
            p.processBlock (b, midi);

            if (outs >= 2)      { io.copyFrom (0, 0, b, 0, 0, n); io.copyFrom (1, 0, b, 1, 0, n); }
            else if (outs == 1) { io.copyFrom (0, 0, b, 0, 0, n); io.copyFrom (1, 0, b, 0, 0, n); }
        }
    }

    juce::CriticalSection lock;

private:
    static int scratchChannels (juce::AudioPluginInstance& p)
    {
        return juce::jmax (2, p.getTotalNumInputChannels(), p.getTotalNumOutputChannels());
    }
public:
    static void configureStereo (juce::AudioPluginInstance& p, double sampleRate, int blockSize, bool prepare)
    {
        // ask for stereo in / stereo out and switch off side-chains where possible
        auto layout = p.getBusesLayout();
        for (int i = 0; i < layout.inputBuses.size(); ++i)
            layout.inputBuses.getReference (i) = i == 0 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled();
        for (int i = 0; i < layout.outputBuses.size(); ++i)
            layout.outputBuses.getReference (i) = i == 0 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled();
        if (p.checkBusesLayoutSupported (layout)) p.setBusesLayout (layout);
        else
        {
            auto l2 = p.getBusesLayout();
            if (l2.outputBuses.size() > 0) l2.outputBuses.getReference (0) = juce::AudioChannelSet::stereo();
            if (l2.inputBuses.size() > 0)  l2.inputBuses.getReference (0)  = juce::AudioChannelSet::stereo();
            if (p.checkBusesLayoutSupported (l2)) p.setBusesLayout (l2);
        }
        p.setPlayConfigDetails (p.getTotalNumInputChannels(), p.getTotalNumOutputChannels(), sampleRate, blockSize);
        if (prepare) p.prepareToPlay (sampleRate, blockSize);
    }
private:
    void configure (juce::AudioPluginInstance& p) { configureStereo (p, sampleRate, blockSize, true); }

    std::vector<std::unique_ptr<Slot>> slots;
    juce::MidiBuffer midi;
    double sampleRate = 48000.0;
    int blockSize = 512;
};
