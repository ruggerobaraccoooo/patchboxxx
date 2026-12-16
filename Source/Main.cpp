#include "MixerView.h"
#include "Patch.h"
#include "Icon.h"

void forceDarkAppearance();   // ProcessTap.mm
void applyDockIcon();         // ProcessTap.mm

class MainWindow : public juce::DocumentWindow
{
public:
    explicit MainWindow (Engine& e) : DocumentWindow ("Patchboxxx", Theme::bg, allButtons)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (new MainView (e), true);
        setResizable (true, false);
        setResizeLimits (900, 820, 4000, 2400);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
        if (auto* v = view()) v->grabKeyboardFocus();
    }
    void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    bool keyPressed (const juce::KeyPress& k) override { return view() != nullptr && view()->keyPressed (k); }
    void activeWindowStatusChanged() override
    {
        if (isActiveWindow() && view() != nullptr && getCurrentlyFocusedComponent() == nullptr) view()->grabKeyboardFocus();
    }
    MainView* view() { return dynamic_cast<MainView*> (getContentComponent()); }
};

class PatchboxxxApp : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return "Patchboxxx"; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override          { return false; }

    void initialise (const juce::String& cmd) override
    {
        juce::LookAndFeel::setDefaultLookAndFeel (&look);
        engine = std::make_unique<Engine>();

        if (cmd.contains ("--fadertest"))
        {
            // a session saved before faders were bound, with a plug-in (loads asynchronously)
            auto* view = new MainView (*engine);
            view->setSize (1200, 900);
            view->setViewMode (Engine::Mode::Patch, false);
            juce::OwnedArray<juce::PluginDescription> found;
            for (auto* f : engine->formats.getFormats())
                if (f->getName() == "VST3")
                    for (auto& path : f->searchPathsForPlugins (f->getDefaultLocationsToSearch(), false))
                        if (path.contains ("Parametric")) f->findAllTypesForFile (found, path);
            auto xml = engine->saveSession();
            auto* patch = xml->getChildByName ("Patch");
            for (auto* nd : patch->getChildWithTagNameIterator ("Node")) nd->removeAttribute ("strip");   // old style: unbound
            if (! found.isEmpty())
            {
                auto* pn = patch->createNewChildElement ("Node");
                pn->setAttribute ("uid", 9999); pn->setAttribute ("type", "plugin");
                pn->addChildElement (found[0]->createXml().release());
            }
            engine->loadSession (*xml, [this, view]
            {
                view->refreshAll();
                auto* pv = dynamic_cast<PatchView*> (view->getChildComponent (view->getNumChildComponents() - 1));
                for (auto* c : view->getChildren()) if (auto* p = dynamic_cast<PatchView*> (c)) pv = p;
                const float shown = pv->testMoveFader (1, -12.0f);
                std::cout << "patch fader box -> -12 dB: strip gain " << engine->input (1).gainDb.load()
                          << " dB, slider shows " << shown << std::endl;
                engine->input (1).gainDb = -3.0f;
                const float shown2 = pv->testMoveFader (1, -3.0f);
                std::cout << "mixer -> -3 dB: patch slider shows " << shown2 << std::endl;
                delete view;
                juce::MessageManager::callAsync ([] { quit(); });
            });
            view->refreshAll();     // like startup: boxes are drawn before the plug-in finished loading
            return;
        }
        if (cmd.contains ("--tabtest"))
        {
            MainView v (*engine);
            auto name = [&] { return engine->getMode() == Engine::Mode::Patch ? "patch" : "mixer"; };
            std::cout << "start " << name();
            v.keyPressed (juce::KeyPress (juce::KeyPress::tabKey));
            std::cout << ", after Tab " << name() << " (patch nodes " << engine->graph.getNumNodes() << ")";
            v.keyPressed (juce::KeyPress (juce::KeyPress::tabKey));
            std::cout << ", after Tab " << name() << std::endl;
            juce::MessageManager::callAsync ([] { quit(); });
            return;
        }
        if (cmd.contains ("--selftest")) { selfTest(); return; }   // quits when done
        if (cmd.contains ("--voltest"))   // read-only: hardware volume of every output device
        {
            auto type = std::unique_ptr<juce::AudioIODeviceType> (juce::AudioIODeviceType::createAudioIODeviceType_CoreAudio());
            type->scanForDevices();
            for (auto& d : type->getDeviceNames (false))
            {
                const auto v = getDeviceVolume (d);
                std::cout << d << ": " << (v.available ? juce::String (juce::roundToInt (v.level * 100)) + "%" : juce::String ("no volume control"))
                          << (v.canMute ? (v.muted ? ", muted" : ", can mute") : "") << std::endl;
            }
            juce::MessageManager::callAsync ([] { quit(); });
            return;
        }
        if (cmd.contains ("--dbltest"))   // plug-in list double-click: mixer slot, then patch node
        {
            auto dir = juce::File (cmd.fromFirstOccurrenceOf ("--dbltest", false, false).trim().unquoted());
            juce::OwnedArray<juce::PluginDescription> found;
            for (auto* f : engine->formats.getFormats())
                if (f->getName() == "VST3")
                    for (auto& path : f->searchPathsForPlugins (f->getDefaultLocationsToSearch(), false))
                        if (path.contains ("Parametric")) f->findAllTypesForFile (found, path);
            if (found.isEmpty()) { std::cout << "no test plug-in" << std::endl; juce::MessageManager::callAsync ([] { quit(); }); return; }
            const auto desc = *found[0];
            auto* v = new MainView (*engine);
            v->setSize (1600, 900);
            v->setViewMode (Engine::Mode::Mixer, false);
            v->refreshAll();
            auto snap = [v, dir] (const char* name)
            {
                v->refreshAll(); v->demoLevels();
                auto img = v->createComponentSnapshot (v->getLocalBounds(), true, 2.0f);
                juce::FileOutputStream os (dir.getChildFile (name)); os.setPosition (0); os.truncate();
                juce::PNGImageFormat().writeImageToStream (img, os);
            };
            v->refreshAll();
            v->selectInputForTest (1);
            const int nodes0 = engine->graph.getNumNodes();
            v->addPluginFromList (desc);
            juce::Timer::callAfterDelay (2500, [this, v, desc, snap, nodes0]
            {
                auto& E = *engine;
                v->windows.closeAll();
                std::cout << "mixer double-click: input 2 inserts " << E.inserts ({ false, 1 }).size()
                          << ", input 1 inserts " << E.inserts ({ false, 0 }).size() << "  (expect 1, 0)" << std::endl;
                if (! E.inserts ({ false, 1 }).empty())
                    E.graph.getNodeForId (E.inserts ({ false, 1 })[0])->setBypassed (true);
                snap ("dbl-mixer.png");
                v->setViewMode (Engine::Mode::Patch, false);
                const int nodes1 = E.graph.getNumNodes();
                v->addPluginFromList (desc);
                juce::Timer::callAfterDelay (2500, [this, v, snap, nodes0, nodes1]
                {
                    auto& E = *engine;
                    v->windows.closeAll();
                    juce::AudioProcessorGraph::Node* last = nullptr;
                    for (auto* n : E.graph.getNodes()) if (last == nullptr || n->nodeID.uid > last->nodeID.uid) last = n;
                    int conns = 0;
                    for (auto& c : E.graph.getConnections()) if (c.source.nodeID == last->nodeID || c.destination.nodeID == last->nodeID) ++conns;
                    std::cout << "patch double-click: nodes " << nodes0 << " -> " << nodes1 << " -> " << E.graph.getNumNodes()
                              << ", new node is plug-in " << (dynamic_cast<juce::AudioPluginInstance*> (last->getProcessor()) != nullptr ? "yes" : "no")
                              << ", connections " << conns << "  (expect +1, +1, yes, 0)" << std::endl;
                    // shared plug-in: Input 1 fader and Input 3 fader both feed it
                    auto link = [&E] (NodeID a, NodeID b) { for (int ch = 0; ch < 2; ++ch) E.graph.addConnection ({ { a, ch }, { b, ch } }); };
                    const auto f1 = E.stripGainFor (0), f3 = E.stripGainFor (2);
                    link (f1, last->nodeID); link (f3, last->nodeID);
                    for (auto* n : E.graph.getNodes()) if (dynamic_cast<OutputNode*> (n->getProcessor()) != nullptr) link (last->nodeID, n->nodeID);
                    auto has = [&E] (int i, NodeID id) { for (auto x : E.inserts ({ false, i })) if (x == id) return true; return false; };
                    std::cout << "shared plug-in: in input 1 " << has (0, last->nodeID) << ", input 3 " << has (2, last->nodeID)
                              << ", input 4 " << has (3, last->nodeID) << ", own counts " << E.ownInserts ({ false, 0 }) << "/" << E.ownInserts ({ false, 2 })
                              << "  (expect 1, 1, 0, 0/0)" << std::endl;
                    // shared fader: Input 4's source also into Input 2 fader
                    const auto f2 = E.stripGainFor (1);
                    E.input (1).gainDb = -6.0f;
                    NodeID src4;
                    for (auto* n : E.graph.getNodes()) if (auto* sn = dynamic_cast<SourceNode*> (n->getProcessor())) if (sn->index == 3) src4 = n->nodeID;
                    link (src4, f2);
                    const bool changed = E.unshareFaders();
                    E.unshareFaders();
                    auto* old = dynamic_cast<GainNode*> (E.graph.getNodeForId (f2)->getProcessor());
                    std::cout << "shared fader: changed " << changed << ", input 2 has a new fader " << (E.stripGainFor (1).uid != 0 && E.stripGainFor (1) != f2)
                              << ", old box unbound " << (old->bound == nullptr) << " at " << old->gainDb.load() << " dB, input 2 still " << E.input (1).gainDb.load()
                              << " dB, input 4 fader unchanged " << (E.stripGainFor (3).uid != 0)
                              << "  (expect 1, 1, 1 at 0, -6, 1)" << std::endl;
                    v->refreshAll(); v->setViewMode (Engine::Mode::Mixer, false); snap ("share-mixer.png");
                    v->setViewMode (Engine::Mode::Patch, false);
                    E.output (0).strip.gainDb = -4.5f; E.output (0).strip.pan = 0.2f;
                    snap ("dbl-patch.png");
                    auto* pv = v->patchForTest();
                    const auto mid = pv->getLocalBounds().getCentre().toFloat();
                    pv->zoomBy (0.1f, mid);
                    std::cout << "zoom out clamps at " << pv->zoom << " (expect 0.3)";
                    snap ("zoom-out.png");
                    pv->zoomBy (100.0f, mid);
                    std::cout << ", zoom in clamps at " << pv->zoom << " (expect 2)";
                    snap ("zoom-in.png");
                    pv->zoomBy (1.0f / pv->zoom * 0.7f, mid);
                    std::cout << ", 70%: " << pv->zoom << "  (expect 0.7)" << std::endl;
                    snap ("zoom-70.png");
                    delete v;
                    juce::MessageManager::callAsync ([] { quit(); });
                });
            });
            return;
        }
        if (cmd.contains ("--icon"))
        {
            auto out = juce::File (cmd.fromFirstOccurrenceOf ("--icon", false, false).trim().unquoted());
            juce::Image img (juce::Image::ARGB, 1024, 1024, true);
            {
                juce::Graphics g (img);
                drawAppIcon (g, { 100.0f, 100.0f, 824.0f, 824.0f }, true);
            }
            juce::FileOutputStream os (out);
            os.setPosition (0); os.truncate();
            juce::PNGImageFormat().writeImageToStream (img, os);
            os.flush();
            juce::MessageManager::callAsync ([] { quit(); });
            return;
        }
        if (cmd.contains ("--snapshot"))
        {
            const bool patch = cmd.contains ("--patch");
            auto out = juce::File (cmd.fromFirstOccurrenceOf ("--snapshot", false, false).upToFirstOccurrenceOf ("--", false, false).trim().unquoted());
            if (cmd.contains ("--multi"))
            {
                auto& b2 = engine->addOutput(); b2.first = 2; b2.strip.name = "Headphones";
                auto& b3 = engine->addOutput(); b3.device = "Loopback Audio"; b3.strip.name = "Stream";
                engine->input (1).outMask = Engine::busBit (b2.id);
                engine->input (4).outMask = Engine::busBit (b3.id);
                engine->input (3).outMask = 0;
                engine->input (2).outMask = Engine::busBit (0) | Engine::busBit (b2.id);
                engine->addInput().name = "Guitar";
                b3.direct = false;
            }
            MainView v (*engine);
            v.setSize (1600, 900);
            if (patch)
            {
                v.setViewMode (Engine::Mode::Patch);
            }
            engine->input (0).pan = -0.5f;
            engine->input (2).pan = 0.4f;
            engine->input (1).gainDb = -12.0f;
            v.refreshAll();
            v.demoLevels();
            auto img = v.createComponentSnapshot (v.getLocalBounds(), true, 2.0f);
            juce::FileOutputStream os (out);
            os.setPosition (0); os.truncate();
            juce::PNGImageFormat().writeImageToStream (img, os);
            os.flush();
            juce::MessageManager::callAsync ([] { quit(); });
            return;
        }

        forceDarkAppearance();
        applyDockIcon();
        engine->startAudio();
        window = std::make_unique<MainWindow> (*engine);
        if (auto xml = juce::XmlDocument::parse (engine->autosaveFile()))
        {
            auto* v = window->view();
            juce::Component::SafePointer<MainView> safe (v);
            engine->loadSession (*xml, [safe] { if (safe) safe->refreshAll(); });
            v->refreshAll();
        }
    }

    void shutdown() override
    {
        if (window != nullptr)
            if (auto xml = engine->saveSession()) xml->writeTo (engine->autosaveFile());
        window.reset();
        engine.reset();
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    }

    void systemRequestedQuit() override { quit(); }

