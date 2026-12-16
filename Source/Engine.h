#pragma once
#include "Capture.h"
#include "PluginChain.h"
#include "Outputs.h"
#include <set>

struct Strip
{
    juce::String name;
    SourceSpec source;              // inputs only
    juce::String sourceError;
    Feed feed;
    PluginChain chain;
    std::atomic<float> gainDb { 0.0f }, pan { 0.0f };
    std::atomic<bool> mute { false }, solo { false };
    std::atomic<juce::uint64> outMask { 1 };   // inputs: bit per output id they go to (0 = nowhere)
    std::atomic<float> peakL { 0.0f }, peakR { 0.0f };
    juce::LinearSmoothedValue<float> gL, gR;
    int visibleSlots = 5;                       // mixer: insert rows shown (UI only)
};

// Small processors used as nodes of the patch graph --------------------------------
class NodeBase : public juce::AudioProcessor
{
public:
    using AudioProcessor::AudioProcessor;
    const juce::String getName() const override { return name; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}
    std::atomic<float> peakL { 0.0f }, peakR { 0.0f };
protected:
    void meter (juce::AudioBuffer<float>& b)
    {
        const int n = b.getNumSamples();
        const float l = b.getMagnitude (0, 0, n), r = b.getNumChannels() > 1 ? b.getMagnitude (1, 0, n) : l;
        if (l > peakL.load()) peakL = l;
        if (r > peakR.load()) peakR = r;
    }
    juce::String name;
};

// One of the five inputs (same source as the mixer channel)
class SourceNode : public NodeBase
{
public:
    SourceNode (Strip& s, int idx)
        : NodeBase (BusesProperties().withOutput ("Out", juce::AudioChannelSet::stereo(), true)), strip (s), index (idx)
    { name = s.name; }
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        if (b.getNumChannels() < 2) { b.clear(); return; }
        strip.feed.pull (b.getWritePointer (0), b.getWritePointer (1), b.getNumSamples());
        meter (b);
    }
    Strip& strip;
    int index;            // position in Engine::inputs (updated when an input is removed)
};

// Gain + pan. When bound to an input it is that channel's fader: it reads the mixer
// strip's gain / pan / mute / solo and feeds the strip's meter.
class GainNode : public NodeBase
{
public:
    explicit GainNode (Strip* boundStrip = nullptr, const std::atomic<bool>* soloActive = nullptr)
        : NodeBase (BusesProperties().withInput ("In", juce::AudioChannelSet::stereo(), true)
                                     .withOutput ("Out", juce::AudioChannelSet::stereo(), true)),
          bound (boundStrip), anySolo (soloActive)
    { name = "Gain"; }
    void prepareToPlay (double sr, int) override { gl.reset (sr, 0.02); gr.reset (sr, 0.02); }
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        float db = gainDb.load(), p = pan.load(), on = 1.0f;
        if (bound != nullptr)
        {
            db = bound->gainDb.load(); p = bound->pan.load();
            const bool soloing = anySolo != nullptr && anySolo->load();
            on = (bound->mute.load() || (soloing && ! bound->solo.load())) ? 0.0f : 1.0f;
        }
        const float g = db <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain (db);
        gl.setTargetValue (g * on * juce::jmin (1.0f, 1.0f - p));
        gr.setTargetValue (g * on * juce::jmin (1.0f, 1.0f + p));
        gl.applyGain (b.getWritePointer (0), b.getNumSamples());
        if (b.getNumChannels() > 1) gr.applyGain (b.getWritePointer (1), b.getNumSamples());
        meter (b);
        if (bound != nullptr)
        {   // this block's level (not the box's running max, which only the patch view resets)
            const int n = b.getNumSamples();
            const float l = b.getMagnitude (0, 0, n), r = b.getNumChannels() > 1 ? b.getMagnitude (1, 0, n) : l;
            if (l > bound->peakL.load()) bound->peakL = l;
            if (r > bound->peakR.load()) bound->peakR = r;
        }
    }
    std::atomic<float> gainDb { 0.0f }, pan { 0.0f };
    Strip* bound = nullptr;
    const std::atomic<bool>* anySolo = nullptr;
