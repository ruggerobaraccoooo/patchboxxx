#include "MixerView.h"
#include "Patch.h"
#include "Icon.h"

using namespace juce;

//==============================================================================
PluginWindow::PluginWindow (AudioPluginInstance& p, const String& title, std::function<void()> closeFn)
    : DocumentWindow (title, Theme::panel, DocumentWindow::closeButton), onClose (std::move (closeFn))
{
    setUsingNativeTitleBar (true);
    AudioProcessorEditor* ed = p.hasEditor() ? p.createEditorIfNeeded() : nullptr;
    if (ed == nullptr) ed = new GenericAudioProcessorEditor (p);
    setContentOwned (ed, true);
    setResizable (ed->isResizable(), false);
    centreWithSize (getWidth(), getHeight());
    setVisible (true);
    toFront (true);
}

void PluginWindowManager::open (AudioPluginInstance* p, const String& title)
{
    if (p == nullptr) return;
    if (auto it = windows.find (p); it != windows.end()) { it->second->toFront (true); return; }
    windows[p] = std::make_unique<PluginWindow> (*p, title, [this, p]
    {
        MessageManager::callAsync ([this, p] { close (p); });
    });
}

//==============================================================================
static String dbText (float db, int decimals)
{
    if (db <= -59.9f) return "-inf";
    return (db > 0.0049f ? "+" : "") + String (db, decimals);
}

class Readout : public Component
{
public:
    explicit Readout (Colour c) : colour (c) {}
    void setText (const String& t) { if (t != text) { text = t; repaint(); } }
    std::function<void()> onClick;
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (Theme::well); g.fillRoundedRectangle (r, 5.0f);
        g.setColour (Theme::wellEdge.withAlpha (0.6f)); g.drawRoundedRectangle (r, 5.0f, 1.0f);
        g.setColour (colour); g.setFont (Theme::font (13.0f, true));
        g.drawText (text, getLocalBounds(), Justification::centred);
    }
    void mouseUp (const MouseEvent&) override { if (onClick) onClick(); }
private:
    Colour colour; String text;
};

class Badge : public Component
{
public:
    void setText (const String& t) { if (t != text) { text = t; repaint(); } }
    void setActive (bool a) { if (a != active) { active = a; repaint(); } }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (active ? Theme::accent : Theme::well); g.fillRoundedRectangle (r, 6.0f);
        g.setColour (active ? Theme::accentHi : Theme::wellEdge); g.drawRoundedRectangle (r, 6.0f, 1.0f);
        g.setColour (active ? Colours::white : Theme::text); g.setFont (Theme::font (13.0f, true));
        g.drawText (text, getLocalBounds(), Justification::centred);
    }
private:
    String text; bool active = false;
};

class Meter : public Component
{
public:
    static float toProp (float db) { return jlimit (0.0f, 1.0f, (db + 60.0f) / 66.0f); }
    void setLevels (float l, float r)
    {
        // time-based ballistics: instant rise, ~26 dB/s fall, peak line held 1.5 s then falls 20 dB/s
        const double now = Time::getMillisecondCounterHiRes();
        const float dt = lastT > 0 ? (float) jlimit (0.0, 0.1, (now - lastT) / 1000.0) : 0.0f;
        lastT = now;
        auto upd = [dt] (float& disp, float& hold, float& holdT, float v)
        {
            float db = Decibels::gainToDecibels (v, -100.0f);
            if (db < -70.0f) db = -100.0f;
            disp = db > disp ? db : disp - 26.0f * dt;
            if (disp < -70.0f) disp = -100.0f;
            if (db >= hold) { hold = db; holdT = 1.5f; }
            else if ((holdT -= dt) < 0) hold = jmax (disp, hold - 20.0f * dt);
            if (hold < -70.0f) hold = -100.0f;
        };
        upd (dl, hl, tl, l); upd (dr, hr, tr, r);
        // redraw only when the picture changes (silence = no repaints)
        auto q = [] (float db) { return db <= -60.0f ? -1 : roundToInt (db * 4.0f); };
        const int sig = q (dl) * 7 + q (dr) * 131 + q (hl) * 1031 + q (hr) * 10007;
        if (sig != lastSig) { lastSig = sig; repaint(); }
    }
    Colour background = Theme::panel;
    int lastSig = 0;
    float peakHold() const { return jmax (hl, hr); }
    void reset() { dl = dr = hl = hr = -100.0f; tl = tr = 0; lastT = 0; lastSig = 0; repaint(); }
    void paint (Graphics& g) override
    {
        g.fillAll (background);           // opaque: the strip behind doesn't have to redraw
        auto r = getLocalBounds().toFloat();
        auto scale = r.removeFromLeft (20.0f);
        auto slot = r.reduced (1.0f, 0.0f);
        g.setColour (Colour (0xff0b0a09)); g.fillRoundedRectangle (slot, 4.0f);
        g.setColour (Theme::wellEdge.withAlpha (0.5f)); g.drawRoundedRectangle (slot.reduced (0.5f), 4.0f, 1.0f);

        g.setFont (Theme::font (8.5f, true));
        for (int db : { 6, 0, -6, -12, -24, -36, -48 })
        {
            const float y = slot.getBottom() - toProp ((float) db) * slot.getHeight();
            g.setColour (Theme::faint);
            g.drawText (String (std::abs (db)), Rectangle<float> (scale.getX(), y - 5, scale.getWidth() - 3, 10),
                        Justification::centredRight);
        }

        auto inner = slot.reduced (3.0f, 3.0f);
        const float bw = (inner.getWidth() - 2.0f) * 0.5f;
        auto bar = [&] (float x, float db, float hold)
        {
            auto col = Rectangle<float> (x, inner.getY(), bw, inner.getHeight());
            const float h = toProp (db) * col.getHeight();
            if (h > 0.5f)
            {
                // cream meters, orange in the last few dB, red at clip
                ColourGradient gr (Colour (0xffa99d8c), 0, col.getBottom(), Theme::red, 0, col.getY(), false);
                gr.addColour ((double) toProp (-18.0f), Theme::cream);
                gr.addColour ((double) toProp (-6.0f), Theme::cream);
                gr.addColour ((double) toProp (-3.0f), Theme::accent);
                gr.addColour ((double) toProp (0.0f), Theme::red);
                g.setGradientFill (gr);
                g.fillRoundedRectangle (col.withTop (col.getBottom() - h), 1.5f);
            }
            if (hold > -59.0f)
            {
                const float y = col.getBottom() - toProp (hold) * col.getHeight();
                g.setColour (hold > 0.0f ? Theme::red : Theme::text.withAlpha (0.8f));
                g.fillRect (col.getX(), y - 1.0f, col.getWidth(), 1.5f);
            }
        };
        bar (inner.getX(), dl, hl);
        bar (inner.getX() + bw + 2.0f, dr, hr);
    }
    float dl = -100, dr = -100, hl = -100, hr = -100;
    float tl = 0, tr = 0;
    double lastT = 0;
};

//==============================================================================
class SlotView;

DeviceVolumeControl::DeviceVolumeControl (std::function<String()> deviceName) : device (std::move (deviceName))
{
    slider.setRange (0.0, 1.0, 0.001);
    slider.setColour (Slider::trackColourId, Theme::accent);
    slider.setColour (Slider::backgroundColourId, Theme::well);
    slider.setColour (Slider::thumbColourId, Colour (0xffd8dadd));
    slider.onValueChange = [this]
    {
        if (setDeviceVolume (lastDevice, (float) slider.getValue())) state.level = (float) slider.getValue();
        repaint();
    };
    addChildComponent (slider);
    refreshNow();
    startTimer (400);
}

