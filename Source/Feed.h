#pragma once
#include <JuceHeader.h>

// Single-producer / single-consumer stereo ring that bridges a capture clock (an input
// device or an app tap) to the output device clock: resamples src -> out rate and
// nudges the ratio a little so the fill level stays near its target (drift correction).
class Feed
{
public:
    static constexpr int ringSize = 1 << 16;
    static constexpr int tmpSize  = 16384;

    Feed() : fifo (ringSize) { ring.setSize (2, ringSize); tmp.setSize (2, tmpSize); }

    void prepare (double outRate)       { outSr.store (outRate); resetPending.store (true); }
    void setSourceRate (double rate)    { if (rate > 0) srcSr.store (rate); resetPending.store (true); }

    // capture thread
    void push (const float* l, const float* r, int n)
    {
        n = juce::jmin (n, fifo.getFreeSpace());
        if (n <= 0) return;
        int s1, n1, s2, n2;
        fifo.prepareToWrite (n, s1, n1, s2, n2);
        if (n1 > 0) { ring.copyFrom (0, s1, l, n1);      ring.copyFrom (1, s1, r, n1); }
        if (n2 > 0) { ring.copyFrom (0, s2, l + n1, n2); ring.copyFrom (1, s2, r + n1, n2); }
        fifo.finishedWrite (n1 + n2);
    }

    // output (audio) thread
    void pull (float* L, float* R, int n)
    {
        if (resetPending.exchange (false))
        {
            fifo.finishedRead (fifo.getNumReady());
            primed = false; iL.reset(); iR.reset(); margin = 512;
        }

        const double ratio  = srcSr.load() / outSr.load();
        const int    base   = (int) std::ceil (n * ratio) + 4;
        const int    target = base * 2 + margin;
        int avail = fifo.getNumReady();

        if (! primed)
        {
            if (avail < target) { silence (L, R, n); return; }
            primed = true; smoothed = avail;
        }
        if (avail > target * 4 + 8192)                       // way behind: jump forward
        {
            fifo.finishedRead (avail - target);
            avail = target; smoothed = avail;
        }

        smoothed += 0.02 * (avail - smoothed);
        const double err   = (smoothed - target) / (double) target;
        const double speed = ratio * (1.0 + juce::jlimit (-0.004, 0.004, err * 0.004));
        const int    need  = juce::jmin (tmpSize, (int) std::ceil (n * speed) + 4);

        if (avail < need)                                    // underrun: re-prime with more margin
        {
            primed = false; margin = juce::jmin (8192, margin + 512);
            silence (L, R, n); return;
        }

        int s1, n1, s2, n2;
        fifo.prepareToRead (need, s1, n1, s2, n2);           // peek, commit only what is used
        for (int c = 0; c < 2; ++c)
        {
            if (n1 > 0) tmp.copyFrom (c, 0,  ring, c, s1, n1);
            if (n2 > 0) tmp.copyFrom (c, n1, ring, c, s2, n2);
        }
        const int used = iL.process (speed, tmp.getReadPointer (0), L, n);
        iR.process (speed, tmp.getReadPointer (1), R, n);
        fifo.finishedRead (juce::jmin (used, avail));
    }

private:
    static void silence (float* L, float* R, int n)
    {
        juce::FloatVectorOperations::clear (L, n);
        juce::FloatVectorOperations::clear (R, n);
    }

    juce::AbstractFifo fifo;
    juce::AudioBuffer<float> ring, tmp;
    std::atomic<double> srcSr { 48000.0 }, outSr { 48000.0 };
    std::atomic<bool> resetPending { true };
    juce::LagrangeInterpolator iL, iR;
    bool primed = false;
    double smoothed = 0;
    int margin = 512;
};
