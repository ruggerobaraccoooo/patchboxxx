#include "Engine.h"
#include <set>

juce::File Engine::dataDir()
{
    auto support = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Application Support");
    auto d = support.getChildFile ("Patchboxxx");
    auto old = support.getChildFile ("Hostbox");          // the app was called Hostbox before: carry its data over once
    if (! d.isDirectory() && old.isDirectory())
    {
        old.copyDirectoryTo (d);
        d.getChildFile ("session.hostbox").moveFileTo (d.getChildFile ("session.patchboxxx"));
        d.getChildFile ("Patchboxxx.settings").moveFileTo (d.getChildFile ("Patchboxxx.settings"));
        for (auto& f : d.findChildFiles (juce::File::findFiles, false, "*.hostbox"))
            f.moveFileTo (f.withFileExtension ("patchboxxx"));
    }
    d.createDirectory();
    return d;
}

Engine::Engine()
{
    for (int i = 0; i < defaultInputs; ++i)
    {
        inputs.push_back (std::make_unique<Strip>());
        inputs.back()->name = "Input " + juce::String (i + 1);
    }
    auto main = std::make_unique<OutputBus>();
    main->id = 0;
    main->strip.name = "Output 1";
    outputs.push_back (std::move (main));
    work.setSize (2, 16384);
    mix.setSize (2, 16384);

    sinkType.reset (juce::AudioIODeviceType::createAudioIODeviceType_CoreAudio());
    sinkType->scanForDevices();
    formats.addDefaultFormats();
    graph.setPlayConfigDetails (0, 2, 48000.0, 512);

    juce::PropertiesFile::Options o;
    o.applicationName = "Patchboxxx";
    o.filenameSuffix = ".settings";
    o.folderName = "Patchboxxx";
    o.osxLibrarySubFolder = "Application Support";
    props = std::make_unique<juce::PropertiesFile> (dataDir().getChildFile ("Patchboxxx.settings"), o);

    if (auto xml = juce::XmlDocument::parse (dataDir().getChildFile ("plugins.xml")))
        knownPlugins.recreateFromXml (*xml);
    knownPlugins.addChangeListener (this);
    graph.addChangeListener (this);
    hub.onAsyncError = [this] (Feed* f, juce::String err)
    {
        for (auto& s : inputs)
            if (&s->feed == f) s->sourceError = err;
        if (onOutputsChanged) onOutputsChanged();
    };
    ensureDefaultPatch();
}

void Engine::dropStripPlugins (Strip& s)
{
    for (int i = s.chain.size(); --i >= 0;)
        if (auto p = s.chain.setPlugin (i, nullptr))
            if (beforePluginDeleted) beforePluginDeleted (p.get());
}

Engine::~Engine()
{
    deviceManager.removeChangeListener (this);
    graph.removeChangeListener (this);
    deviceManager.removeAudioCallback (this);
    deviceManager.closeAudioDevice();
    sinks.clear();
    for (auto& s : inputs) hub.detach (&s->feed);
    for (auto& s : inputs) dropStripPlugins (*s);
    for (auto& b : outputs) dropStripPlugins (b->strip);
    for (auto* n : graph.getNodes())
        if (auto* p = dynamic_cast<juce::AudioPluginInstance*> (n->getProcessor()))
            if (beforePluginDeleted) beforePluginDeleted (p);
    graph.clear();
}

void Engine::startAudio()
{
    deviceManager.initialise (0, 2, nullptr, true);
    deviceManager.addAudioCallback (this);
    deviceManager.addChangeListener (this);
    if (auto* d = deviceManager.getCurrentAudioDevice()) openMain (d->getName());
}

void Engine::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    if (source == &graph)
    {
        if (unshareFaders()) return;           // patch changed again: handled on the next callback
        syncMixerFromPatch();
        if (onOutputsChanged) onOutputsChanged();
        return;
    }
    if (source == &deviceManager)
    {
        // the main device can change behind our back (e.g. Bluetooth headphones drop out and
        // macOS falls back to the speakers): Output 1 always follows it, the others re-route
        const auto now = outputName();
        if (now != lastMainDevice)
        {
            lastMainDevice = now;
            if (now.isNotEmpty())
            {
                const int want = juce::jmax (2, outputChannelNames (now).size());
                auto setup = deviceManager.getAudioDeviceSetup();
                if (setup.outputChannels.countNumberOfSetBits() < want) { openMain (now); return; }
            }
            outputs.front()->device = now;
            updateRouting();
        }
        return;
    }
    if (auto xml = knownPlugins.createXml())
        xml->writeTo (dataDir().getChildFile ("plugins.xml"));
}

//==============================================================================
bool Engine::setSource (int i, const SourceSpec& spec, juce::String& error)
{
    auto& s = input (i);
    s.source = spec;
    s.sourceError = {};
    if (! hub.attach (spec, &s.feed, error))
    {
        s.sourceError = error;
        return false;
    }
    return true;
}

juce::StringArray Engine::outputDevices()
{
    if (auto* t = deviceManager.getCurrentDeviceTypeObject())
    {
        t->scanForDevices();
        return t->getDeviceNames (false);
    }
    sinkType->scanForDevices();
    return sinkType->getDeviceNames (false);
}

juce::StringArray Engine::outputChannelNames (const juce::String& device)
{
    if (auto* cur = deviceManager.getCurrentAudioDevice())
        if (cur->getName() == device) return cur->getOutputChannelNames();
    std::unique_ptr<juce::AudioIODevice> d (sinkType->createDevice (device, {}));
    return d != nullptr ? d->getOutputChannelNames() : juce::StringArray();
}

juce::String Engine::outputName()
{
    auto* d = deviceManager.getCurrentAudioDevice();
    return d != nullptr ? d->getName() : juce::String();
}

// the main device is opened with all its outputs, so every pair can be addressed directly
juce::String Engine::openMain (const juce::String& device)
{
    auto setup = deviceManager.getAudioDeviceSetup();
    setup.outputDeviceName = device;
    setup.inputDeviceName = {};
    setup.useDefaultInputChannels = false;
    setup.inputChannels.clear();
    setup.useDefaultOutputChannels = false;
    setup.outputChannels.clear();
    setup.outputChannels.setRange (0, juce::jmax (2, outputChannelNames (device).size()), true);
    auto err = deviceManager.setAudioDeviceSetup (setup, true);
    outputs.front()->device = outputName();
    lastMainDevice = outputName();
    updateRouting();
    return err;
}

OutputBus* Engine::busById (int id)
{
    for (auto& b : outputs) if (b->id == id) return b.get();
    return nullptr;
}

juce::String Engine::busDevice (const OutputBus& b)
{
    return b.device.isEmpty() ? outputName() : b.device;
}

