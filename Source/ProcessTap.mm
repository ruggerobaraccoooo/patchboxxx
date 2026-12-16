// Core Audio process taps (macOS 14.2+): capture one app's audio (or all system audio)
// through a private aggregate device whose input is the tap.
#import <AppKit/AppKit.h>
#import <CoreAudio/CoreAudio.h>
#import <CoreAudio/AudioHardwareTapping.h>
#import <CoreAudio/CATapDescription.h>
#import <AudioToolbox/AudioToolbox.h>
#include <unistd.h>
#define DONT_SET_USING_JUCE_NAMESPACE 1
#include <JuceHeader.h>
#include "Capture.h"

namespace
{
    AudioObjectPropertyAddress addr (AudioObjectPropertySelector s)
    {
        return { s, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    }

    struct Proc { AudioObjectID obj; pid_t pid; juce::String bundle; bool running; };

    std::vector<Proc> audioProcesses()
    {
        std::vector<Proc> out;
        auto a = addr (kAudioHardwarePropertyProcessObjectList);
        UInt32 size = 0;
        if (AudioObjectGetPropertyDataSize (kAudioObjectSystemObject, &a, 0, nullptr, &size) != noErr) return out;
        std::vector<AudioObjectID> ids (size / sizeof (AudioObjectID));
        if (ids.empty() || AudioObjectGetPropertyData (kAudioObjectSystemObject, &a, 0, nullptr, &size, ids.data()) != noErr) return out;

        for (auto id : ids)
        {
            Proc p { id, 0, {}, false };
            auto pa = addr (kAudioProcessPropertyPID);
            UInt32 s = sizeof (pid_t);
            AudioObjectGetPropertyData (id, &pa, 0, nullptr, &s, &p.pid);

            auto ba = addr (kAudioProcessPropertyBundleID);
            CFStringRef cf = nullptr; s = sizeof (cf);
            if (AudioObjectGetPropertyData (id, &ba, 0, nullptr, &s, &cf) == noErr && cf != nullptr)
            {
                p.bundle = juce::String::fromCFString (cf);
                CFRelease (cf);
            }
            auto ra = addr (kAudioProcessPropertyIsRunningOutput);
            UInt32 running = 0; s = sizeof (running);
            AudioObjectGetPropertyData (id, &ra, 0, nullptr, &s, &running);
            p.running = running != 0;
            out.push_back (p);
        }
        return out;
    }

    // process objects that belong to an app (its own process + helpers such as browser renderers)
    std::vector<Proc> processesOf (const std::vector<Proc>& all, const juce::String& bundleId, pid_t pid)
    {
        std::vector<Proc> out;
        for (auto& p : all)
        {
            const bool mine = (pid != 0 && p.pid == pid)
                           || p.bundle == bundleId
                           || p.bundle.startsWith (bundleId + ".")
                           || (bundleId == "com.apple.Safari" && p.bundle.startsWith ("com.apple.WebKit"));
            if (mine) out.push_back (p);
        }
        return out;
    }

    AudioObjectID ownProcessObject()
    {
        auto a = addr (kAudioHardwarePropertyTranslatePIDToProcessObject);
        pid_t pid = getpid();
        AudioObjectID obj = kAudioObjectUnknown;
        UInt32 size = sizeof (obj);
        AudioObjectGetPropertyData (kAudioObjectSystemObject, &a, sizeof (pid), &pid, &size, &obj);
        return obj;
    }

    NSString* defaultOutputUID()
    {
        auto a = addr (kAudioHardwarePropertyDefaultSystemOutputDevice);
        AudioDeviceID dev = kAudioObjectUnknown;
        UInt32 size = sizeof (dev);
        if (AudioObjectGetPropertyData (kAudioObjectSystemObject, &a, 0, nullptr, &size, &dev) != noErr) return nil;
        auto ua = addr (kAudioDevicePropertyDeviceUID);
        CFStringRef uid = nullptr; size = sizeof (uid);
        if (AudioObjectGetPropertyData (dev, &ua, 0, nullptr, &size, &uid) != noErr || uid == nullptr) return nil;
        return (__bridge_transfer NSString*) uid;
    }
}

juce::Array<AudioApp> listAudioApps()
{
    juce::Array<AudioApp> apps;
    const auto procs = audioProcesses();
    NSString* me = [[NSBundle mainBundle] bundleIdentifier];

    for (NSRunningApplication* app in [[NSWorkspace sharedWorkspace] runningApplications])
    {
        if (app.activationPolicy != NSApplicationActivationPolicyRegular || app.bundleIdentifier == nil) continue;
        if (me != nil && [app.bundleIdentifier isEqualToString: me]) continue;
        const auto bundle = juce::String::fromUTF8 (app.bundleIdentifier.UTF8String);
        const auto mine = processesOf (procs, bundle, app.processIdentifier);
        if (mine.empty()) continue;
        AudioApp a;
        a.bundleId = bundle;
        a.name = app.localizedName != nil ? juce::String::fromUTF8 (app.localizedName.UTF8String) : bundle;
        for (auto& p : mine) a.playing = a.playing || p.running;
        apps.add (a);
    }
    std::sort (apps.begin(), apps.end(), [] (const AudioApp& x, const AudioApp& y)
    {
        if (x.playing != y.playing) return x.playing;
        return x.name.compareIgnoreCase (y.name) < 0;
    });
    return apps;
}

struct TapCapture::Impl
{
    TapCapture& owner;
    juce::String bundleId;
    bool system, muteOriginal;
    AudioObjectID tap = kAudioObjectUnknown, aggregate = kAudioObjectUnknown;
    AudioDeviceIOProcID proc = nullptr;
    AudioStreamBasicDescription fmt {};
    std::vector<float> L, R;

