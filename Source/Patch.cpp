#include "Patch.h"
#include <set>

using namespace juce;

static constexpr int pinR = 7;

class NodeComp : public Component
{
public:
    NodeComp (PatchView& p, NodeID nid) : view (p), id (nid)
    {
        auto* n = node();
        type = n->properties["type"].toString();
        auto* proc = n->getProcessor();
        hasIn = proc->getTotalNumInputChannels() > 0 && type != "output" ? true : type == "output";
        hasOut = proc->getTotalNumOutputChannels() > 0 && type != "output";
        if (type == "output") hasIn = true;
        setRepaintsOnMouseActivity (true);

        auto* g = dynamic_cast<GainNode*> (proc);
        auto* outNode = dynamic_cast<OutputNode*> (proc);
        if (g != nullptr || outNode != nullptr)
        {
            for (auto* s : { &gain, &pan })
            {
                s->setSliderStyle (Slider::LinearHorizontal);
                s->setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
                s->setColour (Slider::trackColourId, Theme::accent);
                s->setColour (Slider::backgroundColourId, Theme::well);
                s->setColour (Slider::thumbColourId, Colour (0xffd8dadd));
                addAndMakeVisible (s);
            }
            gain.setRange (-60.0, 12.0, 0.01); gain.setSkewFactorFromMidPoint (-12.0);
            gain.setDoubleClickReturnValue (true, 0.0);
            // a bound Gain box is the channel's fader: same values as the mixer strip. The binding can
            // happen after this box exists (sessions load plug-ins asynchronously), so look it up each time.
            // an output box carries that output's fader (applied after the graph, like the mixer strip)
            Strip* outStrip = outNode != nullptr ? &outNode->bus.strip : nullptr;
            auto gainOf = [g, outStrip]() -> std::atomic<float>& { return outStrip != nullptr ? outStrip->gainDb : g->bound != nullptr ? g->bound->gainDb : g->gainDb; };
            auto panOf  = [g, outStrip]() -> std::atomic<float>& { return outStrip != nullptr ? outStrip->pan : g->bound != nullptr ? g->bound->pan : g->pan; };
            gain.setValue (gainOf().load(), dontSendNotification);
            gain.onValueChange = [this, gainOf] { gainOf() = (float) gain.getValue(); repaint(); };
            pan.setRange (-1.0, 1.0, 0.01); pan.setDoubleClickReturnValue (true, 0.0);
            pan.setValue (panOf().load(), dontSendNotification);
            pan.onValueChange = [this, panOf] { panOf() = (float) pan.getValue(); repaint(); };
        }
        if (outNode != nullptr)
        {
            auto* eng = &view.engine; const int bid = outNode->bus.id;
            devVol = std::make_unique<DeviceVolumeControl> ([eng, bid]
            {
                auto* b = eng->busById (bid);
                return b != nullptr ? eng->busDevice (*b) : String();
            });
            addAndMakeVisible (*devVol);
        }
        const int h = type == "gain" ? 112 : type == "output" ? 160 : (type == "plugin" ? 76 : 88);
        setSize (210 + pinR * 2, h);
    }

    AudioProcessorGraph::Node* node() const { return view.engine.graph.getNodeForId (id); }
    Rectangle<float> box() const { return getLocalBounds().toFloat().reduced ((float) pinR, 0); }
    Point<float> inPin() const  { return { (float) pinR, 46.0f }; }
    Point<float> outPin() const { return { (float) getWidth() - pinR, 46.0f }; }
    // pin positions in the patch view's coordinates (boxes are laid out in canvas units, then zoomed + panned)
    Point<float> inPinCanvas() const  { return (getPosition().toFloat() + inPin()).transformedBy (getTransform()); }
    Point<float> outPinCanvas() const { return (getPosition().toFloat() + outPin()).transformedBy (getTransform()); }

    // far zoomed out: just the box, title and pins (no sliders, selectors or switches)
    bool compact = false;
    void setCompact (bool c)
    {
        if (c == compact) return;
        compact = c;
        gain.setVisible (! c && (type == "gain" || type == "output"));
        pan.setVisible  (! c && (type == "gain" || type == "output"));
        if (devVol != nullptr) devVol->setVisible (! c);
        repaint();
    }