OutputBus& Engine::addOutput (int forcedId)
{
    auto b = std::make_unique<OutputBus>();
    int id = forcedId;
    if (id < 0) { id = 1; while (busById (id) != nullptr) ++id; }
    b->id = juce::jmin (id, 63);
    b->strip.name = "Output " + juce::String (numOutputs() + 1);
    // default: the next free pair on the main device, else its 1/2
    b->device = outputName();
    const int chans = outputChannelNames (b->device).size();
    std::set<int> used;
    for (auto& o : outputs) if (busDevice (*o) == b->device) used.insert (o->first);
    for (int f = 0; f + 1 < chans; f += 2) if (used.count (f) == 0) { b->first = f; break; }
    b->strip.feed.prepare (sr);
    b->strip.chain.prepare (sr, block);
    b->strip.gL.reset (sr, 0.02); b->strip.gR.reset (sr, 0.02);
    b->strip.gL.setCurrentAndTargetValue (1.0f); b->strip.gR.setCurrentAndTargetValue (1.0f);
    auto& ref = *b;
    {
        const juce::ScopedLock sl (busLock);
        outputs.push_back (std::move (b));
    }
    updateRouting();
    return ref;
}

void Engine::removeOutput (int id)
{
    if (id == outputs.front()->id) return;
    std::vector<NodeID> nodes = walkOutput (id).plugins;
    for (auto* n : graph.getNodes())
        if (auto* o = dynamic_cast<OutputNode*> (n->getProcessor())) if (o->bus.id == id) nodes.push_back (n->nodeID);
    for (auto nid : nodes)
        if (auto* p = pluginOf (nid)) if (beforePluginDeleted) beforePluginDeleted (p);

    std::unique_ptr<OutputBus> gone;
    {
        const juce::ScopedLock sl (busLock);           // audio thread is not inside a block now
        for (auto nid : nodes) graph.removeNode (nid);
        for (auto& s : inputs)
        {
            const auto m = s->outMask.load();
            if ((m & busBit (id)) == 0) continue;
            const auto rest = m & ~busBit (id);
            s->outMask = rest != 0 ? rest : busBit (outputs.front()->id);
        }
        for (auto it = outputs.begin(); it != outputs.end(); ++it)
            if ((*it)->id == id) { gone = std::move (*it); outputs.erase (it); break; }
        if (gone != nullptr && gone->sink != nullptr) gone->sink->detach (&gone->sendFeed);
    }
    if (gone != nullptr) dropStripPlugins (gone->strip);
    updateRouting();
}

juce::String Engine::setOutputDest (int id, const juce::String& device, int first)
{
    auto* b = busById (id);
    if (b == nullptr) return "No such output";
    if (b == outputs.front().get() && device != outputName())
    {
        b->first = first;
        return openMain (device);
    }
    {
        const juce::ScopedLock sl (busLock);
        b->device = device;
        b->first = first;
    }
    updateRouting();
    return {};
}

void Engine::updateRouting()
{
    const auto main = outputName();
    const juce::ScopedLock sl (busLock);
    for (auto& bp : outputs)
    {
        auto& b = *bp;
        if (b.sink != nullptr) { b.sink->detach (&b.sendFeed); b.sink = nullptr; }
        b.error = {};
        const auto dev = b.device.isEmpty() ? main : b.device;
        if (dev == main) { b.direct = true; continue; }
        b.direct = false;
        auto it = sinks.find (dev);
        if (it == sinks.end())
        {
            auto sink = std::make_unique<OutputSink> (*sinkType, dev);
            juce::String err;
            if (! sink->start (sr, err)) { b.error = err; continue; }
            it = sinks.emplace (dev, std::move (sink)).first;
        }
        b.sendFeed.setSourceRate (sr);
        it->second->attach (&b.sendFeed, b.first);
        b.sink = it->second.get();
    }
    for (auto it = sinks.begin(); it != sinks.end();)
        it = it->second->empty() ? sinks.erase (it) : std::next (it);
    if (onOutputsChanged) juce::MessageManager::callAsync ([this] { if (onOutputsChanged) onOutputsChanged(); });
}

juce::Array<double> Engine::availableSampleRates()
{
    if (auto* d = deviceManager.getCurrentAudioDevice()) return d->getAvailableSampleRates();
    return {};
}

juce::String Engine::setSampleRate (double rate)
{
    auto setup = deviceManager.getAudioDeviceSetup();
    setup.sampleRate = rate;
    auto err = deviceManager.setAudioDeviceSetup (setup, true);
    updateRouting();
    return err;
}

juce::Array<int> Engine::availableBufferSizes()
{
    if (auto* d = deviceManager.getCurrentAudioDevice()) return d->getAvailableBufferSizes();
    return {};
}

juce::String Engine::setBufferSize (int size)
{
    auto setup = deviceManager.getAudioDeviceSetup();
    setup.bufferSize = size;
    return deviceManager.setAudioDeviceSetup (setup, true);
}

void Engine::playTestTone (int busId)
{
    if (auto* b = busById (busId)) { b->testPhase = 0; b->testLeft = (int) (sr * 1.2); }
}

//==============================================================================
void Engine::audioDeviceAboutToStart (juce::AudioIODevice* d)
{
    sr = d->getCurrentSampleRate();
    block = d->getCurrentBufferSizeSamples();
    hub.setPreferredRate (sr);
    auto prep = [this] (Strip& s)
    {
        s.feed.prepare (sr);
        s.chain.prepare (sr, block);
        s.gL.reset (sr, 0.02); s.gR.reset (sr, 0.02);
    };
    for (auto& s : inputs) prep (*s);
    for (auto& b : outputs) { prep (b->strip); b->sendFeed.setSourceRate (sr); }
    graph.setPlayConfigDetails (0, 2, sr, block);
    graph.prepareToPlay (sr, block);
}

void Engine::applyFader (Strip& s, juce::AudioBuffer<float>& b, int n)
{
    const float db = s.gainDb.load();
    const float g = (db <= -59.9f || s.mute.load()) ? 0.0f : juce::Decibels::decibelsToGain (db);
    const float p = s.pan.load();
    s.gL.setTargetValue (g * juce::jmin (1.0f, 1.0f - p));
    s.gR.setTargetValue (g * juce::jmin (1.0f, 1.0f + p));
    s.gL.applyGain (b.getWritePointer (0), n);
    s.gR.applyGain (b.getWritePointer (1), n);
    const float pl = b.getMagnitude (0, 0, n), pr = b.getMagnitude (1, 0, n);
    if (pl > s.peakL.load()) s.peakL = pl;
    if (pr > s.peakR.load()) s.peakR = pr;
}

void Engine::runStrip (Strip& s, juce::AudioBuffer<float>& b, int n, bool audible)
{
    s.chain.process (b, n);
    const float db = s.gainDb.load();
    const float g = db <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain (db);
    const float p = s.pan.load();
    const float on = audible ? 1.0f : 0.0f;
    s.gL.setTargetValue (g * on * juce::jmin (1.0f, 1.0f - p));
    s.gR.setTargetValue (g * on * juce::jmin (1.0f, 1.0f + p));
    s.gL.applyGain (b.getWritePointer (0), n);
    s.gR.applyGain (b.getWritePointer (1), n);
    const float pl = b.getMagnitude (0, 0, n), pr = b.getMagnitude (1, 0, n);
    if (pl > s.peakL.load()) s.peakL = pl;
    if (pr > s.peakR.load()) s.peakR = pr;
}