void DeviceVolumeControl::refreshNow()
{
    const auto dev = device ? device() : String();
    const auto v = getDeviceVolume (dev);
    const bool changed = dev != lastDevice || v.available != state.available || v.muted != state.muted || v.canMute != state.canMute
                         || std::abs (v.level - state.level) > 0.002f;
    lastDevice = dev; state = v;
    if (! changed) return;
    slider.setVisible (v.available);
    if (! slider.isMouseButtonDown()) slider.setValue (v.level, dontSendNotification);
    setTooltip (dev.isEmpty() ? String ("No device")
                : v.available ? "Output volume of " + dev + " (same as the macOS volume)" + (v.canMute ? String (". Click the speaker to mute.") : String())
                              : dev + " has no volume control");
    repaint();
}

void DeviceVolumeControl::resized()
{
    auto r = getLocalBounds();
    r.removeFromLeft (22);
    r.removeFromRight (36);
    slider.setBounds (r);
}

void DeviceVolumeControl::paint (Graphics& g)
{
    auto ic = iconArea();
    const float cx = ic.getX() + 2.0f, cy = ic.getCentreY();
    Path spk;   // speaker
    spk.startNewSubPath (cx, cy - 2.5f);
    spk.lineTo (cx + 3.5f, cy - 2.5f); spk.lineTo (cx + 7.5f, cy - 6.0f); spk.lineTo (cx + 7.5f, cy + 6.0f);
    spk.lineTo (cx + 3.5f, cy + 2.5f); spk.lineTo (cx, cy + 2.5f); spk.closeSubPath();
    const bool off = ! state.available || state.muted || state.level <= 0.001f;
    g.setColour (state.available ? (state.muted ? Theme::red : Theme::text) : Theme::faint);
    g.fillPath (spk);
    if (state.available && ! off)
    {
        Path w;
        w.addCentredArc (cx + 8.0f, cy, 4.0f, 4.0f, 0.0f, 0.6f, 2.55f, true);
        if (state.level > 0.5f) { w.startNewSubPath (cx + 8.0f, cy); w.addCentredArc (cx + 8.0f, cy, 7.5f, 7.5f, 0.0f, 0.65f, 2.5f, true); }
        g.strokePath (w, PathStrokeType (1.3f, PathStrokeType::curved, PathStrokeType::rounded));
    }
    else if (state.available)
    {
        g.drawLine (cx + 10.0f, cy - 3.0f, cx + 15.0f, cy + 3.0f, 1.3f);
        g.drawLine (cx + 15.0f, cy - 3.0f, cx + 10.0f, cy + 3.0f, 1.3f);
    }
    g.setFont (Theme::font (11.0f, true));
    auto r = getLocalBounds().toFloat();
    if (state.available)
    {
        g.setColour (state.muted ? Theme::faint : Theme::dim);
        g.drawText (state.muted ? String ("Muted") : String (roundToInt (state.level * 100.0f)) + "%",
                    r.removeFromRight (36.0f), Justification::centredRight);
    }
    else
    {
        g.setColour (Theme::faint);
        g.drawText ("Fixed level", r.withTrimmedLeft (24.0f), Justification::centredLeft, true);
    }
}

void DeviceVolumeControl::mouseUp (const MouseEvent& e)
{
    if (state.canMute && iconArea().expanded (2.0f).contains (e.position) && setDeviceMuted (lastDevice, ! state.muted))
    {
        state.muted = ! state.muted;
        repaint();
    }
}

//==============================================================================
class StripView : public Component
{
public:
    StripView (MainView& mv, Strip& s, int inputIndex, int busId = -1);
    ~StripView() override;

    void paint (Graphics&) override;
    void resized() override;
    void mouseDown (const MouseEvent&) override { main.select (this); }

    void refresh();
    void tick();
    void setSelected (bool s) { selected = s; badge.setActive (s); repaint(); }
    void pluginMenu (int slot, Component* target);
    void slotMenu (int slot, Component* target);
    void openEditor (int slot);
    void bindFader() { if (index >= 0 && engine.stripGainFor (index).uid == 0) engine.ensureStripGain (index); }

    MainView& main;
    Engine& engine;
    Strip& strip;
    const int index;             // -1 = output
    const int busId;             // outputs: bus id
    bool selected = false;

private:
    void sourceMenu();
    void outputMenu();
    void routeMenu();
    void layoutSlots();
    String sourceText() const;

    class Selector : public Component, public SettableTooltipClient
    {
    public:
        String caption, text; Colour dot = Theme::faint;
        std::function<void()> onClick;
        Selector() { setRepaintsOnMouseActivity (true); }
        bool compact = false, clickable = true;
        void paint (Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (0.5f);
            if (compact)
            {
                if (clickable)
                {
                    g.setColour (isMouseOver() ? Theme::well.brighter (0.06f) : Theme::well); g.fillRoundedRectangle (r, 6.0f);
                    g.setColour (Theme::wellEdge); g.drawRoundedRectangle (r, 6.0f, 1.0f);
                }
                auto in = getLocalBounds().reduced (clickable ? 9 : 2, 0);
                if (clickable)
                {
                    auto chev = in.removeFromRight (10);
                    Path p; const float cx = (float) chev.getCentreX(), cy = (float) chev.getCentreY();
                    p.addTriangle (cx - 3.5f, cy - 1.5f, cx + 3.5f, cy - 1.5f, cx, cy + 2.5f);
                    g.setColour (Theme::dim); g.fillPath (p);
                }
                g.setColour (dot); g.fillEllipse ((float) in.getX(), (float) in.getCentreY() - 3.0f, 6.0f, 6.0f);
                g.setColour (clickable ? Theme::text : Theme::dim); g.setFont (Theme::font (12.0f, true));
                g.drawText (text, in.withTrimmedLeft (12), Justification::centredLeft, true);
                return;
            }
            g.setColour (isMouseOver() ? Theme::well.brighter (0.06f) : Theme::well); g.fillRoundedRectangle (r, 6.0f);
            g.setColour (Theme::wellEdge); g.drawRoundedRectangle (r, 6.0f, 1.0f);
            auto in = getLocalBounds().reduced (9, 4);
            auto top = in.removeFromTop (13);
            g.setFont (Theme::font (9.5f, true)); g.setColour (Theme::faint);
            g.drawText (caption.toUpperCase(), top, Justification::centredLeft);
            g.setColour (dot); g.fillEllipse ((float) top.getRight() - 6.0f, (float) top.getCentreY() - 3.0f, 6.0f, 6.0f);
            auto line = in;
            auto chev = line.removeFromRight (10);
            g.setColour (Theme::text); g.setFont (Theme::font (13.0f, true));
            g.drawText (text, line, Justification::centredLeft, true);
            Path p; const float cx = (float) chev.getCentreX(), cy = (float) chev.getCentreY();
            p.addTriangle (cx - 3.5f, cy - 1.5f, cx + 3.5f, cy - 1.5f, cx, cy + 2.5f);
            g.setColour (Theme::dim); g.fillPath (p);
        }
        void mouseUp (const MouseEvent& e) override { if (clickable && onClick && contains (e.getPosition())) onClick(); }
    };

