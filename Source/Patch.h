#pragma once
#include "MixerView.h"

class NodeComp;

// Node editor: inputs, plug-ins, gain utilities and the output as boxes; drag from an
// output pin to an input pin to connect. Alternative to the mixer (MainView switches).
class PatchView : public juce::Component, private juce::ChangeListener
{
public:
    explicit PatchView (MainView&);
    ~PatchView() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override { setHover (-1); }
    void mouseMagnify (const juce::MouseEvent&, float scaleFactor) override;     // trackpad pinch
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void zoomBy (float factor, juce::Point<float> anchor);
    juce::Point<float> toCanvas (juce::Point<float> viewPos) const;
    juce::AffineTransform viewTransform() const;
    float zoom = 1.0f;
    static constexpr float minZoom = 0.3f, maxZoom = 2.0f, compactBelow = 0.6f;

    void rebuild();
    float testMoveFader (int inputIndex, float db);   // test hook: drag a fader box's gain slider
    void select (NodeComp*);
    void tick();
    void resetMeters();
    void layoutNodes();
    void addPluginAtCentre (const juce::PluginDescription&);  // unwired plug-in node in view

    void beginLink (NodeComp*, bool fromOutput);
    void dragLink (juce::Point<float>);
    void endLink (juce::Point<float>);

    MainView& main;
    Engine& engine;
    juce::Point<float> offset { 0, 0 };

private:
    struct Cable { NodeID src, dst; juce::Path path; };
    void changeListenerCallback (juce::ChangeBroadcaster*) override { rebuild(); }
    void addMenu (juce::Point<float> canvasPos);
    NodeComp* compFor (NodeID);
    void computeCables();
    int cableAt (juce::Point<float>);
    void setHover (int);
    static juce::Path cablePath (juce::Point<float> a, juce::Point<float> b);

    juce::OwnedArray<NodeComp> comps;
    std::vector<Cable> cables;
    int hover = -1;
    juce::Image gridTile;
    NodeComp* linkFrom = nullptr;
    bool linkFromOut = true, linking = false, panning = false;
    juce::Point<float> linkEnd, panStartOffset;
    juce::TextButton addBtn { "+ Add node" };
    juce::TextButton zoomOutBtn { juce::String::charToString (0x2212) }, zoomInBtn { "+" }, zoomLabel { "100%" };
    void updateZoomLabel();
};