void Engine::audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut, int n,
                                               const juce::AudioIODeviceCallbackContext&)
{
    for (int c = 0; c < numOut; ++c) if (out[c] != nullptr) juce::FloatVectorOperations::clear (out[c], n);
    if (n > work.getNumSamples()) return;
    const juce::ScopedTryLock tl (busLock);
    if (! tl.isLocked()) return;

    for (auto& b : outputs) b->acc.clear (0, n);
    // one engine for both views: the patch graph. Inputs' faders are bound Gain nodes,
    // OutputNodes add into their bus; the output strips' faders are applied here.
    bool solo = false;
    for (auto& s : inputs) solo = solo || s->solo.load();
    soloActive = solo;
    juce::AudioBuffer<float> m (mix.getArrayOfWritePointers(), 2, n);
    m.clear();
    graphMidi.clear();
    graph.processBlock (m, graphMidi);

    for (auto& bp : outputs)
    {
        auto& b = *bp;
        juce::AudioBuffer<float> a (b.acc.getArrayOfWritePointers(), 2, n);
        applyFader (b.strip, a, n);
        if (b.testLeft.load() > 0)
        {
            const int total = (int) (sr * 1.2), fade = (int) (sr * 0.01);
            int left = b.testLeft.load();
            const double inc = juce::MathConstants<double>::twoPi * 440.0 / sr;
            for (int i = 0; i < n && left > 0; ++i, --left)
            {
                const int pos = total - left;
                const float env = (float) juce::jmin (1.0, juce::jmin (pos, left) / (double) juce::jmax (1, fade));
                const float v = 0.25f * env * (float) std::sin (b.testPhase);
                b.testPhase += inc;
                a.addSample (0, i, v); a.addSample (1, i, v);
            }
            b.testLeft = left;
            const float pl = a.getMagnitude (0, 0, n);
            if (pl > b.strip.peakL.load()) { b.strip.peakL = pl; b.strip.peakR = pl; }
        }
    }

    for (auto& bp : outputs)
    {
        auto& b = *bp;
        const float* L = b.acc.getReadPointer (0);
        const float* R = b.acc.getReadPointer (1);
        if (b.direct)
        {
            if (numOut == 1 && out[0] != nullptr)
            {
                juce::FloatVectorOperations::addWithMultiply (out[0], L, 0.5f, n);
                juce::FloatVectorOperations::addWithMultiply (out[0], R, 0.5f, n);
                continue;
            }
            if (b.first < numOut && out[b.first] != nullptr)         juce::FloatVectorOperations::add (out[b.first], L, n);
            if (b.first + 1 < numOut && out[b.first + 1] != nullptr) juce::FloatVectorOperations::add (out[b.first + 1], R, n);
        }
        else if (b.sink != nullptr) b.sendFeed.push (L, R, n);
    }
}

//==============================================================================
void Engine::loadPlugin (Strip& s, int slot, const juce::PluginDescription& desc, juce::MemoryBlock state, bool bypass,
                         std::function<void (juce::String)> done)
{
    Strip* sp = &s;
    formats.createPluginInstanceAsync (desc, sr, block,
        [this, sp, slot, state, bypass, done] (std::unique_ptr<juce::AudioPluginInstance> inst, const juce::String& err)
        {
            if (inst == nullptr) { if (done) done (err.isNotEmpty() ? err : juce::String ("Couldn't load the plug-in")); return; }
            if (state.getSize() > 0) inst->setStateInformation (state.getData(), (int) state.getSize());
            while (sp->chain.size() <= slot) sp->chain.addSlot();
            auto old = sp->chain.setPlugin (slot, std::move (inst));
            sp->chain.slot (slot).bypass = bypass;
            if (old != nullptr) { if (beforePluginDeleted) beforePluginDeleted (old.get()); old->releaseResources(); }
            if (done) done ({});
        });
}

void Engine::removePlugin (Strip& s, int slot)
{
    if (auto old = s.chain.setPlugin (slot, nullptr))
    {
        if (beforePluginDeleted) beforePluginDeleted (old.get());
        old->releaseResources();
    }
}

void Engine::deleteSlot (Strip& s, int slot)
{
    if (auto old = s.chain.removeSlot (slot))
    {
        if (beforePluginDeleted) beforePluginDeleted (old.get());
        old->releaseResources();
    }
}

//==============================================================================
static void stripToXml (Strip& s, juce::XmlElement& e)
{
    e.setAttribute ("name", s.name);
    e.setAttribute ("gain", (double) s.gainDb.load());
    e.setAttribute ("pan", (double) s.pan.load());
    e.setAttribute ("mute", s.mute.load());
    e.setAttribute ("solo", s.solo.load());
    e.setAttribute ("outs", juce::String ((juce::int64) s.outMask.load()));
    e.setAttribute ("slots", s.visibleSlots);
    s.source.toXml (*e.createNewChildElement ("Source"));
    auto* slots = e.createNewChildElement ("Slots");
    slots->setAttribute ("count", s.chain.size());
    for (int i = 0; i < s.chain.size(); ++i)
    {
        auto& sl = s.chain.slot (i);
        if (sl.plugin == nullptr) continue;
        auto* x = slots->createNewChildElement ("Slot");
        x->setAttribute ("index", i);
        x->setAttribute ("bypass", sl.bypass.load());
        x->addChildElement (sl.plugin->getPluginDescription().createXml().release());
        juce::MemoryBlock mb;
        sl.plugin->getStateInformation (mb);
        x->createNewChildElement ("State")->addTextElement (mb.toBase64Encoding());
    }
}

std::unique_ptr<juce::XmlElement> Engine::saveSession()
{
    auto xml = std::make_unique<juce::XmlElement> ("HostboxSession");
    xml->setAttribute ("version", 2);
    xml->setAttribute ("mode", getMode() == Mode::Patch ? "patch" : "mixer");
    auto* o = xml->createNewChildElement ("Output");
    o->setAttribute ("device", outputName());
    o->setAttribute ("rate", sr);
    for (int i = 0; i < numInputs(); ++i)
    {
        auto* e = xml->createNewChildElement ("Strip");
        e->setAttribute ("role", "input");
        e->setAttribute ("index", i);
        stripToXml (input (i), *e);
    }
    for (auto& b : outputs)
    {
        auto* e = xml->createNewChildElement ("Strip");
        e->setAttribute ("role", "output");
        e->setAttribute ("id", b->id);
        e->setAttribute ("device", b->device);
        e->setAttribute ("first", b->first);
        stripToXml (b->strip, *e);
    }
    xml->addChildElement (savePatch().release());
    return xml;
}

void Engine::clearSession()
{
    clearPatch();
    while (numOutputs() > 1) removeOutput (outputs.back()->id);
    auto reset = [this] (Strip& s)
    {
        for (int i = s.chain.size(); --i >= 0;) deleteSlot (s, i);
        s.gainDb = 0.0f; s.pan = 0.0f; s.mute = false; s.solo = false; s.outMask = 1;
    };
    while (numInputs() > defaultInputs) removeInput (numInputs() - 1);
    while (numInputs() < defaultInputs) addInput();
    for (int i = 0; i < numInputs(); ++i)
    {
        juce::String err;
        setSource (i, {}, err);
        reset (input (i));
        input (i).name = "Input " + juce::String (i + 1);
    }
    reset (master());
    master().name = "Output 1";
    outputs.front()->first = 0;
    for (auto& s : inputs) s->visibleSlots = PluginChain::defaultSlots;
    master().visibleSlots = PluginChain::defaultSlots;
    setMode (Mode::Mixer);
    clearPatch();
    ensureDefaultPatch();
}