    String title() const
    {
        auto* n = node();
        if (n == nullptr) return {};
        if (auto* o = dynamic_cast<OutputNode*> (n->getProcessor())) return o->bus.strip.name;
        if (auto* s = dynamic_cast<SourceNode*> (n->getProcessor())) return s->strip.name;
        if (auto* g = dynamic_cast<GainNode*> (n->getProcessor()); g != nullptr && g->bound != nullptr) return g->bound->name + " fader";
        return n->getProcessor()->getName();
    }
    String subtitle() const
    {
        auto* n = node();
        if (n == nullptr) return {};
        if (auto* s = dynamic_cast<SourceNode*> (n->getProcessor())) return s->strip.source.label();
        if (auto* o = dynamic_cast<OutputNode*> (n->getProcessor()))
        {
            auto name = view.engine.busDevice (o->bus);
            if (o->bus.error.isNotEmpty()) return "Can't open " + name;
            return name.isEmpty() ? String ("No output device")
                                  : name + "  " + String (o->bus.first + 1) + "/" + String (o->bus.first + 2);
        }
        if (auto* p = dynamic_cast<AudioPluginInstance*> (n->getProcessor()))
        {
            auto d = p->getPluginDescription();
            return (d.pluginFormatName == "AudioUnit" ? String ("AU") : d.pluginFormatName) + "  " + d.manufacturerName;
        }
        if (auto* g = dynamic_cast<GainNode*> (n->getProcessor()))
        {
            const float db = g->bound != nullptr ? g->bound->gainDb.load() : g->gainDb.load();
            const float p  = g->bound != nullptr ? g->bound->pan.load() : g->pan.load();
            if (g->bound != nullptr && g->bound->mute.load()) return "Muted";
            return (db <= -59.9f ? String ("-inf") : (db > 0.005f ? "+" : "") + String (db, 1)) + " dB    "
                 + (std::abs (p) < 0.005f ? String ("C") : (p < 0 ? "L" : "R") + String (roundToInt (std::abs (p) * 100)));
        }
        return {};
    }
    Colour accent() const
    {
        if (type == "source") return Theme::green;
        if (type == "gain")   return Theme::amber;
        if (type == "output") return Theme::cream;
        return Theme::accent;
    }

    void tickMeter()
    {
        auto* n = node();
        if (n == nullptr) return;
        Strip* fs = nullptr; GainNode* gn = nullptr;
        if (auto* o = dynamic_cast<OutputNode*> (n->getProcessor())) fs = &o->bus.strip;
        else if ((gn = dynamic_cast<GainNode*> (n->getProcessor())) != nullptr) fs = gn->bound;
        if (fs != nullptr || gn != nullptr)
        {   // follow the mixer fader (or other edits)
            const float db = fs != nullptr ? fs->gainDb.load() : gn->gainDb.load();
            const float pn = fs != nullptr ? fs->pan.load() : gn->pan.load();
            if (! gain.isMouseButtonDown()) gain.setValue (db, dontSendNotification);
            if (! pan.isMouseButtonDown())  pan.setValue (pn, dontSendNotification);
        }
        float l = -1, r = -1;
        if (auto* o = dynamic_cast<OutputNode*> (n->getProcessor()))
        { o->peakL = 0; o->peakR = 0; l = o->bus.strip.peakL.exchange (0.0f); r = o->bus.strip.peakR.exchange (0.0f); }
        else if (auto* b = dynamic_cast<NodeBase*> (n->getProcessor())) { l = b->peakL.exchange (0.0f); r = b->peakR.exchange (0.0f); }
        if (l < 0) return;
        auto upd = [] (float& d, float v) { const float db = Decibels::gainToDecibels (v, -100.0f); d = db > d ? db : jmax (-100.0f, d - 0.45f); };
        upd (ml, l); upd (mr, r);
        auto q = [] (float db) { return db <= -60.0f ? -1 : roundToInt (db * 2.0f); };
        const int sig = q (ml) * 131 + q (mr);
        if (sig != lastSig) { lastSig = sig; repaint (box().withTop (box().getBottom() - 12).toNearestInt()); }
        auto sub = subtitle();
        if (auto* o = dynamic_cast<OutputNode*> (n->getProcessor()))
            sub << "|" << o->bus.strip.gainDb.load() << "|" << o->bus.strip.pan.load() << "|" << (int) o->bus.strip.mute.load();
        if (sub != lastSubtitle) { lastSubtitle = sub; repaint(); }
    }
    int lastSig = 0;
    String lastSubtitle;