    Label name;
    Selector selector, route;
    TextButton deleteBtn { CharPointer_UTF8 ("\xc3\x97") };
    Viewport slotsViewport;
    Component slotsHolder;
    OwnedArray<SlotView> slotViews;
public:
    std::vector<NodeID> insertIds;          // plug-in boxes of this channel's chain in the patch
    int ownCount = 0;                       // insertIds[ownCount..] are shared with other inputs
    Engine::ChainRef ref() const { return index >= 0 ? Engine::ChainRef { false, index } : Engine::ChainRef { true, busId }; }
    int rows() const { return jmax (strip.visibleSlots, (int) insertIds.size()); }
private:
    TextButton addSlot { "+ Insert slot" };
    TextButton muteBtn { "M" }, soloBtn { "S" };
    Slider pan { Slider::RotaryHorizontalVerticalDrag, Slider::NoTextBox };
    Badge badge;
    Readout gainBox { Theme::text }, peakBox { Theme::amber };
    Slider fader { Slider::LinearVertical, Slider::NoTextBox };
    std::unique_ptr<DeviceVolumeControl> devVol;     // outputs: hardware volume of the device
    Meter meter;
    friend class MainView;
};

//==============================================================================
class SlotView : public Component
{
public:
    SlotView (StripView& o, int i) : owner (o), index (i) { setRepaintsOnMouseActivity (true); }

    NodeID nodeId() const { return index < (int) owner.insertIds.size() ? owner.insertIds[(size_t) index] : NodeID(); }
    AudioProcessorGraph::Node* node() const { auto id = nodeId(); return id.uid != 0 ? owner.engine.graph.getNodeForId (id) : nullptr; }

    void paint (Graphics& g) override
    {
        auto* n = node();
        auto* p = n != nullptr ? dynamic_cast<AudioPluginInstance*> (n->getProcessor()) : nullptr;
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        const bool over = isMouseOver (true);
        g.setColour (over ? Theme::well.brighter (0.05f) : Theme::well); g.fillRoundedRectangle (r, 5.0f);
        g.setColour (Theme::wellEdge.withAlpha (p != nullptr ? 0.9f : 0.45f));
        g.drawRoundedRectangle (r, 5.0f, 1.0f);

        auto in = getLocalBounds().reduced (8, 0);
        if (p != nullptr)
        {
            const bool on = ! n->isBypassed();
            Theme::drawToggle (g, toggleRect(), on);
            in.removeFromLeft (26);
            auto fmt = p->getPluginDescription().pluginFormatName == "AudioUnit" ? String ("AU") : String ("VST3");
            g.setFont (Theme::font (9.0f, true)); g.setColour (Theme::faint);
            g.drawText (fmt, in.removeFromRight (26), Justification::centredRight);
            g.setFont (Theme::font (12.5f, true));
            g.setColour (on ? Theme::text : Theme::faint);
            if (index >= owner.ownCount)
            {   // also in other channels' chains
                const String tag (" (shared)");
                auto tagFont = Theme::font (11.0f);
                const int tagW = GlyphArrangement::getStringWidthInt (tagFont, tag) + 2;
                const int nameW = jmin (in.getWidth() - tagW, GlyphArrangement::getStringWidthInt (Theme::font (12.5f, true), p->getName()) + 2);
                g.drawText (p->getName(), in.removeFromLeft (jmax (0, nameW)), Justification::centredLeft, true);
                g.setFont (tagFont); g.setColour (Theme::accentHi.withAlpha (on ? 0.9f : 0.45f));
                g.drawText (tag, in, Justification::centredLeft, true);
            }
            else g.drawText (p->getName(), in, Justification::centredLeft, true);
        }
        else
        {
            g.setFont (Theme::font (12.0f));
            g.setColour (over ? Theme::dim : Theme::faint.withAlpha (0.7f));
            g.drawText (over ? "+  Add plug-in" : String::charToString (0x2013), in, over ? Justification::centredLeft : Justification::centred);
        }
    }

    void mouseUp (const MouseEvent& e) override
    {
        owner.main.select (&owner);
        if (! contains (e.getPosition())) return;
        auto* n = node();
        if (e.mods.isPopupMenu()) { owner.slotMenu (index, this); return; }
        if (n == nullptr) { owner.pluginMenu (index, this); return; }
        if (e.x < 34) { n->setBypassed (! n->isBypassed()); repaint(); return; }
        owner.openEditor (index);
    }

    Rectangle<float> toggleRect() const { return { 7.0f, getHeight() * 0.5f - 6.0f, 22.0f, 12.0f }; }

    StripView& owner;
    const int index;
};

//==============================================================================
StripView::StripView (MainView& mv, Strip& s, int idx, int bus)
    : main (mv), engine (mv.engine), strip (s), index (idx), busId (bus)
{
    name.setText (strip.name, dontSendNotification);
    name.setFont (Theme::font (14.0f, true));
    name.setColour (Label::textColourId, Theme::text);
    name.setJustificationType (Justification::centredLeft);
    name.setEditable (false, true, false);
    name.onTextChange = [this] { strip.name = name.getText(); };
    addAndMakeVisible (name);

    selector.caption = index >= 0 ? "Input" : "Sends to";
    selector.onClick = [this] { main.select (this); index >= 0 ? sourceMenu() : outputMenu(); };
    addAndMakeVisible (selector);
    route.compact = true;
    route.clickable = index >= 0;
    route.onClick = [this] { main.select (this); routeMenu(); };
    addAndMakeVisible (route);
    if (index < 0)
    {
        auto* eng = &engine; const int bid = busId;
        devVol = std::make_unique<DeviceVolumeControl> ([eng, bid]
        {
            auto* b = eng->busById (bid);
            return b != nullptr ? eng->busDevice (*b) : String();
        });
        addAndMakeVisible (*devVol);
    }
    if (index >= 0 && engine.numInputs() > 1)
    {
        deleteBtn.setTooltip ("Remove this input");
        deleteBtn.onClick = [this]
        {
            SafePointer<MainView> m (&main);
            const int idx = index;
            AlertWindow::showAsync (MessageBoxOptions::makeOptionsOkCancel (MessageBoxIconType::QuestionIcon,
                                        "Remove " + strip.name + "?", "Its plug-ins are removed, and its box in the patch too.",
                                        "Remove", "Cancel", this),
                [m, idx] (int r) { if (r == 1 && m) { m->windows.closeAll(); m->engine.removeInput (idx); m->refreshAll(); } });
        };
        addAndMakeVisible (deleteBtn);
    }
    if (index < 0 && busId != 0)
    {
        deleteBtn.setTooltip ("Remove this output");
        deleteBtn.onClick = [this]
        {
            SafePointer<MainView> m (&main);
            const int id = busId;
            AlertWindow::showAsync (MessageBoxOptions::makeOptionsOkCancel (MessageBoxIconType::QuestionIcon,
                                        "Remove " + strip.name + "?", "Inputs sent to it go to Output 1. Its plug-ins are removed.",
                                        "Remove", "Cancel", this),
                [m, id] (int r) { if (r == 1 && m) { m->engine.removeOutput (id); m->refreshAll(); } });
        };
        addAndMakeVisible (deleteBtn);
    }

    slotsViewport.setViewedComponent (&slotsHolder, false);
    slotsViewport.setScrollBarsShown (true, false);
    slotsViewport.setScrollBarThickness (6);
    addAndMakeVisible (slotsViewport);
    addSlot.setColour (TextButton::textColourOffId, Theme::dim);
    addSlot.onClick = [this]
    {
        strip.visibleSlots = rows() + 1;
        refresh();
        slotsViewport.setViewPosition (0, slotsHolder.getHeight());
    };
    slotsHolder.addAndMakeVisible (addSlot);

    for (auto* b : { &muteBtn, &soloBtn })
    {
        b->setClickingTogglesState (true);
        addAndMakeVisible (b);
    }
    muteBtn.setColour (TextButton::buttonOnColourId, Theme::accent);
    soloBtn.setColour (TextButton::buttonOnColourId, Colour (0xffc98a2a));
    muteBtn.onClick = [this] { strip.mute = muteBtn.getToggleState(); bindFader(); };
    soloBtn.onClick = [this] { strip.solo = soloBtn.getToggleState(); bindFader(); };
    muteBtn.setTooltip ("Mute");
    soloBtn.setTooltip ("Solo");
    soloBtn.setVisible (index >= 0);

    pan.setRange (-1.0, 1.0, 0.01);
    pan.setDoubleClickReturnValue (true, 0.0);
    pan.setRotaryParameters (MathConstants<float>::pi * 1.22f, MathConstants<float>::pi * 2.78f, true);
    pan.onValueChange = [this] { strip.pan = (float) pan.getValue(); bindFader(); };
    pan.setPopupDisplayEnabled (false, false, nullptr);
    addAndMakeVisible (pan);
    addAndMakeVisible (badge);

    fader.setRange (-60.0, 12.0, 0.01);
    fader.setSkewFactorFromMidPoint (-12.0);
    fader.setDoubleClickReturnValue (true, 0.0);
    fader.onValueChange = [this] { strip.gainDb = (float) fader.getValue(); bindFader(); };
    addAndMakeVisible (fader);
    addAndMakeVisible (gainBox);
    addAndMakeVisible (peakBox);
    peakBox.onClick = [this] { meter.hl = meter.hr = -100.0f; };
    meter.background = index < 0 ? Theme::panelHi : Theme::panel;
    meter.setOpaque (true);
    addAndMakeVisible (meter);

    for (auto* c : getChildren()) c->addMouseListener (this, true);
    refresh();
}