void Engine::loadSession (const juce::XmlElement& xml, std::function<void()> done)
{
    clearSession();
    juce::String mainDev;
    if (auto* o = xml.getChildByName ("Output")) mainDev = o->getStringAttribute ("device");
    setMode (xml.getStringAttribute ("mode") == "patch" ? Mode::Patch : Mode::Mixer);

    // the patch is the engine; sessions from before keep their plug-ins in mixer slots:
    // those are loaded first and turned into a patch
    auto* patchXml = xml.getChildByName ("Patch");
    const bool hasPatch = patchXml != nullptr && patchXml->getNumChildElements() > 0;
    auto patchCopy = hasPatch ? std::make_shared<juce::XmlElement> (*patchXml) : nullptr;
    auto chainsLeft = std::make_shared<int> (1);
    std::function<void()> afterChains = [this, chainsLeft, patchCopy, done]
    {
        if (--*chainsLeft > 0) return;
        auto finishAll = [this, done]
        {
            bindStripGains();
            ensureDefaultPatch();
            syncMixerFromPatch();
            if (done) done();
        };
        if (patchCopy != nullptr) { loadPatch (*patchCopy, finishAll); return; }
        auto px = patchFromMixer();
        for (auto& s : inputs) dropStripPlugins (*s);
        for (auto& b : outputs) dropStripPlugins (b->strip);
        loadPatch (*px, finishAll);
    };
    const auto devices = outputDevices();
    {
        int count = 0;
        for (auto* e : xml.getChildWithTagNameIterator ("Strip"))
            if (e->getStringAttribute ("role") == "input") count = juce::jmax (count, e->getIntAttribute ("index", -1) + 1);
        if (count > 0) while (numInputs() > count) removeInput (numInputs() - 1);
        while (numInputs() < count) addInput();
    }

    for (auto* e : xml.getChildWithTagNameIterator ("Strip"))
    {
        const auto role = e->getStringAttribute ("role");
        Strip* sp = nullptr;
        if (role == "input")
        {
            const int idx = e->getIntAttribute ("index", -1);
            if (idx < 0 || idx >= numInputs()) continue;
            sp = &input (idx);
            if (e->hasAttribute ("outs")) sp->outMask = (juce::uint64) e->getStringAttribute ("outs").getLargeIntValue();
            else sp->outMask = busBit (e->getIntAttribute ("out", 0));
            if (auto* src = e->getChildByName ("Source"))
            {
                juce::String err;
                setSource (idx, SourceSpec::fromXml (*src), err);
            }
        }
        else    // "output", or "master" from version 1
        {
            const int id = role == "master" ? 0 : e->getIntAttribute ("id", 0);
            auto* b = id == 0 ? outputs.front().get() : &addOutput (id);
            const auto dev = e->getStringAttribute ("device", role == "master" ? mainDev : juce::String());
            const int first = e->getIntAttribute ("first", 0);
            if (id == 0)
            {
                if (dev.isNotEmpty() && devices.contains (dev) && dev != outputName()) openMain (dev);
                b->first = first;
            }
            else if (dev.isEmpty() || devices.contains (dev)) setOutputDest (id, dev, first);
            sp = &b->strip;
        }
        auto& s = *sp;
        s.name   = e->getStringAttribute ("name", s.name);
        s.gainDb = (float) e->getDoubleAttribute ("gain", 0.0);
        s.pan    = (float) e->getDoubleAttribute ("pan", 0.0);
        s.mute   = e->getBoolAttribute ("mute");
        s.solo   = e->getBoolAttribute ("solo");
        s.visibleSlots = juce::jmax (PluginChain::defaultSlots, e->getIntAttribute ("slots", PluginChain::defaultSlots));
        if (auto* slots = e->getChildByName ("Slots"); slots != nullptr && ! hasPatch)   // old sessions: mixer-only plug-ins
        {
            while (s.chain.size() < slots->getIntAttribute ("count", PluginChain::defaultSlots)) s.chain.addSlot();
            for (auto* x : slots->getChildWithTagNameIterator ("Slot"))
            {
                auto* pd = x->getChildByName ("PLUGIN");
                if (pd == nullptr) continue;
                juce::PluginDescription desc;
                if (! desc.loadFromXml (*pd)) continue;
                juce::MemoryBlock state;
                if (auto* st = x->getChildByName ("State")) state.fromBase64Encoding (st->getAllSubText().trim());
                ++*chainsLeft;
                loadPlugin (s, x->getIntAttribute ("index"), desc, state, x->getBoolAttribute ("bypass"),
                            [afterChains] (juce::String) { afterChains(); });
            }
        }
    }
    if (auto* o = xml.getChildByName ("Output"))
    {
        const double rate = o->getDoubleAttribute ("rate", 0);
        if (rate > 0 && rate != sr && availableSampleRates().contains (rate)) setSampleRate (rate);
    }
    updateRouting();
    afterChains();
}

//==============================================================================
// Patch graph
static juce::Point<float> nodePos (juce::AudioProcessorGraph::Node& n)
{
    return { (float) (double) n.properties.getWithDefault ("x", 0), (float) (double) n.properties.getWithDefault ("y", 0) };
}
static void setNodePos (juce::AudioProcessorGraph::Node& n, juce::Point<float> p)
{
    n.properties.set ("x", p.x); n.properties.set ("y", p.y);
}

bool Engine::hasOutputNode (int busId)
{
    for (auto* n : graph.getNodes())
        if (auto* o = dynamic_cast<OutputNode*> (n->getProcessor())) if (o->bus.id == busId) return true;
    return false;
}

NodeID Engine::addOutputNode (int busId, juce::Point<float> pos)
{
    auto* b = busById (busId);
    if (b == nullptr || hasOutputNode (busId)) return {};
    auto n = graph.addNode (std::make_unique<OutputNode> (*b));
    if (n == nullptr) return {};
    n->properties.set ("type", "output");
    setNodePos (*n, pos);
    return n->nodeID;
}

bool Engine::hasSourceNode (int index)
{
    for (auto* n : graph.getNodes())
        if (auto* s = dynamic_cast<SourceNode*> (n->getProcessor())) if (s->index == index) return true;
    return false;
}

NodeID Engine::addSourceNode (int index, juce::Point<float> pos)
{
    if (index < 0 || index >= numInputs() || hasSourceNode (index)) return {};
    auto n = graph.addNode (std::make_unique<SourceNode> (input (index), index));
    if (n == nullptr) return {};
    n->properties.set ("type", "source");
    setNodePos (*n, pos);
    return n->nodeID;
}

NodeID Engine::addGainNode (juce::Point<float> pos, float gainDb, float pan, int boundInput)
{
    Strip* bound = boundInput >= 0 && boundInput < numInputs() && stripGainFor (boundInput).uid == 0 ? &input (boundInput) : nullptr;
    auto g = std::make_unique<GainNode> (bound, &soloActive);
    g->gainDb = gainDb; g->pan = pan;
    auto n = graph.addNode (std::move (g));
    if (n == nullptr) return {};
    n->properties.set ("type", "gain");
    setNodePos (*n, pos);
    return n->nodeID;
}