    void paint (Graphics& g) override
    {
        auto* n = node();
        if (n == nullptr) return;
        auto b = box();
        const bool bypassed = n->isBypassed();
        g.setColour (Colours::black.withAlpha (0.45f));
        g.fillRoundedRectangle (b.translated (0, 3), 8.0f);
        g.setColour (isMouseOver (true) ? Theme::panelHi : Theme::panel);
        g.fillRoundedRectangle (b, 8.0f);

        // header
        auto head = b.withHeight (28.0f);
        Path hp; hp.addRoundedRectangle (head.getX(), head.getY(), head.getWidth(), head.getHeight(), 8.0f, 8.0f, true, true, false, false);
        g.setColour (Colour (0xff181614)); g.fillPath (hp);
        // outline after the header, so the header doesn't cover its top edge
        g.setColour (selected ? Theme::accentHi : Theme::edge);
        g.drawRoundedRectangle (b.reduced (selected ? 0.75f : 0.5f), 8.0f, selected ? 1.5f : 1.0f);
        g.setColour (accent().withAlpha (bypassed ? 0.3f : 1.0f));
        g.fillRoundedRectangle (head.getX() + 10, head.getCentreY() - 4, 8, 8, 2.0f);
        g.setColour (bypassed ? Theme::faint : Theme::text);
        g.setFont (Theme::font (13.0f, true));
        g.drawText (title(), head.withTrimmedLeft (26).withTrimmedRight (type == "plugin" && ! compact ? 40 : 10), Justification::centredLeft, true);
        if (type == "plugin" && ! compact) Theme::drawToggle (g, toggleRect(), ! bypassed);

        // body
        auto body = b.withTrimmedTop (34).reduced (12, 0);
        auto line = body.removeFromTop (22);
        const bool clickable = (type == "source" || type == "output") && ! compact;
        g.setColour (clickable ? Theme::well : Colours::transparentBlack);
        if (clickable)
        {
            g.fillRoundedRectangle (line.expanded (2, 0), 5.0f);
            g.setColour (Theme::wellEdge); g.drawRoundedRectangle (line.expanded (2, 0), 5.0f, 1.0f);
            Path tri; const float cx = line.getRight() - 6, cy = line.getCentreY();
            tri.addTriangle (cx - 3.5f, cy - 1.5f, cx + 3.5f, cy - 1.5f, cx, cy + 2.5f);
            g.setColour (Theme::dim); g.fillPath (tri);
        }
        g.setColour (Theme::dim); g.setFont (Theme::font (12.0f, true));
        g.drawText (subtitle(), line.withTrimmedLeft (clickable ? 6 : 0).withTrimmedRight (clickable ? 14 : 0), Justification::centredLeft, true);
        if (type == "output")
            if (auto* o = dynamic_cast<OutputNode*> (n->getProcessor()))
            {   // the output's fader value, as in the mixer
                const auto& st = o->bus.strip;
                const float db = st.gainDb.load(), pn = st.pan.load();
                const String txt = st.mute.load() ? String ("Muted")
                    : (db <= -59.9f ? String ("-inf") : (db > 0.005f ? "+" : "") + String (db, 1)) + " dB    "
                      + (std::abs (pn) < 0.005f ? String ("C") : (pn < 0 ? "L" : "R") + String (roundToInt (std::abs (pn) * 100)));
                g.setColour (Theme::dim);
                g.drawText (txt, body.removeFromTop (22).withTrimmedTop (2), Justification::centredLeft, true);
            }

        if (type != "plugin")   // level bar
        {
            auto m = b.withTop (b.getBottom() - 10).reduced (12, 3);
            g.setColour (Colour (0xff0b0a09)); g.fillRoundedRectangle (m, 2.0f);
            auto bar = [&] (Rectangle<float> r, float db)
            {
                const float p = jlimit (0.0f, 1.0f, (db + 60.0f) / 66.0f);
                g.setColour (db > 0 ? Theme::red : db > -6 ? Theme::accent : Theme::cream);
                g.fillRect (r.withWidth (r.getWidth() * p));
            };
            bar (m.withHeight (m.getHeight() * 0.5f - 0.5f), ml);
            bar (m.withTrimmedTop (m.getHeight() * 0.5f + 0.5f), mr);
        }

        // pins
        auto pin = [&] (Point<float> c, bool connected)
        {
            g.setColour (Theme::bg); g.fillEllipse (c.x - pinR, c.y - pinR, pinR * 2.0f, pinR * 2.0f);
            g.setColour (connected ? Theme::accentHi : Theme::faint);
            g.drawEllipse (c.x - pinR + 1.5f, c.y - pinR + 1.5f, pinR * 2.0f - 3, pinR * 2.0f - 3, 2.0f);
            if (connected) g.fillEllipse (c.x - 2.5f, c.y - 2.5f, 5, 5);
        };
        if (hasIn)  pin (inPin(), inConnected);
        if (hasOut) pin (outPin(), outConnected);
    }

    void resized() override
    {
        if (type == "gain" || type == "output")
        {
            auto b = box().toNearestInt().withTrimmedTop (type == "output" ? 80 : 60).reduced (12, 0);
            gain.setBounds (b.removeFromTop (20));
            pan.setBounds (b.removeFromTop (20).withTrimmedLeft (b.getWidth() / 4).withTrimmedRight (b.getWidth() / 4));
            if (devVol != nullptr) devVol->setBounds (b.removeFromTop (24).withTrimmedTop (2));
        }
    }