    Impl (TapCapture& o, juce::String b, bool s, bool m) : owner (o), bundleId (std::move (b)), system (s), muteOriginal (m)
    {
        L.resize (16384); R.resize (16384);
    }

    bool start (juce::String& error)
    {
        CATapDescription* desc = nil;
        if (system)
        {
            auto me = ownProcessObject();      // never capture ourselves (feedback)
            NSArray* exclude = me != kAudioObjectUnknown ? @[ @(me) ] : @[];
            desc = [[CATapDescription alloc] initStereoGlobalTapButExcludeProcesses: exclude];
        }
        else
        {
            pid_t pid = 0;
            NSArray* running = [NSRunningApplication runningApplicationsWithBundleIdentifier:
                                   [NSString stringWithUTF8String: bundleId.toRawUTF8()]];
            if (running.count > 0) pid = ((NSRunningApplication*) running.firstObject).processIdentifier;
            auto procs = processesOf (audioProcesses(), bundleId, pid);
            if (procs.empty()) { error = "The app isn't running or hasn't used audio yet."; return false; }
            NSMutableArray* objs = [NSMutableArray array];
            for (auto& p : procs) [objs addObject: @(p.obj)];
            desc = [[CATapDescription alloc] initStereoMixdownOfProcesses: objs];
        }
        NSUUID* tapUUID = [NSUUID UUID];
        desc.UUID = tapUUID;
        desc.name = @"Patchboxxx tap";
        desc.privateTap = YES;
        // muted: the app is heard only through Patchboxxx (otherwise it also keeps playing on the system output)
        desc.muteBehavior = muteOriginal ? CATapMutedWhenTapped : CATapUnmuted;

        OSStatus st = AudioHardwareCreateProcessTap (desc, &tap);
        if (st != noErr || tap == kAudioObjectUnknown)
        {
            error = "Couldn't capture app audio (error " + juce::String ((int) st)
                  + "). Allow Patchboxxx in System Settings > Privacy & Security > Screen & System Audio Recording.";
            tap = kAudioObjectUnknown;
            return false;
        }

        auto fa = addr (kAudioTapPropertyFormat);
        UInt32 size = sizeof (fmt);
        AudioObjectGetPropertyData (tap, &fa, 0, nullptr, &size, &fmt);

        NSString* outUID = defaultOutputUID();
        NSMutableDictionary* agg = [@{
            @kAudioAggregateDeviceNameKey: @"Patchboxxx tap",
            @kAudioAggregateDeviceUIDKey: [[NSUUID UUID] UUIDString],
            @kAudioAggregateDeviceIsPrivateKey: @YES,
            @kAudioAggregateDeviceIsStackedKey: @NO,
            @kAudioAggregateDeviceTapAutoStartKey: @YES,
            @kAudioAggregateDeviceTapListKey: @[ @{ @kAudioSubTapDriftCompensationKey: @YES,
                                                    @kAudioSubTapUIDKey: tapUUID.UUIDString } ]
        } mutableCopy];
        if (outUID != nil)      // clock the aggregate from the system output device
        {
            agg[@kAudioAggregateDeviceMainSubDeviceKey] = outUID;
            agg[@kAudioAggregateDeviceSubDeviceListKey] = @[ @{ @kAudioSubDeviceUIDKey: outUID } ];
        }
        st = AudioHardwareCreateAggregateDevice ((__bridge CFDictionaryRef) agg, &aggregate);
        if (st != noErr) { error = "Couldn't create the capture device (" + juce::String ((int) st) + ")"; stop(); return false; }

        Float64 sr = fmt.mSampleRate;
        auto ra = addr (kAudioDevicePropertyNominalSampleRate);
        size = sizeof (sr);
        AudioObjectGetPropertyData (aggregate, &ra, 0, nullptr, &size, &sr);
        owner.setRate (sr > 0 ? sr : 48000.0);

        Impl* self = this;
        st = AudioDeviceCreateIOProcIDWithBlock (&proc, aggregate, nil,
            ^(const AudioTimeStamp*, const AudioBufferList* in, const AudioTimeStamp*, AudioBufferList*, const AudioTimeStamp*)
            { self->handle (in); });
        if (st == noErr) st = AudioDeviceStart (aggregate, proc);
        if (st != noErr) { error = "Couldn't start app capture (" + juce::String ((int) st) + ")"; stop(); return false; }
        return true;
    }

