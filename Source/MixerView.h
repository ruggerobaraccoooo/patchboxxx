#pragma once
#include "Engine.h"
#include "Theme.h"

class PluginWindow : public juce::DocumentWindow
{
public:
    PluginWindow (juce::AudioPluginInstance& p, const juce::String& title, std::function<void()> closeFn);
    void closeButtonPressed() override { if (onClose) onClose(); }
private:
    std::function<void()> onClose;
};

class PluginWindowManager
{
public:
    void open (juce::AudioPluginInstance* p, const juce::String& title);
    void close (juce::AudioPluginInstance* p) { windows.erase (p); }
    void closeAll() { windows.clear(); }
    bool isOpen (juce::AudioPluginInstance* p) const { return windows.count (p) > 0; }
private:
    std::map<juce::AudioPluginInstance*, std::unique_ptr<PluginWindow>> windows;
};

class StripView;
class PatchView;

// An output device's hardware volume (the macOS volume slider): speaker icon (click = mute), slider, %.
// Follows changes made elsewhere (menu bar, keyboard) by polling.
class DeviceVolumeControl : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit DeviceVolumeControl (std::function<juce::String()> deviceName);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent&) override;
    void refreshNow();
    juce::Slider slider { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
private:
    void timerCallback() override { refreshNow(); }
    juce::Rectangle<float> iconArea() const { return getLocalBounds().toFloat().removeFromLeft (18.0f); }
    std::function<juce::String()> device;
    DeviceVolume state;
    juce::String lastDevice;
};