void Engine::addPluginNode (const juce::PluginDescription& desc, juce::Point<float> pos, juce::MemoryBlock state, bool bypass,
                            std::function<void (NodeID, juce::String)> done)
{
    formats.createPluginInstanceAsync (desc, sr, block,
        [this, pos, state, bypass, done] (std::unique_ptr<juce::AudioPluginInstance> inst, const juce::String& err)
        {
            if (inst == nullptr) { if (done) done ({}, err.isNotEmpty() ? err : juce::String ("Couldn't load the plug-in")); return; }
            if (state.getSize() > 0) inst->setStateInformation (state.getData(), (int) state.getSize());
            PluginChain::configureStereo (*inst, sr, block, false);
            auto n = graph.addNode (std::move (inst));
            if (n == nullptr) { if (done) done ({}, "Couldn't add the node"); return; }
            n->properties.set ("type", "plugin");
            setNodePos (*n, pos);
            n->setBypassed (bypass);
            if (done) done (n->nodeID, {});
        });
}

void Engine::removeNode (NodeID id)
{
    if (auto* n = graph.getNodeForId (id))
        if (auto* p = dynamic_cast<juce::AudioPluginInstance*> (n->getProcessor()))
            if (beforePluginDeleted) beforePluginDeleted (p);
    graph.removeNode (id);
}

bool Engine::connectNodes (NodeID src, NodeID dst)
{
    auto* s = graph.getNodeForId (src);
    auto* d = graph.getNodeForId (dst);
    if (s == nullptr || d == nullptr || src == dst) return false;
    const int so = s->getProcessor()->getTotalNumOutputChannels();
    const int di = d->getProcessor()->getTotalNumInputChannels();
    if (so == 0 || di == 0) return false;
    using C = juce::AudioProcessorGraph::Connection;
    std::vector<C> cs;
    if (so == 1)      for (int c = 0; c < di; ++c)             cs.push_back ({ { src, 0 }, { dst, c } });
    else if (di == 1) for (int c = 0; c < juce::jmin (so, 2); ++c) cs.push_back ({ { src, c }, { dst, 0 } });
    else              for (int c = 0; c < juce::jmin (so, di, 2); ++c) cs.push_back ({ { src, c }, { dst, c } });
    for (auto& c : cs) if (! graph.canConnect (c) && ! graph.isConnected (c)) return false;   // e.g. would make a loop
    for (auto& c : cs) graph.addConnection (c);
    return true;
}

void Engine::disconnectNodes (NodeID src, NodeID dst)
{
    for (auto& c : graph.getConnections())
        if (c.source.nodeID == src && c.destination.nodeID == dst) graph.removeConnection (c);
}

bool Engine::patchIsEmpty() { return graph.getNumNodes() == 0; }

void Engine::clearPatch()
{
    std::vector<NodeID> ids;
    for (auto* n : graph.getNodes()) ids.push_back (n->nodeID);
    for (auto id : ids) removeNode (id);
}

std::unique_ptr<juce::XmlElement> Engine::savePatch()
{
    auto xml = std::make_unique<juce::XmlElement> ("Patch");
    for (auto* n : graph.getNodes())
    {
        auto* e = xml->createNewChildElement ("Node");
        e->setAttribute ("uid", (int) n->nodeID.uid);
        e->setAttribute ("type", n->properties["type"].toString());
        const auto p = nodePos (*n);
        e->setAttribute ("x", p.x); e->setAttribute ("y", p.y);
        if (auto* s = dynamic_cast<SourceNode*> (n->getProcessor())) e->setAttribute ("index", s->index);
        if (auto* o = dynamic_cast<OutputNode*> (n->getProcessor())) e->setAttribute ("bus", o->bus.id);
        if (auto* g = dynamic_cast<GainNode*> (n->getProcessor()))
        {
            e->setAttribute ("gain", (double) g->gainDb.load());
            e->setAttribute ("pan", (double) g->pan.load());
            if (g->bound != nullptr) e->setAttribute ("strip", indexOfStrip (g->bound));
        }
        if (auto* pl = dynamic_cast<juce::AudioPluginInstance*> (n->getProcessor()))
        {
            e->setAttribute ("bypass", n->isBypassed());
            e->addChildElement (pl->getPluginDescription().createXml().release());
            juce::MemoryBlock mb;
            pl->getStateInformation (mb);
            e->createNewChildElement ("State")->addTextElement (mb.toBase64Encoding());
        }
    }
    std::set<std::pair<juce::uint32, juce::uint32>> links;
    for (auto& c : graph.getConnections()) links.insert ({ c.source.nodeID.uid, c.destination.nodeID.uid });
    for (auto& l : links)
    {
        auto* e = xml->createNewChildElement ("Link");
        e->setAttribute ("src", (int) l.first);
        e->setAttribute ("dst", (int) l.second);
    }
    return xml;
}

void Engine::loadPatch (const juce::XmlElement& xml, std::function<void()> done)
{
    clearPatch();
    auto ids = std::make_shared<std::map<int, NodeID>>();
    auto pending = std::make_shared<int> (1);
    auto links = std::make_shared<std::vector<std::pair<int, int>>>();
    for (auto* l : xml.getChildWithTagNameIterator ("Link"))
        links->push_back ({ l->getIntAttribute ("src"), l->getIntAttribute ("dst") });

    auto finish = [this, ids, pending, links, done]
    {
        if (--*pending > 0) return;
        for (auto& l : *links)
        {
            auto a = ids->find (l.first), b = ids->find (l.second);
            if (a != ids->end() && b != ids->end()) connectNodes (a->second, b->second);
        }
        if (done) done();
    };

    for (auto* e : xml.getChildWithTagNameIterator ("Node"))
    {
        const auto type = e->getStringAttribute ("type");
        const int uid = e->getIntAttribute ("uid");
        const juce::Point<float> pos ((float) e->getDoubleAttribute ("x"), (float) e->getDoubleAttribute ("y"));
        if (type == "output")
        {
            auto id = addOutputNode (e->getIntAttribute ("bus", 0), pos);
            if (id.uid != 0) (*ids)[uid] = id;
        }
        else if (type == "source")
        {
            auto id = addSourceNode (e->getIntAttribute ("index"), pos);
            if (id.uid != 0) (*ids)[uid] = id;
        }
        else if (type == "gain")
            (*ids)[uid] = addGainNode (pos, (float) e->getDoubleAttribute ("gain"), (float) e->getDoubleAttribute ("pan"),
                                       e->getIntAttribute ("strip", -1));
        else if (type == "plugin")
        {
            auto* pd = e->getChildByName ("PLUGIN");
            juce::PluginDescription desc;
            if (pd == nullptr || ! desc.loadFromXml (*pd)) continue;
            juce::MemoryBlock state;
            if (auto* st = e->getChildByName ("State")) state.fromBase64Encoding (st->getAllSubText().trim());
            ++*pending;
            addPluginNode (desc, pos, state, e->getBoolAttribute ("bypass"), [ids, uid, finish] (NodeID id, juce::String)
            {
                if (id.uid != 0) (*ids)[uid] = id;
                finish();
            });
        }
    }
    finish();
}