private:
    void selfTest()
    {
        auto log = [] (const juce::String& s) { std::cout << s << std::endl; };
        auto& E = *engine;
        log ("inputs: " + E.hub.inputDevices().joinIntoString (", "));
        E.graph.setPlayConfigDetails (0, 2, 48000, 512);
        E.graph.prepareToPlay (48000, 512);
        auto& feed = E.input (0).feed;
        feed.prepare (48000); feed.setSourceRate (48000);

        auto outs = std::make_shared<juce::AudioBuffer<float>> (4, 512);
        auto t = std::make_shared<int> (0);
        auto run = [&E, outs, t, &feed] (int blocks)
        {
            std::vector<float> src (512);
            for (int blk = 0; blk < blocks; ++blk)
            {
                for (auto& x : src) x = std::sin ((float) (*t)++ * 0.05f);
                feed.push (src.data(), src.data(), 512);
                E.renderForTest (outs->getArrayOfWritePointers(), 4, 512);
            }
        };
        auto rms = [outs] (int c) { return juce::String (outs->getRMSLevel (c, 0, 512), 3); };

        log ("default patch: nodes " + juce::String (E.graph.getNumNodes()) + ", fader of input 1 bound: "
             + (E.stripGainFor (0).uid != 0 ? "yes" : "no"));
        run (40);
        log ("input 1 -> Output 1: ch1 " + rms (0) + "  (expect ~0.70)");

        auto& b2 = E.addOutput();
        b2.first = 2;
        E.setRoutes (0, Engine::busBit (b2.id));
        run (40);
        log ("route to Output 2 (3/4): ch1 " + rms (0) + "  ch3 " + rms (2) + "  (expect 0, ~0.70)");
        E.input (0).gainDb = -6.0f;
        run (40);
        log ("mixer fader -6 dB: ch3 " + rms (2) + "  (expect ~0.35)");
        E.input (0).mute = true; run (40);
        log ("mute: ch3 " + rms (2) + "  (expect 0)");
        E.input (0).peakL.exchange (0.0f); run (2);
        log ("channel meter while muted: " + juce::String (E.input (0).peakL.exchange (0.0f), 3) + "  (expect 0, no stale peak)");
        E.input (0).mute = false; E.input (0).gainDb = 0.0f;

        // a plug-in for the insert tests
        juce::OwnedArray<juce::PluginDescription> found;
        for (auto* f : E.formats.getFormats())
            if (f->getName() == "VST3")
                for (auto& path : f->searchPathsForPlugins (f->getDefaultLocationsToSearch(), false))
                    if (path.contains ("Parametric")) f->findAllTypesForFile (found, path);
        if (found.isEmpty()) { log ("no test plug-in"); juce::MessageManager::callAsync ([] { quit(); }); return; }
        const auto desc = *found[0];

        // mixer: insert on input 1 -> it is a box in the patch, between the input and its fader
        E.insertPlugin ({ false, 0 }, 0, desc, [this, log, desc, run, rms] (NodeID id1, juce::String err)
        {
            auto& E = *engine;
            auto w = E.inserts ({ false, 0 });
            log ("insert on input 1: " + (err.isEmpty() ? juce::String ("ok") : err) + ", inserts " + juce::String ((int) w.size())
                 + ", same node in patch: " + (w.size() == 1 && w[0] == id1 ? "yes" : "no")
                 + ", connections " + juce::String ((int) E.graph.getConnections().size()));
            run (40);
            log ("audio through the insert: ch3 " + rms (2) + "  (expect ~0.70, EQ flat)");

            // output strip insert + second input insert, then reorder
            E.insertPlugin ({ true, 1 }, 0, desc, [this, log, desc, run, rms, id1] (NodeID idOut, juce::String)
            {
                auto& E = *engine;
                log ("insert on Output 2: output inserts " + juce::String ((int) E.inserts ({ true, 1 }).size())
                     + ", input 1 inserts " + juce::String ((int) E.inserts ({ false, 0 }).size()) + "  (expect 1, 1)");
                run (40);
                log ("audio through both: ch3 " + rms (2) + "  (expect ~0.70)");
                E.insertPlugin ({ false, 0 }, 1, desc, [this, log, run, rms, id1, idOut] (NodeID id2, juce::String)
                {
                    auto& E = *engine;
                    E.moveInsert ({ false, 0 }, 0, 1);
                    auto w = E.inserts ({ false, 0 });
                    log ("two inserts, swapped: order ok " + juce::String (w.size() == 2 && w[0] == id2 && w[1] == id1 ? "yes" : "no"));
                    run (40);
                    log ("audio: ch3 " + rms (2) + "  (expect ~0.70)");
                    E.removeInsert ({ false, 0 }, id2);
                    run (40);
                    log ("removed one: input 1 inserts " + juce::String ((int) E.inserts ({ false, 0 }).size())
                         + ", ch3 " + rms (2) + "  (expect 1, ~0.70)");

                    // session round trip
                    E.input (0).gainDb = -6.0f;
                    auto session = E.saveSession();
                    E.loadSession (*session, [this, log]
                    {
                        auto& E = *engine;
                        log ("reloaded: input 1 inserts " + juce::String ((int) E.inserts ({ false, 0 }).size())
                             + ", Output 2 inserts " + juce::String ((int) E.inserts ({ true, 1 }).size())
                             + ", fader bound " + (E.stripGainFor (0).uid != 0 ? "yes" : "no")
                             + " at " + juce::String (E.input (0).gainDb.load(), 1) + " dB  (expect 1, 1, yes, -6.0)");

                        // a session from before (plug-ins only in mixer slots, no patch)
                        auto legacy = E.saveSession();
                        legacy->removeChildElement (legacy->getChildByName ("Patch"), true);
                        for (auto* st : legacy->getChildWithTagNameIterator ("Strip"))
                            if (st->getIntAttribute ("index", -1) == 2 && st->getStringAttribute ("role") == "input")
                            {
                                auto* slots = st->getChildByName ("Slots");
                                auto* sl = slots->createNewChildElement ("Slot");
                                sl->setAttribute ("index", 0);
                                sl->addChildElement (E.pluginOf (E.inserts ({ false, 0 })[0])->getPluginDescription().createXml().release());
                            }
                        E.loadSession (*legacy, [this, log]
                        {
                            auto& E = *engine;
                            log ("old mixer-only session: input 3 inserts " + juce::String ((int) E.inserts ({ false, 2 }).size())
                                 + ", faders bound " + juce::String (E.stripGainFor (0).uid != 0 && E.stripGainFor (4).uid != 0 ? "yes" : "no")
                                 + "  (expect 1, yes)");
                            juce::MessageManager::callAsync ([] { quit(); });
                        });
                    });
                });
            });
        });
    }

    HostLook look;
    std::unique_ptr<Engine> engine;
    std::unique_ptr<MainWindow> window;
};

START_JUCE_APPLICATION (PatchboxxxApp)