    bool hitTest (int x, int y) override
    {
        const Point<float> p ((float) x, (float) y);
        if (box().contains (p)) return true;
        return (hasIn && p.getDistanceFrom (inPin()) <= pinR + 3) || (hasOut && p.getDistanceFrom (outPin()) <= pinR + 3);
    }

    void mouseDown (const MouseEvent& e) override
    {
        dragged = false;
        toFront (false);
        view.select (this);
        if (e.mods.isPopupMenu()) { menu(); return; }
        if (type == "plugin" && ! compact && toggleRect().expanded (4).contains (e.position))
        {
            if (auto* n = node()) n->setBypassed (! n->isBypassed());
            toggling = true; repaint(); return;
        }
        if (hasOut && e.position.getDistanceFrom (outPin()) <= pinR + 4) { view.beginLink (this, true); linking = true; return; }
        if (hasIn && e.position.getDistanceFrom (inPin()) <= pinR + 4)   { view.beginLink (this, false); linking = true; return; }
        dragger.startDraggingComponent (this, e);
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() || toggling) return;
        if (linking) { view.dragLink (e.getEventRelativeTo (&view).position); return; }
        if (e.getDistanceFromDragStart() > 2) dragged = true;
        dragger.dragComponent (this, e, nullptr);
        view.repaint();
    }
    void mouseUp (const MouseEvent& e) override
    {
        if (linking) { linking = false; view.endLink (e.getEventRelativeTo (&view).position); return; }
        if (toggling) { toggling = false; return; }
        if (e.mods.isPopupMenu()) return;
        if (dragged)
        {
            if (auto* n = node())
            {
                n->properties.set ("x", (float) getX());
                n->properties.set ("y", (float) getY());
            }
            return;
        }
        // click on the selector line
        auto line = box().withTrimmedTop (34).reduced (12, 0).removeFromTop (22);
        if (! compact && line.contains (e.position))
        {
            SafePointer<PatchView> v (&view);
            auto after = [v] { if (v) v->main.refreshAll(); };
            if (auto* s = dynamic_cast<SourceNode*> (node()->getProcessor())) showSourceMenu (view.engine, s->index, this, after);
            else if (auto* o = dynamic_cast<OutputNode*> (node()->getProcessor()))
                showOutputMenu (view.engine, o->bus.id, this, after, nullptr);
        }
    }
    void mouseDoubleClick (const MouseEvent& e) override
    {
        if (type == "plugin" && toggleRect().expanded (4).contains (e.position)) return;
        if (e.position.y < box().getY() + 28.0f && (type == "source" || type == "output")) { rename(); return; }
        openEditor();
    }

    Strip* namedStrip() const
    {
        auto* n = node();
        if (n == nullptr) return nullptr;
        if (auto* s = dynamic_cast<SourceNode*> (n->getProcessor())) return &s->strip;
        if (auto* o = dynamic_cast<OutputNode*> (n->getProcessor())) return &o->bus.strip;
        return nullptr;
    }

    void rename()
    {
        auto* s = namedStrip();
        if (s == nullptr) return;
        titleEditor = std::make_unique<Label>();
        titleEditor->setText (s->name, dontSendNotification);
        titleEditor->setFont (Theme::font (13.0f, true));
        titleEditor->setColour (Label::backgroundWhenEditingColourId, Theme::well);
        titleEditor->setColour (Label::outlineWhenEditingColourId, Theme::accentHi);
        titleEditor->setBounds (box().toNearestInt().withHeight (28).withTrimmedLeft (20).reduced (2, 3));
        SafePointer<PatchView> v (&view);
        titleEditor->onTextChange = [this, v]
        {
            if (auto* st = namedStrip())
            {
                const auto t = titleEditor->getText().trim();
                if (t.isNotEmpty()) st->name = t;
            }
            repaint();
            if (v) v->main.refreshAll();
        };
        titleEditor->onEditorHide = [this] { MessageManager::callAsync ([sp = SafePointer<NodeComp> (this)] { if (sp) sp->titleEditor.reset(); }); };
        addAndMakeVisible (*titleEditor);
        titleEditor->showEditor();
    }

    void openEditor()
    {
        if (auto* n = node())
            if (auto* p = dynamic_cast<AudioPluginInstance*> (n->getProcessor()))
                view.main.windows.open (p, p->getName());
    }

    void menu()
    {
        auto* n = node();
        if (n == nullptr) return;
        PopupMenu m;
        SafePointer<PatchView> v (&view);
        const NodeID nid = id;
        if (type == "source" || type == "output") m.addItem ("Rename...", [this] { rename(); });
        if (type == "plugin")
        {
            m.addItem ("Open editor", [this] { openEditor(); });
            m.addItem ("Bypass", true, n->isBypassed(), [v, nid]
            {
                if (! v) return;
                if (auto* nn = v->engine.graph.getNodeForId (nid)) nn->setBypassed (! nn->isBypassed());
                v->repaint();
                v->tick();
            });
            m.addSeparator();
        }
        m.addItem ("Disconnect all", [v, nid]
        {
            if (! v) return;
            v->engine.graph.disconnectNode (nid);
        });
        if (auto* o = dynamic_cast<OutputNode*> (n->getProcessor()))
        {
            const int busId = o->bus.id;
            m.addItem ("Remove from patch", [v, nid] { if (v) v->engine.removeNode (nid); });
            m.addItem ("Delete output", busId != 0, false, [v, busId] { if (v) { v->engine.removeOutput (busId); v->main.refreshAll(); } });
        }
        else if (auto* s = dynamic_cast<SourceNode*> (n->getProcessor()))
        {
            const int idx = s->index;
            m.addItem ("Remove from patch", [v, nid] { if (v) v->engine.removeNode (nid); });
            m.addItem ("Delete input", view.engine.numInputs() > 1, false, [v, idx]
            {
                if (! v) return;
                v->main.windows.closeAll();
                v->engine.removeInput (idx);
                v->main.refreshAll();
            });
        }
        else m.addItem ("Remove", [v, nid] { if (v) v->engine.removeNode (nid); });
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (this));
    }

    PatchView& view;
    const NodeID id;
    String type;
    bool hasIn = false, hasOut = false, inConnected = false, outConnected = false;
    bool selected = false, dragged = false, linking = false, toggling = false;
    Rectangle<float> toggleRect() const { auto h = box().withHeight (28.0f); return { h.getRight() - 32.0f, h.getCentreY() - 6.0f, 22.0f, 12.0f }; }
    float ml = -100, mr = -100;
    Slider gain, pan;
    ComponentDragger dragger;
    std::unique_ptr<Label> titleEditor;
    std::unique_ptr<DeviceVolumeControl> devVol;    // output boxes: hardware volume of the device
};