private:
    juce::LinearSmoothedValue<float> gl, gr;
};

// One output: a stereo pair on a device. In the mixer it is an output strip (inserts, fader).
struct OutputBus
{
    int id = 0;
    Strip strip;
    juce::String device;      // empty = main device
    int first = 0;            // first channel of the pair
    juce::String error;
    juce::AudioBuffer<float> acc;        // audio thread: what goes out this block
    Feed sendFeed;                       // to an extra device
    // routing, written by Engine::updateRouting under the bus lock
    bool direct = true;
    OutputSink* sink = nullptr;
    std::atomic<int> testLeft { 0 };     // samples of test tone still to play
    double testPhase = 0;

    OutputBus() { acc.setSize (2, 16384); }
};

// Patch node that hands its input to an output bus
class OutputNode : public NodeBase
{
public:
    explicit OutputNode (OutputBus& b)
        : NodeBase (BusesProperties().withInput ("In", juce::AudioChannelSet::stereo(), true)), bus (b)
    { name = b.strip.name; }
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        const int n = juce::jmin (b.getNumSamples(), bus.acc.getNumSamples());
        for (int c = 0; c < 2; ++c) bus.acc.addFrom (c, 0, b, juce::jmin (c, b.getNumChannels() - 1), 0, n);
        meter (b);
    }
    OutputBus& bus;
};

using NodeID = juce::AudioProcessorGraph::NodeID;

class Engine : private juce::AudioIODeviceCallback, private juce::ChangeListener
{
public:
    static constexpr int defaultInputs = 5;
    int numInputs() const { return (int) inputs.size(); }
    Strip& addInput();
    void removeInput (int index);

    Engine();
    ~Engine() override;

    void startAudio();

    Strip& input (int i) { return *inputs[(size_t) i]; }
    Strip& master()      { return outputs.front()->strip; }

    // inputs
    bool setSource (int i, const SourceSpec&, juce::String& error);
    InputHub hub;

    // outputs (bus 0 = main: its device is the clock of the whole engine)
    juce::AudioDeviceManager deviceManager;
    juce::StringArray outputDevices();
    juce::StringArray outputChannelNames (const juce::String& device);
    juce::String outputName();                     // main device
    int numOutputs() const { return (int) outputs.size(); }
    OutputBus& output (int i) { return *outputs[(size_t) i]; }
    OutputBus* busById (int id);
    OutputBus& addOutput (int forcedId = -1);
    void removeOutput (int id);
    juce::String setOutputDest (int id, const juce::String& device, int first);
    juce::String busDevice (const OutputBus& b);   // resolved device name
    std::function<void()> onOutputsChanged;
    static juce::uint64 busBit (int id) { return id >= 0 && id < 64 ? (juce::uint64) 1 << id : 0; }

    // routing shared by both views: setting it in the mixer rewires the patch,
    // and patch edits update the mixer (what each input reaches)
    void setRoutes (int input, juce::uint64 mask);
    void syncMixerFromPatch();
    double sampleRate() const { return sr; }
    int blockSize() const     { return block; }

    // plugins
    juce::AudioPluginFormatManager formats;
    juce::KnownPluginList knownPlugins;
    std::unique_ptr<juce::PropertiesFile> props;
    void loadPlugin (Strip&, int slot, const juce::PluginDescription&, juce::MemoryBlock state, bool bypass,
                     std::function<void (juce::String)> done);
    void removePlugin (Strip&, int slot);           // empties the slot
    void deleteSlot (Strip&, int slot);              // removes the slot row
    std::function<void (juce::AudioPluginInstance*)> beforePluginDeleted;

    // sample rate / buffer size of the main device, test tone per output
    juce::Array<double> availableSampleRates();
    juce::String setSampleRate (double);
    juce::Array<int> availableBufferSizes();
    juce::String setBufferSize (int);
    void playTestTone (int busId);