// The mixer's routing as a patch: input -> its inserts -> gain -> (sum per output) -> output inserts -> output
std::unique_ptr<juce::XmlElement> Engine::patchFromMixer()
{
    auto xml = std::make_unique<juce::XmlElement> ("Patch");
    int uid = 1000;
    auto node = [&] (const juce::String& type, float x, float y)
    {
        auto* e = xml->createNewChildElement ("Node");
        e->setAttribute ("uid", ++uid); e->setAttribute ("type", type);
        e->setAttribute ("x", x); e->setAttribute ("y", y);
        return e;
    };
    auto pluginNode = [&] (PluginChain::Slot& sl, float x, float y)
    {
        auto* e = node ("plugin", x, y);
        e->setAttribute ("bypass", sl.bypass.load());
        e->addChildElement (sl.plugin->getPluginDescription().createXml().release());
        juce::MemoryBlock mb; sl.plugin->getStateInformation (mb);
        e->createNewChildElement ("State")->addTextElement (mb.toBase64Encoding());
        return e;
    };
    auto link = [&] (int a, int b)
    {
        auto* e = xml->createNewChildElement ("Link");
        e->setAttribute ("src", a); e->setAttribute ("dst", b);
    };
    const float colW = 290.0f, rowH = 128.0f, top = 70.0f;
    int longest = 0;
    for (int i = 0; i < numInputs(); ++i)
    {
        int count = 0;
        for (int k = 0; k < input (i).chain.size(); ++k) if (input (i).chain.slot (k).plugin) ++count;
        longest = juce::jmax (longest, count);
    }
    std::map<int, std::vector<int>> tails;     // bus id -> gain nodes feeding it
    for (int i = 0; i < numInputs(); ++i)
    {
        auto& s = input (i);
        const float y = top + (float) i * rowH;
        auto* src = node ("source", 40.0f, y);
        src->setAttribute ("index", i);
        int prev = src->getIntAttribute ("uid"), col = 1;
        for (int k = 0; k < s.chain.size(); ++k)
            if (s.chain.slot (k).plugin)
            {
                auto* p = pluginNode (s.chain.slot (k), 40.0f + colW * (float) col++, y);
                link (prev, p->getIntAttribute ("uid"));
                prev = p->getIntAttribute ("uid");
            }
        auto* g = node ("gain", 40.0f + colW * (float) (longest + 1), y);
        g->setAttribute ("gain", (double) s.gainDb.load()); g->setAttribute ("pan", (double) s.pan.load());
        g->setAttribute ("strip", i);
        link (prev, g->getIntAttribute ("uid"));
        if (! s.mute.load())
            for (auto& b : outputs)
                if ((s.outMask.load() & busBit (b->id)) != 0) tails[b->id].push_back (g->getIntAttribute ("uid"));
    }
    const float startX = 40.0f + colW * (float) (longest + 2);
    const float span = rowH * (float) juce::jmax (1, numInputs() - 1);
    for (int bi = 0; bi < numOutputs(); ++bi)
    {
        auto& b = output (bi);
        const float y = numOutputs() == 1 ? top + span * 0.5f
                                          : top + span * (float) bi / (float) (numOutputs() - 1);
        float x = startX;
        std::vector<int> heads = tails[b.id];
        for (int k = 0; k < b.strip.chain.size(); ++k)
            if (b.strip.chain.slot (k).plugin)
            {
                auto* p = pluginNode (b.strip.chain.slot (k), x, y);
                for (int h : heads) link (h, p->getIntAttribute ("uid"));
                heads = { p->getIntAttribute ("uid") };
                x += colW;
            }
        auto* out = node ("output", x, y);
        out->setAttribute ("bus", b.id);
        for (int h : heads) link (h, out->getIntAttribute ("uid"));
    }
    return xml;
}

//==============================================================================
// Routing shared by mixer and patch
NodeID Engine::sourceNodeFor (int index)
{
    for (auto* n : graph.getNodes())
        if (auto* s = dynamic_cast<SourceNode*> (n->getProcessor())) if (s->index == index) return n->nodeID;
    return {};
}

NodeID Engine::outputNodeFor (int busId)
{
    for (auto* n : graph.getNodes())
        if (auto* o = dynamic_cast<OutputNode*> (n->getProcessor())) if (o->bus.id == busId) return n->nodeID;
    return {};
}

void Engine::syncMixerFromPatch()
{
    if (patchIsEmpty()) return;
    const auto cons = graph.getConnections();
    for (int i = 0; i < numInputs(); ++i)
    {
        juce::uint64 mask = 0;
        const auto src = sourceNodeFor (i);
        if (src.uid != 0)
        {
            std::set<juce::uint32> seen { src.uid };
            std::vector<NodeID> todo { src };
            while (! todo.empty())
            {
                const auto cur = todo.back(); todo.pop_back();
                if (auto* n = graph.getNodeForId (cur))
                    if (auto* o = dynamic_cast<OutputNode*> (n->getProcessor())) mask |= busBit (o->bus.id);
                for (auto& c : cons)
                    if (c.source.nodeID == cur && seen.insert (c.destination.nodeID.uid).second)
                        todo.push_back (c.destination.nodeID);
            }
        }
        input (i).outMask = mask;
    }
}

void Engine::setRoutes (int index, juce::uint64 mask)
{
    if (index < 0 || index >= numInputs()) return;
    input (index).outMask = mask;
    applyRoutesToPatch (index);
}

void Engine::applyRoutesToPatch (int index)
{
    if (patchIsEmpty()) return;
    const auto mask = input (index).outMask.load();
    auto isOut = [this] (NodeID id)
    {
        auto* n = graph.getNodeForId (id);
        return n != nullptr && dynamic_cast<OutputNode*> (n->getProcessor()) != nullptr;
    };
    auto outsOf = [this] (NodeID id)
    {
        std::set<NodeID> r;
        for (auto& c : graph.getConnections()) if (c.source.nodeID == id) r.insert (c.destination.nodeID);
        return r;
    };
    auto insOf = [this] (NodeID id)
    {
        std::set<NodeID> r;
        for (auto& c : graph.getConnections()) if (c.destination.nodeID == id) r.insert (c.source.nodeID);
        return r;
    };

    auto src = sourceNodeFor (index);
    if (src.uid == 0)
    {
        if (mask == 0) return;
        src = addSourceNode (index, { 40.0f, 70.0f + 128.0f * (float) index });
    }
    // walk this input's own chain (each next node fed only by it) to its last node
    NodeID tail = src;
    for (int guard = 0; guard < 64; ++guard)
    {
        std::vector<NodeID> next;
        for (auto d : outsOf (tail)) if (! isOut (d)) next.push_back (d);
        if (next.size() != 1 || insOf (next[0]).size() != 1) break;
        tail = next[0];
    }
    for (auto d : outsOf (tail)) if (isOut (d)) disconnectNodes (tail, d);

    for (int bi = 0; bi < numOutputs(); ++bi)
    {
        auto& b = output (bi);
        if ((mask & busBit (b.id)) == 0) continue;
        auto on = outputNodeFor (b.id);
        if (on.uid == 0)
        {
            float x = 0, y = 70.0f + 200.0f * (float) bi;
            for (auto* n : graph.getNodes()) x = juce::jmax (x, (float) (double) n->properties.getWithDefault ("x", 0));
            on = addOutputNode (b.id, { x + 290.0f, y });
        }
        connectNodes (tail, on);
    }
}