//==============================================================================
PatchView::PatchView (MainView& m) : main (m), engine (m.engine)
{
    engine.graph.addChangeListener (this);
    addAndMakeVisible (addBtn);
    addBtn.onClick = [this] { addMenu (toCanvas ({ 260.0f, 120.0f })); };
    for (auto* b : { &zoomOutBtn, &zoomInBtn, &zoomLabel }) addAndMakeVisible (b);
    zoomInBtn.setTooltip ("Zoom in (Cmd +)");
    zoomOutBtn.setTooltip ("Zoom out (Cmd -)");
    zoomLabel.setTooltip ("Reset zoom to 100% (Cmd 0)");
    zoomInBtn.onClick  = [this] { zoomBy (1.25f, getLocalBounds().getCentre().toFloat()); };
    zoomOutBtn.onClick = [this] { zoomBy (0.8f,  getLocalBounds().getCentre().toFloat()); };
    zoomLabel.onClick  = [this] { zoomBy (1.0f / zoom, getLocalBounds().getCentre().toFloat()); };
    updateZoomLabel();
}

PatchView::~PatchView() { engine.graph.removeChangeListener (this); }

void PatchView::select (NodeComp* c) { for (auto* x : comps) if (x->selected != (x == c)) { x->selected = (x == c); x->repaint(); } }

NodeComp* PatchView::compFor (NodeID id)
{
    for (auto* c : comps) if (c->id == id) return c;
    return nullptr;
}

void PatchView::rebuild()
{
    for (int i = comps.size(); --i >= 0;)
        if (engine.graph.getNodeForId (comps[i]->id) == nullptr) comps.remove (i);
    for (auto* n : engine.graph.getNodes())
        if (compFor (n->nodeID) == nullptr)
            addAndMakeVisible (comps.add (new NodeComp (*this, n->nodeID)));
    for (auto* b : std::initializer_list<Component*> { &addBtn, &zoomOutBtn, &zoomLabel, &zoomInBtn }) b->toFront (false);
    layoutNodes();
}

void PatchView::layoutNodes()
{
    for (auto* c : comps)
        if (auto* n = engine.graph.getNodeForId (c->id))
        {
            const float x = (float) (double) n->properties.getWithDefault ("x", 0);
            const float y = (float) (double) n->properties.getWithDefault ("y", 0);
            c->setTopLeftPosition (roundToInt (x), roundToInt (y));
            c->setTransform (viewTransform());
            c->setCompact (zoom < compactBelow);
        }
    repaint();
}