StripView::~StripView()
{
    for (auto* c : getChildren()) c->removeMouseListener (this);
}

static String busDestText (Engine& engine, OutputBus& b)
{
    auto dev = engine.busDevice (b);
    if (dev.isEmpty()) return "None";
    return dev + "  " + String (b.first + 1) + "/" + String (b.first + 2);
}

String StripView::sourceText() const
{
    if (index < 0)
        if (auto* b = engine.busById (busId)) return busDestText (engine, *b);
    return strip.source.label();
}

void StripView::refresh()
{
    name.setText (strip.name, dontSendNotification);
    selector.text = sourceText();
    if (index < 0)
    {
        auto* b = engine.busById (busId);
        selector.dot = (b == nullptr || b->error.isNotEmpty() || engine.busDevice (*b).isEmpty()) ? Theme::red
                     : b->direct ? Theme::green : Theme::accentHi;
        selector.setTooltip (b != nullptr ? b->error : String());
        if (b != nullptr)
        {
            route.dot = selector.dot;
            route.text = b->error.isNotEmpty() ? String ("Can't open")
                       : busId == 0 ? String ("Main clock")
                       : b->direct ? String ("In sync")
                                   : String ("Resampled");
            route.setTooltip (b->error.isNotEmpty() ? b->error
                              : busId == 0 ? String ("This output's device is the clock for the whole mixer.")
                              : b->direct ? String ("Same device as Output 1: in sync with the main clock.")
                              : String ("This device runs on its own clock; audio is resampled to it (adds a few ms)."));
            if (devVol != nullptr) devVol->refreshNow();
        }
    }
    else if (strip.sourceError.isNotEmpty()) selector.dot = Theme::red;
    else selector.dot = strip.source.kind == SourceSpec::None ? Theme::faint
                      : strip.source.kind == SourceSpec::Device ? Theme::green : Theme::accentHi;
    if (index >= 0)
    {
        selector.setTooltip (strip.sourceError);
        StringArray names;
        const auto mask = strip.outMask.load();
        for (int i = 0; i < engine.numOutputs(); ++i)
            if ((mask & Engine::busBit (engine.output (i).id)) != 0) names.add (engine.output (i).strip.name);
        route.text = names.isEmpty() ? String ("No output") : String::fromUTF8 ("\xe2\x86\x92 ") + names.joinIntoString (" + ");
        route.dot = names.isEmpty() ? Theme::faint : Theme::accentHi;
        route.setTooltip (names.isEmpty() ? String ("Not sent to any output") : "Sent to " + names.joinIntoString (", "));
    }
    route.repaint();
    selector.repaint();

    muteBtn.setToggleState (strip.mute.load(), dontSendNotification);
    soloBtn.setToggleState (strip.solo.load(), dontSendNotification);
    pan.setValue (strip.pan.load(), dontSendNotification);
    fader.setValue (strip.gainDb.load(), dontSendNotification);

    insertIds = engine.inserts (ref());
    ownCount = engine.ownInserts (ref());
    if (slotViews.size() != rows())
    {
        slotViews.clear();
        for (int i = 0; i < rows(); ++i)
            slotsHolder.addAndMakeVisible (slotViews.add (new SlotView (*this, i)));
        layoutSlots();
    }
    for (auto* s : slotViews) s->repaint();
}

void StripView::layoutSlots()
{
    const int w = slotsViewport.getWidth() - (rows() > 5 ? 8 : 0);
    int y = 0;
    for (auto* s : slotViews) { s->setBounds (0, y, w, 24); y += 27; }
    addSlot.setBounds (0, y + 1, w, 22);
    slotsHolder.setSize (w, y + 24);
}

void StripView::tick()
{
    const float l = strip.peakL.exchange (0.0f), r = strip.peakR.exchange (0.0f);
    meter.setLevels (l, r);
    const float p = (float) pan.getValue();
    badge.setText (std::abs (p) < 0.005f ? String ("C") : (p < 0 ? "L" : "R") + String (roundToInt (std::abs (p) * 100)));
    gainBox.setText (dbText ((float) fader.getValue(), 2));
    const float h = meter.peakHold();
    peakBox.setText (h <= -59.0f ? String ("-inf") : String (roundToInt (h)));
}

void StripView::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (index < 0 ? Theme::panelHi : Theme::panel);
    g.fillRoundedRectangle (r, 8.0f);
    g.setColour (selected ? Theme::accent.withAlpha (0.55f) : Theme::edge);
    g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, 1.0f);
    g.setColour (Theme::faint);
    g.setFont (Theme::font (9.5f, true));
    g.drawText ("INSERTS", slotsViewport.getBounds().translated (0, -16).withHeight (14), Justification::centredLeft);
    g.drawText (String ((int) insertIds.size()) + " / " + String (rows()), slotsViewport.getBounds().translated (0, -16).withHeight (14), Justification::centredRight);
}

