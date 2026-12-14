#pragma once
#include "Theme.h"

// App icon: a black box with two jacks and an orange cable ending in a 3.5 mm plug,
// on a cream rounded square. Drawn in the 1254-unit space of the reference artwork.
inline void drawAppIcon (juce::Graphics& g, juce::Rectangle<float> area, bool shadow)
{
    using namespace juce;
    // the reference square spans 112..1140 (1028 units)
    const float k = area.getWidth() / 1028.0f;
    auto P = [&] (float x, float y) { return Point<float> (area.getX() + (x - 112.0f) * k, area.getY() + (y - 112.0f) * k); };
    auto C = [&] (float cx, float cy, float r) { auto c = P (cx, cy); return Rectangle<float> (c.x - r * k, c.y - r * k, 2 * r * k, 2 * r * k); };

    const Colour cream (0xfffbf4ea), ink (0xff141312), orange (0xffff5a0a);

    Path square; square.addRoundedRectangle (area, area.getWidth() * 0.225f);
    if (shadow)
        DropShadow (Colours::black.withAlpha (0.35f), roundToInt (area.getWidth() * 0.03f), { 0, roundToInt (area.getWidth() * 0.012f) })
            .drawForPath (g, square);
    g.setColour (cream);
    g.fillPath (square);
    g.setColour (Colours::black.withAlpha (0.06f));
    g.strokePath (square, PathStrokeType (jmax (0.75f, area.getWidth() * 0.003f)));

    // the box: hexagon, cream top face, gap between the two front faces
    Path hex;
    hex.startNewSubPath (P (626, 212));
    hex.lineTo (P (963, 402)); hex.lineTo (P (963, 708)); hex.lineTo (P (598, 905));
    hex.lineTo (P (276, 720)); hex.lineTo (P (276, 410));
    hex.closeSubPath();
    g.setColour (ink); g.fillPath (hex);

    Path top;
    top.startNewSubPath (P (624, 272)); top.lineTo (P (898, 428)); top.lineTo (P (598, 584)); top.lineTo (P (332, 436));
    top.closeSubPath();
    g.setColour (cream); g.fillPath (top);
    Path gap;
    gap.startNewSubPath (P (598, 584)); gap.lineTo (P (598, 905));
    g.strokePath (gap, PathStrokeType (20.0f * k));

    // jacks
    g.setColour (cream);
    g.fillEllipse (C (855, 602, 52));
    g.fillEllipse (C (717, 668, 58));
    g.setColour (ink);
    g.fillEllipse (C (855, 602, 36));
    g.fillEllipse (C (717, 668, 41));
    g.setColour (orange);
    g.fillEllipse (C (855, 602, 24));
    g.fillEllipse (C (717, 664, 33));

    // cable: cream outline first so it reads where it crosses the box
    Path cable;
    cable.startNewSubPath (P (717, 668));
    cable.cubicTo (P (745, 700), P (745, 770), P (690, 812));
    cable.cubicTo (P (640, 850), P (600, 860), P (602, 912));
    cable.cubicTo (P (604, 952), P (640, 960), P (660, 960));
    cable.lineTo (P (750, 960));
    g.setColour (cream);
    g.strokePath (cable, PathStrokeType (62.0f * k, PathStrokeType::curved, PathStrokeType::rounded));
    g.setColour (orange);
    g.strokePath (cable, PathStrokeType (40.0f * k, PathStrokeType::curved, PathStrokeType::rounded));
    g.fillEllipse (C (717, 664, 33));

    // 3.5 mm plug
    auto R = [&] (float x1, float y1, float x2, float y2) { auto a = P (x1, y1), b = P (x2, y2); return Rectangle<float> (a, b); };
    g.fillRoundedRectangle (R (737, 895, 877, 1001), 18 * k);
    g.fillRect (R (885, 917, 940, 971));
    g.fillRect (R (952, 917, 976, 971));
    Path tip;
    tip.startNewSubPath (P (988, 917)); tip.lineTo (P (1006, 917)); tip.lineTo (P (1030, 944));
    tip.lineTo (P (1006, 971)); tip.lineTo (P (988, 971)); tip.closeSubPath();
    g.fillPath (tip);
}
