# plugin-libsamplerate

An official Amplitude Audio plugin, offering a [Resampler](https://docs.amplitudeaudiosdk.com/nightly/api/dsp/Resampler) implementation using the best quality converter of [libsamplerate](http://libsndfile.github.io/libsamplerate/).

Requires the [Amplitude Audio SDK](https://github.com/AmplitudeAudio/sdk) 1.0.0 or later.

## Install

Projects built with [xmake](https://xmake.io) can add the plugin as a package:

```lua
add_repositories("amplitude-audio https://github.com/AmplitudeAudio/repo-xmake.git")
add_requires("amplitudeaudiosdk", "amplitude-plugin-libsamplerate", { configs = { shared = true } })

target("game")
  add_packages("amplitudeaudiosdk", "amplitude-plugin-libsamplerate")
```

Remove `shared = true` to link the SDK and the plugin statically.

For other projects, build the plugin as shown below, or download it from the [releases](https://github.com/AmplitudeAudio/plugin-libsamplerate/releases).

## Build

You need xmake 3.0.4 or later and a C++20 compiler. The SDK and the other dependencies are downloaded and built by xmake.

```bash
xmake f -m release        # or: -m debug
xmake build
xmake test
xmake install -o /path/to/sdk
```

The last command installs the library in `lib/<arch>-<platform>/shared`, the same folder as the libraries of the SDK. Add `--static_plugin=y` to the first command to build a static library instead, installed in `lib/<arch>-<platform>/static`. Plugins are always static on iOS and Android.

## Use

Load the plugin after the memory manager is initialized, and before the engine is:

```cpp
// Release builds
Engine::LoadPlugin(AM_OS_STRING("AmplitudeLibsamplerateResampler"));

// Debug builds
Engine::LoadPlugin(AM_OS_STRING("AmplitudeLibsamplerateResampler_d"));
```

If the library is not next to your game, call `Engine::AddPluginSearchPath()` first.

When the plugin is linked statically, reference it once in a source file of your game, then register it:

```cpp
// At global scope
AM_STATIC_LINK_PLUGIN(LibsamplerateResampler)

// Before the initialization of the engine
Engine::RegisterStaticPlugins();
```

The resampler is registered under the name `libsamplerate`. Select it in the engine configuration file:

```json
"mixer": {
  "resampler": "libsamplerate"
}
```

Each playing sound uses about 450 KB of memory per channel for this resampler, and it costs more CPU than the ones of the engine. The built-in `sinc_best` resampler is a lighter choice for most games.

A voice reads at most 9 frames of its file for each output frame. Faster sounds play at this limit: for a file at the output rate, it is 9 times the normal speed. The same limit applies when you change the rates of an `AudioConverter`: configure it again to go further.

## License

Licensed under the [Apache License 2.0](https://github.com/AmplitudeAudio/plugin-libsamplerate/blob/main/LICENSE).