void StripView::resized()
{
    auto r = getLocalBounds().reduced (10, 10);
    auto head = r.removeFromTop (22);
    if (deleteBtn.isVisible()) deleteBtn.setBounds (head.removeFromRight (22));
    name.setBounds (head.withTrimmedLeft (-4));
    r.removeFromTop (6);
    selector.setBounds (r.removeFromTop (38));
    r.removeFromTop (6);
    route.setBounds (r.removeFromTop (26));
    r.removeFromTop (22);
    const int slotsH = 5 * 27 + 24;
    slotsViewport.setBounds (r.removeFromTop (slotsH));
    layoutSlots();
    r.removeFromTop (14);

    auto row = r.removeFromTop (28);
    if (index >= 0)
    {
        const int bw = 44, gap = 8, total = bw * 2 + gap;
        auto b = row.withSizeKeepingCentre (total, 28);
        muteBtn.setBounds (b.removeFromLeft (bw));
        b.removeFromLeft (gap);
        soloBtn.setBounds (b);
    }
    else if (devVol != nullptr)
    {   // outputs have no solo: mute on the left, the device's hardware volume beside it
        muteBtn.setBounds (row.removeFromLeft (44));
        row.removeFromLeft (10);
        devVol->setBounds (row.withSizeKeepingCentre (row.getWidth(), 24));
    }
    else muteBtn.setBounds (row.withSizeKeepingCentre (44, 28));
    r.removeFromTop (10);

    pan.setBounds (r.removeFromTop (74).withSizeKeepingCentre (74, 74));
    r.removeFromTop (6);
    badge.setBounds (r.removeFromTop (28).withSizeKeepingCentre (52, 28));
    r.removeFromTop (14);

    auto ro = r.removeFromTop (28);
    const int half = (ro.getWidth() - 8) / 2;
    gainBox.setBounds (ro.removeFromLeft (half));
    peakBox.setBounds (ro.removeFromRight (half));
    r.removeFromTop (12);

    auto left = r.removeFromLeft (r.getWidth() / 2);
    fader.setBounds (left.withSizeKeepingCentre (44, left.getHeight()));
    meter.setBounds (r.withSizeKeepingCentre (jmin (r.getWidth(), 46), r.getHeight()).reduced (0, 4));
}

void StripView::openEditor (int slot)
{
    if (slot >= (int) insertIds.size()) return;
    if (auto* p = engine.pluginOf (insertIds[(size_t) slot]))
        main.windows.open (p, p->getName() + "  -  " + strip.name);
}

void StripView::pluginMenu (int slot, Component* target)
{
    String current;
    const bool replacing = slot < (int) insertIds.size();
    if (replacing)
        if (auto* p = engine.pluginOf (insertIds[(size_t) slot])) current = p->getPluginDescription().createIdentifierString();
    SafePointer<StripView> safe (this);
    showPluginMenu (engine, target, current, [safe, slot, replacing] (const PluginDescription& d)
    {
        if (safe == nullptr) return;
        if (replacing) safe->engine.removeInsert (safe->ref(), safe->insertIds[(size_t) slot]);
        safe->engine.insertPlugin (safe->ref(), slot, d, [safe] (NodeID id, String err)
        {
            if (safe == nullptr) return;
            safe->main.refreshAll();
            if (err.isNotEmpty())
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't load plug-in", err);
            else if (auto* p = safe->engine.pluginOf (id))
                safe->main.windows.open (p, p->getName() + "  -  " + safe->strip.name);
        });
    }, [safe] { if (safe) safe->main.openPluginManager(); });
}

void StripView::slotMenu (int slot, Component* target)
{
    PopupMenu m;
    SafePointer<StripView> safe (this);
    const int count = (int) insertIds.size();
    if (slot < count)
    {
        const auto id = insertIds[(size_t) slot];
        auto* n = engine.graph.getNodeForId (id);
        m.addItem ("Open editor", [safe, slot] { if (safe) safe->openEditor (slot); });
        m.addItem ("Bypass", true, n != nullptr && n->isBypassed(), [safe, id]
        {
            if (! safe) return;
            if (auto* nn = safe->engine.graph.getNodeForId (id)) nn->setBypassed (! nn->isBypassed());
            safe->main.refreshAll();
        });
        const bool shared = slot >= ownCount;
        m.addItem ("Replace...", ! shared, false, [safe, slot, target] { if (safe) safe->pluginMenu (slot, target); });
        m.addSeparator();
        m.addItem ("Move up", ! shared && slot > 0, false, [safe, slot] { if (safe) { safe->engine.moveInsert (safe->ref(), slot, slot - 1); safe->main.refreshAll(); } });
        m.addItem ("Move down", ! shared && slot < ownCount - 1, false, [safe, slot] { if (safe) { safe->engine.moveInsert (safe->ref(), slot, slot + 1); safe->main.refreshAll(); } });
        m.addSeparator();
        m.addItem (shared ? "Remove plug-in (from every channel)" : "Remove plug-in", [safe, id] { if (safe) { safe->engine.removeInsert (safe->ref(), id); safe->main.refreshAll(); } });
    }
    else m.addItem ("Add plug-in...", [safe, slot, target] { if (safe) safe->pluginMenu (slot, target); });
    m.addItem ("Delete slot", rows() > jmax (PluginChain::defaultSlots, count), false,
               [safe] { if (safe) { safe->strip.visibleSlots = jmax (PluginChain::defaultSlots, safe->strip.visibleSlots - 1); safe->refresh(); } });
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (target));
}

void StripView::sourceMenu()
{
    SafePointer<StripView> safe (this);
    showSourceMenu (engine, index, &selector, [safe] { if (safe) safe->main.refreshAll(); });
}

void StripView::routeMenu()
{
    PopupMenu m;
    SafePointer<StripView> safe (this);
    const auto cur = strip.outMask.load();
    const int idx = index;
    m.addItem ("No output", true, cur == 0, [safe, idx] { if (safe) { safe->engine.setRoutes (idx, 0); safe->main.refreshAll(); } });
    m.addSeparator();
    for (int i = 0; i < engine.numOutputs(); ++i)
    {
        auto& b = engine.output (i);
        const auto bit = Engine::busBit (b.id);
        m.addItem (b.strip.name + "   " + busDestText (engine, b), true, (cur & bit) != 0,
                   [safe, idx, bit] { if (safe) { safe->engine.setRoutes (idx, safe->strip.outMask.load() ^ bit); safe->main.refreshAll(); } });
    }
    m.addSeparator();
    m.addItem ("New output...", [safe, idx]
    {
        if (! safe) return;
        auto& b = safe->engine.addOutput();
        safe->engine.setRoutes (idx, safe->strip.outMask.load() | Engine::busBit (b.id));
        safe->main.refreshAll();
    });
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&route).withMinimumWidth (jmax (220, route.getWidth())));
}

void StripView::outputMenu()
{
    SafePointer<StripView> safe (this);
    showOutputMenu (engine, busId, &selector, [safe] { if (safe) safe->main.refreshAll(); },
                    nullptr);
}

//==============================================================================
void showPluginMenu (Engine& engine, Component* target, const String& current,
                     std::function<void (const PluginDescription&)> chosen, std::function<void()> openManager)
{
    PopupMenu m;
    auto types = engine.knownPlugins.getTypes();
    if (types.isEmpty()) m.addItem (1, "No plug-ins scanned yet", false);
    else KnownPluginList::addToMenu (m, types, KnownPluginList::sortByManufacturer, current);
    m.addSeparator();
    m.addItem (2, "Scan / manage plug-ins...");
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (target).withMinimumWidth (220),
        [types, chosen, openManager] (int result)
        {
            if (result == 0) return;
            if (result == 2) { if (openManager) openManager(); return; }
            const int idx = KnownPluginList::getIndexChosenByMenu (types, result);
            if (idx >= 0 && chosen) chosen (types[idx]);
        });
}

