# sdi-audio-tracking

A reference design for carrying camera tracking inside SDI audio, so it is recorded with the picture and can be recovered on playback. The tracking travels as an LTC-style signal on two audio channels.

```
tracker --FreeD/UDP--> tracking_embed --SDI--> recorder --SDI--> tracking_extract --FreeD/UDP--> renderer
camera --SDI--------->                                                            --SDI--------->
```

Tested at 1080p59.94 with an UltraStudio HD Mini and synthetic tracking, recorded to ProRes on a HyperDeck. Not yet tested with a real tracker.

## Where to look

| File | Contents |
|---|---|
| [SPEC.md](SPEC.md) | The packet and audio formats |
| [src/tracking_packet.h](src/tracking_packet.h) | CT packets (this project's own format) and FreeD D1 |
| [src/audio_codec.h](src/audio_codec.h) | The audio encoder and decoder. No dependencies; reuse it anywhere |
| [src/passthrough.cpp](src/passthrough.cpp) | SDI in to SDI out on a DeckLink, with access to the audio |
| [src/tracking_embed.cpp](src/tracking_embed.cpp), [src/tracking_extract.cpp](src/tracking_extract.cpp) | The two apps |

## Build

Needs Windows, Visual Studio 2022 with C++ and CMake, Blackmagic Desktop Video, and the DeckLink SDK from Blackmagic's developer site. Built with SDK 16.6; use a version no newer than the installed driver.

```
cmake -S . -B build -A x64 -DDECKLINK_SDK_DIR="C:/path/to/DeckLink SDK/Win/include"
cmake --build build --config Release
build\Release\codec_test.exe
```

Without the SDK, only `codec_test` is built.

## Use

The programs are in `build\Release`. Run either with `--help` for all options.

```
tracking_embed --port 40000
tracking_extract --freed 192.168.1.50:40000
```

With no tracker, `python tests/fake_tracker.py` sends FreeD with a slow pan to port 40000.

One full-duplex device handles both input and output. Otherwise, pick two with `--in` and `--out`.

## Good to know

- Record the tracking channels (7 and 8 by default) as PCM, and keep them out of speakers and transmission mixes. See [signal limits](SPEC.md#signal-limits).
- Tracking is only recovered at normal play speed.
- Each frame carries the newest tracking received when it arrives. Use `--delay` if the camera's picture is later than its tracking.
- `tracking_extract` sends FreeD when the SDI frame arrives, so it leads the SDI output by about `--preroll` frames. Use `--delay` to line them up. The remaining part-frame difference varies between starts.
- Resyncs are frames dropped or repeated because the input and output clocks differ. Lock the output's reference to the source to avoid them.
- Timecode passes through where the device allows it. Other ancillary data, such as captions, does not.