void PatchView::resized()
{
    auto r = getLocalBounds().reduced (14);
    auto top = r.removeFromTop (30);
    addBtn.setBounds (top.removeFromLeft (110));
    top.removeFromLeft (8);
    auto bottom = getLocalBounds().reduced (14).removeFromBottom (30).removeFromRight (150);
    zoomInBtn.setBounds (bottom.removeFromRight (34));
    zoomLabel.setBounds (bottom.removeFromRight (64));
    zoomOutBtn.setBounds (bottom.removeFromRight (34));
    layoutNodes();
}

AffineTransform PatchView::viewTransform() const { return AffineTransform::scale (zoom).translated (offset); }
Point<float> PatchView::toCanvas (Point<float> p) const { return (p - offset) / zoom; }

void PatchView::zoomBy (float factor, Point<float> anchor)
{
    const float z = jlimit (minZoom, maxZoom, zoom * factor);
    if (std::abs (z - zoom) < 1.0e-4f) return;
    const auto c = toCanvas (anchor);           // keep the point under the pointer where it is
    zoom = z;
    offset = anchor - c * zoom;
    updateZoomLabel();
    layoutNodes();
}

void PatchView::updateZoomLabel()
{
    zoomLabel.setButtonText (String (roundToInt (zoom * 100.0f)) + "%");
    zoomInBtn.setEnabled (zoom < maxZoom - 1.0e-3f);
    zoomOutBtn.setEnabled (zoom > minZoom + 1.0e-3f);
}

void PatchView::mouseMagnify (const MouseEvent& e, float scaleFactor)
{
    zoomBy (scaleFactor, e.getEventRelativeTo (this).position);
}

void PatchView::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        zoomBy (std::pow (2.0f, w.deltaY * 2.0f), e.getEventRelativeTo (this).position);
        return;
    }
    offset += Point<float> (w.deltaX, w.deltaY) * 300.0f * (w.isReversed ? -1.0f : 1.0f);   // two-finger scroll pans
    layoutNodes();
}

bool PatchView::keyPressed (const KeyPress& k)
{
    if (! k.getModifiers().isCommandDown()) return false;
    const auto ch = k.getTextCharacter();
    const auto mid = getLocalBounds().getCentre().toFloat();
    if (ch == '=' || ch == '+') { zoomBy (1.25f, mid); return true; }
    if (ch == '-')              { zoomBy (0.8f, mid);  return true; }
    if (ch == '0')              { zoomBy (1.0f / zoom, mid); return true; }
    return false;
}

void PatchView::resetMeters() { for (auto* c : comps) { c->ml = c->mr = -100.0f; c->lastSig = 0; c->repaint(); } }

void PatchView::tick() { for (auto* c : comps) c->tickMeter(); }

Path PatchView::cablePath (Point<float> a, Point<float> b)
{
    const float dx = jmax (30.0f, std::abs (b.x - a.x) * 0.5f);
    Path p;
    p.startNewSubPath (a);
    p.cubicTo (a.translated (dx, 0), b.translated (-dx, 0), b);
    return p;
}

void PatchView::computeCables()
{
    cables.clear();
    for (auto* c : comps) c->inConnected = c->outConnected = false;
    std::set<std::pair<uint32, uint32>> seen;
    for (auto& con : engine.graph.getConnections())
    {
        if (! seen.insert ({ con.source.nodeID.uid, con.destination.nodeID.uid }).second) continue;
        auto* a = compFor (con.source.nodeID);
        auto* b = compFor (con.destination.nodeID);
        if (a == nullptr || b == nullptr) continue;
        a->outConnected = b->inConnected = true;
        cables.push_back ({ con.source.nodeID, con.destination.nodeID, cablePath (a->outPinCanvas(), b->inPinCanvas()) });
    }
}