void showSourceMenu (Engine& engine, int index, Component* target, std::function<void()> after)
{
    auto set = [&engine, index, after] (SourceSpec spec)
    {
        String err;
        if (! engine.setSource (index, spec, err))
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't open input", err);
        if (after) after();
    };
    const auto cur = engine.input (index).source;

    PopupMenu m;
    m.addItem ("No input", true, cur.kind == SourceSpec::None, [set] { set ({}); });

    m.addSectionHeader ("Audio inputs");
    auto devices = engine.hub.inputDevices();
    if (devices.isEmpty()) m.addItem ("No input devices", false, false, nullptr);
    for (auto& dev : devices)
    {
        PopupMenu sub;
        auto names = engine.hub.channelNames (dev);
        auto spec = [dev] (int a, int b) { SourceSpec s; s.kind = SourceSpec::Device; s.device = dev; s.chA = a; s.chB = b; return s; };
        auto isCur = [&] (int a, int b) { return cur.kind == SourceSpec::Device && cur.device == dev && cur.chA == a && cur.chB == b; };
        for (int i = 0; i + 1 < names.size(); i += 2)
            sub.addItem ("Stereo " + String (i + 1) + "/" + String (i + 2), true, isCur (i, i + 1), [set, spec, i] { set (spec (i, i + 1)); });
        if (names.size() > 1) sub.addSeparator();
        for (int i = 0; i < names.size(); ++i)
            sub.addItem ("Mono " + String (i + 1) + "   " + names[i], true, isCur (i, -1), [set, spec, i] { set (spec (i, -1)); });
        m.addSubMenu (dev, sub, true, nullptr, cur.kind == SourceSpec::Device && cur.device == dev);
    }

    m.addSectionHeader ("Apps");
    auto apps = listAudioApps();
    if (apps.isEmpty()) m.addItem ("No apps using audio", false, false, nullptr);
    for (auto& a : apps)
    {
        SourceSpec s; s.kind = SourceSpec::App; s.bundleId = a.bundleId; s.appName = a.name;
        if (cur.kind == SourceSpec::App || cur.kind == SourceSpec::System) s.muteOriginal = cur.muteOriginal;
        m.addItem (a.name + (a.playing ? String ("   ") + String::charToString (0x25CF) + " playing" : String()), true,
                   cur.kind == SourceSpec::App && cur.bundleId == a.bundleId, [set, s] { set (s); });
    }
    SourceSpec sys; sys.kind = SourceSpec::System;
    m.addItem ("System audio (all apps)", true, cur.kind == SourceSpec::System, [set, sys] { set (sys); });
    if (cur.kind == SourceSpec::App || cur.kind == SourceSpec::System)
    {
        m.addSeparator();
        auto flipped = cur;
        flipped.muteOriginal = ! cur.muteOriginal;
        m.addItem (cur.kind == SourceSpec::App ? "Only through Patchboxxx (mute " + cur.appName + "'s own output)"
                                               : String ("Only through Patchboxxx (mute the apps' own output)"),
                   true, cur.muteOriginal, [set, flipped] { set (flipped); });
    }

    m.showMenuAsync (PopupMenu::Options().withTargetComponent (target).withMinimumWidth (jmax (200, target->getWidth())));
}

static PopupMenu sampleRateItems (Engine& engine, std::function<void()> after)
{
    PopupMenu rates;
    auto avail = engine.availableSampleRates();
    const double cur = engine.sampleRate();
    Array<double> all { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 };
    for (auto r : avail) all.addIfNotAlreadyThere (r);
    std::sort (all.begin(), all.end());
    const String dev = engine.outputName();
    for (auto r : all)
    {
        const bool ok = avail.contains (r);
        const String label = String (r / 1000.0, std::fmod (r, 1000.0) == 0 ? 0 : 1) + " kHz"
                           + (ok ? String() : "   (" + dev + " can't)");
        rates.addItem (label, ok, std::abs (cur - r) < 1.0, [&engine, r, after]
        {
            auto err = engine.setSampleRate (r);
            if (err.isNotEmpty()) AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't change sample rate", err);
            if (after) after();
        });
    }
    return rates;
}

void showSampleRateMenu (Engine& engine, Component* target, std::function<void()> after)
{
    auto m = sampleRateItems (engine, after);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (target).withMinimumWidth (180));
}

void showOutputMenu (Engine& engine, int busId, Component* target, std::function<void()> after, std::function<void()> openSettings)
{
    PopupMenu m;
    auto* bus = engine.busById (busId);
    if (bus == nullptr) return;
    const auto curName = engine.busDevice (*bus);
    const int curFirst = bus->first;
    const auto mainName = engine.outputName();
    if (busId != 0) m.addSectionHeader ("Same device as Output 1 = sample-accurate");
    for (auto& dev : engine.outputDevices())
    {
        PopupMenu sub;
        auto names = engine.outputChannelNames (dev);
        for (int i = 0; i + 1 < names.size() || (i == 0 && names.size() == 1); i += 2)
        {
            const String label = names.size() == 1 ? String ("Mono 1") : "Out " + String (i + 1) + "/" + String (i + 2);
            String used;
            for (int k = 0; k < engine.numOutputs(); ++k)
            {
                auto& o = engine.output (k);
                if (o.id != busId && engine.busDevice (o) == dev && o.first == i) used = o.strip.name;
            }
            sub.addItem (label + (used.isNotEmpty() ? "   (also " + used + ")" : String()), true,
                         dev == curName && curFirst == i, [&engine, busId, dev, i, after]
            {
                auto err = engine.setOutputDest (busId, dev, i);
                if (err.isNotEmpty()) AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't open output", err);
                if (after) after();
            });
        }
        m.addSubMenu (dev + (busId != 0 && dev != mainName ? String ("   (own clock)") : String()), sub, true, nullptr, dev == curName);
    }
    m.addSeparator();
    if (busId == 0 || engine.busDevice (*bus) == mainName)
    {
        m.addSubMenu ("Sample rate", sampleRateItems (engine, after));
        PopupMenu sizes;
        const int cur = engine.blockSize();
        for (auto sz : engine.availableBufferSizes())
            sizes.addItem (String (sz) + " samples   (" + String (sz * 1000.0 / engine.sampleRate(), 1) + " ms)", true, sz == cur,
                           [&engine, sz, after]
                           {
                               auto err = engine.setBufferSize (sz);
                               if (err.isNotEmpty()) AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't change buffer size", err);
                               if (after) after();
                           });
        m.addSubMenu ("Buffer size", sizes);
    }
    else m.addItem (engine.busDevice (*bus) + " runs on its own clock", false, false, nullptr);
    m.addSeparator();
    m.addItem ("Play test tone", [&engine, busId] { engine.playTestTone (busId); });
    ignoreUnused (openSettings);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (target).withMinimumWidth (jmax (200, target->getWidth())));
}

//==============================================================================
class AddColumn : public Component
{
public:
    std::function<void()> onClick;
    explicit AddColumn (String t) : label (std::move (t)) { setRepaintsOnMouseActivity (true); }
    String label;
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (isMouseOver() ? Theme::panel : Theme::bg.brighter (0.02f));
        g.fillRoundedRectangle (r, 8.0f);
        Path p; p.addRoundedRectangle (r, 8.0f);
        Path dashed;
        const float dash[] = { 5.0f, 4.0f };
        PathStrokeType (1.0f).createDashedStroke (dashed, p, dash, 2);
        g.setColour (isMouseOver() ? Theme::accentHi : Theme::wellEdge);
        g.fillPath (dashed);
        g.setColour (isMouseOver() ? Theme::text : Theme::dim);
        g.setFont (Theme::font (20.0f, true));
        g.drawText ("+", getLocalBounds().withHeight (60), Justification::centred);
        g.saveState();
        g.addTransform (AffineTransform::rotation (-MathConstants<float>::halfPi, (float) getWidth() * 0.5f, 140.0f));
        g.setFont (Theme::font (12.5f, true));
        g.drawText (label, Rectangle<float> ((float) getWidth() * 0.5f - 60.0f, 130.0f, 120.0f, 20.0f), Justification::centred);
        g.restoreState();
    }
    void mouseUp (const MouseEvent& e) override { if (onClick && contains (e.getPosition())) onClick(); }
};