    void handle (const AudioBufferList* in)
    {
        if (in == nullptr || in->mNumberBuffers == 0) return;
        const bool nonInterleaved = (fmt.mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;
        const float* chans[2] = { nullptr, nullptr };
        int frames = 0;

        if (nonInterleaved && in->mNumberBuffers >= 2)
        {   // tap streams come after any sub-device streams
            auto& bl = in->mBuffers[in->mNumberBuffers - 2];
            auto& br = in->mBuffers[in->mNumberBuffers - 1];
            frames = (int) (bl.mDataByteSize / sizeof (float));
            chans[0] = (const float*) bl.mData; chans[1] = (const float*) br.mData;
            owner.dispatch (chans, 2, frames);
            return;
        }
        auto& b = in->mBuffers[in->mNumberBuffers - 1];
        const int nch = juce::jmax (1, (int) b.mNumberChannels);
        frames = (int) (b.mDataByteSize / (sizeof (float) * (size_t) nch));
        auto* src = (const float*) b.mData;
        if (src == nullptr) return;
        for (int done = 0; done < frames; )
        {
            const int n = juce::jmin ((int) L.size(), frames - done);
            for (int i = 0; i < n; ++i)
            {
                const float* f = src + (size_t) (done + i) * (size_t) nch;
                L[(size_t) i] = f[0];
                R[(size_t) i] = nch > 1 ? f[1] : f[0];
            }
            chans[0] = L.data(); chans[1] = R.data();
            owner.dispatch (chans, 2, n);
            done += n;
        }
    }

    void stop()
    {
        if (aggregate != kAudioObjectUnknown)
        {
            if (proc != nullptr) { AudioDeviceStop (aggregate, proc); AudioDeviceDestroyIOProcID (aggregate, proc); proc = nullptr; }
            AudioHardwareDestroyAggregateDevice (aggregate);
            aggregate = kAudioObjectUnknown;
        }
        if (tap != kAudioObjectUnknown) { AudioHardwareDestroyProcessTap (tap); tap = kAudioObjectUnknown; }
    }
};

TapCapture::TapCapture (juce::String bundleId, bool wholeSystem, bool muteOriginal)
    : impl (std::make_unique<Impl> (*this, std::move (bundleId), wholeSystem, muteOriginal)) {}
TapCapture::~TapCapture() { alive->store (false); stop(); }

bool TapCapture::start (juce::String&)
{
    auto flag = alive;
    starter = std::thread ([this, flag]
    {
        juce::String err;
        if (impl->start (err)) return;
        juce::MessageManager::callAsync ([this, flag, err] { if (flag->load() && onFailed) onFailed (err); });
    });
    return true;
}

void TapCapture::stop()
{
    if (starter.joinable()) starter.join();
    impl->stop();
}

void forceDarkAppearance()
{
    [NSApp setAppearance: [NSAppearance appearanceNamed: NSAppearanceNameDarkAqua]];
}

// Use the bundled icon for the Dock even when macOS still has an older one cached
void applyDockIcon()
{
    if (NSString* path = [[NSBundle mainBundle] pathForResource: @"Icon" ofType: @"icns"])
        if (NSImage* img = [[NSImage alloc] initWithContentsOfFile: path])
            [NSApp setApplicationIconImage: img];
}

//==============================================================================
// Hardware output volume: the same control as the macOS volume slider (works for Bluetooth too)
static AudioObjectID outputDeviceNamed (const juce::String& name)
{
    if (name.isEmpty()) return kAudioObjectUnknown;
    AudioObjectPropertyAddress a { kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize (kAudioObjectSystemObject, &a, 0, nullptr, &size) != noErr) return kAudioObjectUnknown;
    std::vector<AudioObjectID> ids (size / sizeof (AudioObjectID));
    if (AudioObjectGetPropertyData (kAudioObjectSystemObject, &a, 0, nullptr, &size, ids.data()) != noErr) return kAudioObjectUnknown;
    for (auto id : ids)
    {
        AudioObjectPropertyAddress na { kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
        CFStringRef cf = nullptr; UInt32 sz = sizeof (cf);
        if (AudioObjectGetPropertyData (id, &na, 0, nullptr, &sz, &cf) != noErr || cf == nullptr) continue;
        const auto n = juce::String::fromCFString (cf);
        CFRelease (cf);
        if (n != name) continue;
        AudioObjectPropertyAddress sa { kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain };
        UInt32 ss = 0;
        if (AudioObjectGetPropertyDataSize (id, &sa, 0, nullptr, &ss) == noErr && ss > 0) return id;
    }
    return kAudioObjectUnknown;
}

static const AudioObjectPropertyAddress volAddr  { kAudioHardwareServiceDeviceProperty_VirtualMainVolume, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain };
static const AudioObjectPropertyAddress muteAddr { kAudioDevicePropertyMute, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain };

DeviceVolume getDeviceVolume (const juce::String& deviceName)
{
    DeviceVolume v;
    const auto id = outputDeviceNamed (deviceName);
    if (id == kAudioObjectUnknown) return v;
    Boolean settable = false;
    if (AudioHardwareServiceHasProperty (id, &volAddr)
        && AudioHardwareServiceIsPropertySettable (id, &volAddr, &settable) == noErr && settable)
    {
        Float32 f = 0; UInt32 sz = sizeof (f);
        if (AudioHardwareServiceGetPropertyData (id, &volAddr, 0, nullptr, &sz, &f) == noErr) { v.available = true; v.level = f; }
    }
    Boolean ms = false;
    if (AudioObjectHasProperty (id, &muteAddr) && AudioObjectIsPropertySettable (id, &muteAddr, &ms) == noErr && ms)
    {
        UInt32 m = 0, sz = sizeof (m);
        if (AudioObjectGetPropertyData (id, &muteAddr, 0, nullptr, &sz, &m) == noErr) { v.canMute = true; v.muted = m != 0; }
    }
    return v;
}

bool setDeviceVolume (const juce::String& deviceName, float level)
{
    const auto id = outputDeviceNamed (deviceName);
    if (id == kAudioObjectUnknown) return false;
    Float32 f = juce::jlimit (0.0f, 1.0f, level);
    return AudioHardwareServiceSetPropertyData (id, &volAddr, 0, nullptr, sizeof (f), &f) == noErr;
}

bool setDeviceMuted (const juce::String& deviceName, bool muted)
{
    const auto id = outputDeviceNamed (deviceName);
    if (id == kAudioObjectUnknown) return false;
    UInt32 m = muted ? 1 : 0;
    return AudioObjectSetPropertyData (id, &muteAddr, 0, nullptr, sizeof (m), &m) == noErr;
}
