#pragma once
#include "Feed.h"

// An extra output device (not the main one). It runs on its own clock; each output bus
// sent here pushes into a Feed that this device pulls from (resampled + drift corrected).
class OutputSink : private juce::AudioIODeviceCallback
{
public:
    OutputSink (juce::AudioIODeviceType& t, juce::String n) : type (t), name (std::move (n))
    {
        tmp.setSize (2, 16384);
    }
    ~OutputSink() override { stop(); }

    bool start (double preferredRate, juce::String& error)
    {
        device.reset (type.createDevice (name, {}));
        if (device == nullptr) { error = "Can't open " + name; return false; }
        juce::BigInteger outs;
        outs.setRange (0, juce::jmax (1, device->getOutputChannelNames().size()), true);
        auto rates = device->getAvailableSampleRates();
        double rate = rates.contains (preferredRate) ? preferredRate : device->getCurrentSampleRate();
        if (rate <= 0) rate = rates.isEmpty() ? 48000.0 : rates[0];
        error = device->open ({}, outs, rate, device->getDefaultBufferSize());
        if (error.isNotEmpty()) { device.reset(); return false; }
        rateNow = device->getCurrentSampleRate();
        device->start (this);
        return true;
    }
    void stop() { if (device != nullptr) { device->stop(); device->close(); device.reset(); } }

    void attach (Feed* f, int first)
    {
        f->prepare (rateNow.load());
        const juce::SpinLock::ScopedLockType sl (lock);
        subs.push_back ({ f, first });
    }
    void detach (Feed* f)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        subs.erase (std::remove_if (subs.begin(), subs.end(), [f] (auto& s) { return s.feed == f; }), subs.end());
    }
    bool empty() { const juce::SpinLock::ScopedLockType sl (lock); return subs.empty(); }
    double rate() const { return rateNow.load(); }

private:
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut, int n,
                                           const juce::AudioIODeviceCallbackContext&) override
    {
        for (int c = 0; c < numOut; ++c) if (out[c] != nullptr) juce::FloatVectorOperations::clear (out[c], n);
        if (n > tmp.getNumSamples()) return;
        const juce::SpinLock::ScopedTryLockType sl (lock);
        if (! sl.isLocked()) return;
        for (auto& s : subs)
        {
            float* L = tmp.getWritePointer (0);
            float* R = tmp.getWritePointer (1);
            s.feed->pull (L, R, n);
            if (numOut == 1) { juce::FloatVectorOperations::addWithMultiply (out[0], L, 0.5f, n);
                               juce::FloatVectorOperations::addWithMultiply (out[0], R, 0.5f, n); continue; }
            if (s.first < numOut && out[s.first] != nullptr)         juce::FloatVectorOperations::add (out[s.first], L, n);
            if (s.first + 1 < numOut && out[s.first + 1] != nullptr) juce::FloatVectorOperations::add (out[s.first + 1], R, n);
        }
    }
    void audioDeviceAboutToStart (juce::AudioIODevice* d) override
    {
        rateNow = d->getCurrentSampleRate();
        const juce::SpinLock::ScopedLockType sl (lock);
        for (auto& s : subs) s.feed->prepare (rateNow.load());
    }
    void audioDeviceStopped() override {}

    struct Sub { Feed* feed; int first; };
    juce::AudioIODeviceType& type;
    juce::String name;
    std::unique_ptr<juce::AudioIODevice> device;
    juce::SpinLock lock;
    std::vector<Sub> subs;
    juce::AudioBuffer<float> tmp;
    std::atomic<double> rateNow { 48000.0 };
};