MainView::MainView (Engine& e) : engine (e)
{
    mixerScroll.setViewedComponent (&mixerArea, false);
    mixerScroll.setScrollBarsShown (false, true);
    mixerScroll.setScrollBarThickness (8);
    addAndMakeVisible (mixerScroll);
    auto inCol = std::make_unique<AddColumn> ("Add input");
    inCol->onClick = [this]
    {
        engine.addInput();
        refreshAll();
    };
    addInputColumn = std::move (inCol);
    mixerArea.addAndMakeVisible (*addInputColumn);
    auto col = std::make_unique<AddColumn> ("Add output");
    col->onClick = [this]
    {
        engine.addOutput();
        refreshAll();
        mixerScroll.setViewPosition (mixerArea.getWidth(), 0);
    };
    addColumn = std::move (col);
    mixerArea.addAndMakeVisible (*addColumn);
    rebuildStrips();
    strips[0]->setSelected (true);
    engine.onOutputsChanged = [this] { refreshAll(); };

    for (auto* b : { &pluginsBtn, &newBtn, &openBtn, &saveBtn, &rateBtn }) addAndMakeVisible (b);
    addAndMakeVisible (viewTabs);
    viewTabs.setTooltip ("Mixer / Patch view (Tab)");
    viewTabs.onChange = [this] (int i) { setViewMode (i == 1 ? Engine::Mode::Patch : Engine::Mode::Mixer); };
    rateBtn.setTooltip ("Sample rate");
    rateBtn.onClick = [this] { showSampleRateMenu (engine, &rateBtn, [this] { refreshAll(); }); };
    patchView = std::make_unique<PatchView> (*this);
    addChildComponent (*patchView);
    pluginsBtn.onClick = [this] { openPluginManager(); };
    newBtn.onClick = [this] { newSession(); };
    openBtn.onClick = [this] { openSession(); };
    saveBtn.onClick = [this] { saveSession(); };

    engine.beforePluginDeleted = [this] (AudioPluginInstance* p) { windows.close (p); };
    setSize (1180, 900);
    setViewMode (engine.getMode(), false);
    setWantsKeyboardFocus (true);
    startTimerHz (60);
}

MainView::~MainView()
{
    stopTimer();
    windows.closeAll();
    engine.beforePluginDeleted = nullptr;
    engine.onOutputsChanged = nullptr;
    patchView.reset();
    pluginManager.reset();
}

void MainView::rebuildStrips()
{
    // inputs stay; output strips follow the engine's output list
    std::vector<int> want;
    for (int i = 0; i < engine.numOutputs(); ++i) want.push_back (engine.output (i).id);
    std::vector<int> have;
    int haveInputs = 0;
    for (auto* s : strips) { if (s->index < 0) have.push_back (s->busId); else ++haveInputs; }
    bool sameInputs = haveInputs == engine.numInputs();
    for (auto* s : strips) if (s->index >= 0 && (s->index >= engine.numInputs() || &engine.input (s->index) != &s->strip)) sameInputs = false;
    if (sameInputs && want == have) return;

    strips.clear();
    for (int i = 0; i < engine.numInputs(); ++i) mixerArea.addAndMakeVisible (strips.add (new StripView (*this, engine.input (i), i)));
    for (int i = 0; i < engine.numOutputs(); ++i)
        mixerArea.addAndMakeVisible (strips.add (new StripView (*this, engine.output (i).strip, -1, engine.output (i).id)));
    resized();
}

void MainView::refreshAll()
{
    rebuildStrips();
    for (auto* s : strips) s->refresh();
    const bool patch = engine.getMode() == Engine::Mode::Patch;
    if (viewTabs.getSelected() != (patch ? 1 : 0)) viewTabs.setSelected (patch ? 1 : 0, false);
    mixerScroll.setVisible (! patch);
    patchView->setVisible (patch);
    patchView->rebuild();
    repaint();
}

bool MainView::keyPressed (const KeyPress& k)
{
    if (engine.getMode() == Engine::Mode::Patch && patchView->keyPressed (k)) return true;   // Cmd +/-/0 zoom
    if (k.getKeyCode() != KeyPress::tabKey || k.getModifiers().isCommandDown() || k.getModifiers().isAltDown()) return false;
    if (dynamic_cast<TextEditor*> (getCurrentlyFocusedComponent()) != nullptr) return false;   // renaming a channel
    setViewMode (engine.getMode() == Engine::Mode::Patch ? Engine::Mode::Mixer : Engine::Mode::Patch);
    return true;
}

void MainView::setViewMode (Engine::Mode m, bool seedPatch)
{
    if (m == Engine::Mode::Patch && seedPatch && engine.patchIsEmpty())
    {
        SafePointer<MainView> safe (this);
        if (auto xml = engine.patchFromMixer())
            engine.loadPatch (*xml, [safe] { if (safe) safe->refreshAll(); });
    }
    const bool changed = m != engine.getMode();
    if (changed)
    {   // levels gathered while a view was hidden are stale: start the incoming view's meters from silence
        engine.resetPeaks();
        for (auto* s : strips) { s->meter.reset(); s->peakBox.setText ("-inf"); }
        patchView->resetMeters();
    }
    engine.setMode (m);
    viewTabs.setSelected (m == Engine::Mode::Patch ? 1 : 0, changed && isShowing());
    refreshAll();
    if (changed && isShowing())
    {   // fade the view in
        Component* incoming = m == Engine::Mode::Patch ? static_cast<Component*> (patchView.get()) : &mixerScroll;
        incoming->setAlpha (0.0f);
        Desktop::getInstance().getAnimator().animateComponent (incoming, incoming->getBounds(), 1.0f, 200, false, 0.0, 1.0);
    }
}

void MainView::select (StripView* s) { for (auto* x : strips) if (x->selected != (x == s)) x->setSelected (x == s); }

void MainView::timerCallback()
{
    if (engine.getMode() == Engine::Mode::Patch) patchView->tick();
    else for (auto* s : strips) s->tick();
    String st;
    if (auto* d = engine.deviceManager.getCurrentAudioDevice())
    {
        st << d->getCurrentBufferSizeSamples() << " smp   " << "CPU " << roundToInt (engine.deviceManager.getCpuUsage() * 100.0) << "%";
        const double r = d->getCurrentSampleRate();
        const String rt = String (r / 1000.0, std::fmod (r, 1000.0) == 0 ? 0 : 1) + " kHz";
        if (rateBtn.getButtonText() != rt) rateBtn.setButtonText (rt);
    }
    else { st = "No output device"; rateBtn.setButtonText ("-- kHz"); }
    if (st != status) { status = st; repaint (getLocalBounds().removeFromTop (56)); }
}

void MainView::paint (Graphics& g)
{
    g.fillAll (Theme::bg);
    auto top = getLocalBounds().removeFromTop (56);
    g.setColour (Theme::bar); g.fillRect (top);
    g.setColour (Theme::edge); g.fillRect (top.removeFromBottom (1));

    drawAppIcon (g, Rectangle<float> (14.0f, 13.0f, 30.0f, 30.0f), false);

    g.setColour (Theme::dim); g.setFont (Theme::font (12.5f, true));
    g.drawText (status, getLocalBounds().removeFromTop (56).reduced (16, 0).withTrimmedRight (96), Justification::centredRight);
}