void PatchView::paint (Graphics& g)
{
    g.fillAll (Theme::bg);
    // dot grid
    if (gridTile.isNull())
    {
        const float scale = 2.0f;                       // drawn at 2x for Retina, tiled
        gridTile = Image (Image::ARGB, (int) (24 * scale), (int) (24 * scale), true);
        Graphics tg (gridTile);
        tg.setColour (Colours::white.withAlpha (0.05f));
        tg.fillRect (0.0f, 0.0f, 1.5f * scale, 1.5f * scale);
    }
    g.setTiledImageFill (gridTile, 0, 0, 1.0f);
    g.saveState();
    const float step = 24.0f * zoom;
    g.addTransform (AffineTransform::scale (0.5f * zoom).translated (std::fmod (offset.x, step), std::fmod (offset.y, step)));
    g.setTiledImageFill (gridTile, 0, 0, 1.0f);
    g.fillRect (Rectangle<float> (-96.0f, -96.0f, getWidth() * 2.0f / zoom + 192.0f, getHeight() * 2.0f / zoom + 192.0f));
    g.restoreState();

    g.setColour (Theme::faint); g.setFont (Theme::font (12.0f));
    g.drawText ("Drag from an output pin to an input pin. Right-click the background to add inputs, outputs and plug-ins. Double-click a name to rename it.  Double-click a plug-in to open it.  Right-click a cable or node to remove it.  Drag or scroll to pan, pinch or Cmd-scroll to zoom.",
                getLocalBounds().removeFromBottom (44).withTrimmedRight (180).reduced (16, 0), Justification::centredLeft, 2);

    computeCables();
    for (int i = 0; i < (int) cables.size(); ++i)
    {
        const bool h = i == hover;
        const auto col = h ? Theme::cream : Theme::accent;
        g.setColour (col.withAlpha (0.18f));
        g.strokePath (cables[(size_t) i].path, PathStrokeType (jmax (3.0f, 7.0f * zoom), PathStrokeType::curved, PathStrokeType::rounded));
        g.setColour (col);
        g.strokePath (cables[(size_t) i].path, PathStrokeType (jmax (1.2f, 2.4f * zoom), PathStrokeType::curved, PathStrokeType::rounded));
    }
    if (linking && linkFrom != nullptr)
    {
        auto a = linkFromOut ? linkFrom->outPinCanvas() : linkEnd;
        auto b = linkFromOut ? linkEnd : linkFrom->inPinCanvas();
        g.setColour (Theme::amber);
        g.strokePath (cablePath (a, b), PathStrokeType (2.4f, PathStrokeType::curved, PathStrokeType::rounded));
    }
}

int PatchView::cableAt (Point<float> p)
{
    for (int i = (int) cables.size(); --i >= 0;)
    {
        Point<float> near;
        cables[(size_t) i].path.getNearestPoint (p, near);
        if (near.getDistanceFrom (p) < 7.0f) return i;
    }
    return -1;
}

void PatchView::setHover (int h) { if (h != hover) { hover = h; repaint(); } }

void PatchView::mouseMove (const MouseEvent& e) { setHover (cableAt (e.position)); }

void PatchView::mouseDown (const MouseEvent& e)
{
    select (nullptr);
    const int c = cableAt (e.position);
    if (e.mods.isPopupMenu())
    {
        if (c >= 0)
        {
            const auto cab = cables[(size_t) c];
            PopupMenu m;
            m.addItem ("Remove connection", [this, cab] { engine.disconnectNodes (cab.src, cab.dst); });
            m.showMenuAsync (PopupMenu::Options().withTargetScreenArea ({ e.getScreenX(), e.getScreenY(), 1, 1 }));
        }
        else addMenu (toCanvas (e.position));
        return;
    }
    panning = true;
    panStartOffset = offset;
}

void PatchView::mouseDrag (const MouseEvent& e)
{
    if (! panning) return;
    offset = panStartOffset + e.getOffsetFromDragStart().toFloat();
    layoutNodes();
}

void PatchView::mouseUp (const MouseEvent&) { panning = false; }

void PatchView::mouseDoubleClick (const MouseEvent& e)
{
    const int c = cableAt (e.position);
    if (c >= 0) engine.disconnectNodes (cables[(size_t) c].src, cables[(size_t) c].dst);
    else addMenu (toCanvas (e.position));
}

void PatchView::beginLink (NodeComp* c, bool fromOutput)
{
    linkFrom = c; linkFromOut = fromOutput; linking = true;
    linkEnd = fromOutput ? c->outPinCanvas() : c->inPinCanvas();
    repaint();
}

void PatchView::dragLink (Point<float> p) { linkEnd = p; repaint(); }

void PatchView::endLink (Point<float> p)
{
    linking = false;
    NodeComp* target = nullptr;
    float best = 26.0f;
    for (auto* c : comps)
    {
        if (c == linkFrom) continue;
        const bool ok = linkFromOut ? c->hasIn : c->hasOut;
        if (! ok) continue;
        const auto pin = linkFromOut ? c->inPinCanvas() : c->outPinCanvas();
        float d = pin.getDistanceFrom (p);
        if (c->getBoundsInParent().toFloat().contains (p)) d = jmin (d, 20.0f);    // dropping on the box works too
        if (d < best) { best = d; target = c; }
    }
    if (target != nullptr && linkFrom != nullptr)
    {
        const auto src = linkFromOut ? linkFrom->id : target->id;
        const auto dst = linkFromOut ? target->id : linkFrom->id;
        if (! engine.connectNodes (src, dst))
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Can't connect",
                                              "That connection would create a feedback loop.");
    }
    linkFrom = nullptr;
    repaint();
}