    // inserts: the plug-in boxes of a channel's chain in the patch (the mixer shows these)
    struct ChainRef { bool output = false; int key = 0; };      // key = input index or bus id
    std::vector<NodeID> inserts (ChainRef);
    void resetPeaks();                 // clear every meter accumulator (UI view switch)
    int ownInserts (ChainRef);
    juce::Point<float> freeSpot (juce::Point<float> want);         // inserts[0..own) belong to this channel only; the rest are shared
    bool unshareFaders();              // a fader fed by several inputs becomes a Gain box; each input gets its own
    NodeID stripGainFor (int inputIndex);
    NodeID ensureStripGain (int inputIndex);
    void insertPlugin (ChainRef, int position, const juce::PluginDescription&,
                       std::function<void (NodeID, juce::String)> done);
    void removeInsert (ChainRef, NodeID);
    void moveInsert (ChainRef, int from, int to);
    juce::AudioPluginInstance* pluginOf (NodeID);

    // which view is shown (the audio is always the patch graph)
    enum class Mode { Mixer, Patch };
    void setMode (Mode m) { mode.store ((int) m); }
    Mode getMode() const { return (Mode) mode.load(); }
    juce::AudioProcessorGraph graph;
    NodeID addSourceNode (int index, juce::Point<float> pos);
    NodeID addGainNode (juce::Point<float> pos, float gainDb = 0, float pan = 0, int boundInput = -1);
    void addPluginNode (const juce::PluginDescription&, juce::Point<float> pos, juce::MemoryBlock state, bool bypass,
                        std::function<void (NodeID, juce::String)> done);
    void removeNode (NodeID);
    bool connectNodes (NodeID src, NodeID dst);
    void disconnectNodes (NodeID src, NodeID dst);
    bool hasSourceNode (int index);
    bool hasOutputNode (int busId);
    NodeID addOutputNode (int busId, juce::Point<float> pos);
    std::unique_ptr<juce::XmlElement> savePatch();
    void loadPatch (const juce::XmlElement&, std::function<void()> done);
    std::unique_ptr<juce::XmlElement> patchFromMixer();
    void clearPatch();
    bool patchIsEmpty();

    // test hook: run one block of the engine as the main device would
    void renderForTest (float* const* out, int numOut, int n)
    {
        audioDeviceIOCallbackWithContext (nullptr, 0, out, numOut, n, {});
    }

    // sessions
    std::unique_ptr<juce::XmlElement> saveSession();
    void loadSession (const juce::XmlElement&, std::function<void()> done);
    void clearSession();
    static juce::File dataDir();
    juce::File autosaveFile() const { return dataDir().getChildFile ("session.patchboxxx"); }

private:
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override {}
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void runStrip (Strip&, juce::AudioBuffer<float>&, int n, bool audible);
    juce::String openMain (const juce::String& device);
    void updateRouting();
    void dropStripPlugins (Strip&);
    NodeID sourceNodeFor (int index);
    NodeID outputNodeFor (int busId);
    void applyRoutesToPatch (int index);
    void applyFader (Strip&, juce::AudioBuffer<float>&, int n);
    void bindStripGains();
    void ensureDefaultPatch();
    int indexOfStrip (const Strip*) const;
    std::set<NodeID> outsOf (NodeID), insOf (NodeID);
    bool isOutputNode (NodeID), isPluginNode (NodeID);
    juce::Point<float> posOf (NodeID);
    void setPos (NodeID, juce::Point<float>);
    std::atomic<bool> soloActive { false };
    struct InputWalk  { NodeID src, last, fader; std::vector<NodeID> plugins; int own = 0; };   // plugins[own..] are shared
    struct OutputWalk { NodeID out; std::vector<NodeID> plugins; };
    InputWalk walkInput (int index);
    OutputWalk walkOutput (int busId);
    void shiftRight (const std::vector<NodeID>&, float dx);

    std::vector<std::unique_ptr<Strip>> inputs;
    std::vector<std::unique_ptr<OutputBus>> outputs;
    juce::CriticalSection busLock;
    std::unique_ptr<juce::AudioIODeviceType> sinkType;
    std::map<juce::String, std::unique_ptr<OutputSink>> sinks;
    juce::String lastMainDevice;
    juce::AudioBuffer<float> mix, work;
    juce::MidiBuffer graphMidi;
    std::atomic<int> mode { 0 };
    double sr = 48000.0;
    int block = 512;
};