//==============================================================================
Strip& Engine::addInput()
{
    auto s = std::make_unique<Strip>();
    int n = numInputs() + 1;
    auto taken = [this] (const juce::String& nm) { for (auto& i : inputs) if (i->name == nm) return true; return false; };
    while (taken ("Input " + juce::String (n))) ++n;
    s->name = "Input " + juce::String (n);
    s->feed.prepare (sr);
    s->chain.prepare (sr, block);
    s->gL.reset (sr, 0.02); s->gR.reset (sr, 0.02);
    s->outMask = busBit (outputs.front()->id);
    auto& ref = *s;
    {
        const juce::ScopedLock sl (busLock);
        inputs.push_back (std::move (s));
    }
    applyRoutesToPatch (numInputs() - 1);      // in the patch: a new Input box wired to Output 1 ...
    ensureStripGain (numInputs() - 1);         // ... through its fader
    return ref;
}

void Engine::removeInput (int index)
{
    if (index < 0 || index >= numInputs() || numInputs() <= 1) return;
    hub.detach (&input (index).feed);
    std::unique_ptr<Strip> gone;
    {
        const juce::ScopedLock sl (busLock);
        auto w = walkInput (index);
        std::vector<NodeID> doomed (w.plugins.begin(), w.plugins.begin() + w.own);   // shared ones stay
        if (w.src.uid != 0) doomed.push_back (w.src);
        for (auto* n : graph.getNodes())
            if (auto* g = dynamic_cast<GainNode*> (n->getProcessor())) if (g->bound == inputs[(size_t) index].get()) doomed.push_back (n->nodeID);
        for (auto id : doomed) removeNode (id);
        gone = std::move (inputs[(size_t) index]);
        inputs.erase (inputs.begin() + index);
        for (auto* n : graph.getNodes())
            if (auto* s = dynamic_cast<SourceNode*> (n->getProcessor())) if (s->index > index) --s->index;
    }
    dropStripPlugins (*gone);
}

//==============================================================================
// Inserts = plug-in boxes in a channel's chain
std::set<NodeID> Engine::outsOf (NodeID id)
{
    std::set<NodeID> r;
    for (auto& c : graph.getConnections()) if (c.source.nodeID == id) r.insert (c.destination.nodeID);
    return r;
}
std::set<NodeID> Engine::insOf (NodeID id)
{
    std::set<NodeID> r;
    for (auto& c : graph.getConnections()) if (c.destination.nodeID == id) r.insert (c.source.nodeID);
    return r;
}
bool Engine::isOutputNode (NodeID id)
{
    auto* n = graph.getNodeForId (id);
    return n != nullptr && dynamic_cast<OutputNode*> (n->getProcessor()) != nullptr;
}
juce::AudioPluginInstance* Engine::pluginOf (NodeID id)
{
    auto* n = graph.getNodeForId (id);
    return n != nullptr ? dynamic_cast<juce::AudioPluginInstance*> (n->getProcessor()) : nullptr;
}
bool Engine::isPluginNode (NodeID id) { return pluginOf (id) != nullptr; }
juce::Point<float> Engine::posOf (NodeID id)
{
    if (auto* n = graph.getNodeForId (id))
        return { (float) (double) n->properties.getWithDefault ("x", 0), (float) (double) n->properties.getWithDefault ("y", 0) };
    return {};
}
void Engine::setPos (NodeID id, juce::Point<float> p)
{
    if (auto* n = graph.getNodeForId (id)) { n->properties.set ("x", p.x); n->properties.set ("y", p.y); }
}
void Engine::shiftRight (const std::vector<NodeID>& ids, float dx)
{
    for (auto id : ids) if (id.uid != 0) setPos (id, posOf (id) + juce::Point<float> (dx, 0));
}
int Engine::indexOfStrip (const Strip* s) const
{
    for (size_t i = 0; i < inputs.size(); ++i) if (inputs[i].get() == s) return (int) i;
    return -1;
}

NodeID Engine::stripGainFor (int index)
{
    if (index < 0 || index >= numInputs()) return {};
    for (auto* n : graph.getNodes())
        if (auto* g = dynamic_cast<GainNode*> (n->getProcessor())) if (g->bound == inputs[(size_t) index].get()) return n->nodeID;
    return {};
}

// source -> plug-in -> plug-in ... -> fader, following boxes that only this input feeds (exclusive,
// the first w.own of w.plugins). The walk then goes on through plug-ins that other inputs also feed
// (shared): the mixer lists them in every channel that runs through them.
Engine::InputWalk Engine::walkInput (int index)
{
    InputWalk w;
    w.src = sourceNodeFor (index);
    w.last = w.src;
    if (w.src.uid == 0) return w;
    const auto fader = stripGainFor (index);
    NodeID cur = w.src;
    bool exclusive = true;
    std::set<juce::uint32> seen { cur.uid };
    for (int guard = 0; guard < 128; ++guard)
    {
        std::vector<NodeID> next;
        for (auto d : outsOf (cur)) if (! isOutputNode (d)) next.push_back (d);
        if (next.size() != 1 || ! seen.insert (next[0].uid).second) break;
        const auto n = next[0];
        const bool sharedHere = insOf (n).size() != 1;
        if (n == fader && w.fader.uid == 0)
        {
            if (! exclusive || sharedHere) break;       // fed by others: not this channel's fader
            w.fader = n;
            cur = n;
            continue;                                   // look for shared plug-ins after it
        }
        if (! isPluginNode (n)) break;
        if (sharedHere) exclusive = false;
        if (exclusive && w.fader.uid != 0) break;       // post-fader exclusive plug-in: not an insert
        w.plugins.push_back (n);
        if (exclusive) { w.own = (int) w.plugins.size(); w.last = n; }
        cur = n;
    }
    return w;
}

// nearest canvas position to `want` where a box doesn't overlap another (boxes ~220x110 incl. margin)
juce::Point<float> Engine::freeSpot (juce::Point<float> want)
{
    auto clear = [this] (juce::Point<float> p)
    {
        const juce::Rectangle<float> r (p.x, p.y, 230.0f, 115.0f);
        for (auto* n : graph.getNodes())
        {
            const auto q = posOf (n->nodeID);
            if (n->properties.contains ("x") && r.intersects (juce::Rectangle<float> (q.x, q.y, 230.0f, 115.0f))) return false;
        }
        return true;
    };
    if (clear (want)) return want;
    juce::Point<float> best = want;
    float bestD = 1e30f;
    for (int dy = -8; dy <= 12; ++dy)
        for (int dx = -2; dx <= 10; ++dx)
        {
            const juce::Point<float> p (want.x + (float) dx * 40.0f, juce::jmax (10.0f, want.y + (float) dy * 40.0f));
            if (! clear (p)) continue;
            const float d = p.getDistanceSquaredFrom (want);
            if (d < bestD) { bestD = d; best = p; }
        }
    return best;
}

int Engine::ownInserts (ChainRef ref)
{
    return ref.output ? (int) walkOutput (ref.key).plugins.size() : walkInput (ref.key).own;
}