// Mixer | Patch switch: icon + label per side, an orange highlight that slides between them
class ViewTabs : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    ViewTabs() { setRepaintsOnMouseActivity (true); }
    std::function<void (int)> onChange;
    int getSelected() const { return selected; }

    void setSelected (int index, bool animate)
    {
        selected = index;
        if (! animate) { pos = (float) index; stopTimer(); repaint(); return; }
        from = pos; t0 = juce::Time::getMillisecondCounterHiRes();
        startTimerHz (120);
    }

    void paint (juce::Graphics& g) override
    {
        using namespace juce;
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (Theme::well); g.fillRoundedRectangle (r, 8.0f);
        g.setColour (Theme::wellEdge); g.drawRoundedRectangle (r, 8.0f, 1.0f);

        const float segW = r.getWidth() / 2.0f;
        auto pill = Rectangle<float> (r.getX() + pos * segW, r.getY(), segW, r.getHeight()).reduced (3.0f);
        g.setColour (Theme::accent); g.fillRoundedRectangle (pill, 6.0f);

        for (int i = 0; i < 2; ++i)
        {
            auto seg = Rectangle<float> (r.getX() + (float) i * segW, r.getY(), segW, r.getHeight());
            // how much the highlight covers this side: drives the label colour during the slide
            const float cover = jlimit (0.0f, 1.0f, 1.0f - std::abs (pos - (float) i));
            const bool hover = isMouseOver() && seg.contains (getMouseXYRelative().toFloat());
            auto ink = Theme::dim.brighter (hover ? 0.35f : 0.0f).interpolatedWith (Colours::white, cover);

            const String label = i == 0 ? "Mixer" : "Patch";
            const auto font = Theme::font (13.0f, true);
            const float textW = GlyphArrangement::getStringWidth (font, label);
            const float iconW = 14.0f, gap = 7.0f;
            const float x0 = seg.getCentreX() - (iconW + gap + textW) * 0.5f;
            auto icon = Rectangle<float> (x0, seg.getCentreY() - 7.0f, iconW, 14.0f);
            g.setColour (ink);
            if (i == 0) drawMixerIcon (g, icon); else drawPatchIcon (g, icon);
            g.setFont (font);
            g.drawText (label, Rectangle<float> (x0 + iconW + gap, seg.getY(), textW + 4.0f, seg.getHeight()), Justification::centredLeft);
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (! getLocalBounds().contains (e.getPosition())) return;
        const int i = e.x < getWidth() / 2 ? 0 : 1;
        if (i != selected && onChange) onChange (i);
    }

private:
    static void drawMixerIcon (juce::Graphics& g, juce::Rectangle<float> r)
    {   // three fader tracks with caps at different heights
        const float caps[] = { 0.65f, 0.3f, 0.5f };
        for (int i = 0; i < 3; ++i)
        {
            const float x = r.getX() + 2.0f + (float) i * 5.0f;
            g.fillRect (x - 0.6f, r.getY() + 1.0f, 1.2f, r.getHeight() - 2.0f);
            g.fillRoundedRectangle (x - 2.2f, r.getY() + caps[i] * r.getHeight() - 1.6f, 4.4f, 3.2f, 1.0f);
        }
    }
    static void drawPatchIcon (juce::Graphics& g, juce::Rectangle<float> r)
    {   // two boxes joined by a cable
        g.drawRoundedRectangle (r.getX() + 0.6f, r.getY() + 1.0f, 5.0f, 5.0f, 1.2f, 1.2f);
        g.drawRoundedRectangle (r.getRight() - 5.6f, r.getBottom() - 6.0f, 5.0f, 5.0f, 1.2f, 1.2f);
        juce::Path p;
        p.startNewSubPath (r.getX() + 5.6f, r.getY() + 3.5f);
        p.cubicTo (r.getCentreX() + 2.0f, r.getY() + 3.5f, r.getCentreX() - 2.0f, r.getBottom() - 3.5f, r.getRight() - 5.6f, r.getBottom() - 3.5f);
        g.strokePath (p, juce::PathStrokeType (1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void timerCallback() override
    {
        const double ms = 220.0;
        const double t = juce::jlimit (0.0, 1.0, (juce::Time::getMillisecondCounterHiRes() - t0) / ms);
        const double ease = 1.0 - std::pow (1.0 - t, 3.0);          // ease-out cubic
        pos = (float) (from + ((float) selected - from) * ease);
        repaint();
        if (t >= 1.0) { pos = (float) selected; stopTimer(); }
    }

    int selected = 0;
    float pos = 0.0f, from = 0.0f;
    double t0 = 0;
};

// shared menus (mixer + patch views)
void showSourceMenu (Engine&, int index, juce::Component* target, std::function<void()> after);
void showOutputMenu (Engine&, int busId, juce::Component* target, std::function<void()> after, std::function<void()> openSettings);
void showSampleRateMenu (Engine&, juce::Component* target, std::function<void()> after);
void showPluginMenu (Engine&, juce::Component* target, const juce::String& currentId,
                     std::function<void (const juce::PluginDescription&)> chosen, std::function<void()> openManager);

class MainView : public juce::Component, private juce::Timer
{
public:
    explicit MainView (Engine&);
    ~MainView() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void refreshAll();
    void select (StripView*);
    void openPluginManager();
    void addPluginFromList (const juce::PluginDescription&);   // plug-in list double-click
    void openAudioSettings();
    void demoLevels();                    // snapshot only
    void selectInputForTest (int i);
    PatchView* patchForTest() { return patchView.get(); }
    void setViewMode (Engine::Mode, bool seedPatch = true);
    bool keyPressed (const juce::KeyPress&) override;

    Engine& engine;
    PluginWindowManager windows;

private:
    void timerCallback() override;
    void openSession();
    void saveSession();
    void newSession();

    ViewTabs viewTabs;
    juce::TextButton rateBtn;
    std::unique_ptr<PatchView> patchView;
    juce::TextButton pluginsBtn { "Plug-ins" }, newBtn { "New" }, openBtn { "Open" }, saveBtn { "Save" };
    void rebuildStrips();
    juce::Viewport mixerScroll;
    juce::Component mixerArea;
    std::unique_ptr<juce::Component> addColumn, addInputColumn;
    juce::OwnedArray<StripView> strips;
    std::unique_ptr<juce::DocumentWindow> pluginManager;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String status;
    juce::TooltipWindow tooltips { this, 500 };
};