void MainView::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (56).reduced (0, 13);
    rateBtn.setBounds (top.removeFromRight (96).withTrimmedRight (14));
    top.removeFromLeft (58);
    viewTabs.setBounds (top.removeFromLeft (196).expanded (0, 2));
    top.removeFromLeft (20);
    for (auto* b : { &pluginsBtn, &newBtn, &openBtn, &saveBtn })
    {
        b->setBounds (top.removeFromLeft (b == &pluginsBtn ? 84 : 66));
        top.removeFromLeft (8);
    }

    if (patchView != nullptr) patchView->setBounds (r);
    mixerScroll.setBounds (r);

    const int n = strips.size(), gap = 10, pad = 10, addW = 44, split = 8, minW = 150;
    const int avail = r.getWidth() - pad * 2 - addW * 2 - gap * (n + 1) - split;
    const int w = jmax (minW, n > 0 ? avail / n : minW);
    const int total = pad * 2 + n * w + gap * (n + 1) + split + addW * 2;
    const bool scroll = total > r.getWidth();
    const int h = r.getHeight() - (scroll ? mixerScroll.getScrollBarThickness() : 0);
    mixerArea.setSize (jmax (total, r.getWidth()), h);
    int x = pad;
    for (int i = 0; i < n; ++i)
    {
        if (i == engine.numInputs())
        {
            if (addInputColumn != nullptr) addInputColumn->setBounds (x, pad, addW, h - pad * 2);
            x += addW + gap + split;
        }
        strips[i]->setBounds (x, pad, w, h - pad * 2);
        x += w + gap;
    }
    if (addColumn != nullptr) addColumn->setBounds (x, pad, addW, h - pad * 2);
}

void MainView::demoLevels()
{
    if (patchView != nullptr) patchView->tick();
    const float lv[] = { 0.5f, 0.2f, 0.8f, 0.05f, 0.35f, 0.7f, 0.45f, 0.3f, 0.6f, 0.25f, 0.5f, 0.4f };
    for (int i = 0; i < jmin (12, strips.size()); ++i)
        { strips[i]->pan.setValue (i == 2 ? 0.4 : 0.0); for (int k = 0; k < 3; ++k) strips[i]->meter.setLevels (lv[i], lv[i] * 0.8f); strips[i]->strip.peakL = lv[i]; strips[i]->tick(); }
}

//==============================================================================
class PluginManagerWindow : public DocumentWindow
{
public:
    PluginManagerWindow (Engine& e, MainView* mv) : DocumentWindow ("Plug-ins", Theme::bg, closeButton), main (mv)
    {
        setUsingNativeTitleBar (true);
        auto* list = new PluginListComponent (e.formats, e.knownPlugins,
                                              Engine::dataDir().getChildFile ("scan-crash.txt"), e.props.get(), true);
        list->setSize (720, 520);
        auto& table = list->getTableListBox();
        table.getHeader().setColour (TableHeaderComponent::textColourId, Theme::text);
        table.getHeader().setColour (TableHeaderComponent::backgroundColourId, Theme::panel);
        table.getHeader().setColour (TableHeaderComponent::outlineColourId, Theme::edge);
        table.getHeader().setColour (TableHeaderComponent::highlightColourId, Theme::panelHi);
        table.addMouseListener (&clicks, true);
        clicks.table = &table;
        clicks.onDouble = [&e, this] (int row)
        {
            if (row < 0 || row >= e.knownPlugins.getNumTypes() || main == nullptr) return;
            main->addPluginFromList (e.knownPlugins.getTypes()[row]);
        };
        setContentOwned (list, true);
        setResizable (true, false);
        centreWithSize (720, 520);
    }
    void closeButtonPressed() override { setVisible (false); }

    // double-click a row (not the header) -> add that plug-in where the user is working
    struct Clicks : MouseListener
    {
        TableListBox* table = nullptr;
        std::function<void (int)> onDouble;
        void mouseDoubleClick (const MouseEvent& e) override
        {
            if (table == nullptr || e.mods.isPopupMenu()) return;
            if (e.eventComponent == &table->getHeader() || table->getHeader().isParentOf (e.eventComponent)) return;
            const auto p = e.getEventRelativeTo (table).getPosition();
            const int row = table->getRowContainingPosition (p.x, p.y);
            if (row >= 0 && onDouble) onDouble (row);
        }
    } clicks;
    SafePointer<MainView> main;
};

void MainView::addPluginFromList (const PluginDescription& d)
{
    if (engine.getMode() == Engine::Mode::Patch) { patchView->addPluginAtCentre (d); return; }
    StripView* target = nullptr;
    for (auto* s : strips) if (s->selected) target = s;
    if (target == nullptr && ! strips.isEmpty()) target = strips[0];
    if (target == nullptr) return;
    const int slot = (int) target->insertIds.size();
    if (slot >= target->strip.visibleSlots) target->strip.visibleSlots = slot + 1;
    SafePointer<StripView> safe (target);
    engine.insertPlugin (target->ref(), slot, d, [safe] (NodeID id, String err)
    {
        if (safe == nullptr) return;
        safe->main.refreshAll();
        if (err.isNotEmpty())
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't load plug-in", err);
        else if (auto* p = safe->engine.pluginOf (id))
            safe->main.windows.open (p, p->getName() + "  -  " + safe->strip.name);
    });
}

void MainView::openPluginManager()
{
    if (pluginManager == nullptr) pluginManager = std::make_unique<PluginManagerWindow> (engine, this);
    pluginManager->setVisible (true);
    pluginManager->toFront (true);
}

void MainView::openAudioSettings()
{
    auto* sel = new AudioDeviceSelectorComponent (engine.deviceManager, 0, 0, 2, 2, false, false, true, false);
    sel->setSize (520, 300);
    DialogWindow::LaunchOptions o;
    o.content.setOwned (sel);
    o.dialogTitle = "Output device";
    o.dialogBackgroundColour = Theme::panel;
    o.useNativeTitleBar = true;
    o.resizable = false;
    o.launchAsync();
}

void MainView::newSession()
{
    windows.closeAll();
    engine.clearSession();
    refreshAll();
}

void MainView::openSession()
{
    chooser = std::make_unique<FileChooser> ("Open session", Engine::dataDir(), "*.patchboxxx;*.hostbox");
    SafePointer<MainView> safe (this);
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [safe] (const FileChooser& fc)
    {
        if (! safe || fc.getResult() == File()) return;
        if (auto xml = XmlDocument::parse (fc.getResult()))
        {
            safe->windows.closeAll();
            safe->engine.loadSession (*xml, [safe] { if (safe) safe->refreshAll(); });
            safe->refreshAll();
        }
    });
}

void MainView::saveSession()
{
    chooser = std::make_unique<FileChooser> ("Save session", Engine::dataDir().getChildFile ("Untitled.patchboxxx"), "*.patchboxxx");
    SafePointer<MainView> safe (this);
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::warnAboutOverwriting, [safe] (const FileChooser& fc)
    {
        if (! safe || fc.getResult() == File()) return;
        if (auto xml = safe->engine.saveSession()) xml->writeTo (fc.getResult().withFileExtension ("patchboxxx"));
    });
}

void MainView::selectInputForTest (int i) { for (auto* s : strips) if (s->index == i) select (s); }