// a fader box that another input also feeds (directly or through a shared plug-in) is no longer
// that channel's fader: it becomes a plain Gain box at 0 dB and the channel gets its own fader
// right after its own chain, keeping the mixer value. Returns true if the patch changed.
bool Engine::unshareFaders()
{
    bool changed = false;
    for (int i = 0; i < numInputs(); ++i)
    {
        const auto g = stripGainFor (i);
        if (g.uid == 0) continue;
        const auto w = walkInput (i);
        if (w.fader == g) continue;
        bool shared = insOf (g).size() > 1;
        if (! shared && w.plugins.size() > (size_t) w.own)
            for (auto in : insOf (g)) if (in == w.plugins.back()) shared = true;
        if (! shared) continue;
        if (auto* n = graph.getNodeForId (g))
            if (auto* gn = dynamic_cast<GainNode*> (n->getProcessor()))
            {
                gn->gainDb = 0.0f; gn->pan = 0.0f;
                gn->bound = nullptr;
            }
        ensureStripGain (i);
        changed = true;
    }
    return changed;
}

// plug-ins right before an output box (each feeding only the next one)
Engine::OutputWalk Engine::walkOutput (int busId)
{
    OutputWalk w;
    w.out = outputNodeFor (busId);
    if (w.out.uid == 0) return w;
    std::set<NodeID> inputInserts;
    for (int i = 0; i < numInputs(); ++i) for (auto p : walkInput (i).plugins) inputInserts.insert (p);   // shared ones too
    NodeID cur = w.out;
    for (int guard = 0; guard < 128; ++guard)
    {
        auto ins = insOf (cur);
        if (ins.size() != 1) break;
        const auto p = *ins.begin();
        if (! isPluginNode (p) || outsOf (p).size() != 1 || inputInserts.count (p) > 0) break;
        w.plugins.insert (w.plugins.begin(), p);
        cur = p;
    }
    return w;
}

std::vector<NodeID> Engine::inserts (ChainRef ref)
{
    return ref.output ? walkOutput (ref.key).plugins : walkInput (ref.key).plugins;
}

NodeID Engine::ensureStripGain (int index)
{
    if (index < 0 || index >= numInputs()) return {};
    if (auto g = stripGainFor (index); g.uid != 0) return g;
    auto w = walkInput (index);
    if (w.src.uid == 0)
    {
        w.src = addSourceNode (index, { 40.0f, 70.0f + 128.0f * (float) index });
        w.last = w.src;
    }
    const auto p = posOf (w.last);
    const auto g = addGainNode (freeSpot ({ p.x + 290.0f, p.y }), 0, 0, index);
    const auto outs = outsOf (w.last);
    for (auto d : outs) { disconnectNodes (w.last, d); connectNodes (g, d); }
    connectNodes (w.last, g);
    if (outs.empty()) applyRoutesToPatch (index);
    return g;
}

// sessions saved before faders were bound: adopt the Gain box at the end of each input's chain
void Engine::bindStripGains()
{
    for (int i = 0; i < numInputs(); ++i)
    {
        if (stripGainFor (i).uid != 0 || sourceNodeFor (i).uid == 0) continue;
        auto w = walkInput (i);
        std::vector<NodeID> next;
        for (auto d : outsOf (w.last)) if (! isOutputNode (d)) next.push_back (d);
        if (next.size() == 1 && insOf (next[0]).size() == 1)
            if (auto* n = graph.getNodeForId (next[0]))
                if (auto* g = dynamic_cast<GainNode*> (n->getProcessor()); g != nullptr && g->bound == nullptr)
                {
                    input (i).gainDb = g->gainDb.load();
                    input (i).pan = g->pan.load();
                    g->bound = &input (i);
                    g->anySolo = &soloActive;
                    continue;
                }
        ensureStripGain (i);
    }
}

void Engine::ensureDefaultPatch()
{
    if (! patchIsEmpty()) return;
    if (auto xml = patchFromMixer()) loadPatch (*xml, {});
}

void Engine::insertPlugin (ChainRef ref, int position, const juce::PluginDescription& desc,
                           std::function<void (NodeID, juce::String)> done)
{
    addPluginNode (desc, {}, {}, false, [this, ref, position, done] (NodeID id, juce::String err)
    {
        if (id.uid == 0) { if (done) done ({}, err); return; }
        if (! ref.output)
        {
            ensureStripGain (ref.key);
            auto w = walkInput (ref.key);
            const int p = juce::jlimit (0, w.own, position);
            const NodeID prev = p == 0 ? w.src : w.plugins[(size_t) p - 1];
            const NodeID next = p < w.own ? w.plugins[(size_t) p] : w.fader;
            std::vector<NodeID> downstream (w.plugins.begin() + p, w.plugins.begin() + w.own);
            downstream.push_back (w.fader);
            setPos (id, posOf (next));
            shiftRight (downstream, 290.0f);
            disconnectNodes (prev, next);
            connectNodes (prev, id);
            connectNodes (id, next);
        }
        else
        {
            auto w = walkOutput (ref.key);
            if (w.out.uid == 0) w.out = addOutputNode (ref.key, { 900.0f, 70.0f });
            const int p = juce::jlimit (0, (int) w.plugins.size(), position);
            const NodeID next = p < (int) w.plugins.size() ? w.plugins[(size_t) p] : w.out;
            const auto heads = p == 0 ? insOf (next) : std::set<NodeID> { w.plugins[(size_t) p - 1] };
            std::vector<NodeID> downstream (w.plugins.begin() + p, w.plugins.end());
            downstream.push_back (w.out);
            setPos (id, posOf (next));
            shiftRight (downstream, 290.0f);
            for (auto h : heads) { disconnectNodes (h, next); connectNodes (h, id); }
            connectNodes (id, next);
        }
        if (done) done (id, {});
    });
}

void Engine::removeInsert (ChainRef, NodeID id)
{
    const auto heads = insOf (id), nexts = outsOf (id);
    removeNode (id);
    for (auto h : heads) for (auto n : nexts) connectNodes (h, n);
}

void Engine::moveInsert (ChainRef ref, int from, int to)
{
    auto list = inserts (ref);
    list.resize ((size_t) juce::jmin ((int) list.size(), ownInserts (ref)));
    if (from < 0 || to < 0 || from >= (int) list.size() || to >= (int) list.size() || from == to) return;
    std::set<NodeID> heads;
    NodeID tail;
    if (! ref.output)
    {
        auto w = walkInput (ref.key);
        heads = { w.src };
        tail = w.fader;
    }
    else
    {
        heads = insOf (list.front());
        tail = walkOutput (ref.key).out;
    }
    auto relink = [&] (const std::vector<NodeID>& seq, bool on)
    {
        auto f = [&] (NodeID a, NodeID b) { if (on) connectNodes (a, b); else disconnectNodes (a, b); };
        for (auto h : heads) f (h, seq.front());
        for (size_t i = 0; i + 1 < seq.size(); ++i) f (seq[i], seq[i + 1]);
        if (tail.uid != 0) f (seq.back(), tail);
    };
    relink (list, false);
    const auto pa = posOf (list[(size_t) from]), pb = posOf (list[(size_t) to]);
    setPos (list[(size_t) from], pb); setPos (list[(size_t) to], pa);
    std::swap (list[(size_t) from], list[(size_t) to]);
    relink (list, true);
}

void Engine::resetPeaks()
{
    for (auto* n : graph.getNodes())
        if (auto* b = dynamic_cast<NodeBase*> (n->getProcessor())) { b->peakL = 0.0f; b->peakR = 0.0f; }
    for (auto& s : inputs) { s->peakL = 0.0f; s->peakR = 0.0f; }
    for (auto& o : outputs) { o->strip.peakL = 0.0f; o->strip.peakR = 0.0f; }
}
