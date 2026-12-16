<p align="center"><img src="docs/icon.png" width="128" alt="Patchboxxx icon"></p>

# Patchboxxx

A small native live mixer and patchbay for macOS. Pull audio from devices **or from individual apps**, run it through AU / VST3 plug-ins, and send it to any number of outputs on any device, with a mixer and a node patch view on the same engine.

![Mixer view](docs/mixer.png)

![Patch view](docs/patch.png)

## Features

- **Inputs from devices or apps**: each channel takes an audio interface input or a single app's audio, captured with Core Audio process taps (no virtual driver needed). Five inputs to start with; add more.
- **Plug-in inserts**: AU and VST3 effects on every input and output strip, reorderable, with their own editors.
- **Multiple outputs on any device**: route each input to one or more outputs (speakers, headphones, a Loopback/stream device...). Outputs on other devices are resampled and kept in sync with the main clock.
- **Device volume**: each output has the device's own hardware volume and mute (the same as the macOS volume slider, Bluetooth included).
- **Mixer and Patch views**: a classic channel-strip mixer (fader, pan, mute, solo, meters) and a node graph where you drag cables. Both edit the same routing; press Tab to switch. The patch view zooms with pinch, Cmd-scroll or Cmd +/−/0.
- **Sessions**: autosaved, plus Save / Open of `.patchboxxx` files.

## Install

Requires an Apple silicon Mac with macOS 14.2 or later.

1. Download `Patchboxxx-<version>-macOS.zip` from [Releases](https://github.com/ruggerobaraccoooo/patchboxxx/releases) and unzip it.
2. Double-click **Install.command** (if macOS refuses, right-click it → Open). It copies the app to `/Applications` and removes the download flag.
3. On first launch allow **Microphone** (device inputs) and **System Audio Recording** (app capture).

Patchboxxx is not notarised by Apple, which is why the install script clears the quarantine flag.

## Build from source

Needs CMake 3.22+, the Xcode Command Line Tools and [JUCE 8.0.4](https://github.com/juce-framework/JUCE/releases/tag/8.0.4).

```bash
git clone --branch 8.0.4 --depth 1 https://github.com/juce-framework/JUCE.git ~/JUCE
cmake -B build -DCMAKE_BUILD_TYPE=Release -DJUCE_DIR=$HOME/JUCE
cmake --build build -j8
```

The app lands in `build/Patchboxxx_artefacts/Release/Patchboxxx.app`. It is signed with the identity in `PBX_SIGN_IDENTITY` (default `Patchboxxx Local Signing`) if your keychain has it, otherwise ad-hoc. A stable identity keeps macOS's audio permissions across rebuilds.

- `scripts/package.sh` builds and packs `dist/Patchboxxx-<version>-macOS.zip`.
- `scripts/install-local.sh` builds and installs into `/Applications`.
- `Patchboxxx --selftest` runs the engine checks and quits.
- CI (`.github/workflows/build.yml`) runs only on demand: Actions tab → build → Run workflow.

## Licence

[AGPL-3.0](LICENSE). Built with [JUCE](https://juce.com).
