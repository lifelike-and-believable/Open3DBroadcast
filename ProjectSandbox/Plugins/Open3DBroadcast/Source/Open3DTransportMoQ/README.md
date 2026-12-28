# Open3DTransportMoQ

The **MoQ** transport sends Open3D frames, audio and control through a MoQ (Media over QUIC)
relay, using the `moq-ffi` library. The relay must speak draft-ietf-moq-transport-18, as
Cloudflare's hosted relay (`https://draft-18.cloudflare.mediaoverquic.com`) does. The module
registers MoQ only when `moq_ffi.dll` is the IETF Draft 18 build (`moq_version()` reports
`(IETF Draft 18)`).

To use it in the editor, pick **MoQ** in the transport list of the Open3D sender component or of
the **Open3DStream Receiver** LiveLink source and fill in the options below. The plugin's
`USER_GUIDE.md` describes the sender component and the LiveLink source.

- Separate tracks for mocap, audio and control (see [Track naming](#track-naming)).
- Audio as PCM16 or Opus, with the codec read from each audio frame.
- Reconnects with capped exponential backoff (see [Error Handling](#error-handling)).

## Configuration Options

Options without a **Shown as** entry are not in the settings panel. Set them with
**Set Transport Option** on the sender component, or in the options map of
**Create Open3DStream LiveLink Source**. Each key has the alternate names in the second column;
the first one set wins.

| Key | Also read as | Side | Shown as | Default | Notes |
|---|---|---|---|---|---|
| `relay_url` | `moq.relay` | both | **Relay URL** | none | Required, for example `https://draft-18.cloudflare.mediaoverquic.com`. Saved with the level or preset, and logged with its path replaced by `<redacted>`. |
| `relay_token` | | both | **Relay Token** | none | Secret (ADR 0004): the relay connection token, appended to `relay_url` as its path when connecting. The plugin does not write it to its logs, UI or saved settings (moq-ffi's own output is not covered). Environment variable `O3DB_MOQ_RELAY_TOKEN`. With a token, `relay_url` must have no path, query or fragment. |
| `track_namespace` | `moq.namespace` | both | **Track Namespace (optional)** | `mocap/<session>` | A namespace that starts with `mocap/` or `audio/` gets the matching prefix for each track. Any other namespace is used as it is for mocap; audio, control and video get `audio/`, `control/` and `video/` in front of it. |
| `track_name` | `moq.track` | both | **Track Name (optional)** | the stream id's last part; `primary` when there is none | The sender has no stream id, so with no options both ends use `mocap/default` and `primary`. |
| `moq.session` | | both | | the stream id's first part; `default` when there is none | Used only when no namespace is set. |
| `delivery_mode` | `moq.delivery` | sender | **Delivery Mode** | `stream` | `stream` is retransmitted and keeps order only within a 20 ms group (see [Ordering](#ordering)); `datagram` drops late frames and refuses a frame over 1127 bytes (one error is logged; each counts as a send error). |
| `queue_bytes` | `moq.queue_bytes`, `moq.qbytes` | sender | **Queue Capacity (MiB)** | 8 MiB | Stored in bytes. Clamped to 256 KiB to 256 MiB. |
| `connect_timeout` | `moq.connect_timeout` | both | | 15 | Seconds before an unfinished connect attempt is abandoned and retried on a new client. Clamped to 1 to 120. |

The receiver has no delivery or queue options: the publisher picks the delivery.

## Track naming

Each track is `<type>/<session>/<track>`:

```
mocap/session1/character1     frames
audio/session1/character1     audio
control/session1/character1   control events and values
video/session1/character1     video access units
```

The video track carries one object per access unit, a video payload with no envelope
(`docs/adr/0016-video-over-moq.md` and `docs/wire-format.md` section 2 in the Open3DBroadcast
repository). The sender announces it on every connect, as control, always with stream delivery
whatever `delivery_mode` says: an access unit is larger than a datagram. The receiver subscribes
to it only while an encoded video sink is set. A custom namespace gets `video/` in place of
`mocap/`, or in front of it, as control does.

## Using the transport from C++

Code that drives the transport directly, without the sender component or the LiveLink source,
creates it from the transport registry and passes the options in `AdvancedParams`.
`Config.Uri` is used as the relay URL when `relay_url` is not set. A relay token goes in
`Config.Secrets` under `relay_token`, never in `AdvancedParams` or the URL.

```cpp
FO3DTransportConfig Config;
Config.Uri = TEXT("https://relay.example.com:443");
Config.StreamId = TEXT("session1/character1");
Config.AdvancedParams.Add(TEXT("delivery_mode"), TEXT("stream"));  // or "datagram"
Config.AdvancedParams.Add(TEXT("queue_bytes"), TEXT("8388608"));   // 8 MiB

TSharedPtr<IOpen3DSender, ESPMode::ThreadSafe> Sender = FO3DTransportRegistry::Get().CreateSender(TEXT("MoQ"));
Sender->Initialize(Config);
Sender->Start();

// Audio
TSharedPtr<IO3DSenderAudioSink, ESPMode::ThreadSafe> AudioSink = Sender->CreateAudioSink(AudioConfig);
AudioSink->SubmitPcm(...);
```

```cpp
TSharedPtr<IOpen3DReceiver, ESPMode::ThreadSafe> Receiver = FO3DTransportRegistry::Get().CreateReceiver(TEXT("MoQ"));
Receiver->SetConsumer(FrameConsumer);
Receiver->Initialize(Config);
Receiver->SetAudioSink(ReceiverAudioSink, AudioConfig);  // an IO3DReceiverAudioSink
Receiver->Start();

// Every game-thread tick
Receiver->Poll();
```

Video arrives encoded: the transport neither encodes nor decodes it (Open3DVideo does, ADR 0016).
The sender's sink numbers each access unit within its stream label and queues it; the receiver
parses each payload in `Poll()` and hands the access unit to its sink on the game thread.

```cpp
// Sender: any thread except the game thread, one thread per stream label
TSharedPtr<IO3DSenderEncodedVideoSink, ESPMode::ThreadSafe> VideoSink = Sender->CreateEncodedVideoSink();
FO3DVideoAccessUnit AccessUnit;  // from an encoder: codec, keyframe flag, size, capture time, Data
AccessUnit.StreamLabel = TEXT("camera");
if (VideoSink->SubmitAccessUnit(MoveTemp(AccessUnit)) == EO3DSendResult::DroppedBackpressure)
{
    Encoder->RequestKeyframe();  // the stream waits for a keyframe until one is accepted
}

// Receiver: before Start(), as the other sinks
Receiver->SetEncodedVideoSink(ReceiverVideoSink);  // an IO3DReceiverEncodedVideoSink
```

## Architecture

```
┌─────────────────────────────────────────────────────────────┐
│                    MoQ Transport Layer                       │
├─────────────────────────────────────────────────────────────┤
│  ┌──────────────────┐              ┌──────────────────┐     │
│  │   MoQSender      │              │   MoQReceiver    │     │
│  │  ┌────────────┐  │              │  ┌────────────┐  │     │
│  │  │ Mocap Pub  │  │─────────────▶│  │ Mocap Sub  │  │     │
│  │  └────────────┘  │              │  └────────────┘  │     │
│  │  ┌────────────┐  │              │  ┌────────────┐  │     │
│  │  │ Audio Pub  │  │─────────────▶│  │ Audio Sub  │  │     │
│  │  └────────────┘  │              │  └────────────┘  │     │
│  │  ┌────────────┐  │              │  ┌────────────┐  │     │
│  │  │Control Pub │  │─────────────▶│  │Control Sub │  │     │
│  │  └────────────┘  │              │  └────────────┘  │     │
│  │  ┌────────────┐  │              │  ┌────────────┐  │     │
│  │  │ Video Pub  │  │─────────────▶│  │ Video Sub  │  │     │
│  │  └────────────┘  │              │  └────────────┘  │     │
│  └──────────────────┘              └──────────────────┘     │
│           │                                 │               │
│           ▼                                 ▼               │
│  ┌──────────────────────────────────────────────────────┐   │
│  │               MoQSessionWrapper                       │   │
│  │         (Thread-safe connection management)           │   │
│  └──────────────────────────────────────────────────────┘   │
│                            │                                 │
│                            ▼                                 │
│  ┌──────────────────────────────────────────────────────┐   │
│  │                    moq-ffi (Rust)                     │   │
│  │            WebTransport / QUIC Transport              │   │
│  └──────────────────────────────────────────────────────┘   │
└─────────────────────────────────────────────────────────────┘
```

## Threading Model

- **Game Thread**: Initialize(), Start(), Stop(), Tick(), Poll()
- **Audio Thread**: SubmitPcm() (via audio sink)
- **Worker Thread**: Actual network publishing (sender). Frames, audio, control and video share one bounded send queue (`FO3DSendQueue`): a full frame budget (`queue_bytes`) refuses the newest frame, audio (1 MiB), control (1,024 envelopes) and video (16 MiB) have budgets of their own, and items whose track is not ready are dropped by the worker so a reconnect never replays a stale backlog. A refused access unit, or one the worker could not send, makes its stream wait for the next keyframe (`FO3DQueuedSenderVideoSink`)
- **Video producer thread**: `SubmitAccessUnit()` (via the encoded video sink)
- **Receive path**: data callbacks are queued for `Poll()`, which hands them to the shared receive demux (consumer, audio sink, control sink), and video payloads to the encoded video sink after `O3DVideo::DeserializeVideoPayload`; a malformed one is a receive error, counted by reason. The receiver holds its consumer and sinks until `Stop()`
- **Connect**: `moq_connect` blocks, so it runs on a background task, never on the game thread
- **moq-ffi Callbacks**: Connection and data callbacks are queued and delivered on the game thread by a core ticker (`FMoQAsyncDispatcher`). The module stops the dispatcher before it unloads moq-ffi; callbacks that arrive later are dropped.

## Audio Support

Audio follows the same pattern as NNG transport:
1. PCM audio captured via `IO3DSenderAudioSink::SubmitPcm()`
2. Encoded to PCM16 or Opus using `O3DAudio::FFrameEncoder`
3. Published to dedicated audio track
4. Received and decoded using `O3DAudio::FFrameDecoder`, with the codec read from each frame's header (the receiver's own codec setting is not used for decoding)
5. Delivered via `IO3DReceiverAudioSink::SubmitPcm16()`

## Error Handling

The transport implements automatic reconnection with capped exponential backoff:
- Initial delay: 0.5 seconds
- Maximum delay: 10 seconds
- Backoff factor: 2x per failure
- Jitter: each delay is shortened by up to 25%, derived from a per-instance seed so that many instances do not retry in step

Every connect attempt uses a new moq-ffi client and ends in `CONNECTED` or `FAILED`, including error paths where moq-ffi returns an error without calling back. An attempt that has not finished after `connect_timeout` seconds is abandoned: its late callbacks are ignored and its client is closed when the blocking call returns. After a reconnect, namespaces are announced again, once per connection.

A session that ends on its own after `CONNECTED` (the relay closed it, the network was lost, the relay refused the relay token a moment after connecting) is reported by moq-ffi from a library thread as `FAILED` or `DISCONNECTED`. Each attempt reports exactly one such end. The reason moq-ffi gives (`Session ended: ...`) is read on that thread, redacted, logged and put in the Reconnecting state's reason. The sender then drops its publishers and the receiver its subscribers, and both reconnect with the backoff above. A session that ends less than 10 seconds after it connected counts as a failed attempt, so a refused token does not cause a reconnect every half second; the reported reason then names the Relay Token as the usual cause.

`moq_announce_namespace` does not wait for the relay. If the relay refuses a namespace (a subscribe-only relay token), the sender sees it when it creates the publisher or when it publishes. It then drops that publisher, announces the namespace again and creates a new publisher, per track and with the same backoff, without touching the session, and logs `MoQ relay refused publishing to <namespace>: ...` (rate-limited).

When the uplink is slower than what is sent, moq-ffi builds after v0.2.3 refuse a payload while an earlier one of the same track has waited more than 500 ms (`MOQ_ERROR_BACKLOGGED`). The track and the session stay as they are: the sender drops mocap and audio, drops video to the next keyframe, holds control and tries it again, and logs `The connection to the MoQ relay is too slow for what is sent; ...` (rate-limited). moq-ffi v0.2.3 itself never refuses: it queues, so everything on the session arrives later and later. Keep the video bitrate below the uplink.

`moq_subscribe` returns before the relay answers, and moq-ffi renews the subscription until the track is published. The receiver retries, with the same backoff, only a subscribe that moq-ffi rejected outright.

Options moq-ffi always rejects never reach it. Empty namespace fields are removed (`/mocap//stage/` becomes `mocap/stage`). More than 32 namespace fields, a relay token that is not one plain URL path segment, and a relay URL path with an empty segment, a `%` or more than 1024 bytes are `InvalidConfig` from `Initialize`.

Connection state changes are broadcast via delegates on the game thread.

## Ordering

The transport is rated `Unreliable` in both delivery modes (`MoQHelpers::GetCapabilities`; ADR 0005). With moq-ffi v0.2.1 and later, stream mode writes the payloads a track publishes within 20 ms as the objects of one MoQ group, sent on one QUIC stream: they arrive in publish order. Groups are separate streams, and QUIC does not order streams against each other, so two payloads published either side of a group's end can still arrive swapped (with v0.2.0, one stream per payload, two objects 20 ms apart were seen swapped through Cloudflare's relay on 2026-12-01). A stream reset loses the rest of its group; falling 1,024 groups (about 20 s) behind ends the reader and the library subscribes again. A burst published back to back is one group and arrives whole, also as the first data of a subscription (v0.2.0 cut it to its newest 8 payloads at the relay), so control cues sent in a reconnect burst now arrive; moq-ffi's live test of three tracks with 20 payloads each passes against Cloudflare. Mocap, audio and control are separate tracks: nothing orders one against another. A subscriber drops a payload over 16 MiB with a warning; nothing the plugin sends comes near that. What copes with what is left:
- **Mocap:** frames carry `tx_seq`, and `O3DS::ReorderGate` (`src/o3ds/reorder_gate.h`) reorders within 16 frames or 50 ms and drops stale frames; an update whose base full frame was not applied is dropped until the next full sync (`FullSyncIntervalSeconds`, 1 s by default).
- **Audio:** the receiver's jitter buffer is a FIFO (`FO3DAudioJitterBuffer`); a swap across a group's end is a short click.
- **Control:** values and clears are version-checked (`FO3DControlBus`); events fire in arrival order (`O3DS::Control::ControlAligner` keeps arrival order within a source).

Library facts that matter here (moq-ffi v0.2.3, `moq_ffi.h`): `moq_connect` on a client that is connected or connecting is refused, so the session wrapper creates a fresh client for every attempt; `moq_disconnect` cancels a connect in progress ("Connect cancelled by moq_disconnect"), which the wrapper sees only for an attempt it has already abandoned and logs as such; `moq_publish_data` on a publisher whose session ended returns `MOQ_ERROR_NOT_CONNECTED`, which the sender leaves to the session's end instead of treating it as a refused namespace; a second `moq_subscribe` for the same track on one client returns NULL, which the receiver never does (it subscribes to a track only while it holds no subscriber for it, and every reconnect starts on a new client); and an invalid URL is rejected without any callback, for which the wrapper reports FAILED itself.

## Testing Seam

All moq-ffi calls go through `FMoQFfiApi` (`Public/MoQFfiApi.h`), a per-instance function table (ADR 0006, option F2). Production code uses `FMoQFfiApi::GetProduction()`. `FMoQSessionWrapper`, `FO3DMoQSender` and `FO3DMoQReceiver` each have a constructor that takes a table, and the sender and receiver also take a clock and a jitter seed, so tests run without a relay or sleeps. Tests live in the `Open3DBroadcastTests` module and reach the transport only through `Public/Testing/MoQTesting.h` (`CreateSenderForTest`, `CreateReceiverForTest`, the `FMoQTestSession` façade); the fake table is `Open3DBroadcastTests/Private/Transport/MoQ/MoQFakeFfi.h`.

## See Also

- Developer planning and review notes: `docs/dev/Open3DTransportMoQ/` in the Open3DBroadcast repository (historical; not part of the plugin package)
- [moq-ffi README](ThirdParty/moq-ffi/README.md)
- [O3DAudio Framework](../Open3DShared/Public/O3DAudioFrameCodec.h)
