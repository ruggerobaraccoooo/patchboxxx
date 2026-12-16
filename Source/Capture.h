#pragma once
#include "Feed.h"
#include <map>
#include <thread>

// What a channel listens to.
struct SourceSpec
{
    enum Kind { None, Device, App, System };
    Kind kind = None;
    juce::String device;          // Device: Core Audio input device name
    int chA = 0, chB = 1;         // Device: channel pair (chB < 0 = mono)
    juce::String bundleId, appName;
    bool muteOriginal = true;     // App/System: silence the app's own playback while Patchboxxx captures it

    juce::String sourceKey() const
    {
        switch (kind)
        {
            case Device: return "dev:" + device;
            case App:    return "app:" + bundleId + (muteOriginal ? ":m" : "");
            case System: return juce::String ("sys") + (muteOriginal ? ":m" : "");
            default:     return {};
        }
    }
    juce::String label() const
    {
        switch (kind)
        {
            case Device: return device + "  " + (chB < 0 ? juce::String (chA + 1)
                                                         : juce::String (chA + 1) + "/" + juce::String (chB + 1));
            case App:    return appName;
            case System: return "System audio";
            default:     return "No input";
        }
    }
    void toXml (juce::XmlElement& e) const
    {
        e.setAttribute ("kind", (int) kind);
        e.setAttribute ("device", device);
        e.setAttribute ("chA", chA); e.setAttribute ("chB", chB);
        e.setAttribute ("bundleId", bundleId); e.setAttribute ("appName", appName);
        e.setAttribute ("muteOriginal", muteOriginal);
    }
    static SourceSpec fromXml (const juce::XmlElement& e)
    {
        SourceSpec s;
        s.kind = (Kind) e.getIntAttribute ("kind", None);
        s.device = e.getStringAttribute ("device");
        s.chA = e.getIntAttribute ("chA", 0); s.chB = e.getIntAttribute ("chB", 1);
        s.bundleId = e.getStringAttribute ("bundleId"); s.appName = e.getStringAttribute ("appName");
        s.muteOriginal = e.getBoolAttribute ("muteOriginal", true);
        return s;
    }
};

// A running capture (one per device / app). Several channels can subscribe to it.
class CaptureSource
{
public:
    virtual ~CaptureSource() = default;
    virtual bool start (juce::String& error) = 0;
    virtual void stop() = 0;

    void add (Feed* f, int a, int b)
    {
        f->setSourceRate (rate.load());
        const juce::SpinLock::ScopedLockType sl (lock);
        subs.push_back ({ f, a, b });
    }
    void remove (Feed* f)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        subs.erase (std::remove_if (subs.begin(), subs.end(), [f] (auto& s) { return s.feed == f; }), subs.end());
    }
    bool empty() { const juce::SpinLock::ScopedLockType sl (lock); return subs.empty(); }

    // called from capture threads
    void dispatch (const float* const* ch, int numCh, int n)
    {
        const juce::SpinLock::ScopedTryLockType sl (lock);
        if (! sl.isLocked()) return;
        for (auto& s : subs)
        {
            const float* l = (s.a >= 0 && s.a < numCh) ? ch[s.a] : nullptr;
            const float* r = s.b < 0 ? l : (s.b < numCh ? ch[s.b] : nullptr);
            if (l == nullptr) continue;
            s.feed->push (l, r != nullptr ? r : l, n);
        }
    }
    void setRate (double r)
    {
        rate.store (r);
        const juce::SpinLock::ScopedLockType sl (lock);
        for (auto& s : subs) s.feed->setSourceRate (r);
    }

private:
    struct Sub { Feed* feed; int a, b; };
    juce::SpinLock lock;
    std::vector<Sub> subs;
    std::atomic<double> rate { 48000.0 };
};

// Hardware / virtual input device, opened input-only through Core Audio.
class DeviceCapture : public CaptureSource, private juce::AudioIODeviceCallback
{
public:
    DeviceCapture (juce::AudioIODeviceType& t, juce::String n, double preferredRate)
        : type (t), name (std::move (n)), preferred (preferredRate) {}
    ~DeviceCapture() override { stop(); }

