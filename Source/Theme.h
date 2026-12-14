#pragma once
#include <JuceHeader.h>
#include <map>

namespace Theme
{
    // palette from the app icon: warm black, cream, signal orange
    const juce::Colour bg       { 0xff121110 };
    const juce::Colour bar      { 0xff181716 };
    const juce::Colour panel    { 0xff1f1d1b };
    const juce::Colour panelHi  { 0xff262320 };
    const juce::Colour edge     { 0xff2f2b27 };
    const juce::Colour well     { 0xff0f0e0d };
    const juce::Colour wellEdge { 0xff38322d };
    const juce::Colour text     { 0xfff7efe3 };
    const juce::Colour dim      { 0xffa69c90 };
    const juce::Colour faint    { 0xff676058 };
    const juce::Colour cream    { 0xfffbf4ea };
    const juce::Colour accent   { 0xffff5a0a };
    const juce::Colour accentHi { 0xffff8a4c };
    const juce::Colour amber    { 0xfff2b54a };
    const juce::Colour red      { 0xffe5484d };
    const juce::Colour green    { 0xff7fcf8e };
    const juce::Colour track    { 0xff0b0a09 };

    // small on/off switch (plug-in enable): orange track + knob right when on
    inline void drawToggle (juce::Graphics& g, juce::Rectangle<float> r, bool on)
    {
        const float rad = r.getHeight() * 0.5f;
        g.setColour (on ? juce::Colour (0xffff5a0a) : juce::Colour (0xff0b0a09));
        g.fillRoundedRectangle (r, rad);
        g.setColour (on ? juce::Colour (0xffff8a4c) : juce::Colour (0xff4a4540));
        g.drawRoundedRectangle (r.reduced (0.5f), rad - 0.5f, 1.0f);
        const float k = r.getHeight() - 4.0f;
        const float x = on ? r.getRight() - 2.0f - k : r.getX() + 2.0f;
        g.setColour (on ? juce::Colour (0xfff7efe3) : juce::Colour (0xff8a837a));
        g.fillEllipse (x, r.getY() + 2.0f, k, k);
    }

    inline juce::Font font (float h, bool bold = false)
    {
        // cached: creating a Font from scratch looks the typeface up again, which is
        // expensive when done for every label on every repaint
        // (never destroyed on purpose: at exit the fonts must not outlive JUCE's typeface system)
        static auto* cache = new std::map<int, juce::Font>();
        const int key = juce::roundToInt (h * 100.0f) * 2 + (bold ? 1 : 0);
        auto it = cache->find (key);
        if (it == cache->end())
            it = cache->emplace (key, juce::Font (juce::FontOptions (h, bold ? juce::Font::bold : juce::Font::plain))).first;
        return it->second;
    }
}

class HostLook : public juce::LookAndFeel_V4
{
public:
    HostLook() : juce::LookAndFeel_V4 (getDarkColourScheme())
    {
        using namespace juce;
        auto scheme = getCurrentColourScheme();
        scheme.setUIColour (ColourScheme::windowBackground, Theme::bg);
        scheme.setUIColour (ColourScheme::widgetBackground, Theme::panel);
        scheme.setUIColour (ColourScheme::menuBackground, Colour (0xff1f1d1b));
        scheme.setUIColour (ColourScheme::outline, Theme::wellEdge);
        scheme.setUIColour (ColourScheme::defaultText, Theme::text);
        scheme.setUIColour (ColourScheme::defaultFill, Theme::accent);
        scheme.setUIColour (ColourScheme::highlightedText, Colours::white);
        scheme.setUIColour (ColourScheme::highlightedFill, Theme::accent);
        scheme.setUIColour (ColourScheme::menuText, Theme::text);
        setColourScheme (scheme);

        setColour (ResizableWindow::backgroundColourId, Theme::bg);
        setColour (DocumentWindow::backgroundColourId, Theme::bg);
        setColour (TextButton::buttonColourId, Theme::well);
        setColour (TextButton::buttonOnColourId, Theme::accent);
        setColour (TextButton::textColourOffId, Theme::text);
        setColour (TextButton::textColourOnId, Colours::white);
        setColour (PopupMenu::backgroundColourId, Colour (0xff1f1d1b));
        setColour (PopupMenu::highlightedBackgroundColourId, Theme::accent);
        setColour (PopupMenu::headerTextColourId, Theme::dim);
        setColour (Label::textColourId, Theme::text);
        setColour (Label::textWhenEditingColourId, Theme::text);
        setColour (TextEditor::backgroundColourId, Theme::well);
        setColour (TextEditor::outlineColourId, Theme::wellEdge);
        setColour (TextEditor::focusedOutlineColourId, Theme::accentHi);
        setColour (TextEditor::highlightColourId, Theme::accent.withAlpha (0.5f));
        setColour (ListBox::backgroundColourId, Theme::well);
        setColour (TableHeaderComponent::backgroundColourId, Theme::panel);
        setColour (ScrollBar::thumbColourId, Theme::faint);
        setColour (ComboBox::backgroundColourId, Theme::well);
        setColour (ComboBox::outlineColourId, Theme::wellEdge);
        setColour (AlertWindow::backgroundColourId, Theme::panel);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        const bool on = b.getToggleState();
        auto fill = on ? b.findColour (juce::TextButton::buttonOnColourId) : b.findColour (juce::TextButton::buttonColourId);
        if (over) fill = fill.brighter (0.07f);
        if (down) fill = fill.darker (0.12f);
        const bool l = ! b.isConnectedOnLeft(), rr = ! b.isConnectedOnRight();
        juce::Path p;
        p.addRoundedRectangle (r.getX(), r.getY(), r.getWidth(), r.getHeight(), 6.0f, 6.0f, l, rr, l, rr);
        g.setColour (fill);
        g.fillPath (p);
        g.setColour (on ? Theme::accentHi : Theme::wellEdge);
        g.strokePath (p, juce::PathStrokeType (1.0f));
    }

