# Camera Tracking Format

**Version 1, draft.** Reference code is in [src/](src/). See [Open questions](#open-questions) for what may still change.

The same data has two forms: a 36-byte **CT packet** for UDP, and an [audio transport](#audio-transport) that carries it on two SDI audio channels.

A fixed-size binary packet carrying one camera's position, rotation, zoom and focus. It fills the same role as FreeD's D1 message, with these differences:

| | FreeD D1 | This format |
|---|---|---|
| Size | 29 bytes | 36 bytes |
| Values | 24-bit integers, scaled | 32-bit floats |
| Position | 1/64 mm steps | centimetres |
| Rotation | 1/32768 degree steps | degrees |
| Zoom and focus | usually raw encoder counts | field of view and focus distance, or raw counts marked by a flag |
| Camera ID | yes | no |
| User/spare field | 2 bytes | no |
| Checksum | yes | no |
| Version and sequence number | no | yes |

## CT packet layout

Every packet is exactly 36 bytes, with no padding. All floats are IEEE 754 binary32, **little-endian**.

| Offset | Field | Type | Unit / value |
|---|---|---|---|
| 0 | Magic | 2 bytes | ASCII `CT` (`43 54`), placeholder |
| 2 | Version and flags | uint8 | see below |
| 3 | Sequence | uint8 | +1 per packet, wraps from 255 to 0 |
| 4 | Pan | float32 | degrees |
| 8 | Tilt | float32 | degrees |
| 12 | Roll | float32 | degrees |
| 16 | X | float32 | cm |
| 20 | Y | float32 | cm |
| 24 | Z | float32 | cm |
| 28 | Zoom | float32 | horizontal field of view, degrees, or raw count |
| 32 | Focus | float32 | focus distance, cm, or raw count |

Version and flags byte:

| Bits | Meaning |
|---|---|
| 0-3 | Version, `1` |
| 4 | Lens raw: Zoom and Focus are uncalibrated encoder counts |
| 5 | Audio transport only: `0` left block, `1` right block. Must be 0 in a CT packet |
| 6-7 | Reserved, send as 0 |

## Conventions

**Axes.** Right-handed, seen from behind the camera at zero pan, tilt and roll:

- X is positive to the right.
- Y is positive forward, along the lens axis.
- Z is positive up.

**Rotation.** Zero pan, tilt and roll means the camera is level and looking along +Y.

- Pan is positive to the right.
- Tilt is positive up.
- Roll is positive clockwise, seen from behind the camera.
- Apply pan first, then tilt, then roll, each about the camera's own axes as already rotated.

**Position.** The lens entrance pupil, if known. Otherwise, a fixed point on the camera mount, which the sender must document.

**Special values.**

- `NaN` in any float field means that value is not available, for example zoom with no lens data.
- `+Inf` in Focus means focused at infinity.
- Infinity in any other field, or `-Inf` in Focus, is invalid.

## Sending

- Send one packet per tracking sample.
- Convert raw lens encoder values using a lens calibration if there is one. Otherwise send the counts unchanged and set the lens raw flag. Every 24-bit count is exact in a float32.
- Give each camera its own channel, such as a UDP port, because packets do not identify the camera.

## Receiving

1. Discard the packet unless it is 36 bytes, starts with the magic, and has a supported version.
2. Use gaps in Sequence to detect lost or out-of-order packets, allowing for the wrap at 255.
3. Check the lens raw flag before treating Zoom and Focus as degrees and centimetres.
4. Check each float for `NaN` or infinity before using it.

## UDP transport

Send one CT packet per datagram. The packet has no checksum of its own; UDP's checksum covers corruption, provided it is enabled.

## Audio transport

Two channels of 48 kHz PCM, by default SDI channels 7 (left) and 8 (right). Like LTC, the signal is self-clocking and does not depend on level or polarity. It must be recorded as PCM; lossy audio codecs are not supported.

**Modulation.** Biphase mark, 4 samples per bit (12 kbit/s per channel). The level flips at the start of every bit, and again after 2 samples for a `1`. The reference encoder uses a square wave at -12 dBFS. Between blocks, send `0` bits so the waveform never stops.

**Blocks.** Each channel carries one 24-byte block per video frame. Bytes are sent in order, least significant bit first.

| Offset | Field | Left block | Right block |
|---|---|---|---|
| 0 | Sync | `FC BF` | `FC BF` |
| 2 | Version and flags | bit 5 = 0 | bit 5 = 1 |
| 3 | Sequence | same in both | same in both |
| 4 | float32 | Pan | X |
| 8 | float32 | Tilt | Y |
| 12 | float32 | Roll | Z |
| 16 | float32 | Zoom | Focus |
| 20 | CRC-32 | of bytes 2-19 | of bytes 2-19 |

The sync bytes are the LTC sync word, `0011111111111101` as sent. The CRC is the common zlib/Ethernet CRC-32, stored little-endian.

**Timing.** Both blocks start at the first bit boundary in the video frame's audio. A block lasts 768 samples, so it fits within one frame at up to 60 fps (800 samples).

**Decoding.** Accept a block only if its sync, version and CRC are all correct. Combine a left and a right block only if their sequence numbers and their version and flags (ignoring bit 5) match. The tracking belongs to the video frame whose audio contains the end of the blocks. If there is no valid pair, there is no tracking for that frame.

### Signal limits

Keep the two channels as untouched PCM where possible. Where they must pass through audio processing, stay within these limits:

| Processing | Limit |
|---|---|
| Level at the decoder | Above -40 dBFS peak. The reference decoder ignores anything below about -48 dBFS |
| High cut (low pass) | No lower than 10 kHz. The data is carried at 6 and 12 kHz |
| Low cut (high pass) | No higher than 500 Hz |
| Other audio mixed in | Peaks at least 6 dB below the tracking signal |
| Pan, balance, mute | Both channels must stay above the level limit; each carries half the data |
| Lossy audio encoding | Not supported, and not tested |

Outside these limits, expect tracking to be missing rather than wrong: the CRC rejects damaged blocks.

The level limits were measured through an ATEM 2 M/E HD. The filter and mixing limits come from simulation.

## FreeD conversion

| FreeD D1 field | Conversion |
|---|---|
| Pan, tilt, roll | count / 32768 = degrees |
| X, Y, Z | count / 640 = cm |
| Zoom, focus | unsigned count, unchanged, with the lens raw flag set |
| Camera ID, spare | dropped; the receiver sets its own camera ID and sends spare as 0 |

Converting to float and back returns every 24-bit count exactly. Axes and signs are passed through without remapping, so FreeD from a system that uses other conventions keeps them.

FreeD has no agreed unit for zoom and focus, so calibrated lens values are sent to FreeD as 0. `NaN` is also sent as 0.

## Example packet

| Field | Value | Bytes |
|---|---|---|
| Magic | `CT` | `43 54` |
| Version and flags | 1, no flags | `01` |
| Sequence | 42 | `2A` |
| Pan | 45.5 | `00 00 36 42` |
| Tilt | -10.25 | `00 00 24 C1` |
| Roll | 0 | `00 00 00 00` |
| X | 150 | `00 00 16 43` |
| Y | -320.5 | `00 40 A0 C3` |
| Z | 175 | `00 00 2F 43` |
| Zoom | 60 | `00 00 70 42` |
| Focus | +Inf | `00 00 80 7F` |

Complete packet:

```
43 54 01 2A 00 00 36 42 00 00 24 C1 00 00 00 00 00 00 16 43
00 40 A0 C3 00 00 2F 43 00 00 70 42 00 00 80 7F
```

## Open questions

- **Lens calibration:** how raw counts will be turned into field of view and focus distance, and where in the chain.
- **Name and magic:** the format has no final name, so `CT` is a placeholder.