    bool start (juce::String& error) override
    {
        device.reset (type.createDevice ({}, name));
        if (device == nullptr) { error = "Can't open " + name; return false; }
        juce::BigInteger chans;
        chans.setRange (0, device->getInputChannelNames().size(), true);
        auto rates = device->getAvailableSampleRates();
        double sr = device->getCurrentSampleRate();
        if (sr <= 0) sr = rates.contains (preferred) ? preferred : (rates.isEmpty() ? 48000.0 : rates[0]);
        error = device->open (chans, {}, sr, device->getDefaultBufferSize());
        if (error.isNotEmpty()) { device.reset(); return false; }
        setRate (device->getCurrentSampleRate());
        device->start (this);
        return true;
    }
    void stop() override
    {
        if (device != nullptr) { device->stop(); device->close(); device.reset(); }
    }

private:
    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut,
                                           int n, const juce::AudioIODeviceCallbackContext&) override
    {
        for (int i = 0; i < numOut; ++i) if (out[i] != nullptr) juce::FloatVectorOperations::clear (out[i], n);
        dispatch (in, numIn, n);
    }
    void audioDeviceAboutToStart (juce::AudioIODevice* d) override { setRate (d->getCurrentSampleRate()); }
    void audioDeviceStopped() override {}

    juce::AudioIODeviceType& type;
    juce::String name;
    double preferred;
    std::unique_ptr<juce::AudioIODevice> device;
};

// Audio of one app (or of the whole system) through a Core Audio process tap (macOS 14.2+).
class TapCapture : public CaptureSource
{
public:
    TapCapture (juce::String bundleId, bool wholeSystem, bool muteOriginal);
    ~TapCapture() override;
    // starts in the background: macOS may hold the start until the user answers the
    // "System Audio Recording" prompt, and the app must stay usable meanwhile
    bool start (juce::String& error) override;
    void stop() override;
    std::function<void (juce::String)> onFailed;      // called on the message thread
    struct Impl;
private:
    std::unique_ptr<Impl> impl;
    std::thread starter;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
};

struct AudioApp { juce::String name, bundleId; bool playing = false; };
juce::Array<AudioApp> listAudioApps();     // ProcessTap.mm

// hardware output volume of a device (the macOS volume slider), ProcessTap.mm
struct DeviceVolume { bool available = false, canMute = false, muted = false; float level = 0.0f; };
DeviceVolume getDeviceVolume (const juce::String& deviceName);
bool setDeviceVolume (const juce::String& deviceName, float level);   // 0..1
bool setDeviceMuted (const juce::String& deviceName, bool muted);

// Owns all running captures and connects channel feeds to them.
class InputHub
{
public:
    InputHub() : type (juce::AudioIODeviceType::createAudioIODeviceType_CoreAudio()) { type->scanForDevices(); }
    ~InputHub() { hubAlive->store (false); sources.clear(); }

    juce::StringArray inputDevices()
    {
        type->scanForDevices();
        return type->getDeviceNames (true);
    }
    juce::StringArray channelNames (const juce::String& dev)
    {
        std::unique_ptr<juce::AudioIODevice> d (type->createDevice ({}, dev));
        return d != nullptr ? d->getInputChannelNames() : juce::StringArray();
    }
    void setPreferredRate (double r) { preferredRate = r; }
    std::function<void (Feed*, juce::String)> onAsyncError;   // e.g. app capture refused later

    bool attach (const SourceSpec& spec, Feed* feed, juce::String& error)
    {
        detach (feed);
        if (spec.kind == SourceSpec::None) return true;
        const auto key = spec.sourceKey();
        auto it = sources.find (key);
        if (it == sources.end())
        {
            std::unique_ptr<CaptureSource> src;
            if (spec.kind == SourceSpec::Device) src = std::make_unique<DeviceCapture> (*type, spec.device, preferredRate);
            else
            {
                auto tap = std::make_unique<TapCapture> (spec.bundleId, spec.kind == SourceSpec::System, spec.muteOriginal);
                tap->onFailed = [this, key, flag = hubAlive] (juce::String err)
                {
                    if (! flag->load() || ! onAsyncError) return;
                    for (auto& o : owners) if (o.second == key) onAsyncError (o.first, err);
                };
                src = std::move (tap);
            }
            if (! src->start (error)) return false;
            it = sources.emplace (key, std::move (src)).first;
        }
        const bool dev = spec.kind == SourceSpec::Device;
        it->second->add (feed, dev ? spec.chA : 0, dev ? spec.chB : 1);
        owners[feed] = key;
        return true;
    }
    void detach (Feed* feed)
    {
        auto o = owners.find (feed);
        if (o == owners.end()) return;
        auto it = sources.find (o->second);
        owners.erase (o);
        if (it == sources.end()) return;
        it->second->remove (feed);
        if (it->second->empty()) { it->second->stop(); sources.erase (it); }
    }

private:
    std::unique_ptr<juce::AudioIODeviceType> type;
    std::map<juce::String, std::unique_ptr<CaptureSource>> sources;
    std::map<Feed*, juce::String> owners;
    double preferredRate = 48000.0;
    std::shared_ptr<std::atomic<bool>> hubAlive = std::make_shared<std::atomic<bool>> (true);
};