    juce::Font getTextButtonFont (juce::TextButton&, int h) override { return Theme::font (juce::jmin (13.5f, h * 0.56f), true); }
    juce::Font getPopupMenuFont() override { return Theme::font (14.0f); }
    juce::Font getLabelFont (juce::Label& l) override { return l.getFont(); }

    int getSliderThumbRadius (juce::Slider& s) override
    {
        return s.isVertical() ? 19 : juce::LookAndFeel_V4::getSliderThumbRadius (s);
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                           float start, float end, juce::Slider& s) override
    {
        using namespace juce;
        auto bounds = Rectangle<float> ((float) x, (float) y, (float) w, (float) h);
        const float size = jmin (bounds.getWidth(), bounds.getHeight());
        const auto c = bounds.getCentre();
        const float arcR = size * 0.5f - 3.0f;
        const float knobR = arcR - 7.0f;
        const float ang = start + pos * (end - start);
        const float from = s.getMinimum() < 0 ? (start + end) * 0.5f : start;

        // drop shadow + body
        g.setColour (Colours::black.withAlpha (0.55f));
        g.fillEllipse (c.x - knobR - 1, c.y - knobR + 1.5f, (knobR + 1) * 2, (knobR + 1) * 2);
        ColourGradient body (Colour (0xff302c28), c.x, c.y - knobR, Colour (0xff0a0908), c.x, c.y + knobR, false);
        g.setGradientFill (body);
        g.fillEllipse (c.x - knobR, c.y - knobR, knobR * 2, knobR * 2);
        g.setColour (Colour (0xff3d3732).withAlpha (0.7f));
        g.drawEllipse (c.x - knobR + 0.5f, c.y - knobR + 0.5f, knobR * 2 - 1, knobR * 2 - 1, 1.0f);

        if (s.isMouseOverOrDragging())
        {
            g.setColour (Theme::accentHi);
            g.drawEllipse (c.x - knobR - 2.5f, c.y - knobR - 2.5f, (knobR + 2.5f) * 2, (knobR + 2.5f) * 2, 1.6f);
        }

        // value arc
        Path track; track.addCentredArc (c.x, c.y, arcR, arcR, 0, start, end, true);
        g.setColour (Colour (0xff161412));
        g.strokePath (track, PathStrokeType (2.0f, PathStrokeType::curved, PathStrokeType::rounded));
        if (std::abs (ang - from) > 0.01f)
        {
            Path arc; arc.addCentredArc (c.x, c.y, arcR, arcR, 0, jmin (from, ang), jmax (from, ang), true);
            g.setColour (Theme::accent.brighter (0.2f));
            g.strokePath (arc, PathStrokeType (2.2f, PathStrokeType::curved, PathStrokeType::rounded));
        }

        // indicator dot
        auto d = c.getPointOnCircumference (knobR * 0.7f, ang);
        g.setColour (Theme::accentHi);
        g.fillEllipse (d.x - 2.6f, d.y - 2.6f, 5.2f, 5.2f);

        // L / R markers
        auto mark = [&] (const String& t, float a)
        {
            auto p = c.getPointOnCircumference (arcR + 1.0f, a);
            Rectangle<float> rr (p.x - 5.5f, p.y - 3.0f, 11.0f, 11.0f);
            g.setColour (Colour (0xff181614)); g.fillEllipse (rr);
            g.setColour (t == "R" ? Theme::accentHi : Theme::faint);
            g.setFont (Theme::font (7.5f, true));
            g.drawText (t, rr, Justification::centred);
        };
        if (s.getMinimum() < 0) { mark ("L", start); mark ("R", end); }
    }