void PatchView::addMenu (Point<float> pos)
{
    PopupMenu m;
    PopupMenu ins;
    for (int i = 0; i < engine.numInputs(); ++i)
        ins.addItem (engine.input (i).name + "   " + engine.input (i).source.label(), ! engine.hasSourceNode (i), false,
                     [this, i, pos] { engine.addSourceNode (i, pos); });
    ins.addSeparator();
    ins.addItem ("New input", [this, pos]
    {
        engine.addInput();
        if (auto* n = engine.graph.getNodeForId (engine.graph.getNodes().getLast()->nodeID))
            if (dynamic_cast<SourceNode*> (n->getProcessor()) != nullptr) { n->properties.set ("x", pos.x); n->properties.set ("y", pos.y); }
        main.refreshAll();
    });
    m.addSubMenu ("Input", ins);
    PopupMenu outs;
    for (int i = 0; i < engine.numOutputs(); ++i)
    {
        const int id = engine.output (i).id;
        outs.addItem (engine.output (i).strip.name, ! engine.hasOutputNode (id), false,
                      [this, id, pos] { engine.addOutputNode (id, pos); });
    }
    outs.addSeparator();
    outs.addItem ("New output", [this, pos]
    {
        auto& b = engine.addOutput();
        engine.addOutputNode (b.id, pos);
        main.refreshAll();
    });
    m.addSubMenu ("Output", outs);
    m.addItem ("Gain / pan", [this, pos] { engine.addGainNode (pos); });

    PopupMenu plugs;
    auto types = engine.knownPlugins.getTypes();
    if (types.isEmpty()) plugs.addItem (1, "No plug-ins scanned yet", false);
    else KnownPluginList::addToMenu (plugs, types, KnownPluginList::sortByManufacturer);
    m.addSubMenu ("Plug-in", plugs);
    m.addSeparator();
    m.addItem (2, "Scan / manage plug-ins...");

    SafePointer<PatchView> safe (this);
    m.showMenuAsync (PopupMenu::Options(), [safe, types, pos] (int result)
    {
        if (! safe || result == 0) return;
        if (result == 2) { safe->main.openPluginManager(); return; }
        const int idx = KnownPluginList::getIndexChosenByMenu (types, result);
        if (idx < 0) return;
        safe->engine.addPluginNode (types[idx], pos, {}, false, [safe] (NodeID id, String err)
        {
            if (! safe) return;
            if (err.isNotEmpty()) { AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't load plug-in", err); return; }
            safe->rebuild();
            if (auto* c = safe->compFor (id)) c->openEditor();
        });
    });
}

void PatchView::addPluginAtCentre (const PluginDescription& d)
{
    // first free spot in the visible area (scan from the centre outwards), else right of everything
    Rectangle<int> sz (0, 0, 190, 90);
    for (auto* c : comps) { sz.setSize (jmax (sz.getWidth(), c->getWidth()), jmax (sz.getHeight(), c->getHeight())); break; }
    const auto tl = toCanvas ({ 10.0f, 60.0f }).roundToInt(), br = toCanvas ({ getWidth() - 10.0f, getHeight() - 50.0f }).roundToInt();
    const Rectangle<int> visible (tl, br);
    auto isFree = [this, visible] (Rectangle<int> r)
    {
        for (auto* c : comps) if (c->getBounds().expanded (16).intersects (r)) return false;
        return visible.contains (r);
    };
    Point<int> best { -1, -1 };
    const Point<int> centre = visible.getCentre() - Point<int> (sz.getWidth() / 2, sz.getHeight() / 2);
    double bestD = 1e18;
    for (int y = visible.getY(); y + sz.getHeight() < visible.getBottom(); y += 20)
        for (int x = visible.getX(); x + sz.getWidth() < visible.getRight(); x += 20)
            if (isFree (sz.withPosition (x, y)))
            {
                const double d = Point<int> (x, y).getDistanceSquaredFrom (centre);
                if (d < bestD) { bestD = d; best = { x, y }; }
            }
    if (best.x < 0)
    {
        int right = 0, top = 1 << 30;
        for (auto* c : comps) { right = jmax (right, c->getRight()); top = jmin (top, c->getY()); }
        best = { right + 40, comps.isEmpty() ? 120 : top };
    }
    const Point<float> pos ((float) best.x, (float) best.y);
    SafePointer<PatchView> safe (this);
    engine.addPluginNode (d, pos, {}, false, [safe] (NodeID id, String err)
    {
        if (! safe) return;
        if (err.isNotEmpty()) { AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't load plug-in", err); return; }
        safe->rebuild();
        if (auto* c = safe->compFor (id)) { safe->select (c); c->openEditor(); }
    });
}

float PatchView::testMoveFader (int inputIndex, float db)
{
    rebuild();
    if (auto* c = compFor (engine.stripGainFor (inputIndex)))
    {
        c->gain.setValue (db, sendNotificationSync);
        c->tickMeter();
        return (float) c->gain.getValue();
    }
    return -999.0f;
}