    void drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                           juce::Slider::SliderStyle style, juce::Slider& s) override
    {
        using namespace juce;
        if (style == Slider::LinearHorizontal)
        {
            // track, fill (from the centre for ranges around 0, like pan), round thumb
            const float cy = (float) y + (float) h * 0.5f, th = 4.0f;
            Rectangle<float> track ((float) x, cy - th * 0.5f, (float) w, th);
            g.setColour (s.findColour (Slider::backgroundColourId));
            g.fillRoundedRectangle (track, th * 0.5f);
            const bool bipolar = s.getMinimum() < 0 && std::abs (s.getMinimum() + s.getMaximum()) < 1.0e-6;   // symmetric: pan
            const float from = bipolar ? (float) s.getPositionOfValue (0.0) : (float) x;
            g.setColour (s.findColour (Slider::trackColourId));
            g.fillRoundedRectangle (Rectangle<float> (jmin (from, pos), cy - th * 0.5f, std::abs (pos - from), th), th * 0.5f);
            if (bipolar)
            {
                g.setColour (Theme::faint);
                g.fillRect (from - 0.5f, cy - 5.0f, 1.0f, 10.0f);
            }
            const float r = 6.5f;
            g.setColour (Colours::black.withAlpha (0.4f));
            g.fillEllipse (pos - r, cy - r + 1.0f, r * 2, r * 2);
            g.setColour (s.findColour (Slider::thumbColourId));
            g.fillEllipse (pos - r, cy - r, r * 2, r * 2);
            return;
        }
        if (style != Slider::LinearVertical)
        {
            LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, pos, minPos, maxPos, style, s);
            return;
        }
        const float cx = (float) x + (float) w * 0.5f;
        auto track = Rectangle<float> (cx - 2.5f, (float) y - 6.0f, 5.0f, (float) h + 12.0f);
        g.setColour (Colour (0xff0b0a09));
        g.fillRoundedRectangle (track, 2.5f);

        // unity mark
        const float unityY = (float) s.getPositionOfValue (0.0);
        g.setColour (Theme::faint);
        g.fillRect (cx - 9.0f, unityY - 0.5f, 18.0f, 1.0f);

        const float capW = jmin (30.0f, (float) w - 4.0f), capH = 40.0f;
        Rectangle<float> cap (cx - capW * 0.5f, pos - capH * 0.5f, capW, capH);
        g.setColour (Colours::black.withAlpha (0.5f));
        g.fillRoundedRectangle (cap.translated (0, 2.0f), 4.0f);
        ColourGradient grad (Colour (0xffeceef0), cap.getX(), cap.getY(), Colour (0xff9da0a6), cap.getX(), cap.getBottom(), false);
        grad.addColour (0.48, Colour (0xffc9cbcf));
        grad.addColour (0.52, Colour (0xffb5b8bd));
        g.setGradientFill (grad);
        g.fillRoundedRectangle (cap, 4.0f);
        g.setColour (Colour (0xff6d7076));
        g.drawRoundedRectangle (cap.reduced (0.5f), 4.0f, 1.0f);
        g.setColour (Colour (0xff4a4d52));
        g.fillRect (cap.getX() + 4, cap.getCentreY() - 0.75f, cap.getWidth() - 8, 1.5f);
        g.setColour (Colours::white.withAlpha (0.35f));
        for (int i : { -1, 1 })
            g.fillRect (cap.getX() + 7, cap.getCentreY() + (float) i * 7.0f, cap.getWidth() - 14, 1.0f);
    }

    void drawPopupMenuBackground (juce::Graphics& g, int w, int h) override
    {
        g.fillAll (juce::Colour (0xff1f1d1b));
        g.setColour (Theme::wellEdge);
        g.drawRect (0, 0, w, h);
    }
};
