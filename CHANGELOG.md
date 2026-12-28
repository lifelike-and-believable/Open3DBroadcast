# Changelog

The one changelog for the core library, the plugins and the transports (ADR 0009 item 10).
Each release gets a `## [x.y.z] - date` section that names the wire protocol, transport API
and core library versions it carries (for example "protocol 2, transport API 5, core 1.1.0");
the release workflow refuses a tag without one. Until then changes collect under
`## Unreleased`. A **Schema/Protocol** entry is required for any wire change and states the
protocol version, the `min_reader_version` of affected frames, compatibility in both
directions, and the migration steps ([docs/wire-format.md](docs/wire-format.md) section 8).

## Unreleased

### Schema/Protocol

- **Video reserved on the wire** (WP-V1, [ADR 0016](docs/adr/0016-video-over-moq.md)). Envelope
  kind 3 Video and envelope codecs 4 H.264, 5 AV1, 6 VP8 and 7 VP9 are reserved
  (`O3DS::Wire::EnvelopeKind::Video`, `EnvelopeCodec::H264`/`AV1`/`VP8`/`VP9` in
  `src/o3ds/wire_format.h`), and the video payload version 1 (60-byte little-endian header:
  version, flags keyframe/config included/timecode present, codec, frame seq, sender-clock
  timestamp, width, height, optional ADR 0013 timecode, source GUID, stream label, subject name,
  then one access unit of at most 8 MiB) is defined in
  [docs/wire-format.md](docs/wire-format.md) section 2. MoQ will carry it on
  `video/<session>/<track>` with no envelope (WP-V2); no transport sends video yet.
  - Version: part of protocol 2 (unreleased; section 8); `O3DS_PROTOCOL_VERSION` stays 2 and
    `O3DS_VERSION_TAG` stays 1.1.0.
  - `min_reader_version`: not affected; no mocap frame changes.
  - Compatibility, old reader and new writer: a reader without video ignores envelope kind 3
    (ADR 0011; the receive demux counts it as an unknown kind) and does not subscribe to the
    `video/` track. New reader and old writer: an old writer sends no video; nothing changes.
  - Migration: none. Sync the core mirror (`python3 Build/Scripts/sync_o3ds_core.py`), done in
    this change.
  - Tests: `core.wire_format_tests` `Envelope_VideoKindAndCodecsHaveTheirReservedValues`.

- **`SubjectList.scene_time`** (RCV-8, ADR 0013 PR 1): an optional `SceneTime` struct (frame,
  sub-frame, rate numerator and denominator, as UE's `FQualifiedFrameTime`) carries the sender's
  engine timecode. Appended; part of protocol 2 (unreleased); `min_reader_version` unchanged.
  Core API: `O3DS::SceneTime` and `IsValidSceneTime` (`wire_format.h`); a trailing
  `const SceneTime*` on the `Subject` and `SubjectList` serializers and every `StreamWriter`
  write (per call, never kept); `PacketMeta::has_scene_time`/`scene_time`;
  `SubjectList::mHasSceneTime`/`mSceneTime`, reset on every `Parse`; `ReadSceneTime`. Writers
  drop an invalid value, readers treat one as absent and still apply the frame. The UE sender
  and receiver use it in ADR 0013 PRs 2 and 3. Tests: `core.scene_time_tests`.

- **Updates carry scale** (CORE-11, ADR 0005 (v)). The delta and quantized path sends a
  transform's absolute scale in `SubjectUpdate.scale` when it moved more than the delta
  threshold since it was last sent (the block had been commented out); residual updates send
  absolute scale (not a residual) on every keyframe and when it moved past the threshold, and
  `ParseUpdateResidual` applies it. Before, scale froze at the last full Subject in the
  residual and quantized encodings, so squash-and-stretch and curve-driven scale were lost
  between full syncs.
  - Version: protocol 2, unreleased (`docs/wire-format.md` section 8); no schema change.
  - `min_reader_version`: unchanged (a plain delta with scale stays 1; readers have always
    applied `scale` in plain updates).
  - Compatibility: a reader from before this change ignores `scale` in residual updates and
    keeps the last full Subject's scale, as before. A new reader of an old writer's frames sees
    no scale entries.
  - Tests: `core.scale_update_tests`.

- **`SubjectUpdate.ref_seq`** (ADR 0005 (viii), CORE-5): appended `ulong`, default 0. The
  `tx_seq` of the full Subject an update is relative to; `O3DS::StreamWriter` sets it on every
  update. A receiver that parses with a `ParseContext` drops an update whose `ref_seq` is set
  and names a full Subject it did not apply (ADR 0005 (ix), below).
  - Version: protocol stays **2** and `O3DS_VERSION_TAG` stays 1.1.0. Protocol 2 is "the
    release that ships ADR 0005" (ADR 0009 item 2) and is not released yet, so this field is
    part of it rather than a protocol 3.
  - `min_reader_version`: unchanged. An update with `ref_seq` is stamped exactly as before (1
    for a plain delta, 2 for residual or quantized content); a reader that ignores the field
    applies the update as before.
  - Compatibility: a reader without the field ignores it (old behaviour, no loss detection). A
    new reader given an update with `ref_seq` 0, or parsing without a context, applies it as
    before.
  - Migration: regenerate `src/o3ds_generated.h` (`flatc --cpp -o src src/o3ds.fbs`) and sync
    the core mirror; nothing else.
  - Tests: `core.wire_format_tests` `Wire_RefSeqIsAppendedAndLeavesTheVersionStampAlone`.

- **No compatibility with what came before protocol 2** (WP-A4 follow-up). There are no users of
  old receivers or senders, so what existed only for them is gone:
  - **Envelope v1 is not accepted.** Readers accept only envelope v2 (`O3DU`); the core's v1
    reader and writer, `UnifiedWireHeaderSizeV1` and `FUnifiedHeader::MagicValueV2BE` are
    removed, and `FUnifiedHeader::MagicValueBE()` is now the `O3DU` magic. The UDP classifier no
    longer treats `O3DA` as an envelope.
  - **The TCP keepalive is an envelope v2** (24 bytes; it had stayed v1 for old receivers).
  - **A version-1 frame is no longer checked for residual or quantized content**
    (`FrameCheck::UndeclaredNewContent` is removed); writers stamp version 2 on such frames.
  - **The golden baseline frames (`test/fixtures/wire`), the compat tool (`test/compat`) and the
    old-reader CI step are removed.**
  - Kept: `min_reader_version` stamping and the version check (a frame needing a newer protocol
    is still rejected), and the compatibility-window rule for future releases
    ([docs/wire-format.md](docs/wire-format.md) section 8).
  - Version: still 1.1.0 (unreleased): no release ever accepted the removed formats.
  - Compatibility, old reader and new writer, new reader and old writer: not supported for
    builds from before protocol 2; there are none in use.
  - Tests: envelope and UDP tests now check that v1 is rejected; `Open3DBroadcast.Shared.
    Envelope.V2WrittenV1StillRead` is now `.V2WrittenV1Rejected`.

- **Wire format documented; one changelog** (ADR 0009 item 10, WP-A4 PR 5; DOC-8). New
  [`docs/wire-format.md`](docs/wire-format.md): the frame header and versions, envelope v1 and
  v2, the UDP datagram kinds and fragment header, TCP framing, capture files, clock domains,
  name hashes, and the rules for changing the wire format (bump table, append-only schema,
  compatibility window, the changelog entry and the compatibility tests). `docs/CHANGELOG.md`,
  which only said "Nothing yet", is deleted; this file is the changelog. ADR 0009 gains an
  implementation-notes addendum recording where WP-A4 departed from it. No wire change.

- **One name-hash definition, length-prefixed** (ADR 0009 item 8, WP-A4 PR 4; SHR-33). No wire
  change: the hashes are local (topology and curve-name change detection on the sender and the
  receiver). `O3DS::Wire::HashNames` in the core is 64-bit FNV-1a over the name count (u32 LE),
  then each name's UTF-8 length (u32 LE) and bytes, case preserved;
  `O3DS::Wire::HashParents` continues it with the parent count and each index (i32 LE).
  `O3DHelpers::HashNames` and `HashNamesAndParents` call them. The old hash fed each name's
  TCHAR bytes with no length or count, so `{"ab","c"}` and `{"a","bc"}` collided, and the
  parents were hashed as raw host-order bytes. Hash values change; nothing persists them. A
  topology hash that ever goes on the wire must use this definition and bump the protocol.
  New `core.wire_format_tests` case `NameHash_LengthPrefixedAndCaseSensitive`.

- **Unified envelope v2** (ADR 0009 item 4, WP-A4 PR 3; SHR-7, SHR-30). Wire protocol stays 2;
  this is an envelope layout change, so the envelope carries its own magic and version.
  - **Layout:** 24 bytes, little-endian: magic `O3DU`, version 2, kind, codec, flags 0, u64
    timestamp in microseconds (sender clock), u32 payload size, u32 sequence number (per stream
    and kind, wrapping). Envelope v1 was 20 bytes, big-endian (`O3DA`), with no sequence number.
  - **Writers** emit v2 for audio and control. Audio frames are numbered by their stream's
    encoder; control envelopes by the sender's control publisher. The timestamp is written from
    finite, non-negative values only (a NaN or negative value is 0, an overflow saturates; the
    old cast was undefined behaviour). **The TCP keepalive stays envelope v1** during the
    compatibility window: a receiver from before envelope v2 would otherwise read every
    keepalive as a malformed frame and log it.
  - **Readers** accept v1 and v2 (`O3DS::ParseUnifiedMessage`, `TryGetControlPayload`, the
    receive demux, the WebRTC add-on's control checks). The codec moved to the core
    (`o3ds/wire_format.h`: `ReadEnvelopeHeader`, `WriteEnvelopeHeaderV2`, `HasEnvelopeMagic`);
    the plugin functions keep their names and gain an optional sequence number.
    `O3DS::UnifiedWireHeaderSize` is now 24 (the v2 header writers emit) and
    `UnifiedWireHeaderSizeV1` is 20; code that found an envelope's end from the header size now
    uses where the payload ends.
  - **PCM16 samples are little-endian** on the wire, converted explicitly
    (`O3DAudio::Pcm16HostToWire`); the same bytes as before on every shipped (little-endian)
    platform.
  - **Compatibility, old receiver and new sender:** audio and control are dropped: an old
    receiver does not recognise `O3DU`, passes the message to the frame parser, and the parser
    rejects it (ADR 0009 Q1, accepted). Mocap and the TCP keepalive are unaffected.
  - **Compatibility, new receiver and old sender:** v1 envelopes are read as before.
  - **Migration:** update receivers and senders together where audio or control is used.
  - **Not done, deviation from ADR 0009 item 4:** audio payload v3 (dropping the codec and
    timestamp the payload repeats from the envelope). Envelope-less audio channels, MoQ's audio
    track (TRF-37), read the codec and timestamp from the payload itself, so the payload keeps
    them.
  - **Tests.** New `core.wire_format_tests` cases for the v2 bytes, v1 big-endian reading and
    writing, rejection of a wrong version or flags, the payload-fit check, and the timestamp
    clamp; new `Open3DBroadcast.Shared.Envelope.V2WrittenV1StillRead` and
    `.AudioFramesAreNumbered` (sequence numbers, little-endian samples, the control envelope
    still within the 1,100-byte budget).

- **UDP fragment header v2** (ADR 0009 item 5, WP-A4 PR 2; TRB-17). Wire protocol stays 2; this
  is a header layout change, so fragments carry their own magic and version.
  - **Layout:** 24 bytes, little-endian: magic `O3DF`, version 2, flags 0, two reserved zero
    bytes, then message id, fragment index, total size and fragment size (u32 each). It was 16
    bytes (the four u32 without a magic).
  - **Classification.** The UDP receiver treats a datagram as a fragment only when it starts
    with `O3DF`; a fragment whose header is inconsistent is dropped and counted in the
    transport's receive errors. Every other datagram is passed on whole, as before and as on
    every other transport. Before, a datagram was a fragment if its first 16 bytes happened to
    describe a consistent fragment. `udpClassifyDatagram` in `o3ds/udp_fragment.h` also names
    envelopes (`O3DA`, `O3DU`) and frames (a frame word). **Deviation from ADR 0009 item 5,**
    which asked the UDP receiver to drop and count any other datagram: the transports stay
    byte-opaque (the conformance suite sends arbitrary payloads through all of them), and the
    receiver's demux and frame check already reject and count what is not an envelope or a
    frame.
  - **Compatibility, old receiver and new sender:** only fragmented messages are affected (larger
    than `udp.maxdatagram`). An old receiver does not recognise a v2 fragment, passes it on as a
    frame, and the parser rejects it ("Invalid data structure"): the message is dropped, never
    misassembled. Messages sent in one datagram are unchanged.
  - **Compatibility, new receiver and old sender:** legacy fragments are rejected (ADR 0009 Q3,
    accepted default); there is no option to accept them. Unfragmented datagrams are unchanged.
  - **Migration:** update UDP receivers and senders together if messages exceed
    `udp.maxdatagram` (large skeletons, low `udp.maxdatagram`).
  - **Tests.** `core.udp_reassembly_hardening_tests` checks the v2 bytes, rejects a wrong magic,
    version, flag or reserved byte and the legacy header, and checks the classification of every
    kind. The UDP fuzz seeds are written with the real header writer.

- **Wire protocol 2; core 1.1.0** (D8, [ADR 0009](docs/adr/0009-protocol-versioning.md), WP-A4
  PR 1; CORE-15, CORE-16, CORE-22).
  - **Frame header.** The first 4 bytes of a frame are now `min_reader_version` (byte 0) and
    three zero bytes, little-endian, followed by the little-endian CRC-32 as before. Version 1
    has exactly the bytes of the old flags word.
  - **Which frames are version 2.** Writers stamp 2 on a frame that carries residual content
    (`predictor_id != 0`) or a quantized vector (`*_q8`, `*_q16`), decided from what the frame
    contains, and 1 on everything else: full snapshots and plain deltas, which is what default
    settings send.
  - **Schema.** `file_identifier "O3DS"` is written by every writer, and `SubjectList` gets the
    appended field `protocol_version:ushort` (the writer's protocol, 2; 0 = before D8). Both are
    append-only; `src/o3ds_generated.h` is regenerated.
  - **Readers** (`Parse`, `PeekMeta`, `PeekPacketMeta`, through the new `O3DS::CheckFrame`)
    accept `min_reader_version` 1 or 2 with the reserved bytes zero, check the CRC (`PeekMeta`
    and `PeekPacketMeta` did not, CORE-15), require the identifier only on version-2 frames, and
    reject anything else with a reason (`O3DS::Wire::FrameCheck`). A frame stamped 3 or higher is
    rejected as "sender requires protocol N; update this receiver", so the next breaking change
    is safe too. Reads go through explicit little-endian helpers (`o3ds/wire_format.h`), not
    type-punned pointers (CORE-22).
  - **Compatibility, old reader and new writer:** full snapshots and plain deltas are read as
    before (pre-D8 readers ignore the identifier and the new field). Residual and quantized
    frames are dropped with "Invalid data structure"; they are never misapplied. Checked in CI
    against the baseline reader (`develop@7aea235`).
  - **Compatibility, new reader and old writer:** full snapshots and plain deltas from any
    pre-D8 writer parse as before (golden frames in `test/fixtures/wire/v1`). Residual and
    quantized frames from pre-D8 `develop` builds, which stamped 1, are rejected: their anchor
    and resync semantics differ from ADR 0005. D1 and C2 were never released.
  - **Migration:** update receivers before turning on residual coding or quantization on a
    sender; default senders need nothing. The UE receiver logs which side to update.
  - `O3DS_VERSION_TAG` is 1.1.0 and can be set with `-DO3DS_VERSION_TAG=` (the release
    workflows passed `-DVERSION_TAG`, which CMake never read; an empty value falls back to the
    default). The plugin's core mirror records it in `SYNC_STAMP.txt`.
  - Not in this change (later WP-A4 PRs, ADR 0009 items 4, 5, 8 and 10): the audio envelope v2
    and little-endian PCM, the UDP fragment header v2, the length-prefixed name hash, and the
    merged changelog and `docs/wire-format.md`. ADR 0005's `ref_seq` and stream writer are
    separate.
- **Tests.** New `core.wire_format_tests` (frame word helpers, the stamp of every serialize path,
  reader acceptance and rejection, the CRC in the peeks, the baseline golden frames); a new
  CI step builds the baseline reader from a worktree and reads this writer's frames;
  `test/compat/compat_tool.cpp` writes and reads the four frame kinds for both. The `peek_meta`
  fuzz target's invariant now accounts for the peeks checking the CRC.
- **UE plugin.** The receiver logs "Sender on '...' requires wire protocol N; this receiver
  implements 2. Update this receiver." (or that a pre-D8 sender should be updated) instead of
  the generic malformed-packet warning, with the same throttle. The sender's residual and
  quantization tooltips say these streams need protocol-2 receivers.

### Video seams (WP-V2, [ADR 0016](docs/adr/0016-video-over-moq.md), ADR 0017)

- **Transport API 5 gains video** (unreleased, so folded into 5 with no bump;
  `O3DTransportApiVersion.h` lists it). `FO3DTransportCapabilities` has `bVideoSend` and
  `bVideoReceive`. `IOpen3DSender` has `CreateVideoSink` (captured frames, for a transport that
  encodes itself: WebRTC) and `CreateEncodedVideoSink` (access units, for a transport that
  carries the video payload: MoQ); `IOpen3DReceiver` has `SetVideoSink` (decoded frames) and
  `SetEncodedVideoSink` (access units). All default to no video, so transports without video
  are unchanged. New interfaces: `IO3DSenderVideoSink::SubmitFrame(label, FO3DVideoFrame&&,
  capture time, timecode)`, `IO3DSenderEncodedVideoSink::SubmitAccessUnit`,
  `IO3DReceiverVideoSink::SubmitDecodedFrame`, `IO3DReceiverEncodedVideoSink::SubmitAccessUnit`.
  New types in `Transport/O3DVideoTypes.h`: `EO3DVideoCodec` (the wire codec bytes 4 to 7),
  `FO3DVideoFrame` (a `PF_B8G8R8A8` texture with its GPU fence, or a CPU BGRA buffer),
  `FO3DVideoAccessUnit`, `FO3DDecodedVideoFrame` (an NV12 texture or I420 planes).
  `O3DS::EUnifiedKind::Video` and `EUnifiedCodec::H264`/`AV1`/`VP8`/`VP9` mirror the core's
  reserved values (static_asserts in `O3DUnifiedMessage.cpp`). `Open3DShared` depends publicly
  on `RHI`. The WebRTC add-on builds against these unchanged.
- **New runtime module `Open3DVideo`**, empty for now: WP-V3 and WP-V4 add the encoder and
  decoder backends and register them on the runtime context. It does not depend on Electra or
  AVCodecs yet; how it will is open (ADR 0016 Q10).
- **Video codec interfaces in `Open3DShared`** (ADR 0016 item 8), so transports reach the host's
  codecs without depending on `Open3DVideo` (the WebRTC add-on's host encoder path and its H.264
  receive through the Media Foundation decoder, ADR 0017). `O3DVideoEncoder.h`:
  `IO3DVideoEncoder` (`GetBackend`, `Initialize`, `Encode`, `SetRates`, `RequestKeyframe`; the
  interface that was `FO3DVideoEncoder` in `Open3DVideo`, renamed with no alias),
  `FO3DVideoEncoderConfig`, `EO3DVideoEncoderBackend` (NVENC, AMF, MediaFoundation, LibVpx),
  `IO3DVideoEncoderFactory` (`GetCapabilities`, a list of `FO3DVideoEncoderCapability`: codec and
  its backends; `Create(config)`). `O3DVideoDecoder.h`: `IO3DVideoDecoder` (`Initialize`,
  `Decode` appending the frames ready now, `PollFrames` for output that is ready later, as
  Electra's decoders deliver it; one worker per stream, never the game or render thread) and
  `IO3DVideoDecoderFactory` (`GetSupportedCodecs`, `Create(codec)`). `FO3DRuntimeContext` holds
  one factory of each (`SetVideoEncoderFactory`/`GetVideoEncoderFactory`, and the decoder pair;
  thread-safe, empty until set); a transport that gets none falls back. Nothing registers one yet.
  Test: `Open3DBroadcast.Shared.RuntimeContext.VideoCodecFactories`; the `plugin` test floor rises by 1
  (608 with the video payload tests below, after WP-F12).
- **Video payload codec** `O3DVideoSerialization` in `Open3DShared` (ADR 0016 item 3,
  `docs/wire-format.md` section 2): `SerializeVideoPayload` and `DeserializeVideoPayload` write
  and read the 60-byte version 1 header. Every limit is checked before a field is used (version,
  flags, codec 4 to 7, reserved byte, dimensions 1 to 8192, a finite timestamp, names up to 256
  UTF-8 bytes, access units of 1 byte to 8 MiB); the writer refuses what a reader would reject;
  an invalid timecode is written and read as absent. Rejects carry a reason
  (`EVideoParseError`) and are counted by reason (`FParseRejectCounts`), not logged one by one.
  No wire change: the format was reserved in protocol 2 (WP-V1).
- **Send queue video kind** (ADR 0016 item 9): `EO3DSendItemKind::Video`, `FO3DSendItem::MakeVideo`
  and `bKeyframe`, a hard-capped video budget of its own (`FO3DSendQueueLimits::Video`, stats in
  `FO3DSendQueueStats::Video`), so video never refuses mocap, audio or control. Video is exempt
  from the age limit: dropping one access unit would break the rest of its group of pictures.
- **`FO3DQueuedSenderVideoSink`**: the shared encoded-video sink (the video counterpart of
  `FO3DQueuedSenderAudioSink`). It numbers access units per stream label, serializes and queues
  them, and drops to the next keyframe: after the queue refuses an access unit, that stream's
  delta frames are refused (`DroppedBackpressure`, so the caller asks its encoder for a keyframe)
  until a keyframe is accepted. Refused access units still take a frame seq, so a receiver sees
  the gap. It encodes nothing.
- **MoQ carries video** (ADR 0016 item 5): `bVideoSend` and `bVideoReceive` are true. The sender
  announces `video/<session>/<track>` on every connect beside mocap and control, always with
  stream delivery, and hands out `CreateEncodedVideoSink` (16 MiB video budget); a sender now
  creates one more publisher per session. The receiver subscribes to the video track only while
  `SetEncodedVideoSink` has a sink, parses each payload in `Poll()` and gives the access unit to
  the sink; video is never a frame, and a malformed payload is a receive error.
  Tests: `Open3DBroadcast.Shared.Parsers.VideoPayload.*` (7),
  `Open3DBroadcast.Shared.SendQueue.VideoHasItsOwnBudget` and `.VideoNeverExpires`,
  `Open3DBroadcast.Shared.QueuedVideoSink.*` (3), `Open3DBroadcast.Transport.MoQ.Video.*` (4);
  the MoQ tests that count announces and publishers count the video track. The `plugin` test floor
  rises by 16.

### WebRTC add-on on livekit_ffi 0.4.0 (WR-0)

Not a wire change: the O3DS protocol is untouched.

- `livekit_ffi.dll`, its import library and `livekit_ffi.h` are livekit_ffi `v0.4.0` (commit
  `e2f21ef`), built against an H.264-free libwebrtc (`libwebrtc-m137-noh264-1`). The DLL carries
  no ffmpeg or OpenH264 (ADR 0002 condition (a)), and the wrapper's MIT `LICENSE` ships next to it.
  Provenance and hashes: `ThirdParty/livekit_ffi/README.md`.
- `Build/Scripts/check-no-video-codecs.sh --addon` passes and runs in the plugin CI as a required
  step. The script no longer counts MSVC's mangled `PEAVCodec...` (a WebRTC class) as `avcodec`.
- Receiver: registers only the labeled data callback. livekit_ffi 0.4 calls it after either
  connect call (FFI request section 13 fixed), so the unlabeled fallback is gone.
- Sender: reports joining participants (`bPeerJoinSignal`). A receiver that joins the room, is
  already there when the sender connects, or comes back after a full reconnect gets a full sync on
  the next frame (ADR 0005 (vi)).
- Sender: livekit_ffi 0.4's send codes. 204 (reconnecting, not sent) is `NotConnected`; 203 and
  205 (outcome unknown) and 206 (sent from an FFI callback thread, logged once as a bug) are
  `DroppedBackpressure`, after which the pipeline sends a full sync instead of resending. A send
  can now block the calling thread for up to 1 s (livekit_ffi's send timeout); a send queue is
  WR-2.
- Sender: `webrtc.prefer_lossy` now sends real unreliable packets (`lk_set_lossy_unreliable`);
  livekit_ffi 0.4 otherwise sends lossy data on the reliable channel. Receivers built with
  livekit_ffi older than 0.4 do not get those packets. The default stays reliable.
- Not yet checked live: mocap and Opus audio through a real LiveKit room with the new DLL.

### WebRTC sender: mocap through a send queue (WR-2)

Not a wire change: the O3DS protocol is untouched.

- `SendSerialized` only enqueues: an `FO3DSendQueue` and an `FO3DTransportWorker` hand each frame
  to `lk_send_data_ex`, which can block for up to livekit_ffi's send timeout (1 s). The pose
  pipeline's worker no longer waits on LiveKit (ADR 0008), and the send runs inside the sender's
  lifetime gate, as `SendControl` and the audio sinks do (HANDOFF, `ClientHandle` outside the gate).
- Queue: `DropOldest` with a soft cap of 16 frames. While the worker is behind, the oldest frames
  are discarded and the newest sent; callers get `DroppedBackpressure` only at 32. A full sync is
  never discarded.
- Results: `SendSerialized` returns `Queued` for a frame LiveKit later refuses. The worker counts a
  frame it could not send (not connected, 204, 203, 205, 206, other codes) in `DroppedFrames` (and
  in `SendErrors` except for 204) and calls the frames-dropped callback, so the pipeline sends a
  full sync next. `NotRunning`, `NotConnected`, `Invalid` and `TooLarge` are still returned at once.
- Reliability per frame: a full sync always goes `LkReliable`; with `webrtc.prefer_lossy` other
  frames go `LkLossy` (up to 1,300 bytes). The default stays reliable for every frame.
- Reconnect: frames still waiting when LiveKit reconnects are dropped, not sent after it; when
  LiveKit reports `LkConnConnected` again, the sender asks for a full sync (livekit_ffi.h, "data
  in flight across a reconnect may be lost").
- `Stop` closes the gate (waiting for a send in flight, at most the send timeout), joins the
  worker, then counts frames still waiting as dropped.
- Control envelopes still go to LiveKit on the caller's thread.
- Tests: eight `Open3DBroadcast.Transport.WebRTC.SharedBlocks.Sender*` cases on a fake LiveKit that
  models 0.4's 204 and a blocking send; the result, failure-code, label and control round-trip
  tests wait for the worker. `plugin-with-webrtc` floor 584 to 592.
- Not yet checked live: a real LiveKit room under load.

### WebRTC back in the main plugin (WP-F12, ADR 0018)

Not a wire change: the O3DS protocol and the transport API version (5) are unchanged.

- `Open3DTransportWebRTC` and its `livekit_ffi` moved (`git mv`) from the `Open3DBroadcastWebRTC`
  add-on into `Open3DBroadcast/Source/` and are listed in `Open3DBroadcast.uplugin`. The add-on
  plugin is gone; a project that installed it deletes its folder. Saved `webrtc.*` options and
  credentials are unchanged.
- `livekit_ffi.dll` is still delay-loaded and loaded through `FO3DFfiLibrary`, now from
  Open3DBroadcast's folder: a missing or broken DLL leaves only WebRTC unregistered.
- Removed because they existed only for the separate plugin: the module's startup check of
  `O3D_TRANSPORT_API_VERSION` against the host (the macro, `GetHostApiVersion` and the registry's
  descriptor check stay for transports in other plugins) and its test
  `Transport.WebRTC.AddOn.ApiVersionCheck`; `O3DWebRtcBuildFlags` (`O3D_WITH_TRANSPORT_WEBRTC` is now
  read by `O3DBuildFlags`, and `Build-FlagCombinations.ps1` gains `no-webrtc`);
  `Build-WebRTCAddOn.ps1` and the add-on build and test steps of PR CI, the nightly and the
  release; the release's add-on zips and the `O3D_PUBLISH_WEBRTC_ADDON` variable;
  `release-version.py archives --addon-packages/--publish-addon`; `check-no-video-codecs.sh
  --addon`; the add-on paths in the copyright, runtime-editor-deps, transport-metrics, UE_LOG
  and core-sync checks; `fab-package.py`'s rejection of WebRTC (`ADDON_ONLY_MODULES`).
- Tests: `Transport.WebRTC.AddOn.*` are now `Transport.WebRTC.Module.LiveKitLibraryIsInPlugin` and
  `.RegistersTransport`. The WebRTC tests stay in the module's `Private/Tests` (WP-T2e moves them
  to `Open3DBroadcastTests`) and are left out of the Fab zip (`Build/Fab/exclude-files.txt`). One
  test floor, `plugin`, 591 (the old `plugin-with-webrtc` 592, less the removed API version test).
- Fab package: `fab-package.py` checks ADR 0018's gates G-W1 (the codec scan on the staged
  `livekit_ffi.dll`) and G-W2 (`livekit_ffi.dll` and its `.lib` in the licence index, and
  `LICENSE`, `THIRD_PARTY_NOTICES.md`, `LICENSE-libwebrtc.md` and `THIRD_PARTY_LICENSES_RUST.md`
  next to them). G-W3 (counsel) and G-W4 (Fab rules) are recorded in `docs/fab/requirements.md`.
- Docs: the add-on's README, USER_GUIDE and THIRD_PARTY_LICENSES are merged into the plugin's
  README, USER_GUIDE ("WebRTC Transport") and THIRD_PARTY_LICENSES.
- Not verified: the UE build and the automation tests (no UE in the environment that made the
  change); BuildPlugin on the Fab zip with WebRTC in it.

### WebRTC video (WR-5 sender, WR-6 receiver; ADR 0017)

Not a wire change: the O3DS protocol is unchanged (WebRTC carries video as a WebRTC track,
not in the video payload). The transport API version (5) is unchanged: the WebRTC transport
implements the video seams of WP-V2 and changes none of them.

- **Needs livekit_ffi ABI 1.1, and the plugin now ships it.** `ThirdParty/livekit_ffi` is
  livekit_ffi v0.6.0 (release asset, commit ec1ebfe; ABI 1.1; DLL, import library and header
  from the same release). The module resolves the video entry points from the loaded DLL at
  runtime and uses them only when `lk_get_abi_version` reports 1.1 or a later minor of 1 and
  every one is exported; this DLL does, so `bVideoSend` and `bVideoReceive` are true. With an
  older DLL they stay false and mocap, audio and control work as before. The "Header ahead of
  the DLL" section of `ThirdParty/livekit_ffi/README.md` is gone: the header and DLL match.
- **livekit_ffi notices come from the release.** `NOTICE.md`,
  `THIRD_PARTY_LICENSES_LIBWEBRTC.md` (was `LICENSE-libwebrtc.md`) and
  `THIRD_PARTY_LICENSES_RUST.md` (generated at build time) replace the interim notices; the
  hand-recovered `THIRD_PARTY_NOTICES.md` for livekit_ffi is removed. `fab-package.py` now
  requires `LICENSE`, `NOTICE.md` and those two files. TLS uses the Windows certificate store
  (rustls native roots), so `webpki-roots` (MPL-2.0) is no longer in the DLL and no MPL-2.0
  code ships with it. `check-no-video-codecs.sh` passes on the new DLL. Not a wire change.
- **Patent grants ship with livekit_ffi** (maintainer, 2026-12-02; ADR 0018 G-W2).
  `PATENTS_LIBWEBRTC.txt` (Google's grant for webrtc, `m137_release`), `PATENTS_LIBVPX.txt`
  (Google's grant for VP8/VP9) and `PATENTS_LIBAOM.txt` (the AOMedia Patent License 1.0, which
  asks to go with AV1 binaries) sit next to the DLL, and `NOTICE.md` now says the LiveKit SDK
  crates, including the modified `webrtc-sys` and `libwebrtc`, stay under Apache-2.0 and
  reproduces LiveKit's NOTICE. Taken from livekit-ffi `main` at `c9ec700` (livekit-ffi #22); the
  DLL is unchanged. `fab-package.py` requires the three files. Not a wire change.
- **Sender** (`CreateVideoSink`): `SubmitFrame` never blocks. It queues the frame (four frames,
  DropOldest) for a video worker that publishes one track per stream label, at the frame's
  size, with simulcast off. Host encoder path: when the runtime context's
  `IO3DVideoEncoderFactory` offers H.264 or AV1 on a hardware backend (NVENC, AMF, Media
  Foundation), that encoder is registered with livekit_ffi before the process's first connect,
  frames go to it as native frames (a texture stays on the GPU), and its access units go back
  through `lk_encoder_deliver`. Otherwise CPU BGRA frames go to libwebrtc's software encoders.
  The sink's `GetFrameStorage` (WP-V3) says which it takes, so the video capture component
  hands a host encoder its texture and reads frames back to CPU BGRA only for the software
  encoders. It is fixed when the sink is created; a track that later falls back to VP8 (602)
  drops GPU frames, as before. Tests: `Video.Sender.PathACapturesBgra` and
  `Video.Sender.HostEncoderEncodesAndDelivers` check it (no new tests, the floor is unchanged).
- **`webrtc.video_codec`** (sender): `auto` (default), `h264`, `vp8`, `vp9`, `av1`. `auto` is
  H.264 when a host H.264 encoder was registered, VP8 otherwise (changed since by WP-VC7: `auto`
  is always VP8 and H.264 is sent only when `h264` is chosen). `h264` without one logs a
  warning and sends VP8; a codec this livekit_ffi build cannot send (602) logs a warning and
  sends VP8.
- **Receiver** (`SetVideoSink`): decoded pictures arrive as I420 on LiveKit's thread and go to
  the sink, stream label and subject set to the track name. `CaptureTimeSec` is 0 because
  livekit_ffi does not carry the sender's capture time (ADR 0017 V4). When the context's
  `IO3DVideoDecoderFactory` decodes H.264, its decoder is registered for H.264 (libwebrtc has
  none in this build). Each decoder runs on a worker of its own, so pictures that `PollFrames`
  hands out later still reach libwebrtc. Only I420 output can go back; an NV12 texture is dropped
  and logged once.
- Host codecs are registered once per process, from the runtime context of the first WebRTC
  sender or receiver with video that connects. livekit_ffi refuses registration after the first
  connect (607).
- Tests: the fake LiveKit moved to `Private/Tests/WebRTCFakeLiveKit.h` and models the ABI 1.1
  calls (livekit-ffi ada6a65). 15 new tests, `Open3DBroadcast.Transport.WebRTC.Video.*`. The
  `plugin` test floor rises from 608 to 623.
- Not verified: the UE build and the automation tests (no UE in the environment that made the
  change); a live room with livekit_ffi 0.6.0, NVENC or Media Foundation.

### Video sender: capture and NVENC encode (WP-V3, [ADR 0016](docs/adr/0016-video-over-moq.md))

- **Experimental `UO3DSenderVideoCaptureComponent`** ("O3D Sender Video Capture (Experimental)")
  in `Open3DVideo`: copies a Media Texture or Texture Render Target 2D at a target frame rate
  into a pooled `PF_B8G8R8A8` RenderTargetable/Shared texture on the render thread, writes a GPU
  fence and hands the frame to the video sink of the sender on the same actor. Enqueued from
  the core ticker, so the game thread never waits; at most 3 frames in flight, a newer one is
  dropped. Settings: source texture, stream label, subject, target frame rate, timecode, codec
  (H.264, AV1), rate control (CBR, VBR), bitrate, keyframe interval (1 s by default).
- **Encode path** for a transport that takes access units (MoQ): `FO3DVideoEncodingSink` queues
  two frames (drop newest), polls the oldest frame's fence on its own worker, encodes, and
  submits access units with keyframe and config-included flags; it asks for a keyframe when the
  transport answers `DroppedBackpressure` and stops on `NotRunning`.
- **`FO3DVideoEncoderNVENC`** implements `IO3DVideoEncoder` over the engine's AVCodecs with
  NVENC: H.264 High with SPS/PPS on every keyframe, and AV1 with its sequence header where the
  GPU reports AV1. **`FO3DVideoEncoderFactory`** is registered on the default
  `FO3DRuntimeContext` in `Open3DVideo`'s `StartupModule` and reports what AVCodecs answers.
  NVENC is in the GPU driver: no codec code ships with the plugin.
- **The `.uplugin` enables AVCodecsCore and NVCodecs** on Win64, and `Open3DVideo` depends on
  `AVCodecsCore` and `AVCodecsCoreRHI` (ADR 0016 Q10).
- **Transport API 5** (unreleased, no bump): `IO3DSenderVideoSink::GetFrameStorage` (default
  `GpuTexture`), so a sink that encodes from CPU memory gets read-back BGRA frames.
  `UO3DSenderComponent::CreateTransportVideoSink` and `CreateTransportEncodedVideoSink` give the
  running transport's video sinks to `Open3DVideo`.
- Tests: `Open3DBroadcast.Video.*` (14), none needing a GPU or the network. The `plugin` test floor
  rises by 14, to 637 after WR-5/WR-6.

### Video receiver: Electra decode and remote video component (WP-V4, [ADR 0016](docs/adr/0016-video-over-moq.md))

- **Experimental `UO3DRemoteVideoComponent`** ("O3D Remote Video (Experimental)") in
  `Open3DVideo`: shows received video in a transient `PF_B8G8R8A8` sRGB `UTexture2D`
  (**Get Video Texture**, **On Video Texture Changed**, **Get Video Stats**). Latest frame wins:
  the decoded I420 frame is converted to BGRA (BT.709 limited range) on a background task and
  uploaded with `UpdateTextureRegions`; the game thread only swaps pointers. Settings: Context
  Name, Stream Label Filter, Subject Name Filter.
- **Receiver source setting Enable Video (Experimental)**, off by default. When the transport
  can receive video (MoQ), the source subscribes to it and publishes access units and
  transport-decoded frames to the context's new **`FO3DVideoBus`** (Open3DShared), so
  Open3DReceiver does not depend on Open3DVideo.
- **Decode path**: `FO3DVideoDecodingSink` queues up to 64 access units and, on its own worker,
  locks onto one stream, runs `FO3DVideoReceiveGate` (first keyframe, frame seq reordered within
  16 access units or 50 ms, a hole or a decode error waits for the next keyframe, wrap and
  sender restart), and decodes. `FO3DVideoDecoderElectra` decodes H.264 through Electra's
  decoder factory (the Windows Media Foundation decoder, CPU output) and copies NV12 to cropped
  I420. `FO3DVideoDecoderFactory` is registered on the default context in `StartupModule`.
  No codec code ships with the plugin.
- **The `.uplugin` enables ElectraCodecs and ElectraUtil** on Win64; `Open3DVideo` depends on
  `ElectraBase`, `ElectraCodecFactory` and `ElectraDecoders`. AV1 is not decoded yet
  (AV1DecoderElectra is not enabled; WP-VC5 adds AV1).
- **Transport API 5** (unreleased, no bump): `IO3DVideoDecoderFactory::Create` takes an
  `EO3DVideoDecodeOutput` (`GpuNv12` by default, or `CpuI420`); the Electra factory supports
  only `CpuI420` so far. `FO3DRuntimeContext::GetVideoBus`. WebRTC's host decoder adapter asks for
  `CpuI420`, since livekit_ffi takes I420 pictures only.
- Tests: 19 more, none needing a GPU or the network (`Open3DBroadcast.Video.ReceiveGate.*`,
  `.Pixels.*`, `.DecodingSink.*`, `.RemoteVideo.*`, `.AccessUnits.ExtractH264ParameterSets`,
  `.AccessUnits.H264CodecString`, `.Module.RegistersDecoderFactory`,
  `Open3DBroadcast.Shared.VideoBus.FansOutToListeners`). The `plugin` test floor rises by 19, to
  656. Not run against Electra or a live MoQ relay.

### Video encoder backend setting (WP-VC1, [ADR 0016](docs/adr/0016-video-over-moq.md))

- **Encoder Backend** on the video capture component (**Encoding**): **Auto** (the default) or
  **NVIDIA NVENC**. Auto takes the first backend on the machine that encodes the codec. A chosen
  backend is used or none: when it cannot encode the codec, no video is sent and the Output Log
  shows one warning; there is no silent fallback to another backend. **Get Capture Stats** gains
  **Encoder Backend**, the backend encoding the stream (Auto while none runs, or with WebRTC).
- **`FO3DVideoEncoderFactory` is an ordered backend table** (`DefaultBackends`,
  `FO3DVideoEncoderBackendEntry` in `O3DVideoEncoderBackends.h`): `Create` tries the rows in
  order, or only the preferred one; `GetCapabilities` lists every row's backends per codec (now
  H.264, AV1, VP8 and VP9), in the order `Create` picks them. NVENC is still the only row; each
  later backend is one more line. The encoding sink reports its encoder's backend
  (`FO3DVideoEncodingStats::Backend`) and names it in the "Video encoder ready" log line.
- **Transport API 5** (unreleased, no bump): `FO3DVideoEncoderConfig::PreferredBackend`
  (`TOptional<EO3DVideoEncoderBackend>`, unset is Auto). WebRTC's host encoder leaves it unset.
- Tests: 6 more, none needing a GPU (`Open3DBroadcast.Video.EncoderFactory.*` through the new
  `FO3DVideoEncoderFactoryTestAccess`, `.CaptureComponent.PassesEncoderBackend`,
  `.EncodingSink.PassesAndReportsBackend`). The `plugin` test floor rises by 6, to 662.

### Video: VP8 and VP9 through the engine's libvpx (WP-VC2, [ADR 0016](docs/adr/0016-video-over-moq.md))

- **`FO3DVideoEncoderLibVpx`** implements `IO3DVideoEncoder` over the engine's AVCodecs with
  libvpx: VP8 and VP9 in software, realtime one-pass CBR with no lag, keyframes at the interval
  and on request. It encodes CPU frames, converted by the new `O3DVideo::BgraToI420` (BT.709
  limited range, packed I420). It is the `LibVpx` row of `FO3DVideoEncoderFactory`'s backend table, after
  NVENC, so every machine reports VP8 and VP9; the capture component's **Encoder Backend** gains
  **libvpx (software)**.
- **`FO3DVideoDecoderLibVpx`** decodes VP8 and VP9 to I420 (`CpuI420` only);
  `FO3DVideoDecoderFactory` offers it beside Electra's H.264.
- **The capture component** gets **VP8** and **VP9** codecs (appended to `EO3DVideoCaptureCodec`,
  so saved values keep their meaning; H.264 stays the default). The encoding sink asks for
  read-back CPU frames when the backend that will encode is LibVpx (the chosen **Encoder
  Backend**, or in Auto the codec's first backend), and GPU frames otherwise. In Auto, when the
  machine has no encoder for the chosen codec (H.264 or AV1 without a hardware encoder), it
  sends **VP8** instead, logs one warning naming both codecs, and **Get Capture Stats** reports
  the codec in use (new `Codec` field). VP8 rather than VP9 as the fallback is a guess pending
  CPU measurements at the desk (ADR 0016 V4). A chosen backend never falls back to VP8 (WP-VC1:
  that backend or no video).
- **The `.uplugin` enables LibVpxCodecs** on Win64, and `Open3DVideo` depends on it. libvpx is
  part of the engine: no codec code ships with the plugin. No wire change: the payload already
  carried codecs 6 VP8 and 7 VP9.
- Tests: 7 new (`Open3DBroadcast.Video.Pixels.BgraToI420LimitedRange`,
  `.EncodingSink.FallsBackToVP8`, `.LibVpx.VP8StartsWithKeyframe`, `.LibVpx.VP9StartsWithKeyframe`,
  `.LibVpx.VP8RoundTrip`, `.LibVpx.VP9RoundTrip`, `.LibVpx.DecodingSinkShowsVP8Stream`), which
  run real libvpx and need no GPU; `.Module.RegistersEncoderFactory` and
  `.Module.RegistersDecoderFactory` now expect VP8 and VP9; `.EncoderFactory.AutoPicksFirstSupporting`
  now expects the table NVENC, LibVpx; `.EncodingSink.FallsBackToVP8` and
  `.CaptureComponent.PassesEncoderBackend` also check a forced backend. The `plugin` test floor
  rises by 7, to 669.
- Not verified: the UE build and the automation tests (no UE in the environment that made the
  change); VP8/VP9 over a live MoQ relay; the CPU cost at 1080p30.

### AMD AMF H.264 encoder backend (WP-VC3, [ADR 0016](docs/adr/0016-video-over-moq.md))

- **H.264 on AMD GPUs**: `FO3DVideoEncoderAMF` encodes through the engine's AMFCodecs behind the
  AVCodecs RHI encoder (D3D12 or D3D11): H.264 High, CBR or VBR, low-latency usage, no B-frames.
  It answers only for H.264, on an AMD GPU (`IsRHIDeviceAMD`) after the engine's AVCodecs device
  has its RHI context. AMFCodecs repeats SPS and PPS only on keyframes it is asked for, so AMF's
  own IDR period is off and the encoder forces each keyframe on the configured interval
  (`O3DVideo::FKeyframeSchedule`); a late joiner needs no init segment. WebRTC's host encoder
  hook offers it with no WebRTC change.
- **The `.uplugin` enables AMFCodecs** on Win64. AMF is part of the AMD driver: no codec code
  ships with the plugin.
- The backend table is **NVENC, AMF, then LibVpx** (after WP-VC2); the capture component's
  **Encoder Backend** gains **AMD AMF**. NVENC and AMF share the AVCodecs config mapping and encode call
  (`Private/AVCodecs/O3DAVCodecsEncoding.h`); NVENC's behaviour is unchanged.
- Tests: 4 more, none needing a GPU (`Open3DBroadcast.Video.EncoderAMF.Support.*`,
  `.CaptureComponent.PassesAMFBackend`, `.AccessUnits.KeyframeSchedule`). The `plugin` test
  floor rises by 4, to 673. Not run on AMD hardware: an RX 6000/7000 sending H.264 over MoQ and
  through WebRTC's host encoder hook is a desk check.

### Media Foundation hardware H.264 encoder (WP-VC4, [ADR 0016](docs/adr/0016-video-over-moq.md))

- **`FO3DVideoEncoderMediaFoundation`**: H.264 through a hardware encoder MFT of Windows Media
  Foundation, for Intel Quick Sync and any GPU whose driver registers one. It enumerates with
  `MFTEnumEx` (hardware only, sorted) and never uses Microsoft's software H.264 MFT or an MFT of
  a vendor other than the rendering adapter's. The capture's Shared BGRA texture is opened on
  the backend's own D3D11 device on the RHI's adapter (D3D12 or D3D11 RHI), converted to NV12
  BT.709 limited range by the GPU's video processor and given to the asynchronous MFT through an
  `IMFDXGIDeviceManager`; no CPU readback. Settings: low latency mode, CBR (or peak-constrained
  VBR), mean bitrate, GOP from the keyframe interval, no B-frames, Main profile; keyframe
  requests use `CODECAPI_AVEncVideoForceKeyFrame`. Output is Annex B; a keyframe without SPS
  and PPS gets the last ones in front. The plugin ships no codec code; it drives the OS's MFT.
- **Encoder Backend** gains **Media Foundation (hardware)**, appended to
  `EO3DVideoCaptureEncoderBackend` so saved values keep their meaning. The factory's table is
  NVENC, AMF, Media Foundation, then LibVpx: in Auto the GPU vendors' own encoders come first,
  the MFT catches Intel and the rest, and the software fallback comes last. The encoding sink
  gives it GPU frames (only LibVpx asks for read-back CPU frames). WebRTC's host encoder offers H.264 on such machines with no
  WebRTC change, since it registers what the factory reports.
- **`Open3DVideo` links `mfplat.lib` and `mfuuid.lib`** on Win64 and delay-loads `mfplat.dll`,
  so the module loads on Windows N editions without the Media Feature Pack (the backend then
  reports no codec).
- Tests: 7 more (`Open3DBroadcast.Video.MediaFoundation.*`): MFT selection from fake
  `MFTEnumEx` attributes, config to codec API values, keyframe and parameter set handling, no
  H.264 without a D3D RHI, and one encode of synthetic frames through a hardware MFT that
  reports itself skipped on a machine without one. `.EncoderFactory.AutoPicksFirstSupporting`
  now expects the table NVENC, AMF, MediaFoundation, LibVpx. The `plugin` test floor rises by
  7, to 683.
  Not run on Intel hardware.

### Video receiver: AV1 decode through NVDEC and UE 5.8 Electra (WP-VC5, [ADR 0016](docs/adr/0016-video-over-moq.md))

- **AV1 is decoded** on the receive side (maintainer decision, 2026-12-02). The decoder factory
  picks NVIDIA's hardware decoder first, **`FO3DVideoDecoderNVDEC`** over AVCodecs' NVDEC
  (NVCodecs; UE 5.7 and 5.8, RTX 30 and newer): NVDEC writes each picture into a CUDA array the
  class supplies, which is copied to CPU memory and converted to cropped I420. Otherwise, on UE
  5.8, **`FO3DVideoDecoderElectra` built for AV1** uses Electra's AV1DecoderElectra plugin
  (dav1d, Beta), chosen by the `av01.` codec string of the keyframe's sequence header; its NV12
  picture is read from a CPU buffer or, under a D3D12 RHI, from an upload-heap buffer. A UE 5.7
  receiver without NVDEC AV1 cannot decode AV1 (USER_GUIDE, Receiving Video). Both backends give
  `CpuI420` only. A decoder opens only at a keyframe that carries the sequence header; the
  receive gate keeps keying on the payload's keyframe flag.
- **The `.uplugin` names AV1DecoderElectra as an optional plugin** (Win64). UE 5.7 has no such
  plugin and skips an optional reference (UBT `UEBuildTarget.cs`, `FPluginManager`); UE 5.8
  enables it. `Open3DVideo` depends on `NVCodecs` and `CUDA` (engine modules); no codec code
  ships with the plugin.
- New: `O3DVideo::AV1CodecString` (`O3DVideoAccessUnits.h`), and `O3DVideoDecoderBackends.h`
  (`ProbeAV1Decoders`, `ChooseAV1Decoder`: NVDEC, then Electra, then none).
- Tests: 4 more (`Open3DBroadcast.Video.AV1Decode.Backends.NvdecFirst`,
  `.Backends.ElectraOnlyFrom58`, `.Decoder.EmbeddedSample`, which decodes a 67-byte embedded
  AV1 stream wherever this run has a decoder, `Video.AccessUnits.AV1CodecString`), and
  `Video.Module.RegistersDecoderFactory` now expects AV1 exactly when a backend can decode it
  (it pinned "no AV1 decoder"). The `plugin` test floor rises by 4, to 690.
- Not verified: the UE build and the automation tests (no UE in the environment that made the
  change); NVDEC decode on an NVIDIA GPU (the CI tests run under NullRHI, where there is no CUDA
  context); AV1 end to end on MoQ; the cost of reading Electra's AV1 picture from a D3D12 upload
  heap at 1080p.

### Core library (`src/o3ds`)

- `ConcealmentEngine` with a null predictor falls back to `HoldPredictor` (freeze on loss) instead of crashing on the first frame (WP-Q1; CORE-25, maintainer decision 2026-10-07). Every caller passes a predictor today. `src/o3ds/o3ds.h`, included by nothing since `o3ds.cpp` went in #440 and duplicating `o3ds_version.h`, is removed. Test: `core.concealment_tests` ConcealmentEngine_NullPredictor_HoldsLastRealPose.

- Dead and broken code (WP-Q1; CORE-25, part). `Matrix::Transpose()` returned the undeclared `CMatrix4x4`, so any use failed to compile; it now returns `Matrix` (test `core.model_tests` MatrixTransposeSwapsRowsAndColumns). Removed: an unused `curveUpdates` vector in `SubjectList::SerializeUpdate`, the commented-out `Subject::update`, and `src/o3ds/o3ds.cpp`, which was entirely commented out (`getVersion` lives in `o3ds_version.cpp`). The plugin's core copy is re-synced. No behaviour change. Still open: a guard for a null predictor in `ConcealmentEngine`, and the now unused `o3ds.h`.

- **`apps/QuantEval`** (CORE-12): plays a take through the real quantized encoder and
  decoder and reports per-bone rotation error, frame-to-frame jitter (all bones and idle bones),
  stale error on stopped bones, and bytes per frame, for the full-float reference, the sender's
  defaults and the defaults without the Byte tier. Runs PredictorEval's synthetic suite or a
  recorded `.o3dscap` take. First synthetic numbers: the Byte tier puts about 0.4 degrees (p95)
  to 0.86 degrees (max) of jitter on idle bones; without it, about 0.01 to 0.02 degrees, for 5
  to 10% more bytes. See `apps/QuantEval/README.md`.

- **Resync contract on the receiver** (ADR 0005 (ix); CORE-5, CORE-6). `SubjectList::Parse`
  takes an appended, defaulted `const ParseContext*` (`tx_seq`, `frame_epoch`, `gap_before`).
  With a context for a sequenced frame:
  - a new `frame_epoch` clears every subject's sync state;
  - a full Subject records its `tx_seq` as the subject's sync reference (`Subject::mSyncRef`);
  - an update whose `ref_seq` is set and differs from that reference is dropped;
  - after `gap_before`, every subject's residual updates are dropped until its next full
    Subject (`Subject::mAwaitingFullSync`).
  Dropped updates are not errors: they are left out of `outTouched` and counted in
  `SubjectList::mUpdatesDroppedUnsynced`. Without a context, or with `ref_seq` 0, updates
  apply as before. `MakeParseContext` and `NoteFrameApplied` (`receiver_streams.h`) compute
  `gap_before` per `ReceiverStream`.
- **`ResidualDecoder::BeginFrame` returns `bool`** (CORE-6): false, and the update is dropped
  and counted, when the update is not a keyframe and the decoder has no history to predict
  from. It used to decode against a zero reference, which applied a wrong pose.
- `StreamWriter::LastFullSeq`; `WriteUpdate` and `WriteResidual` set `ref_seq`.
  `Subject::SerializeUpdate` and `SerializeUpdateResidual` (buffer and builder overloads) take
  a trailing, defaulted `ref_seq`.

- **`O3DS::StreamWriter`** (new `src/o3ds/stream_writer.h`; ADR 0005 (iv), WP-A4): one logical
  sender stream. Its `WriteFull`, `WriteUpdate` and `WriteResidual` stamp every frame with
  `tx_seq` (one counter per writer, not reset by `StartSession`), `tx_wallclock_us` (UTC at the
  write) and `frame_epoch`. Each session takes `max(NewSessionEpoch(), last epoch issued in the
  process + 1)`, so a writer created or restarted within the same second as another still gets
  a strictly larger epoch. `Subject::Serialize` and `Subject::SerializeUpdate` take the same
  trailing, defaulted stamp parameters, and `Subject::SerializeUpdateResidual` takes
  `tx_wallclock_us` and `frame_epoch` after its `seq`; unstamped calls still write 0 (unset).

- **Faster Serialize and Parse (WP-A2e, ADR 0008 outline item 6; CORE-7,
  CORE-18).** For one 250-bone, 250-curve subject (MSVC Release, the new
  `o3ds_core_bench`), a full Serialize went from about 500 µs to 96 µs, Parse
  from about 405 µs to 162 µs, and SerializeUpdate from 81 µs to 14 µs:
  Serialize plus Parse is about 3.5 times faster.
  - The buffer header's CRC-32 is computed by `O3DS::Crc32` (new
    `src/o3ds/crc32.h`), slicing-by-8 with tables built once, instead of
    CRCpp's bit-by-bit loop (16 µs instead of 278 µs for 34.7 KB). Same
    polynomial and parameters, so the value, and the wire format, are
    unchanged; old and new readers and writers interoperate.
  - Every `Serialize*` call that writes a whole buffer reuses one
    `FlatBufferBuilder` per thread (cleared, keeping its memory) instead of
    building a new one, and `finalize()` writes the header and payload in
    place with one `resize` instead of appending byte by byte, so a reused
    output vector keeps its capacity.
  - The core no longer includes CRCpp's `CRC.h`; it is still used by the
    tests to check `Crc32` against the bitwise result. The plugin's core
    mirror no longer carries `CRC.h` or the CRC++ licence, and
    `Open3DStreamCore` no longer adds its include path or
    `CRCPP_USE_NAMESPACE`; `THIRD_PARTY_LICENSES.md` drops the CRC++ row.
  - Tests: new suite `core.crc32_tests` (the CRC-32 check value; every length
    0 to 100 at every alignment, large and constant buffers, all against the
    bitwise CRC; the serialized header). New benchmark
    `test/bench/serialize_bench.cpp` (`o3ds_core_bench`, CTest
    `core.bench.serialize`, label `bench`): it prints the timings and checks
    only correctness.
- **Parse reuses its objects on a full sync (CORE-18, the Parse half; WP-A2
  follow-up).** A full sync used to delete every subject (with
  `clearInactive`, the plugin's setting) and every transform and allocate
  them again. Now a subject of the same name takes its object back, reset to
  the state of a new one, its transforms are reused in node order (each
  assigned a freshly constructed `Transform`, so no old state survives) and
  curve names are assigned in place. Subjects the buffer does not carry are
  still dropped, the list is still in buffer order, and a rejected subject
  still leaves the list as a fresh parse would. Parse of one 250-bone,
  250-curve subject: about 160 µs to about 85 µs (MSVC Release), so
  Serialize plus Parse is about 905 µs before WP-A2e and about 190 µs now.
  Pointers to a resynced subject's `Subject` and to its first transforms now
  stay valid across a full sync of the same subject.
  - Tests: new suite `core.parse_reuse_tests`: a sequence of buffers through
    one list (topology growing and shrinking, curves dropped and emptied,
    nameless nodes, subjects reordered, dropped and duplicated, an update for
    a dropped subject, a rejected subject, an empty list) must leave exactly
    the state, result and touched-subject report of a fresh parse after every
    buffer; state the parser never sets (`mReference`, `mJoints`, transform
    tiers) does not survive a resync; objects are reused.
  - Not changed: the second FlatBuffers verification when `PeekMeta` ran
    first (CORE-18 suggests a `Parse` overload that skips it).
- `SubjectList::Parse()` now rejects buffers it used to accept or crash on
  (WP-S1: CORE-1, CORE-8, CORE-9, CORE-23). It returns false with `mError`
  set when a buffer has:
  - a matrix component on a transform without a matching matrix;
  - a parent cycle, a self-parent or an out-of-range parent id;
  - a NaN or Inf translation, rotation, scale, matrix, curve value,
    quantization range or timestamp;
  - more than 256 subjects or updates, more than 4096 transforms or curves
    in a subject, or more than 64 components or matrices on a transform
    (`src/o3ds/parse_limits.h`).

  A rejected subject or update is not applied. The hierarchy is solved in
  one O(N) pass instead of O(N * depth).
- `ParseUpdate()` skips an out-of-range (including negative) index and still
  applies the valid entries after it. It used to stop at the first bad index.
- New `SubjectList::mComputeWorldMatrices` (default `true`, the old
  behaviour). Set it to `false` to skip world-matrix computation when only
  local TRS is consumed; validation runs either way.
- `ClockOffsetEstimator::Observe()` ignores a sample whose timestamps are more
  than one day apart or larger than `kMaxTimestampUs`, as it already did for
  `tx_wallclock_us == 0`. This removes signed-overflow UB on hostile input
  (CORE-26). After a backward step in the sender clock, the next sample no
  longer gets extra slew budget.
- `SubjectList` is now move-only. Copy assignment used to delete every
  subject twice, and the copy constructor silently produced an empty list
  (CORE-17, partial).

- Quantization anchors are re-captured at every full sync on both ends
  (ADR 0005 (vii), WP-S3). `Subject::Serialize()` stores the float32 value it
  writes and `ParseSubject()` stores the value it parses. The old
  anchor-once rule only held for receivers that parse with
  `clearInactive=false`, so senders and receivers could disagree after a
  resync, and a receiver that joined late always did.
- New `src/o3ds/sender_sync.h`: `ConsumeCaptureBudget` (accumulator capture
  rate limiter), `FilterCurveValue` (curve epsilon/delta filter) and
  `FullSyncTracker` (per-subject full-sync policy), used by the UE sender.

- New `src/o3ds/tcp_stream_parser.h`: `TcpStreamParser`, the TCP stream
  frame parser the UE Sockets receiver uses, moved out of the socket code so
  it runs under CTest and the fuzz harness (WP-S6, ADR 0006). New tests in
  `test/tcp_stream_parser_tests.cpp` and a `tcp_stream` fuzz target.

### Fixed

- **Mocap, audio and core review** (2026-12-28). None of these is a wire change. The core fixes
  are tested; the plugin changes were not compiled when this was written.
  - **A captured mesh keeps animating when no camera sees it.** Meshes of `ACharacter` and
    `ASkeletalMeshActor` stop refreshing their bones about a second after they were last rendered,
    and the sender went on sending the frozen pose with new timestamps. The sender now sets the
    mesh's Visibility Based Anim Tick Option to Always Tick Pose and Refresh Bones while it
    captures it and puts the old value back afterwards. Test:
    `Sender.TickOrder.CapturedMeshEvaluatesWhenNotRendered`.
  - **Bones the mesh does not evaluate are sent in their reference pose**, as
    `USkeletalMeshComponent::SnapshotPose` does. Bones dropped by the current LOD, and hidden
    bones, were sent relative to a parent that had moved on. Test:
    `Sender.PoseSampler.UnevaluatedBonesUseTheReferencePose`.
  - **Curves that neither the mesh nor its skeleton lists are sent.** Since UE 5.3 a curve needs no
    skeleton metadata; such a curve was left out without a message. A sender may send more curves
    than before; Exclude Curve Patterns leaves them out. Test:
    `Sender.Curves.CapturesCurvesTheSkeletonDoesNotList`.
  - **Concealment no longer flings the skeleton after a hitch.** The prediction limit (Max Horizon
    Ms) counted from the first poll after the gap, so a long hitch was extrapolated in full. It now
    counts from the newest real frame. Test: `core.concealment_tests`.
  - **A sender whose clock is behind the previous one's is received.** `ReorderGate` dropped a
    smaller `frame_epoch` for good, so a subject moved to a PC with a slower clock stayed frozen
    while the source said Receiving. After 2 s without the current epoch it is taken as a new
    session. Test: `core.reorder_gate_tests`.
  - **The clock mapping restarts** when a new session is applied and when the sender's clock was set
    back by more than 100 ms. Frames were mapped into the past until the estimate caught up. Tests:
    `core.clock_offset_tests`, `core.receiver_correctness_tests`.
  - **A control event nobody could receive is dropped after its retry window** instead of being
    sent when a connection comes up much later. Test: `core.control_state_tests`.
  - **`Subject::SerializeUpdate` keeps later transforms' ids** when it skips a non-finite one. The
    plugin never sent such a pose; other users of the core could. Test: `core.model_tests`.
  - **Game audio sent from a PC with a 5.1 or 7.1 output keeps its level.** The mono mix averaged
    every speaker channel, so ordinary sound came out 9.5 or 12 dB too quiet, and a stereo mix lost
    the centre and surround channels. The submix is now folded down with the engine's weights.
    Test: `Sender.Audio.SurroundSubmixKeepsItsLevel`.
  - **An O3D Remote Audio Component in its default mode says why it is silent**: one warning when a
    labelled stream arrives in Mix mode. Test:
    `Receiver.RemoteAudioComponent.DefaultModeWarnsAboutLabelledStream`.
  - **NNG Pair and Pull receivers keep up with audio.** Both held one message per connection
    between polls, so with audio on, playback fell further behind the longer it ran. They now
    hold 1,024 like Subscriber, and one poll takes up to 256 messages or 8 MiB instead of 16
    messages, which also fell behind in an unfocused editor. Tests:
    `Transport.NNG.OnePollTakesWhatArrived`, `.PollIsBoundedForAnyMessage`.
  - **An NNG receiver or Repeater that connects late gets current frames.** A Push or Pair sender
    with nobody connected kept up to 1,024 messages and played them first. Test:
    `Transport.NNG.LatePeerGetsCurrentFrames`.
  - **An NNG receiver recovers when the sender's PC lost power or its network.** Nothing told it
    that the connection was dead. A receiver that dials now reconnects after 10 s without a
    message, once it has received one. Test: `Transport.NNG.QuietConnectionIsDialedAgain`.
  - **A refused NNG connection no longer upsets the connection count**, in the plugin and the
    Repeater. An end with the wrong mode made the count negative, so the sender or receiver could
    say it was disconnected while it was not. The refusal is now a warning in the log. Tests:
    `Transport.NNG.RefusedPeerKeepsTheState`, `core.repeater_tests`.
  - **UDP multicast joins on the interface that Bind Address names.** It joined on the one the
    system prefers, which can be another network adapter. No test: it needs two adapters.

- **WebRTC: a second video track is sent in the codec it asked for** (WP-F12; livekit_ffi
  v0.6.1). On LiveKit Cloud, a video track published on a connection after another one with a
  different codec was answered with, and sent as, the first track's codec. The LiveKit SFU takes
  its codec list for a connection from the first video m-section, and the LiveKit SDK offered
  only the requested codec. livekit_ffi now offers the sender's other video codecs after the
  requested one, which stays first and is the one negotiated (livekit-ffi PR #23). A local
  `livekit-server` did not show the problem. `ThirdParty/livekit_ffi` moves to the v0.6.1 release
  asset (commit `85d84a9`): `livekit_ffi.dll` is new; the import library and `livekit_ffi.h` are
  unchanged (ABI 1.1), and of the notices only the crate's own version number in
  `THIRD_PARTY_LICENSES_RUST.md` changes. The patent grants now come from the release zip
  (same text). No plugin source change, not a wire change. Not verified: the UE build and the
  automation tests (CI runs them), and two tracks with different codecs from the plugin on
  LiveKit Cloud (livekit-ffi's own end-to-end test covers the library).

- WebRTC video with a host encoder (WP-VC6; [ADR 0016](docs/adr/0016-video-over-moq.md),
  [ADR 0018](docs/adr/0018-webrtc-and-video-in-fab-1-0.md)): the sender no longer hands
  livekit_ffi a texture whose copy the GPU has not finished. The video capture component writes
  a fence after its copy, and NVENC does not wait for it; the WebRTC video worker passed the
  oldest queued frame to `lk_video_track_capture_native` at once, so the encoder could read a
  half-written or stale texture (torn or repeated frames). The worker now leaves the oldest
  frame queued until its fence signalled and polls every millisecond meanwhile, as the MoQ
  encoding sink does; a newer frame never overtakes it, and the queue's DropOldest still bounds
  the wait. CPU frames (libwebrtc's software encoders) are unchanged. The fence test moved from
  `FO3DVideoEncodingSink::IsFrameReadable` (removed) to `FO3DVideoFrame::IsReadable`
  (Open3DShared, transport API 5, unreleased, no bump), which both sinks use. Not a wire change.
  Tests: `Open3DBroadcast.Transport.WebRTC.Video.Sender.HostEncoderWaitsForCaptureFence`,
  `.PendingFenceKeepsCaptureOrder` and `Open3DBroadcast.Shared.VideoFrame.ReadableOnlyAfterFence`
  (which takes over the two `IsFrameReadable` checks of `Video.EncodeQueue.WaitsForOldestFence`).
  The `plugin` test floor rises by 3, to 676. Not verified with a GPU: the UE build and the
  automation tests run in CI only, and a live H.264 WebRTC stream from NVENC needs the desk.

- Repeater: stopping the relay no longer crashes or hangs it now and then. `Relay::Stop` closed the NNG sockets from its own thread while `Run` was receiving on another, which NNG 1.3.2 does not survive: a timed receive that expired as the socket closed locked the freed queue (`panic: pthread_mutex_lock: Invalid argument`, seen in the ASan CI run of `core.repeater_tests`, or a hang), and a receive queued just after the close never returned. `Run` now closes the sockets itself once its receive has returned, and `Stop` closes them only when `Run` is not running; `Stop` ends `Run` within one receive timeout (`RelayOptions::receiveTimeoutMs`). New test `Repeater_StopRacesReceiveRepeatedly`.
- Core tests: two more `core.repeater_tests` cases no longer fail at random on a loaded machine. `Repeater_RelaysEveryMessageInOrderPerSender` sent 400 messages through a relay send queue of 256 and a subscriber receive queue of 128, and pub and sub drop when their queue is full, so a reader thread scheduled late lost messages; both queues now hold every message. `Repeater_OversizeMessageClosesOnlyThatSender` waited for the relay's sender count to fall, but NNG redials after a random delay that can be close to 0, so the count could be back before a poll saw it drop; the test now waits for the oversize sender's own socket to report the dropped connection. Test-only.
- Core tests: `Repeater_OversizeMessageClosesOnlyThatSender` no longer fails at random. It read the relay's relayed-message count straight after the subscriber received the message, but the relay sends first and counts afterwards (`apps/Repeater/relay.cpp`), so the count could still be 0. It now waits for the count, as the test above it does. Test-only; no change to the Repeater.

- Receiver: LiveLink subjects interpolate. The receiver created its subjects with settings that
  named only the Animation role, and `FLiveLinkClient::CreateSubject` keeps the settings it is given,
  so the subjects had no interpolation processor and LiveLink showed the closest frame: motion
  stepped at the sender's frame rate. The settings are now built as LiveLink builds them for
  subjects it creates itself: the settings class, interpolation processor and preprocessors from
  the project's default role settings, then the project's fallback interpolation processor, then
  LiveLink's Animation interpolation. Subjects that already exist (from a preset, or edited by the
  user) keep their settings. Found by the VMCLiveLink plugin, which had the same problem.
- Flag-combination builds compile again (nightlies since 2026-12-01, issue #461): the four transport
  modules depend on Open3DShared when their transport is switched off too. Their stub modules log
  with `O3D_LOG` since #473, but got the include path of its header (`O3DEngineCompat.h`) only with
  the transport on, so every build with an `O3D_WITH_TRANSPORT_*` flag at 0 failed.
- Flag-combination builds compile again (nightly of 2026-10-07, issue #443): the conformance test
  fixtures for TCP, UDP and NNG are compiled only with their transport, like the MoQ fixture; the
  TCP and NNG fixtures called `O3DSocketsTesting`/`O3DNngTesting`, which do not exist when
  `O3D_WITH_TRANSPORT_SOCKETS` or `O3D_WITH_TRANSPORT_NNG` is 0.
- WebRTC receiver: data arrives again. It registers both the labeled and the unlabeled data
  callback; livekit_ffi's async-connect loop, which the receiver uses, calls only the unlabeled
  one, so with only the labeled callback (TRF-16) no frame reached the receiver. No livekit_ffi
  version calls both for one packet, so frames are not doubled. Frames from the unlabeled
  callback carry the `default` label, which only logs use; streams are keyed by the subject
  names in each packet (RCV-5). Found by reading the livekit_ffi source
  (`docs/livekit_ffi_feature_request.md` section 13); not yet checked live.

- **Residual decoding tolerates small prediction differences between builds** (CORE-14).
  Residual coding needs the sender's and the receiver's predictions to agree, but the
  predictors use `acos`, `sin` and `cos`, and UE builds the core with `/fp:fast` by default.
  - **`Open3DStreamCore` is built with precise floating point** (`FPSemantics = Precise` in its
    `Build.cs`), as the CMake build of the core already is. UE's default on MSVC is `/fp:fast`,
    which lets each build reorder and contract FP math differently.
  - **Both ends round the predicted reference to float32** (`O3DS::RoundPoseToFloat`) before
    using it, so predictions a few double ulps apart almost always give the same reference;
    one next to a float rounding boundary is one float step off, and a full Subject (every
    `FullSyncIntervalSeconds`) resets both ends.
  - Not done: rewriting the predictors without transcendental functions, or a CI gate comparing
    MSVC and GCC output of `DeterminismProbe`. The plugin is Win64-only, both ends normally run
    the same build, and the full sync bounds any divergence; the probe stays a diagnostic,
    since MSVC and glibc may legitimately differ in the last bits of `sin`, `cos` and `acos`.
  - No wire change. Tests: `core.residual_codec_tests`
    `ResidualReference_RoundingAbsorbsUlpDifferences` (one-ulp differences give the same
    reference in at least 99.9% of channels).

- **A full sync now counts as sent for later updates** (found by `apps/QuantEval`, CORE-12).
  `Subject::Serialize` did not mark translation, rotation and scale as sent, so the next
  updates were measured against the values sent before the full sync. A value that returned
  near one of those was skipped as unchanged, and the receiver kept the full sync's value: up
  to 1.03 degrees of rotation error on the synthetic sharp-turn take, in every delta encoding
  (plain, quantized, full precision). Test: `core.model_tests`
  `FullSyncMarksValuesSent_SoAReturnToAnEarlierValueIsResent`.

- **Residual rotations stay unit quaternions, and both ends' histories agree** (CORE-13).
  Rotation residuals were added component-wise and never normalized, so the decoded quaternion
  drifted from unit length, and with it the predictor history on both ends. The encoder and
  the decoder now share one reconstruction (reference plus the float residual, normalized),
  which the encoder commits and the decoder applies.
  - The encoder encodes the actual rotation in the reference's hemisphere, so q and -q (the
    same rotation) are neither a large residual nor a forced resend. The plain delta path's
    `TransformRotation::delta()` is sign-aware for the same reason.
  - Curves: the encoder commits `refCurve + residual` in float, the value the decoder
    computes, instead of the exact value (in float, `(a - r) + r` is not always `a`).
  - Residual frames are not changed on the wire; a decoder from before this change does not
    normalize, which no released build depends on (protocol 2 is unreleased).
  - Tests: `core.residual_rotation_tests` (3000 frames without keyframes: unit norm, bounded
    error, curves; a sign flip is not resent on either path), mutation-checked.

- **One forged or corrupted `tx_seq` no longer blackholes a sequenced stream** (CORE-15).
  `ReorderGate` holds a frame more than `Config::max_forward_jump` (default 4096) ahead of the
  last applied seq as an unconfirmed candidate; it is applied only when the next frame
  confirms it (same epoch, seq + 1). The gate then releases what it buffered, re-baselines and
  counts the skipped range as lost, so a legitimate stream resuming after a long outage loses
  at most one frame of latency. Before, such a frame became the baseline at its gap timeout
  and every later legitimate frame was dropped as stale (0 of 90 delivered in the review's
  PoC); the UE sender has stamped `tx_seq` since #341, so this was live. An unconfirmed
  candidate that is replaced counts as `stale_dropped`. The CRC half of CORE-15 (`PeekMeta`
  checks the CRC) was done in #335. Tests: `core.reorder_gate_tests`
  `ReorderGate_ForgedForwardJump_DoesNotBlackholeTheStream`, `_ConfirmedForwardJump_Rebaselines`,
  `_UnconfirmedJumpCandidates_AreReplacedAndCounted`.

- UDP fragment reassembly (`src/o3ds/udp_fragment.*`, WP-S2) is hardened against hostile or malformed datagrams: fragments that disagree with a message's first fragment are rejected (previously a heap overflow), in-flight state is bounded (8 messages, 16 MiB by default) with age-based expiry, message ids use wrapping comparison, messages are keyed per sender, rejected fragments no longer yield empty frames, and a use-after-free in `UdpMapper::getFrame` is gone.
- UE UDP receiver: `Poll()` is bounded per call (1024 datagrams / 8 MiB), the receive buffer is always 65,507 bytes regardless of `udp.maxdatagram`, and receive scratch buffers are reused.
- Receiver: renamed bones are republished. The skeleton cache now keys on bone names as well as parents, and a full descriptor always rebuilds it, so a rig swap with the same hierarchy no longer keeps the old names (WP-S4, RCV-4).
- Receiver: each packet publishes only the subjects it carried. Subjects missing from a packet are no longer re-pushed with their last pose, so inactive subjects now time out (RCV-5).
- Receiver: several senders on one channel no longer interfere. Each sender gets its own parse state, reorder gate, clock estimator and timestamp ordering, found by the subject names it sends. Before, one sender's full descriptor deleted the others' subjects, and their sequence numbers, epochs and clocks were mixed (RCV-5).
- Receiver: the LiveLink subject is created only on the first push of a session, and only if LiveLink doesn't already have it. Hierarchy or curve changes re-push static data only, so user subject settings are kept (RCV-7).
- Receiver: with render-ahead enabled, one predicted frame is pushed per real frame instead of the same future frame on every tick (RCV-10).
- A transform sent without a name no longer shifts the parent of every later bone. The core keeps it under a placeholder name (`o3ds_unnamed_<index>`), and the receiver treats a null transform as a malformed frame instead of skipping it (RCV-14).
- Receiver: a legacy-path silence or timestamp-jump reset no longer wipes the reorder gate, clock estimator and concealment state. Stopping the transport now also clears the bone-name cache (RCV-34).
- NNG receiver: a mocap frame wrapped in a unified message is passed to the consumer without the 20-byte header, as the TCP and UDP receivers already did. It used to fail to parse (TRB-37).
- Audio and FFI lifetime (WP-S5; design in the ADR 0007 addendum). Audio sinks no longer hold a reference to their sender. Each sender shares a small publish state with its sinks and closes a lifetime gate at the start of `Stop()`, so a sink kept alive by the capture component returns false instead of touching a destroyed sender, socket, LiveKit track or client (TRF-1, TRB-30, TRB-35). A sink created before a `Stop()` stays inactive after the next `Start()`.
- TCP, UDP, NNG and MoQ senders encode audio on the audio thread into sink-local buffers and hand the bytes to the transport worker through a lock-free queue. The audio thread no longer takes the socket lock, and UDP audio is sent from a new audio worker thread instead of the audio thread (TRB-10). The worker's wake event now lives as long as any sink that can trigger it (TRB-12).
- Each audio sink has its own encoder per stream label, created from the configuration at sink creation. Creating a sink no longer reconfigures an encoder that another thread is using (TRB-11, TRF-10). The WebRTC sink converts PCM in a per-call buffer with rounding instead of truncation (TRF-40).
- Receivers decode Opus with one decoder per `(SourceGuid, StreamLabel)`, so interleaved streams no longer corrupt each other (SHR-15).
- MoQ, NNG (sender) and WebRTC (sender) FFI callbacks receive an opaque token instead of an object address. A callback that arrives after its owner is gone does nothing (TRF-12).
- The receiver's audio sink holds a snapshot of the audio defaults instead of a back-reference to the LiveLink source, and a frame delivered off the game thread is forwarded to the game thread before the source is pinned (RCV-1). The WebRTC receiver reads its audio sink under a dedicated lock.
- The sender audio capture component hands its audio and capture threads an immutable parameter snapshot, and each producer has its own scratch buffer; they no longer read the component (SND-6). The submix listener is unregistered from the submix it was registered on, and registering it again first removes the old registration (SND-7).
- `FO3DAudioBus` is game-thread-only and checks it; publishing with no listener returns early (SHR-10).
- WebRTC (WP-S7): auto-fetch token mode now connects. The transport tracks a pending connect separately from the token and connects on the next `Tick()`/`Poll()` after the token arrives (TRF-3). Fetch results are stored by the token manager and read on the game thread; the HTTP callback no longer writes transport members (TRF-15).
- WebRTC: refreshed tokens are passed to LiveKit with `lk_refresh_token`. If the receiver's refresh call fails it reconnects with the new token; the sender keeps its session and uses the new token on its next connect (TRF-23). An expired token is logged once instead of every frame.
- WebRTC: token fetch callbacks and retries hold the fetcher's state weakly instead of `this`, retries use the core ticker instead of the `GWorld` timer manager, completion delegates are unbound before a request is cancelled, and the 30 s fetch timeout is enforced (TRF-24).
- WebRTC sender: `Send(SubjectList)` serializes the caller's list once. It no longer copies the caller's transform pointers into a pooled subject, which could delete them twice on a failed send (TRF-4). The serializer pool is gone (TRF-19).
- WebRTC sender: the estimated pending-frame counter no longer drops frames or logs warnings on a healthy link. A send fails only when `lk_send_data_ex` reports an error (TRF-5).
- WebRTC: audio track names, data channel labels, URLs and tokens are converted to UTF-8 with a converter that lives until the LiveKit call returns (TRF-2). The receiver decodes labels and track names as UTF-8, so non-ASCII subject names match on both sides, and the CRC-keyed label cache is removed (TRF-31).
- WebRTC receiver: only the labeled data callback is registered. The unlabeled callback is registered only if the labeled one cannot be, so a packet is no longer queued twice or under a phantom `default` subject (TRF-16).
- WebRTC receiver: LiveKit callbacks receive an opaque registry token instead of the receiver's address, and the state they touch moved into a separate object. This removes the WP-S5 exception for the receiver. The receiver no longer logs part of the token.
- WebRTC: each sender and receiver uses its own LiveKit identity (`sender-<pid>-<id>`, `receiver-<pid>-<id>`), so two in one process no longer disconnect each other (TRF-25).

- UE sender (WP-S3): bone names and parents are correct after Stop/Start,
  after a details-panel edit during PIE, and after a subject rename. Each
  frame now carries its skeleton descriptor, and a frame whose bone count
  does not match it is dropped with a rate-limited warning instead of being
  padded with empty names and parent 0 (SND-1).
- UE sender: quantized translations stay correct across full syncs,
  including for receivers that join mid-stream (SND-2).
- UE sender: in residual and quantized modes, curve values no longer land on
  the wrong curve names when the curve set changes at the same count, and
  per-frame curve filtering no longer forces a full sync every frame
  (SND-3).
- UE sender: a curve that returns to zero is sent once as 0, so receivers no
  longer hold its last non-zero value (SND-4).
- UE sender: at a tick rate close to `CaptureRateHz` (default 60 Hz) the
  sender now captures every tick instead of about half of them (SND-5).
- UE sender: changing the encoding mode, residual predictor, keyframe
  interval or quantization ranges during capture takes effect on the next
  frame with a full sync (SND-14).
- UE sender: `StartCapture()` with no valid mesh and audio disabled no
  longer leaves a transport and serializer running. The reason is available
  from the new `GetLastStartCaptureError()` (SND-19).
- UE sender: curve include/exclude patterns are ignored while curve
  filtering is disabled, and pattern edits apply on the next frame
  (SND-20).

- TCP receiver (WP-S6): every frame in a read is delivered. The receiver used to keep only the first complete frame and discard the bytes after it, so frames were lost whenever TCP coalesced them, for example during a burst or with audio and mocap interleaved (TRB-1). Frames already buffered are delivered before the socket is read again.
- TCP receiver: after garbage or a bad header it skips to the next frame header in one pass instead of dropping one byte per poll (TRB-8). A header announcing a frame above `tcp.maxframe` is rejected and counted in `DroppedFrames`, and the buffer grows only as bytes arrive and shrinks after a large frame (TRB-9).
- TCP receiver: the reconnect backoff now grows from 0.5 s to 5 s. It was reset on every attempt and stayed at 0.5 s (TRB-4). It resets once a connection delivers data. A connect that is still pending after `tcp.connecttimeout` seconds is abandoned and retried, so an unanswered connect no longer leaves the receiver in the connecting state forever (TRB-5). A sender that closes or restarts is noticed on the next poll instead of after the idle timeout.
- TCP sender: a partial send or a full socket buffer no longer drops the client. The worker waits for space and finishes the frame, and drops the client only on a socket error or when a frame makes no progress for `tcp.stalltimeout` (TRB-2). A frame is never left half-written on a connection that stays open.
- TCP sender: accepting, sending and closed-peer detection moved to the worker thread, which owns the client socket. The game thread no longer takes a socket lock that the worker held during sends. A receiver that closes its connection is noticed within about 250 ms, so a reconnecting receiver no longer waits in the listen backlog until a send fails (TRB-6).
- TCP sender: an idle sender writes a keepalive every second, so receivers no longer reconnect every `tcp.timeout` seconds while nothing is being sent (TRB-6).
- TCP sender: `Start()` creates the listen socket before starting the worker, so a failed bind or listen no longer leaves a worker thread running. `Stop()` keeps the socket subsystem, so `Stop()` then `Start()` works without `Initialize()`. The TCP receiver behaves the same way (TRB-13).
- TCP transport: `tcp.timeout` set in the receiver's transport options now reaches the receiver. It was stored but never passed on.
- MoQ (WP-S8): after a dropped connection and a reconnect, the sender
  announces its namespaces again. Each connect attempt now uses a new
  moq-ffi client, and the session's announce cache belongs to that client,
  so a reconnect used to skip the ANNOUNCE and publish on a namespace the
  relay did not know (TRF-8).
- MoQ: the send worker no longer copies publisher handles while the game
  thread resets them. Both sides go through a lock, and the worker publishes
  on its own snapshot (TRF-9).
- MoQ: a connect attempt always ends. When `moq_connect` returns an error
  without a FAILED callback, the session reports FAILED itself, and an
  attempt that has not finished within the new `connect_timeout` option
  (default 15 s) is abandoned and retried on a new client. The sender and
  receiver used to stop retrying for good in both cases (TRF-11).
  `moq_connect` also no longer holds a lock that `Disconnect()` needs, so
  stopping during a slow connect no longer blocks the game thread.
- MoQ: FFI callbacks reach the game thread through a queue drained by a
  core ticker instead of a dedicated dispatcher thread. The module stops it
  before unloading moq-ffi, drops callbacks that arrive afterwards, and no
  longer restarts it lazily during shutdown (TRF-13).
- MoQ receiver: a failed subscribe is retried with capped, jittered
  exponential backoff instead of on every `Poll()` (TRF-20). Reconnects use
  the same backoff with jitter.
- MoQ receiver: audio is decoded with the codec written in each frame's
  header. The receiver used its own codec setting, so every frame failed
  when it differed from the sender's (TRF-37).
- MoQ: `moq_last_error()` is read only on the thread of the call that
  failed, right after it, and its text is kept with the connect error. The
  connection callback no longer reads it, since that thread's value belongs
  to a different call. The `catch (...)` around `moq_connect` is removed: it
  cannot catch a Rust panic, which moq-ffi already converts into an error
  result (TRF-39).

- Loopback: `SendSerialized()` and `Send()` return false before `Start()` and
  after `Stop()`. They used to queue frames on an initialized sender that was
  not running. Its stats counters are now updated under a lock, so concurrent
  senders no longer lose updates or make `GetStats()` go backwards (WP-T2
  conformance suite).
- UDP: `Start()` after `Stop()` works again without `Initialize()`, as it does
  for TCP. `Stop()` cleared the socket subsystem, so the restart failed
  (WP-T2 conformance suite).
- WebRTC: an address with a port, such as `127.0.0.1:7880`, now gets `ws://`
  like the bare host. Only the host part is compared with the localhost list,
  which also accepts `[::1]`. It used to get `wss://`
  (`Open3DBroadcast.Transport.WebRTC.Token.SenderAutoFetchConnects`).
- Receiver: the unused `LastObservedSubjectName` field is removed. Audio
  metadata falls back to the stream label, which is what
  `FinalizeAudioMeta` already did (RCV-2, ADR 0006 Q6).

- NNG: the send and receive buffers are now set as message counts (1024), which is what
  NNG expects. The sender passed a byte count with the wrong type, so the call failed
  silently and a pub socket kept its small default queue, dropping frames from any burst
  (TRB-36, found by the new NNG conformance round-trip test).
- NNG fixes (WP-S11):
  - Sender: a worker thread owns the socket while the sender runs. `Start()` opens it
    before the worker exists, the worker closes and reopens it, and `Stop()` closes it
    after joining the worker. `Tick()` no longer reopens it from the game thread, which
    could free the socket while the worker was sending (TRB-33). `Initialize()` now stops
    a running sender first.
  - Sender: when NNG returns `NNG_EAGAIN` (no peer ready, or its send buffer is full) the
    oldest queued frame is dropped and counted in `DroppedFrames`. It used to be put back
    at the tail of the queue, which reordered frames, spun the worker while no peer was
    connected and replayed a stale backlog on reconnect (TRB-34).
  - Sender: `NNG_OPT_SENDTIMEO` is no longer set. Every send is non-blocking, so the
    30-second timeout never applied (TRB-36).
  - A host in the `Uri`, its `?host=` query or the stream id is used when the `host`
    option is empty. The default host used to win every time (TRB-39).
  - Mode and role defaults and allowed combinations live in one place (`NngHelpers`).
    Pair defaults to listen on the sender and dial on the receiver; the receiver module
    used to make both ends listen. The receiver's "Pull (client dial)" now dials, and
    the sender has a new "Push (listen)" choice; push and pull used to be forced to dial
    and listen (TRB-40).
  - Receiver: `NNG_OPT_RECVMAXSZ` is set to the 50 MiB cap, so NNG's smaller default no
    longer drops large frames before `Poll()` sees them. An audio frame is counted once in
    `FramesReceived`, not twice. Pipe callbacks get an opaque token instead of the
    receiver's address. A dialing socket reads as connected only after a pipe event, not
    right after the non-blocking dial (TRB-42).
  - Open, listen, dial, parse and send failures, and a full send queue, are logged at
    Warning (rate-limited where they repeat). Drops while no peer is ready are logged at
    Log, at most every 2 s. Connection changes are logged at Log (TRB-43).

- Audio codec (WP-S10). A frame's codec label now always matches its payload.
  When Opus is compiled out (every platform but Win64 with `opus.lib`), cannot
  run at the stream's format (for example 44.1 kHz or more than 2 channels), or
  fails, the frame is sent as PCM16 and labelled PCM16. It used to be labelled
  Opus while carrying PCM16 (SHR-1).
- Opus is now actually used when selected. Capture buffers of any size are
  collected into exact 20 ms Opus frames, so one buffer yields zero or more
  packets, each stamped with the capture time of its first sample. The first
  encode error no longer switches the stream to PCM16 for good: failures are
  counted and logged at Warning (throttled), the packet is sent as PCM16, the
  encoder is recreated after 3 failures in a row, and a failed initialisation
  is retried (SHR-2).
- Opus: encoder settings (rate, channels, frame duration) are validated,
  `opus_encoder_ctl` results are checked, the encoder's packet buffer is the
  4000 bytes libOpus recommends, and the decoder accepts 120 ms packets
  (SHR-31).
- Audio parsing range-checks untrusted metadata: 1 to 8 channels (1 or 2 for
  Opus), a known sample rate (Opus rates for Opus), a finite timestamp, and
  stream label and subject names of at most 256 bytes (SHR-8).
- Performance metrics: transport counters live in heap entries that never
  move, so registering a new transport name no longer invalidates pointers
  other threads write through (a use-after-free). Rolling averages and peaks
  use compare-exchange, so concurrent updates are not lost and a peak never
  goes down. `o3d.DumpMetrics` copies the counters and logs without holding a
  lock (SHR-3, SHR-17, SHR-26).
- UE sender: the audio stream label is the pose subject name (sanitized, or
  generated as World/Actor/Component), and it follows renames. It used to be
  the raw `SubjectName`, or `o3ds:audio` when that was empty (SND-16).
- UE sender: audio resampling keeps its state across capture buffers, so the
  output length no longer drifts and there is no discontinuity at buffer
  boundaries, and it low-pass filters (8th-order Butterworth at 0.45 x the
  output rate) before downsampling instead of aliasing (SND-21).
- UE sender: the submix tap is registered only while an audio sink is bound,
  so a disabled or unbound audio path no longer processes every audio buffer
  (SND-28).
- Audio send path allocates and copies less: PCM16 is converted straight into
  the frame, Opus packets are encoded into a reused buffer, the unified
  envelope is written in place in front of the audio payload, decode scratch
  buffers keep their allocation, and the audio bus no longer copies each
  frame (SHR-18).

### Changed

- **VP8 is the default video codec; H.264 is opt-in** (WP-VC7, [ADR 0016](docs/adr/0016-video-over-moq.md) Amendment 1; maintainer, 2026-12-02). This reverses ADR 0016's Q2 (option D2): encoding H.264 on NVIDIA and AMD goes through the engine's NVCodecs and AMFCodecs, whose vendor SDK terms put codec licensing on the developer (counsel question W1), so 1.0 does not choose H.264 for the user. The capture component's **Codec** (and **Get Capture Stats**' codec before a stream binds) now defaults to **VP8**, encoded in software by LibVpx from read-back CPU frames; `FO3DVideoEncoderConfig`, `FO3DVideoEncodingSettings`, `FO3DVideoEncoderCapability` and `FO3DVideoAccessUnit` default to VP8 too. WebRTC's `webrtc.video_codec` = `auto` (still the option's default) now always resolves to VP8, through libwebrtc's software encoder, even where a hardware H.264 encoder is registered; `h264` sends H.264 through the host encoder as before. H.264 stays fully available when chosen, AV1 and VP9 are unchanged, and video stays off unless a capture component is added. A capture component saved with **Codec** left at its default now sends VP8; one saved with H.264 chosen keeps it (no enumerator moved). No wire change: the codec byte already carries VP8 (6), so no version bump. Tests: 3 more (`Open3DBroadcast.Video.CaptureComponent.DefaultsToVP8`, `.Video.EncodingSink.DefaultsToVP8`, `.Transport.WebRTC.Video.Sender.AutoIsVP8WithHostH264`); `.Transport.WebRTC.Video.Sender.HostEncoderEncodesAndDelivers` now sets `h264`. The `plugin` test floor rises by 3, to 686. Not verified: the UE build and the automation tests (no UE in the environment that made the change); the CPU cost of VP8 at 1080p30 as the default (ADR 0016 V4).

- **NNG moves from `v1.3.2` to `v1.12.5`** (`437a5f74`, the latest 1.x release). The `thirdparty/nng` submodule (core tests, Repeater, `docker/Dockerfile.repeater`) and `NNG_TAG`/`NNG_COMMIT` in `.github/workflows/build-nng.yml` point at it; the workflow drops `-DCMAKE_POLICY_VERSION_MINIMUM=3.5`, which only NNG 1.3's old `cmake_minimum_required` needed (1.12 requires CMake 3.15). The plugin's `Source/Open3DTransportNNG/ThirdParty/nng/` gets the `v1.12.5` headers (new: `supplemental/util/idhash.h`) and `LICENSE.txt`; `lib/Win64/nng.lib` is the `v1.12.5` build from `build-nng.yml` [run 46866863648](https://github.com/lifelike-and-believable/Open3DBroadcast/actions/runs/46866863648) (MSVC toolset 14.44, SHA256 `DF164EFF…F961`, no `mbedtls_` symbol), with its README provenance from that run's `build-info.json`. Code: `nng_setopt(..., NNG_OPT_SUB_SUBSCRIBE, ...)`, deprecated in 1.12 (`NNG_DEPRECATED`, a GCC/Clang warning), becomes `nng_socket_set` in `src/o3ds/subscriber.cpp`, `src/o3ds/async_subscriber.cpp` and the plugin's `NngReceiver.cpp`; Non-blocking receives and sends behave as before: since 1.4.0 `nng_recvmsg` and `nng_sendmsg` turn a non-blocking timeout into `NNG_EAGAIN` whenever `NNG_FLAG_NONBLOCK` is set, where 1.3.2 did so only when it was the only flag, and every call site here passes `NNG_FLAG_NONBLOCK` alone or goes through `nng_recv`, which strips `NNG_FLAG_ALLOC` first. No wire change (the SP protocols are unchanged), so there is no Schema/Protocol entry. Not verified: NNG between two machines.

- **MoQ is labelled Experimental in the editor** (WP-F9, FAB-12; ADR 0002 §4). The sender's and the LiveLink source's transport pickers show **MoQ (Experimental)**; the registered name stays `MoQ`, so levels, Blueprints, presets and settings that store it are unchanged. The first MoQ sender or receiver a process creates logs one Warning, `MoQ transport is Experimental: draft-ietf-moq-transport-18; relays must speak draft-18`, and later ones log nothing. USER_GUIDE's MoQ section quotes it. Transport API: `FO3DTransportRegistry::GetDisplayName(FName)` returns a descriptor's `DisplayName`, or the name when it has none or is not registered; the pickers use it. A new non-virtual member only, so `O3D_TRANSPORT_API_VERSION` is unchanged (ADR 0007 item 2). Tests: `Open3DBroadcast.Shared.TransportRegistry.DisplayNameFallsBackToName`, `Open3DBroadcast.Transport.MoQ.Label.PickerShowsExperimental` and `.WarnsOnceOnFirstUse`; `Transport.Results.FailureCasesHaveCodes` and `Network.MoQ` now expect the Warning.
- **Descriptor URLs point at the Lifelike & Believable site** (FAB-13, FAB-14; maintainer, 2026-12-01). `Open3DBroadcast.uplugin`: `CreatedByURL` `https://www.lifelikeandbelievable.com/`, and a versioned `DocsURL` (`/plugins/open3dbroadcast/docs/1.0.0`); `SupportURL` stays on GitHub Issues. `DocsURL` names the docs version, so a release with new docs updates it. The WebRTC add-on gets no page of its own: WebRTC moves into the main plugin for 1.0 (ADR 0018).

- **Target.cs files get a UE 6.0 arm** (rule O3D-001): `ProjectSandbox.Target.cs` and `ProjectSandboxEditor.Target.cs` use `BuildSettingsVersion.V9` and `EngineIncludeOrderVersion.Unreal6_0` under `#if UE_6_0_OR_LATER`, so the host project builds on the UE 6 preview (UBT refuses the V7/`Unreal5_8` settings there). UE 6 is not declared supported (ADR 0014 is unchanged). UE 5.7 and 5.8 builds are unaffected: the arm is only taken when `UE_6_0_OR_LATER` is defined. Verified on UE 6 only through the spike run 46581742111 (branch `claude/ue-5.9-6.0-spike`: `ProjectSandboxEditor` built 67 actions, no warning, no engine relink); CI does not build 6.0 yet.

- **MoQ moves to draft-ietf-moq-transport-18** (maintainer decision; ADR 0002 and ADR 0004 addenda, 2026-11-30), to use Cloudflare's hosted relay. **Breaking** for anyone on a draft-07 relay: the two drafts do not interoperate.
  - **Build check:** the module registers MoQ only when `moq_ffi.dll` reports the IETF Draft 18 build (`moq_version()` contains `(IETF Draft 18)`); otherwise it logs `MoQ transport not registered: MoQ FFI build mismatch ...` naming the build feature `with_moq_draft18`.
  - **New option `relay_token`** (**Relay Token**, sender and receiver): a credential (ADR 0004), like `webrtc.token`. It is kept in the credential store or the environment variable `O3DB_MOQ_RELAY_TOKEN`, never in a level, Blueprint, ini file or LiveLink preset, and the plugin does not write it to its logs or UI (what moq-ffi itself prints is not covered yet). The transport appends it to **Relay URL** as the URL path when it connects, which is how Cloudflare's relay takes its relay connection token (`https://draft-18.cloudflare.mediaoverquic.com/<token>`). With a token set, a Relay URL that has a path, query or fragment is refused (`InvalidConfig`). Connect errors from moq-ffi are logged with the URL, the token and the URL's path redacted.
  - **Logs redact URL paths:** `O3DRedact::Url` now replaces the path of a URL that has a scheme with `/<redacted>` (an empty path or `/` is kept), so a token pasted into Relay URL is not printed by the MoQ logs, `FO3DTransportConfig::ToDebugString` or the LiveLink source's machine name. This applies to every transport's logged URLs (for example a LiveKit `/rtc` path or a token endpoint's path). Strings without `://` (stream ids, namespaces) keep their path.
  - **Sessions the relay ends are noticed, with the reason.** The Draft 18 moq-ffi reports a session that ends on its own after it connected (relay restart, network loss, a relay token the relay refuses a moment after connecting). The transport used to ignore that: it stayed Connected, sent nothing and never reconnected. It now goes to Reconnecting with moq-ffi's reason (`Session ended: ...`, redacted), releases its publishers or subscribers and reconnects with backoff. A session that ends less than 10 seconds after connecting counts as a failed attempt, so the delay keeps growing (up to 10 seconds) instead of restarting at half a second; the reported reason then says that the relay ended the session right after connecting and that the usual cause is a missing, wrong or expired Relay Token.
  - **A namespace the relay refuses is retried.** `moq_announce_namespace` no longer waits for the relay, so a refusal (a subscribe-only token on a sender) shows when the publisher is created or when it publishes. The sender drops that publisher, announces again and creates a new one, per track and with backoff, without disconnecting, and logs `MoQ relay refused publishing to <namespace>: <reason>; the relay token may be subscribe-only` (rate-limited). Before, every frame was a send error for the whole session while the status said Connected.
  - **Datagram mode has a size limit.** moq-ffi refuses a datagram payload over 1127 bytes; most skeleton frames are larger. The sender logs one error with the frame size and the limit and counts each refused frame as a send error and a dropped frame. Use **Delivery Mode** Stream for such frames. (The draft-07 build returned OK for them and the track then stopped delivering.)
  - **Options moq-ffi always rejects are caught in `Initialize`.** Empty namespace fields are removed (`/mocap//stage/` is `mocap/stage`, on the sender and the receiver alike). `InvalidConfig`: a namespace with more than 32 fields; a Relay Token that is not one URL path segment of plain printable ASCII (no `%`, nothing the URL would escape) or that makes the path longer than 1024 bytes; a Relay URL whose own path has an empty segment, a `%` or more than 1024 bytes. **Breaking** for a namespace typed with a leading, trailing or doubled `/`: it now names the track without the empty parts, which is what the other end must use too.
  - **moq-ffi v0.2.0.** `moq_ffi.dll`, its import library and `moq_ffi.h` are now release `v0.2.0` of moq-ffi (commit `2b25bd1`, built on `moq-transport` 0.17.1 from crates.io instead of the moq-rs draft-07 branch), byte-identical to the release assets; the hashes, build details and two known issues of that release are in `Source/Open3DTransportMoQ/ThirdParty/moq-ffi/README.md`. `ProjectSandbox/External/moq-ffi` points at the same commit. Every function, enum and callback type the module binds is unchanged. The licence notices are now generated (`cargo tree` for the 103 linked crates, `cargo about` for the texts in the new `CRATE_LICENSES.md`) instead of recovered from the binary; open for ADR 0002 G3: the mlkem-native attribution and where the OpenSSL/SSLeay acknowledgement must appear.
  - **moq-ffi v0.2.1.** The vendored binary moved on to `v0.2.1` (commit `2922b81`, same C API, same linked crates and licence texts; hashes in the vendored README). In stream mode the payloads a track publishes within 20 ms become one MoQ group on one QUIC stream: they arrive in order, and a burst published back to back arrives whole, also as a subscription's first data (with `v0.2.0` the relay cut it to its newest 8 payloads, so control cues sent in a reconnect burst could be lost). A stream reset loses the rest of its group; a payload cut off by a reset is no longer delivered truncated; a subscriber drops a payload over 16 MiB with a warning.
  - **moq-ffi v0.2.2.** The vendored binary moved on to `v0.2.2` (commit `8988191`, same C API, same linked crates and licence texts: `Cargo.lock` is byte-identical to `v0.2.1`'s; hashes in the vendored README). A `moq_connect` that times out (30 s) now returns `MOQ_ERROR_TIMEOUT` instead of `MOQ_ERROR_CONNECTION_FAILED`, with the same message text; the plugin maps both codes to text only, so nothing changes for users. `moq_subscribe_announces` keeps accepted announcements alive (the plugin does not call it), and the `moq_ffi.h` doc for `moq_connect` says which code a timeout returns. moq-ffi's own live relay tests pass against Cloudflare's draft-18 relay (18 of 18 on Windows and on Linux in the `v0.2.2` release run).
  - **moq-ffi v0.2.3: no OpenSSL licence term.** The vendored binary moved on to `v0.2.3` (commit `2306053`, same C API and `moq_ffi.h`; hashes in the vendored README). It changes only `Cargo.lock`: `aws-lc-rs` 1.15.1 → 1.19.0 and `aws-lc-sys` 0.34.0 → 0.47.0. AWS-LC relicensed its OpenSSL-derived code to Apache-2.0, and `aws-lc-sys` 0.47.0 declares `ISC AND (Apache-2.0 OR ISC) AND Apache-2.0 AND MIT AND BSD-3-Clause AND (Apache-2.0 OR ISC OR MIT) AND (Apache-2.0 OR ISC OR MIT-0)`, with no `OpenSSL` term, so the OpenSSL/SSLeay advertising clauses no longer apply to `moq_ffi.dll` and counsel question L2 (MoQ gate G3) is resolved. `CRATE_LICENSES.md` and `THIRD_PARTY_NOTICES.md` are regenerated from `v0.2.3`, and `Build/moq-ffi-about/about.toml` no longer accepts the OpenSSL licence, so a dependency that brings it back fails the generation. `AWS-LC-LICENSE.txt` is now the crate's `aws-lc/LICENSE` (0.34.0's root `LICENSE`, vendored before, lacked the mlkem-native section); the new `JITTERENTROPY-LICENSE.txt` carries the jitterentropy copyright lines of the 0.47.0 sources (Stephan Mueller to 2025, Joshua E. Hill 2021 - 2025), which the shipped notice gave only as "Stephan Mueller 2017 - 2021". s2n-bignum is still not linked on Windows (checked in `aws-lc-sys` 0.47.0's build script and CMake files, and in the DLL). The import library changes only in the AWS-LC prefix of the nine jitterentropy exports. moq-ffi's own live relay tests pass against Cloudflare's draft-18 relay (18 of 18 on Windows and on Linux in the `v0.2.3` release run).
  - **Ordering corrected in the docs.** MoQ's stream mode was described as delivering every frame in order. It does not: with `v0.2.0` each object travelled on a QUIC stream of its own, and objects published 20 ms apart arrived swapped through Cloudflare's relay (ADR 0005 Q5, answered); with `v0.2.1` that holds across 20 ms groups. The transport stays rated unreliable. Mocap is reordered by the receiver (16 frames or 50 ms); audio packets play in arrival order (a swap is a short click); control events fire in arrival order, values and clears are version-checked. USER_GUIDE ("Ordering over MoQ"), the module README, the comparison and the Delivery Mode tooltip say so.
  - **A publish on an ended session is not a refused namespace.** `moq_publish_data` returns `MOQ_ERROR_NOT_CONNECTED` once the publisher's session has ended, which can reach the sender's worker before the session's end reaches the game thread; the sender no longer drops the publisher and blames the relay token for it.
  - **O3DS protocol unchanged:** protocol 2 and `O3DS_VERSION_TAG` 1.1.0 stay; only the MoQ carrier changes, so no Schema/Protocol entry.
  - **Migration:** move every sender and receiver to a draft-18 relay at the same time (for Cloudflare: create a relay under Media > Realtime > MoQ Relay, set **Relay URL** to `https://draft-18.cloudflare.mediaoverquic.com` and put the publish-and-subscribe token in **Relay Token** on senders, either token on receivers). A self-hosted relay must be upgraded to draft-18.
  - Tests: `Open3DBroadcast.Transport.MoQ.FfiVersion.*` (3), `.RelayToken.*` (5), `.SessionEnd.*` (6), `.Publisher.*` (4), `.Options.RelayTokenIsSecret` and four more `.Options.*`, `Open3DBroadcast.Shared.Secrets.RedactUrlPath`; `Open3DBroadcast.Shared.Secrets.RedactUrl` updated for the path change. The network tests (`Open3DBroadcast.Network.MoQ.*`) read an optional `O3D_MOQ_RELAY_TOKEN`, which the nightly passes from a repository secret of the same name. Not verified: a live run of the plugin against Cloudflare's draft-18 relay (moq-ffi's own live suite passes against it: 18 of 18 in the v0.2.1 release run, on Linux and Windows).
- **mlkem-native gets its licence entry** (FAB-11, MoQ gate G3 in ADR 0002): `moq_ffi.dll` links
  mlkem-native through AWS-LC, whose vendored LICENSE does not cover it. The plugin takes the MIT
  option of its `Apache-2.0 OR ISC OR MIT` terms and ships the text as
  `Source/Open3DTransportMoQ/ThirdParty/moq-ffi/MLKEM-NATIVE-LICENSE.txt`. G3's other open part,
  where the OpenSSL/SSLeay acknowledgement appears, is still for counsel.

- **The Fab zip carries `CHANGELOG.md` and checks its licence index** (WP-F8 for the changelog, ADR 0009
  item 5; WP-F5 for the licence index, ADR 0002 section 5): `fab-package.py` copies the repository's `CHANGELOG.md` into the plugin
  root and `Config/FilterPlugin.ini` lists it. The script now also fails when a prebuilt binary
  in the package has no entry in the plugin's `THIRD_PARTY_LICENSES.md`, or an entry names one
  that is not shipped; entries are backticked plugin-relative paths in the new "Shipped
  binaries" column of its section 3 table. Not done: assembling that file from per-module
  fragments. `fab-package.py --self-test` covers both checks and runs in the Fab zip workflow.

- Logging moves off `UE_LOG` and `UE_CLOG`, which UE 6.0 deprecates for `UE_LOGF` and `UE_CLOGF` (the plugins' UE 6 builds failed on 388 and 498 of these warnings under `-FailOnWarnings`). `UE_LOGF` takes a UTF-8 format string and exists from UE 5.8 only, so the 505 calls in both plugins (all modules, editor and tests included) now use `O3D_LOG` and `O3D_CLOG` from `Open3DShared/Public/O3DEngineCompat.h`: `UE_LOGF`/`UE_CLOGF` from UE 5.8, `UE_LOG`/`UE_CLOG` with `TEXT(Format)` on 5.7. Formats are plain `"..."` literals that name each string's width (`%ls` for `TCHAR*`, `%hs` for `char*`), which both engines read the same way. Log lines, verbosities and categories are unchanged, and so is the text they render, so no test expectation changes. `Build/Scripts/migrate-ue-log.py` did the conversion; run it again after a merge that brings in `UE_LOG` calls (`--check` reports them). The three `FString(Length, Ptr)` constructions UE 6.0 deprecates (`O3DAudioSerialization.cpp` and two in the WebRTC add-on) now use `FString::ConstructFromPtrSize`, which UE 5.7 already has. Not verified here: the UE 5.7 and 5.8 builds (CI builds both) and UE 6.0, which needs the spike workflow.

- **Opus is the engine's `libOpus`** (FAB-10, SHR-23). `Open3DShared` links Unreal Engine's own `libOpus` third-party module on Win64 (`AddEngineThirdPartyPrivateStaticDependencies`, as the engine's `Voice` module does; UE 5.7 and 5.8 both ship it as `libOpus/opus-1.3.1-12`) instead of the vendored `Source/ThirdParty/opus/`, which is deleted. That copy was an untagged development snapshot whose headers did not match the library, a shipped binary that needed its own licence and provenance record, and a second static Opus next to the engine's in a monolithic game link. `O3D_WITH_OPUS` is now 1 on every Win64 build and 0 elsewhere, as before when the library was present. `THIRD_PARTY_LICENSES.md` no longer lists an Opus binary. The Opus API the plugin calls (encoder and decoder create, `opus_encode_float`, `opus_decode`, the bitrate, VBR, complexity and lookahead controls) is declared in the engine's `opus.h` and `opus_defines.h`. Not verified here: the UE 5.7 and 5.8 builds and the Opus audio tests (CI builds and runs them).

- Workflow leftovers: `linux.yml` and `windows.yml` lose the `tag` input of their manual trigger, which nothing read (a manual run builds the ref it is started on, as before). The generated-header checks in `core-tests.yml` compare line endings too: the comment said the committed headers had CRLF, but `.gitattributes` stores them with LF, so `--strip-trailing-cr` hid nothing.

- **Licence files name Lifelike & Believable as the rights holder** (maintainer, 2026-12-01; FAB-9). `LICENSE` in the repository and in both plugins now says the work is © 2026 Lifelike & Believable, written by Athomas Goldberg, governed by the Fab End User License Agreement for the Fab package (the add-on: by the terms it was obtained under), and reproduces Open3DStream's MIT licence (© 2020–2024 Alastair Macleod) in full for the code derived from it. Alastair Macleod's licence moved unchanged to `LICENSE-Open3DStream.txt`, which `sync_o3ds_core.py` now copies into the core mirror (the mirrored file is byte-identical). `CreatedBy` in both descriptors is "Lifelike & Believable (Athomas Goldberg) and Open3DStream Contributors". Copies already published under the old MIT-only `LICENSE` keep that licence.

- FlatBuffers moves from v2.0.6 (`615616cb`, 2022) to v25.12.19 (`7e163021`), the newest release. v2.0.6 does not build on the `ubuntu-latest` image (ubuntu-26.04): its CMake 4 refuses v2.0.6's `cmake_minimum_required(2.8)` and its GCC 15 rejects v2.0.6's `stl_emulation.h`. v25.12.19 asks for CMake 3.8 and no longer builds itself with `-Werror` unless `FLATBUFFERS_STRICT_MODE` is on. What follows from it:
  - `src/o3ds_generated.h` and `src/o3ds_control_generated.h` are regenerated with flatc 25.12.19 (`flatc --cpp -o src src/o3ds.fbs`, `flatc --cpp -o src src/o3ds_control.fbs`); the schemas are unchanged. The generated headers now `static_assert` the FlatBuffers version they were made with. The plugin's core copy (`Source/ThirdParty/Open3DStreamCore`) is re-synced: new runtime headers, `flatbuffers/util.h` is no longer included by them and leaves the copy, and the module's own check in `Open3DStreamCoreModule.cpp` expects 25.12.19. `sync_o3ds_core.py` reads FlatBuffers' licence from `LICENSE` (the file was renamed from `LICENSE.txt` upstream; the text is unchanged).
  - CI: the core tests' Linux ASan/UBSan job runs on `ubuntu-latest` again (the pin added in #462 is removed). The FlatBuffers builds in `core-tests.yml` and `docker/Dockerfile.repeater` drop the `-Wno-stringop-overflow -Wno-stringop-overread -Wno-array-bounds -Wno-restrict` flags, which only kept v2.0.6's hard-coded `-Werror` from failing, and the MSVC jobs (`core-tests.yml`, `windows.yml`) drop `-DCMAKE_POLICY_VERSION_MINIMUM=3.5` for FlatBuffers. The fuzz and warning jobs stay on `ubuntu-24.04` for their own reasons; the warning count is unchanged (8).
  - No wire change: the 45 fuzz seed frames (keyframes, delta, residual and quantized updates, UDP fragments, TCP stream, control messages) serialize to the same bytes with both versions. Protocol version, `min_reader_version` and `O3DS_VERSION_TAG` (1.1.0, unreleased) are unchanged, so there is no Schema/Protocol entry.
  - Not verified here: the plugin build on UE 5.7 and 5.8 and the MSVC core build (CI builds both), and the Linux job on ubuntu-26.04.

- Two workflow actions with no Node 24 release are replaced by scripts. `ilammy/msvc-dev-cmd` (Node 20) becomes `Build/Scripts/Enter-MsvcEnv.ps1`, which runs `vcvarsall.bat` and writes the variables it changed to `GITHUB_ENV`; `core-tests.yml`, `windows.yml` and `build-nng.yml` (with `-Toolset 14.44`, as before) call it. `dhkatz/get-version-action` (Node 16) becomes a step in `linux.yml` and `windows.yml` that takes the version from the tag name; on a manual run its value is now the branch name where it was the full ref. No workflow action declares Node 20 or older any more.

- `nng.lib` is rebuilt from a pinned NNG tag and its provenance is recorded (#462). The library `Open3DTransportNNG` links was a 1.3.0 build with no recorded commit, build flags or date; it is now NNG `v1.3.2` (`32b12a31`), built by the new `.github/workflows/build-nng.yml` on the self-hosted runner (MSVC 19.44, the Visual Studio 2022 toolset, Release, `/MD`, TLS off), with the headers from the same build. `ThirdParty/nng/README.md` records the commit, toolchain, flags and workflow run. 1.3.1 and 1.3.2 are bug-fix releases (among them: `EADDRINUSE` is reported on Windows); no API or wire change. The `thirdparty/nng` submodule (core tests, Repeater) moves from the untagged `3fe63634` to the same `v1.3.2` commit, so the repository has one NNG pin. Not verified: NNG between two machines.

- The core tests' Linux ASan/UBSan job is pinned to `ubuntu-24.04` (#462), as the fuzz and warning jobs are. `ubuntu-latest` became the ubuntu-26.04 image: its CMake 4 refuses the FlatBuffers pin's `cmake_minimum_required(2.8)`, and its GCC 15 rejects the pin's `stl_emulation.h` (`-Wtemplate-body`), so the job failed on every PR.

- Workflow actions move to releases that run on Node 24, which ends the "Node.js 20 is deprecated" warnings for them: `actions/checkout` v7, `actions/upload-artifact` v7, `actions/download-artifact` v8, `actions/github-script` v8, `actions/setup-python` v7, `docker/build-push-action` v7.4.0, `docker/setup-buildx-action` v4.4.1, `docker/login-action` v4.8.0, `softprops/action-gh-release` v3.0.5, `microsoft/setup-msbuild` v3.0.0 and `dorny/paths-filter` v4.0.3 (third-party ones pinned by commit, as before). They need Actions Runner 2.327.1 or later. Two stay as they are because no Node 24 release exists: `ilammy/msvc-dev-cmd` (Node 20) and `dhkatz/get-version-action` (Node 16).

- The Windows CI jobs that ran on GitHub-hosted runners move to the self-hosted Windows runner (maintainer, 2026-11-30). The MSVC job of `core-tests.yml` now builds and tests the core with the toolchain that compiles it for the plugin; it cleans the submodules first, because that runner keeps its workspace, and it waits for the runner when a UE build holds it. The manual `build-webrtc.yml` keeps only its self-hosted Windows job; the `use_self_hosted_windows` input is gone.

- Docs name both supported engines (WP-V7; ADR 0014): the README, both plugins' READMEs and user guides, both `.uplugin` descriptions ("Unreal Engine 5.7 and 5.8, Win64 only"), the ProjectSandbox README (the project stays associated with 5.7; build 5.8 from its own worktree), the PR template and the Copilot agent files. The LiveLink one-client-per-process sentences are left for WP-V6.

- **UE 5.9 is a supported engine, and UE 5.7 no longer is** (maintainer, 2026-12-26; [ADR 0019](docs/adr/0019-ue-5-9-support.md)). The plugin supports UE 5.8 and 5.9; a project on UE 5.7 has to move to 5.8 or later. UE 5.8 is the main development engine: `ProjectSandbox.uproject` is associated with it, PR CI runs the full job on it and a reduced one on 5.9, and the nightly's flag-combination, Linux and Shipping game builds run on it. The nightly and the release build and test both engines in full, and a release has a plugin zip and a Fab zip for each (5.9 artifacts end in `-UE5.9`, 5.8 artifacts have no suffix). The `.uplugin` description, the READMEs, the user guide and the agent files name the two engines, and the scripts default to 5.8. Code only UE 5.7 needed is gone: the `UE_LOG` form of `O3D_LOG` and `O3D_CLOG`, the `OnPostEngineInit` wrapper, the older Electra factory calls, and the `Electra.Win.H264UseOldOutputPath` setting, which also affected Electra Media Player. The `.uplugin` no longer lists AV1DecoderElectra as optional, since both engines have it. `Setup-UE.ps1` prints the engine's changelist, because a UE 5.9 preview and the release both say 5.9.0. The test `Open3DBroadcast.Video.AV1Decode.Backends.ElectraOnlyFrom58` is now `...Backends.ElectraWithItsModule`. Not verified: AV1 receive through NVDEC on UE 5.9 with an NVIDIA GPU.

- The scheduled nightly skips nights without new commits (maintainer, 2026-12-26). It is skipped when an earlier scheduled run already finished on the same commit, green or red; a cancelled run is retried, and a manual run always builds. A skipped night leaves the `nightly-failure` issue as it is.

- Releases and the nightly build on UE 5.7 and UE 5.8 (WP-V5; ADR 0014). The release builds and tests both engines in full and publishes one zip per engine for each plugin, `Open3DBroadcast-Plugin-X.Y.Z-UE<engine>-Win64.zip` and `Open3DBroadcastWebRTC-Plugin-X.Y.Z-UE<engine>-Win64.zip` (they were `...-X.Y.Z-Win64.zip`), made and checked by the new `release-version.py archives`; the release notes name each engine's zip. The Fab zip is built per engine (`Open3DBroadcast-Fab-Source-UE<engine>-<sha>.zip`; `open3dbroadcast-fab-package.yml` takes `engine-version` and `artifact-suffix`). The nightly runs both engines (the flag-combination builds, the Linux check and the Shipping game on UE 5.7 only), and the manual test workflow takes `ue-version`. `Build-WebRTCAddOn.ps1` now stamps `EngineVersion` (X.Y.0, the engine that built it) into the staged add-on's descriptor, as ADR 0014 says; the release dry run showed it was missing.

- The plugin builds and passes its tests on UE 5.9 (5.9.0 pre-release install), checked ahead of the engine's release; UE 5.9 is not yet a supported engine (ADR 0014 is unchanged, and the nightly and the release do not build it). PR CI gains a reduced UE 5.9 job (build with warnings as errors and the tests; artifacts end in `-UE5.9`) and the manual test workflow takes `ue-version` 5.9. The Target.cs files get a `UE_5_9_OR_LATER` arm (`BuildSettingsVersion.V8`, `EngineIncludeOrderVersion.Unreal5_9`; rule O3D-001). Two engine changes needed code, each under `UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)`: `FVideoDescriptor` takes a colour matrix before the raw descriptor (the NVDEC decoder's CUDA picture), and Electra's AV1 decoder hands pictures out as separate 8-bit Y, U and V planes (`IElectraDecoderVideoOutputYUVAPlanes`) instead of the NV12 image buffer of UE 5.8, which `FO3DVideoDecoderElectra` now copies as I420 (`Open3DBroadcast.Video.AV1Decode.Decoder.EmbeddedSample` failed on 5.9 without it). File-local helpers that shared a name across files (`ClampBitrate`, `IsSupportedOnCpu`, and the MoQ functional tests' namespace constants) are renamed, because they collide when UnrealBuildTool compiles a module as one unity file (`-DisableAdaptiveUnity`), on every engine. Verified locally: editor build, `Build-Plugin.ps1 -FailOnWarnings` and the automation tests (690) on UE 5.9, 5.8 and 5.7; the moq-ffi, livekit_ffi and NNG binaries link and load on 5.9 unchanged. Not verified: NVDEC on 5.9 with an NVIDIA GPU (compiled only) and Electra on 5.9 beyond the embedded AV1 sample. UE 5.9 builds here with MSVC 14.50.35740 (the folder is named `14.50.35717`; UnrealBuildTool reads the version from `cl.exe`), one of its preferred toolsets.

- PR CI builds and tests on UE 5.8 as well (WP-V4; ADR 0014). The plugin CI runs the UE job as a matrix: the full job on UE 5.7, and a reduced one on UE 5.8 (BuildPlugin with warnings as errors, the tests, the WebRTC add-on and the tests with both plugins; no strict build, no Fab zip build). `open3dbroadcast-ue-build-test.yml` takes `ue-version`, `profile` and `artifact-suffix` (5.8 artifacts end in `-UE5.8`), and `Setup-UE.ps1 -EngineVersion` fails the job when the engine at the path is another version. The release, nightly and manual workflows still use UE 5.7.

- WebRTC reconnect (ADR 0015; TRF-6, TRF-26; maintainer decision 2026-10-07).
  - **Sender:** after LiveKit gives up on the room (`LkConnDisconnected`) or a connect fails (`LkConnFailed`), it connects again with backoff (1 s doubling to 30 s, jitter, no limit) instead of staying `Failed` until Stop and Start. It closes the room livekit_ffi still holds first, and audio after the reconnect goes to fresh tracks; the old ones are destroyed at Stop.
  - **Receiver:** reconnects after LiveKit gives up with the same backoff, not on the next Poll. The no-data watchdog (`webrtc.reconnect_timeout`) is off by default (was 2 s) and, when set, counts only while LiveKit reports the room connected, so it no longer cuts a slow join, fights LiveKit's own reconnect or tears down an idle room. A token-refresh fallback still reconnects at once.
  - **State:** both report `Reconnecting` while they retry; the sender no longer reports `Failed` for a dropped room.
  - `lk_set_reconnect_backoff` (a no-op in livekit_ffi) and `lk_client_is_ready` (not a health signal) are not used; `docs/livekit_ffi_feature_request.md` says why.
  - Tests: `WebRTC.Reconnect.*` (4), on a fake LiveKit that now models livekit_ffi's room (104 while it is held, cleared by `lk_disconnect`); `State.SenderTransitions` updated.
- Builds cleanly on UE 5.8 (WP-V3, #446; ADR 0014). `FCoreDelegates::OnPostEngineInit` (deprecated in 5.8) goes through the new `Open3DShared/Public/O3DEngineCompat.h`, which picks `GetOnPostEngineInit()` on 5.8; the WebRTC add-on tests `PLATFORM_WINDOWS` instead of the deprecated `PLATFORM_64BITS`; the capture test reads its file through the full path. No behaviour change on 5.7.
- Build system for UE 5.7 and 5.8 (WP-V2; ADR 0014).
  - **Target.cs:** `ProjectSandbox` and `ProjectSandboxEditor` use V7 and `Unreal5_8` on UE 5.8, V6 and `Unreal5_7` on 5.7 (`#if UE_5_8_OR_LATER`). Rules O3D-001 and O3D-005 are updated.
  - **Descriptors:** both source `.uplugin` files drop `"EngineVersion": "5.7.0"`, which made UE 5.8 skip the plugin in unattended runs. BuildPlugin stamps each package with the engine that built it, as before.
  - **Fab zip:** `fab-package.py` takes a required `--engine-version` and stamps the staged `.uplugin` (`X.Y.0`), and the package check confirms it. The Fab-zip workflow passes 5.7 until the CI matrix (WP-V4).
  - **Tests:** `Run-AutomationTests.ps1` fails before the editor starts when a project plugin's `EngineVersion` names another engine, since the editor would skip that plugin and its tests silently.

- Low-severity cleanup (WP-Q1; SND-31, SND-33, TRF-33, SHR-28; SHR-29 part). No behaviour change.
  - **Sender:** the unused `BoneTransformsFinalizedHandle` and the empty `UpdateEditConditionHelpers` are gone; the curve-value copy shared by two serializer paths is `FO3DSenderSerializer::CopyCurveValues`.
  - **Logs:** the curve processor logs under the new `LogO3DSenderCurves` and the transport controller under `LogO3DSenderTransport` (both were `LogO3DSenderComponent`); the sender Details panel no longer logs from its Slate getters, which run on every paint; the Open3DShared start and shutdown lines are Verbose instead of Display; `LogO3DAudioCodec` and `LogO3DPerformanceMetrics` are exported.
  - **MoQ:** the unused `FMoQSessionWrapper::SubscribeAsync`, the write-only `LastSubscribeAttemptTimeSeconds`, and the receiver's copy of `kErrorLogIntervalSeconds` (the shared `MoQHelpers` value is the same, 5 s) are gone.
  - **WebRTC:** `LiveKitFfiApi.h` says which livekit_ffi functions are not bound and why.
  - **Open3DShared headers:** `WriteBE64` (unused) is gone and `WriteBE32` is `inline`, not a header `static`; `O3DAudioOpus.h` and `.cpp` drop includes they do not use.
- Shared module docs (WP-D3; SHR-37). New `Source/Open3DShared/README.md`: what each public header holds, the threading contract of each class (from its header), and where the wire layouts are. `docs/wire-format.md` section 2 gives the audio payload byte by byte (versions 1 and 2); it was described only in prose. `FFrameDecoder` and the libOpus wrappers now say they are not thread-safe. The plugin README describes the module. Documentation only; the wire format is unchanged.

- Developer docs (WP-D3; DOC-7, DOC-9; DOC-8 was closed by #339). The Copilot agent files in `.github/agents/` point to `AGENTS.md` and `.claude/rules/` instead of rules `.github/copilot-instructions.md` no longer holds, use CTest instead of the `test_curves` binaries that do not exist, give the schema steps from AGENTS.md (both schemas, `sync_o3ds_core.py`), and name existing design docs. The unused `Doxyfile` (legacy core only; no workflow ran it) is removed; Sphinx went with WP-A7.
- Docs stay honest (WP-D4). `Build/Scripts/check-markdown-links.py` checks the relative links, the links into this repository's GitHub tree and the `#anchors` of every tracked Markdown file; the plugin CI runs it as "Markdown links resolve" on every PR, docs-only ones included, and "Plugin CI result" includes it. The 9 links it found broken (developer notes moved to `docs/dev/`) are fixed. `.github/pull_request_template.md` carries the roadmap's review checklist (section 7).
- Root README checked against the code (WP-D1; DOC-3). The receiver source is **Open3DStream Receiver**; the first-stream steps tick **Auto Create Transport**, as the USER_GUIDE quick start does; the core's TCP, UDP and NNG connectors are no longer listed as part of the core (they are the opt-in legacy library); both schemas and the sync step are named; the TCP example uses the default port 17700 and describes the payload as a frame or an envelope; the docs list links the wire format and AGENTS.md.

- Follow-ups found while writing WP-D2 (maintainer decision 2026-10-07 for MoQ defaults).
  - **MoQ defaults match:** with no naming options, the sender now publishes `mocap/default`, track `primary`, as the receiver subscribes. Before, the sender used its Subject Name for both, so a default sender and receiver never connected. **Breaking** for a receiver that was set to a sender's Subject Name: set the namespace and track on the sender too, or clear them on the receiver. Two default senders on one relay now share a track; give each its own namespace.
  - **MoQ audio namespace:** a custom namespace without a `mocap/` or `audio/` prefix put mocap and audio on the same namespace and track. Audio now gets `audio/<namespace>`, as control gets `control/<namespace>`; mocap is unchanged.
  - **WebRTC:** the receiver's no-data reconnect timeout started at 5 s in code, though Initialize always sets it from `webrtc.reconnect_timeout` (default 2 s). One constant now holds the default; behaviour is unchanged.

- UDP multicast and an allow-list of senders (WP-U6; TRB-21; maintainer decision 2026-10-06).
  - **Receiver:** **Multicast Group** (`udp.multicast`) joins an IPv4 group after binding and leaves it on Stop; **Allowed Senders** (`udp.allowsource`) drops datagrams from unlisted addresses and counts them in `ReceiveErrors`; **Share Port** (`udp.reuseaddr`, off) sets SO_REUSEADDR so several receivers on one machine can join the group.
  - **Sender:** **Multicast TTL** (`udp.multicastttl`, 1) and **Multicast Loopback** (`udp.multicastloop`, on) apply when **Destination Host** is a multicast group.
  - **Removed:** the receiver's **Accept Broadcast Packets** (`udp.broadcast` on the receiver). Receiving a broadcast datagram never needed it; the key is ignored on a receiver.
  - **Docs:** USER_GUIDE "UDP multicast setup", option tables; the Sockets README; the transport comparison (which also had the receiver's old `0.0.0.0` default).

- Listening ends default to localhost (WP-U6; TRB-29; maintainer decision 2026-10-06).
  - **Before:** the TCP sender, the UDP receiver and NNG listeners bound `0.0.0.0` by default, so anyone on the network could connect, receive or inject frames, with no authentication or encryption.
  - **Now:** they default to `127.0.0.1`. A listener bound to any non-loopback address logs a warning when it starts.
  - **Breaking:** a setup between machines that relied on the default must now set **Bind Address** (TCP sender, UDP receiver) or **Host** (an NNG listener) to `0.0.0.0` on the listening end, or once per project in **Project Settings > Open3DBroadcast**. The dialing or sending end already defaulted to `127.0.0.1`.
  - **Docs:** a new USER_GUIDE section, "Network Exposure".
  - **New helper:** `O3DTransportOptions::IsLoopbackHost`.

- TCP and UDP defaults in one place (WP-U6; TRB-28). The UDP MTU and Max Datagram Bytes, and the default listen and remote hosts, were written out in the option schemas (what the panels show), the configure functions and the sender and receiver classes. They are now constants next to the option keys (`SocketsTransportCommon.h`), so a panel and its transport cannot disagree. The ports were already in one place. Per-project overrides stay in **Project Settings > Open3DBroadcast** (#385). No behaviour change; a new test checks that each panel default is what the configure function uses.

- TCP and UDP: no silent port sharing (WP-U6; TRB-22). The TCP sender's listen socket and the UDP receiver's socket set `SO_REUSEADDR`. On Windows that lets a second socket bind a port already in use, so a second sender or receiver on the same port started without error and shared or took over the port. A second listener on a port in use now fails to start with `AddressInUse`, and the log says the bind failed. The UDP sender, which binds nothing, no longer sets the option either.

- UDP fragments at the MTU (WP-U6; TRB-16).
  - **The problem:** the sender split a message only above **Max Datagram Bytes** (64000), so the **MTU** setting did nothing for most frames. A large frame went out as one datagram that IP had to fragment, which some networks, NATs and VPNs drop.
  - **Now:** a frame or audio packet larger than the MTU (1200 bytes, header included) is sent as fragments no larger than the MTU. Control messages are still sent whole.
  - **Panel:** the MTU's minimum rises to 280, room for the 24-byte fragment header plus 256 bytes. **Max Datagram Bytes** leaves the sender's panel; the sender still reads it as the ceiling for control messages.
  - **No wire change:** receivers already reassemble v2 fragments of any size, so old and new versions work together both ways.
  - **Limit:** a receiver reassembles at most 4096 fragments, so at the default MTU a frame can be up to about 4.8 MB.

- TCP and UDP: the audio-port options are removed (WP-U6; TRB-25). With audio on, the configure functions wrote `audio.port`, `audio.host` and `audio.bind` (the data port + 1 by default), but nothing read them: audio and control travel on the data socket, in the unified envelope. The **Port** tooltip no longer says that audio uses the next port. Saved configs that still carry these keys are unaffected; the keys are ignored, as before.

- Loopback channel limits and receiver lifecycle (WP-U6; TRB-31, TRB-32).
  - **Queue limits:** a receiver that started after its sender reset the channel's queue capacity to the defaults (64 frames, 32 audio items), because the receiver has no queue options. Now only a sender sets a channel's limits.
  - **Stopped receiver:** a stopped receiver kept delivering frames when polled. `Poll` now delivers only between Start and Stop.
  - **Full queue:** "Loopback queue full" is now a warning, throttled to one every 2 s, instead of a Verbose line.
  - **Channel registry:** channels nobody holds are pruned from it.

- USER_GUIDE reference sections and the transport comparison (WP-D2; mid-project review DOC-10, RCV-32, DOC-4 residue, DOC-5 rest).
  - **Receiver Setup** uses the real panel (**Open3DStream Receiver**, **Transport**, **Audio Codec** with **Transport Default**, **Create Source**); the `role`/`uri`/`protocol` examples, the "Audio Stream Label" field and the unverified Live Link Component and Control Rig routes for applying a subject are gone. A new **Receiver Source Settings** table covers Inactive Subject Timeout Seconds, concealment and Control Accept.
  - **Configuration Reference**: Curve Epsilon defaults to 0.0005; Audio Input Device is a name; Bitrate Kbps 0 lets the encoder choose; new **Encoding Properties** (residual coding, quantization, full sync interval), both off by default.
  - New **Blueprint API Reference** (sender component, Create Open3DStream LiveLink Source, credentials, remote audio, control, connection state and transport stats), **Console Variables and Commands**, **Known Limitations**, **Privacy**, **Updating and Removing the Plugin** and **FAQ** sections; troubleshooting for oversized frames, invalid options and firewalls.
  - Fixes: WebRTC carries control; UDP broadcasts and has no multicast; `GetTransportStats()` returns `FO3DBroadcastTransportStats`; `loopback.maxqueue` instead of `loopback.queue`; no `webrtc.max_bitrate`; the real log categories; custom transports register an `FO3DTransportDescriptor` with `FO3DTransportRegistry` (there is no `FO3DSenderRegistry` or `ProcessAudioBuffer`). Core Concepts' "Transport Modules" is now "Transports at a Glance", so links to `#transport-modules` reach the full section.
  - **Transport_Module_Comparison.md** matches the guide: registered names, delivery guarantees (MoQ, NNG Pub/Sub and lossy WebRTC are unreliable), UDP drop-oldest backpressure, Win64-only for every module, the 24-byte keepalive, the UDP receiver's `host` and `udp.mtu` as fragment size, option-map examples with the real keys and ports, and no repository file:line references.

- Public header docs (WP-D2; SND-37). `IO3DSenderAudioSink::SubmitPcm` and `OnCaptureStopped` say which threads call them. The sender component's `OnDescriptorReady`, `OnPoseFrameReady` and `GetTransportName` have doc comments. The `HideInDetailPanel` meta on `TransportName` and `TransportOptions` is removed: UE 5.7 uses it only for events, and the editor's Details customization hides both properties. `Open3DSender/ThirdParty/README.md` no longer describes a `Lib/` layout the build never used. No behaviour change.

- Transport module docs (WP-D2; TRB-44, TRF-36). Docs only; no behaviour changes.
  - **NNG README rewritten from the code:** the options (`host`, `port`, `nng.mode`, `nng.role`, `nng.qmax`) instead of a URI, the default ports 6000, 7000 and 8000, no subscription topics, the Repeater example per side, and the log lines as the code writes them. The ThirdParty README shows the real `nng/lib/Win64` layout.
  - **New READMEs for Sockets (TCP, UDP) and Loopback:** options and defaults, the TCP framing and the UDP fragment header, fragmenting, broadcast, delivery, and how the Loopback channel's limits are set. Module READMEs stay out of the Fab package (`Source/*/*.md` in `Build/Fab/exclude-files.txt`).
  - **MoQ README:** an options table with the panel names and the sender-only options, the control track, and the C++ example under "Using the transport from C++".
  - **WebRTC add-on user guide:** a `webrtc.*` options table, `ws://` for local servers, audio settings on the sender component (64 kbps default, sent to LiveKit at 16 to 128), reliable sends by default with `webrtc.prefer_lossy` and the 15,000-byte limit, **Get Transport Stats** and receive-to-apply latency, **Capture Rate Hz**, runtime transport switching, and the `lk token create` command. Claims the code does not support are removed.
  - **Historical developer docs** under `docs/dev/Open3DTransportWebRTC/` and `docs/dev/Open3DTransportMoQ/` get a dated note naming what is no longer true.

- USER_GUIDE quick start and transport setup (WP-D2; mid-project review DOC-5, DOC-10 part).
  - **Quick Start** works on a clean machine: it starts from the Third Person template (no sample map ships), turns on **Auto Create Transport**, uses the real panel names (**Open3DStream Receiver**, **Transport**, **Create Source**) and drives a second mannequin with a **Live Link Pose** node. The Transport Options key/value rows it asked for do not exist, and Loopback has no `role` key.
  - **Transport Modules** cover TCP, UDP, NNG and the new MoQ section (relay, tracks, delivery modes) with their real options, plus delivery guarantees and a ports and firewalls table. The **Transport Options Reference** follows each transport's option schema, with the names the panel shows.
  - Every transport carries audio; the "No (V1)" statements are gone. The message format section describes the raw mocap frame and the 24-byte `O3DU` envelope instead of a 20-byte header.

- Plugin README for users (WP-D2; DOC-1, DOC-2, DOC-6). The README ships in the Fab package.
  - **Removed:** the "Marketplace Ready" and "easy distribution via Unreal Marketplace" claims, and the developer-only "MoQ Draft-07 Hotfix" section, which pointed at a file outside this repository.
  - **Fixed:** the licence text, which now points at the plugin's own MIT `LICENSE`; dead links to a workflows README and to `Build/README.md`; the "part of the Open3DStream project" line.
  - **Added:** a documentation index; installation from Fab and from a release zip; updating and removing; a network ports table for the firewall; known limitations, including when microphone audio is captured.
  - **Moved:** build, CI and third-party details go under "For developers".
  - **Also fixed:** the UE 5.4 references in `ProjectSandbox/README.md` and the 5.4 documentation links in `Build/README.md`.

- Transport counters mean the same on every transport (WP-R3; mid-project review TR-5, SR-4).
  - **Sender metrics (`o3d.DumpMetrics`, the sender component's metrics handle):** frames captured, bytes serialized and frames a transport refused are recorded once, by the sender pipeline, for every transport. Before, only NNG, MoQ and WebRTC recorded them, so they read zero on TCP, UDP and Loopback. Every transport now records bytes sent and frames it dropped after accepting them.
  - **`FramesSent` and bytes sent are counted when a frame is sent, not when it is queued.** TCP counted a frame as sent and then as dropped when it aged out of the queue; NNG and MoQ recorded their sender and transport metrics at enqueue.
  - **New conformance case:** `Stats.SenderMetricsCountWhatWasSent`, for the fake, Loopback, TCP, NNG and MoQ.

- Transport fixes from the mid-project review (WP-R1, transport part).
  - **Frames dropped after they were accepted lead to a full sync.**
    - TCP discards queued frames older than `tcp.maxqueueage`, and NNG drops the oldest when no peer is ready or its buffer is full. Both happen after `SendSerialized` has returned Queued.
    - A lost residual update or full sync left receivers holding the subject until the periodic full sync (ADR 0005), although both transports are ReliableOrdered.
    - Now the shared send queue never discards a full sync. TCP and NNG report the other drops through the new `IOpen3DSender::SetFramesDroppedCallback` (transport API 5, unreleased). The sender pipeline answers as it does a peer join: every subject's next frame is a full sync.
  - **NNG: subscription topics removed** (maintainer, 2026-10-06). The receiver subscribed with a topic prefix taken from the Subscription Topic option, the Uri, or any path in the StreamId, but no sender writes a topic, so every message was filtered out. The option is gone, subscribers receive every message, and a topic still in a config is ignored with a warning.
  - **NNG: `Poll` is bounded for every kind of message.** Only mocap and audio counted towards the 16 messages per `Poll`, so a peer sending control, keepalive, empty or malformed messages could keep the game thread in one call.

- Sender fixes from the mid-project review (WP-R1, sender part).
  - **Capture stops when its transport is unloaded.** When the transport's module shut down mid-capture, the sender stopped sampling, but Is Capturing stayed true and Start Capture did nothing until Stop Capture was called. The capture now stops with the transport. The component still reports the Failed connection state, with the reason.
  - **Audio is sent only at rates receivers play** (completes SND-27). A rate receivers reject, for example 30000 Hz, was streamed and dropped by every receiver. With Opus, the same happened at 11025, 22050, 32000 and 44100 Hz. The sender now uses the nearest rate that plays, and warns.

- Receiver source fixes from the mid-project review (WP-R1, receiver part).
  - **A removed source no longer reads freed settings.** A receiver source kept alive after LiveLink removed it (for example by the handle Create Open3DStream LiveLink Source returns to Blueprint) kept ticking with a pointer to LiveLink's freed settings object. It now holds the settings weakly and stops ticking once LiveLink shuts it down.
  - **Cleared subjects stay cleared** (completes RCV-6, #395). With concealment on, a subject cleared for inactivity came straight back with a frozen pose: concealment pushed a held frame in the same tick, and LiveLink applied it after the clear. Inactive subjects are now cleared before concealment runs.
  - **Status for unreadable data** (completes RCV-16, #390). The status said "Receiving" for bytes the receiver could not read, then flapped with "No data received". It now says "Unreadable data via X", or "Error: the sender … needs wire protocol N; update this receiver" for a newer sender, and "Receiving" only once a packet passes the check.
  - **"Parse failed" warnings are throttled** like malformed packets: one line per 10 s, with a count.

- Line endings (WP-R2; mid-project review BC-11). New `.gitattributes`: git stores every text file with LF, and a checkout gets the platform's endings. 127 files that were stored with CRLF or mixed endings are renormalized in one commit, with their content otherwise unchanged. Shell scripts are LF in every checkout, so bash runs them from a Windows checkout. Patch files keep their bytes, and binaries are named so detection never decides. AGENTS.md drops the CRLF staging rules.

- Gated release (WP-R2; mid-project review BC-4, BC-5). A tag `open3dbroadcast-vX.Y.Z` now releases only what PR CI would pass.
  - **Gate:** the version comes from the tag, and `CHANGELOG.md` needs a `## [X.Y.Z]` section naming the protocol, transport API and core versions (`Build/Scripts/release-version.py`, self-tested in PR CI).
  - **Version:** both `.uplugin` files get VersionName X.Y.Z and Version X×10000 + Y×100 + Z. Before, the release added 1 to the committed Version on every run and never wrote it back.
  - **Build and tests:** the same Fab zip and UE jobs as PR CI, with warnings as errors and the automation tests. The UE job moved into `open3dbroadcast-ue-build-test.yml`, which PR CI and the release both call. Before, the release made a separate untested Shipping build.
  - **Publish:** the release attaches the package the tests ran against, with the CHANGELOG section as notes. The Fab zip is a 90-day run artifact.
  - **Dry run:** a manual run is always a dry run and cannot publish.
  - Build/README.md, "Releases".

- MoQ receiver: no stale frames after a reconnect (WP-R3, TR-10). Frames queued when the relay session dropped were delivered once a new session connected, seconds late. The receiver now discards them when the session is lost or a connect attempt times out, and counts them as dropped, as Stop does.

- NNG listener restart checked (WP-R3, TR-4). The NNG conformance profile skipped `Lifecycle.RestartAfterStop` and ran the control stop case with one sender, on the belief that a closed listener lingers on its port. Both run now, and pass repeatedly: restart after Stop on the same port works, so no code change was needed.

- Receiver stats readable from any thread (WP-R3, TR-9). `IOpen3DReceiver::GetStats` may be called from any thread, but the UDP and Loopback receivers copied counters that `Poll` was writing, without a lock. Both now guard their stats with a lock, as the MoQ and WebRTC receivers do. New conformance case `Stats.ReceiverReadFromAnyThread`, for every profile with a receiver: another thread samples `GetStats` while the game thread polls, and the counters never go backwards.

- MoQ receiver options (WP-R3, TR-8). The receiver's options showed **Delivery Mode** and **Queue Capacity (MiB)**, which only the sender reads: the publisher picks the delivery mode, and a receiver has no send queue. The receiver no longer lists them; a value already saved in a receiver config is ignored, as before.

- Hot-path transport logs throttled (WP-R3, TR-6). A peer sending oversized datagrams or messages, or a failing socket, produced one warning per datagram or frame. These log sites now write at most one line per 2 s, with the number of similar lines left out since the last one:
  - **UDP receiver:** recv failures; a datagram, payload or reassembled payload over the size cap.
  - **UDP sender:** send failures and partial sends. The per-fragment failure line is now Verbose, since the datagram failure behind it is already logged.
  - **NNG receiver:** a payload over the size cap.
  - **WebRTC add-on:** a subject payload over the maximum; audio publish and audio track creation failures (retried with every buffer); an oversized incoming data payload.
  - Each transport instance has its own throttle (`FO3DLogThrottle`, `Open3DShared/Public/O3DLogThrottle.h`), so one stream's errors don't hide another's; the WebRTC receiver's oversized-payload line, logged from an FFI callback, shares one throttle per module. The MoQ and NNG senders keep their existing throttles.

- Oversized frames are TooLarge, not backpressure (WP-R3, TR-7).
  - **The problem:** a frame larger than the transport's whole send queue was refused with DroppedBackpressure. The sender pipeline answered that with a full sync on the next frame, which was at least as large, so a skeleton too big for the queue produced a refused full sync on every frame.
  - **Queue:** `FO3DSendQueue::Enqueue` returns `TooLarge` for an item above its kind's byte hard cap. It counts nothing and leaves the item untouched. `SendSerialized` passes that on for the queue-based transports. NNG and MoQ no longer count it as a dropped frame or log "queue full". TCP, UDP and Loopback never did.
  - **Pipeline:** it requests no full sync after `TooLarge`. It still counts the frame as refused and dropped, and warns at most once per 2 s per sender: "the N-byte frame is larger than the transport accepts".
  - **Conformance:** `Send.BackpressureDropsWithoutBlocking` used to send one payload larger than the queue, which is the case above. Now the fixture holds the sender's worker (new `HoldSenderWorker`; TCP gained the pause hook UDP, NNG and MoQ have) and sends frames below the queue's size until it is full.

- Remote audio stream routing (WP-U4, RCV-21). The O3D Remote Audio Component interleaved every matching stream, from every receiver source, into one sound wave, which garbled the audio and, when the streams differed in format, re-created the wave on every packet. It now plays one stream at a time (a source and its label): the first that matches, until it has sent nothing for a second; other streams are dropped meanwhile. New **Receive Mode** **Any Stream** plays any stream; **Mix** stays as it was (labels starting with `o3ds:mix`, now the shared constant `O3DS::MixAudioStreamLabel`; maintainer, 2026-10-06), so labelled streams need Any Stream or Subject. New **Stream Label Filter** narrows any mode to one label. USER_GUIDE: the modes, the filter, and the property table, which listed properties that do not exist.

- Remote audio jitter buffer (WP-U4, RCV-20). Received audio was queued straight onto the sound wave with no bound, so latency grew whenever the sender's clock ran fast or packets arrived in a burst, and playback dropped out when it ran slow. The O3D Remote Audio Component now plays from a buffer (`FO3DAudioJitterBuffer`, pulled on the audio thread by `UO3DJitterSoundWave`): playback starts once **Target Latency** (new property, default 60 ms) of audio is queued and waits for that much again after the audio runs out; when more than the target plus 60 ms has built up, the oldest audio is dropped back to the target. Audio that arrives while playback is stopped (Auto Activate off) stays bounded the same way, and Stop empties the buffer. No resampling for clock drift (maintainer, 2026-10-06).

- Inactive LiveLink subjects (WP-U4, RCV-6). A subject that stops receiving frames was removed after a fixed 5 s, which deleted its LiveLink settings (preprocessors, interpolation, translators). Now its frames are cleared after the source's new **Inactive Subject Timeout** setting (default 5 s, 0 = never): LiveLink shows it with no data and keeps the subject and its settings, and its next frame makes it valid again. The check runs every second instead of every 5 s.

- Remote audio component lifecycle (WP-U4; RCV-22, RCV-23, RCV-24). A component placed under another component keeps that parent: only an **Attach Parent** set by the user moves it, and a component that is its actor's root no longer tries to attach to itself. **Auto Activate** off now works: audio is queued and plays after the new Blueprint function **Play** (and **Stop**). The internal audio component is held as a property, set up before it is registered, and stopped and destroyed at End Play together with the procedural wave. The unused `OnAudioFrame`, which would have applied the gain twice, is removed.

- Transport options and logs (WP-U3; TRB-21 UI part, TRF-30, TRB-43). The UDP receiver no longer shows an MTU option: only the sender fragments frames, so `udp.mtu` is a sender option (the receiver parsed it and never used it); the receiver keeps Max Datagram Bytes. The WebRTC receiver logs "scheduling reconnect" at Log, since the connection loss before it is already a Warning. TRF-30 and TRB-43 were otherwise fixed by earlier work (no [DIAG] scaffolding, the per-tick drop message at Verbose; NNG open, listen, parse and send failures at Warning, queue-full warnings rate-limited).

- Receiver status, validation and live concealment settings (WP-U3; RCV-15, RCV-16, RCV-17). **Status:** a failed start shows "Error: <reason>" (no transport, no receiver registered, Initialize or Start failure) instead of "Inactive", and `IsSourceStillValid` is false after it, so LiveLink shows the source as invalid; a started source shows "Waiting for data via X" until its first frame, "Receiving via X" while frames arrive, "No data received" after 2 s without one, and the transport's Reconnecting and Failed states, which the receiver now receives through the transport's state callback (`FO3DConnectionStateMailbox`, drained in Tick). **Validation:** the LiveLink Create Source button is disabled, with the reason shown, while the transport has no receiver or its options (with the project defaults) fail the transport's validation (`O3DReceiver::ValidateNewSource`); `CreateSource` warns when a connection string cannot be read instead of silently using defaults. **Concealment:** edits to the concealment settings apply at once (the engines are recreated from the new values on the next real frame), and turning concealment off frees them.

- Sender Details panel and properties (WP-U3; SND-24, SND-25, SND-27, SND-30). The residual, quantization, full-sync and control settings, which showed as stray categories, are in **Encoding** (with Residual Coding and Quantization subgroups and the residual transport warning) and **Control** groups; Context Name, which was hidden, is in the Sender group. The Transport group warns while Auto Create Transport is off. **Target Mesh** is now a component picker (`TargetMeshComponent`, works on Blueprint defaults); the resolved `TargetMesh` stays saved and Blueprint-writable but is read-only in the panel, so levels saved before keep their mesh. Without a pick, the owner's skeletal mesh that drives its own pose is chosen over a leader-pose follower, and the choice is logged when there are several. Clamps and tooltips: Capture Rate (Hz, 0 = every tick), the audio capture settings (sample rate 8-48 kHz, 1-8 channels, bitrate 0 = encoder's choice, gains >= 0), and Quantization Half Range is raised to the Byte Range when edited below it. The Start Capture-at-registration wording is corrected (BeginPlay only).

- CI: every workflow that runs on pull requests posts a success comment ("✅ **<workflow> completed successfully!** (head <sha>)", with the skipped jobs listed) from a final "Report success on the PR" job: the plugin CI (which now posts it even when its UE job is skipped, for example on docs-only or core-only PRs; the UE job keeps its started and failed comments), the core library tests, the Repeater image test, and the disabled Repeater publish workflow. A PR watcher learns of a green run without polling.

- Receiver Blueprint library (WP-U2, UX-3): **Create Open3DStream LiveLink Source** (`UO3DReceiverBlueprintLibrary::CreateLiveLinkSource`) adds a receiver source to LiveLink at runtime, in a game or the editor, from a transport name, transport options, a context name and Enable Audio. It returns a LiveLink source handle for LiveLink's Remove Source, Get Source Status and Is Source Still Valid nodes, and sets the connection string and factory so a LiveLink preset saves the source. A credential in the options moves to the credential store for the session (ADR 0004).

- Sender Blueprint API (WP-U2; SND-26, UX-3, DOC-4). The O3D Sender Component gets the Blueprint events On Connection State Changed, On Capture Started, On Capture Stopped and On Sender Error, and the functions Get Connection State, Get Transport Stats, Set Transport Name, Get Transport Name, Set Transport Option, Get Transport Option and Clear Transport Options. The component now receives its transport's connection-state changes (through the transport's state callback, drained on the game thread, so a change between two ticks is not lost); after a transport that could not start, the state stays Failed until the next Start Capture. New Blueprint types `EO3DBroadcastConnectionState` and `FO3DBroadcastTransportStats`, and `FO3DConnectionStateMailbox`, in `Open3DShared`. Start Capture warns when Auto Create Transport is off and no C++ code consumes the frames (the default stays off). **Breaking for Blueprints:** `TransportName` is read-only in Blueprint (use Set Transport Name, which keeps each transport's options apart), and Start Capture and Stop Capture are no longer Details-panel buttons (`CallInEditor`; Start Capture did nothing in the editor). USER_GUIDE: the per-frame delegates are documented as C++ only, the C++ sample binds with `AddUObject`, and the defaults of `bAutoStartCapture` (true) and `bAutoCreateTransport` (false) are corrected.

- Project-wide transport defaults (WP-U1; UX-2, RCV-18): **Project Settings > Plugins > Open3DBroadcast** (`UOpen3DBroadcastSettings`, saved to `Config/DefaultGame.ini`) holds default transport options per transport, separately for sender components and receiver sources: server and relay URLs, ports, the WebRTC token endpoint. An option a component or source leaves empty (or whitespace) takes the project default before the transport's own default; options the transport declares secret are never taken from there (ADR 0004). The Transport Options panels show the project default as an empty row's hint. Creating a LiveLink receiver source no longer saves its settings as the defaults for the next source (RCV-18): a new source starts with no options of its own. Defaults saved to `GameUserSettings.ini` by earlier versions are no longer used; set them in Project Settings instead. `Open3DShared` now depends on `DeveloperSettings`.

- Copyright headers name the year, as Fab TR 4.3.6.1.b asks: plugin source files start with `// Copyright 2026 Lifelike & Believable. All Rights Reserved.` Files that came from Open3DStream, which began `// Copyright (c) Open3DStream Contributors`, now start with that line followed by `// Portions Copyright (c) Open3DStream Contributors` (maintainer, 2026-10-05). `check-copyright-headers.py` accepts any four-digit year and the Portions line; `sync_o3ds_core.py` writes the dated line into the generated core units.

- Agent instructions: `AGENTS.md` is the one instruction file (Claude Code reads it through a root `CLAUDE.md`; `.github/copilot-instructions.md` points to it), replacing `.claude/claude.md` and the long Copilot file. `.claude/rules/` holds the rules-for-robots core and `unreal-plugin` packs, waivers for UE-006, UE-007, FAB-001, FAB-002 and FAB-003, and project rules O3D-001 to O3D-004. `.claude/settings.json` declares the rules-for-robots marketplace and enables its `rfr-core` plugin (hooks that ask before destructive commands and edits to existing tests).

- CI: `core-tests.yml` starts on every PR, and a "Detect core-relevant changes" job skips its core jobs for Markdown or `docs/`-only changes (before, a workflow-level `paths-ignore` kept it from starting). Every core check now reports on every PR, so the checks can be required on `develop`; `Build/README.md` lists which.

- **Legacy connectors in their own library, off by default** (CORE-27): `Connector`/`AsyncConnector`,
  TCP, UDP, the NNG pub/sub/pair/pipeline/request connectors, the libdatachannel WebRTC connector,
  the socket helpers, `binary_stream` and the XSens parser moved out of `open3dstreamstatic` into
  `open3dstream_legacy`, built only with `-DO3DS_BUILD_LEGACY=ON` (the MSVC job in
  `core-tests.yml` builds it so it keeps compiling). Their headers are installed only with it. The
  core no longer needs NNG or libdatachannel to build: the WebRTC options apply only to the legacy
  library, and the FlatBuffers headers come from its package's target (they used to be found
  through NNG's include directory).
- **Legacy apps archived** (CORE-28): `apps/FbxStream`, `apps/Test1`, `apps/SubscribeTest` and
  `apps/XSensTest`, the last users of the legacy connectors, are removed and kept at the git tag
  `archive/legacy-apps`.
- **Repeater image** (`docker/Dockerfile.repeater`): builds only the Repeater, on Ubuntu 24.04,
  against the pinned submodules (NNG, FlatBuffers, CRCpp) as `core-tests.yml` does instead of
  Ubuntu's packages; NNG is linked statically, so the runtime image needs no NNG package; NNG's
  `nngcat` ships beside it. A new `.dockerignore` keeps the UE project and docs out of the build
  context (it used to send the whole repository). `REPEATER_OPTIONS` passes the Repeater's flags,
  and `exec` lets `docker stop` stop it cleanly. The `Build and publish Repeater image` workflow
  (still disabled) runs only for files the image uses, and its smoke test pushes a message
  through the relay with `nngcat` and checks a subscriber receives it, instead of `echo ok`.
  A new `Repeater image test` workflow runs that build and smoke test on pull requests that touch
  the image, plus a check that `docker stop` exits the Repeater with code 0; it never pushes.

- **Repeater rebuilt on raw NNG** (`apps/Repeater`). The relay (`relay.h`/`relay.cpp`, a library
  the core tests link) moves each message from the pull socket to the pub socket unchanged, as an
  NNG message (no copy into a fixed 8 MB buffer). New: a receive size limit (`--max-message-mb`,
  default 64; a larger message closes that sender's connection), a per-subscriber send buffer
  (`--send-buffer`, default 256), a receive timeout so the loop checks for shutdown, backoff
  (10 ms doubling to 1 s) on receive errors instead of a busy loop, a stats line every
  `--stats-seconds` (messages and bytes by kind, errors, connected senders and subscribers)
  instead of a line per message, and a clean stop on SIGINT or SIGTERM. The command line is
  unchanged (`listen-addr broadcast-addr`), so the Docker image and cloud-init still start it.
  Tests: `core.repeater_tests` (real sockets: in order per sender and byte for byte, counts by
  kind with unknown messages still relayed, oversize closes only that sender, stop mid-traffic).

- **Control alignment in LiveLink Timecode mode** (RCV-8, ADR 0013 PR 3b): when the sender's
  mocap carries its timecode and the engine has one, control changes are held until the pose
  LiveLink shows reaches them, as in EngineTime mode. The shown pose's sender time is the newest
  frame's `SubjectList.time` less how far its `scene_time` is ahead of LiveLink's read time (the
  engine timecode less `TimecodeFrameOffset` frames, and less `TimecodeClockOffset` with
  `bUseTimecodeSmoothLatest`; `LiveLinkSubject.cpp:162-187`), never later than the newest frame.
  Without either timecode nothing is held, as before. Test:
  `Open3DBroadcast.Receiver.Control.AlignedInTimecodeMode`.

- **LiveLink frames carry a SceneTime** (RCV-8, ADR 0013 PR 3a). `FO3DSceneTimeMapper` sets each
  pushed frame's `MetaData.SceneTime`: the sender's timecode (`SubjectList.scene_time`) when the
  frame has one; otherwise, for a subject that had one, the sender's timeline continued by the
  elapsed WorldTime (concealed frames too); otherwise (option A') WorldTime on this engine's
  timecode, through one engine-to-platform offset taken again only when it drifts by more than a
  frame, strictly increasing per subject and never negative; and without an engine timecode,
  LiveLink's default as before. A subject keeps the rate of its first timecode; later ones are
  converted. Before, every frame was frame 0 at 24 fps, so Timecode mode silently acted as
  Latest. User guide: "Timecode Mode", including whole-frame providers. Tests:
  `Open3DBroadcast.Receiver.SceneTime.SenderTimecodeAndRate`, `.FallbackOnEngineTimecode`,
  `.PublisherFramesCarryIt`, `.SenderTimecodeThroughTheReceiver`, `.FallbackThroughTheReceiver`.

- **Removed: per-frame string metadata on LiveLink frames** (RCV-11, ADR 0013 PR 3a): the `CurveHash` and
  `SubjectListTime` entries of `MetaData.StringMetaData`, two `FString::Printf` allocations per
  frame. The curve hash stays internal; the sender time is in SceneTime when the sender has a
  timecode.

- **The sender stamps its engine timecode** (RCV-8, ADR 0013 PR 2): `UO3DSenderComponent` reads
  `FApp::GetCurrentFrameTime()` with each frame's sampling time into the new
  `FO3DSPoseFrame::SceneTime` (set only while a `UTimecodeProvider` is synchronized; not
  `FApp::GetTimecode()`, which returns a default otherwise), and the serializer writes it as
  `SubjectList.scene_time` in every encoding, full syncs and updates alike. A sender without a
  synchronized provider writes nothing: no setting, no warning. The receiver uses it in ADR 0013
  PR 3. Tests: `Open3DBroadcast.Sender.Timecode.SampledWithTheFrame`,
  `Open3DBroadcast.Sender.Timecode.OnTheWireInEveryEncoding`.

- **Runtime services documented** (SHR-38, ADR 0012 PR 5): `docs/dev/runtime-services.md`
  lists what each runtime context owns and which services stay process-wide and why (transport
  registry, secret store, audio input devices, MoQ dispatcher, console variables, control receive
  override); the headers of the first four say so too. ADR 0012 is implemented, except the
  names-in-use picker for `ContextName` in the editor panels (a follow-up).

- **Sender runtime context** (SHR-38, ADR 0012 PR 4b): `UO3DSenderComponent::ContextName`
  (advanced; empty is the default context) is resolved at each transport start. The component
  passes that context to its transport (`FO3DTransportConfig::Context`) with a sender metrics
  handle from it, kept across restarts while the context stays the same and acquired again when
  the name changes (a transport refuses a handle from another context). What the sender sends is
  unchanged. Test: `Open3DBroadcast.Sender.Metrics.ContextNameSelectsContext`.

- **Named runtime contexts** (SHR-38, ADR 0012 PR 4a): `UO3DRuntimeSubsystem` (engine
  subsystem) owns named `FO3DRuntimeContext`s, created on first use; the empty name is the default
  context. New `ContextName` on `FO3DReceiverSourceConfig` (advanced; saved in the LiveLink
  connection string), `UO3DRemoteAudioComponent` and `UO3DRemoteControlComponent`: a receiver
  source publishes its audio (through its audio sink) and control (through its control router) to
  its context's buses, takes its metrics handle from that context and passes the context to its
  transport; a component listens to, and queries, the context it bound to at play. With every
  name empty nothing changes. Names are case-insensitive FNames; the control receive override
  stays process-wide. `o3d.DumpMetrics` prints each named context after the default one, and
  `o3d.ResetMetrics` resets them all; the HUD and CSV show the default context. User guide:
  "Separate Receivers: Runtime Contexts" (LiveLink subject names stay process-wide: UE 5.7 has one
  LiveLink client per process). Not yet: the sender component's `ContextName` (PR 4b) and a
  names-in-use picker in the editor panels. Test:
  `Open3DBroadcast.Receiver.RuntimeContext.SelectionByName`.

- **Per-sender metrics** (SHR-38, ADR 0012 PR 3b): `FO3DSenderMetricsHandle`
  (`FO3DPerformanceMetrics::AcquireSenderMetrics`) adds to its counters and to the context's
  aggregate. The sender component acquires one on its first transport start, keeps it across
  restarts and passes it to its transport in the new `FO3DTransportConfig::SenderMetrics`; the
  NNG, MoQ and WebRTC senders record sender metrics only through it (or a handle of their own
  when the config has none, resolved with `FO3DRuntimeContext::ResolveSenderMetrics`), and refuse
  a handle from another context with `InvalidConfig`. `o3d.DumpMetrics` gains a `[SENDERS]`
  section; `Reset()` zeroes the sender handles too; the HUD and CSV output are unchanged. TCP,
  UDP and Loopback still record no sender metrics. Part of transport API version 5 (unreleased).
  `UO3DSenderComponent::GetSenderMetricsHandle()` is new. Tests:
  `Open3DBroadcast.Shared.Metrics.SenderHandles.AggregateIsTheSum`,
  `Open3DBroadcast.Transport.NNG.RecordsIntoConfigSenderMetrics`,
  `Open3DBroadcast.Sender.Metrics.ComponentPassesItsHandle`.

- **Per-receiver metrics** (SHR-38, ADR 0012 PR 3a): each receiver source records through its
  own `FO3DReceiverMetricsHandle` (`FO3DPerformanceMetrics::AcquireReceiverMetrics`), which adds
  to its counters and to the context's aggregate, so the aggregate equals the sum of every handle,
  released ones included, and the HUD and CSV output are unchanged. The decoder, scheduler and
  concealment get the handle from their source. Rolling averages and peaks stay aggregate only;
  the subject count and gate occupancy are also kept per source. `o3d.DumpMetrics` gains a
  `[RECEIVER SOURCES]` section with each live source, named by its transport and redacted
  endpoint, and `Reset()` (`o3d.ResetMetrics`) also zeroes the handles.
  `FO3DReceiverSource::GetMetricsHandle()` is new. Receiver sources use the default context
  until ADR 0012 PR 4. Tests: `Open3DBroadcast.Shared.Metrics.ReceiverHandles.AggregateIsTheSum`,
  `Open3DBroadcast.Receiver.Metrics.EachSourceCountsItsOwn`; the residual-gap test reads its
  source's handle.

- **Transports record into their runtime context** (SHR-38, ADR 0012 PR 2):
  `FO3DTransportConfig` gained `Context` (an `FO3DRuntimeContext`; empty means the default
  context), and the NNG, MoQ and WebRTC senders resolve it in `Initialize` with
  `FO3DRuntimeContext::OrDefault` and record their sender and transport metrics there instead of
  into `FO3DPerformanceMetrics::Get()`. The WebRTC connection callback sets its own transport
  counters instead of looking them up by name. `IOpen3DSender::Initialize` now documents that no
  send may be in flight while it runs. Part of transport API version 5 (unreleased). Nothing
  sets `Context` yet, so every transport still records into the default context; the sender
  component passes one in ADR 0012 PR 4. CI: `Build/Scripts/check-transport-metrics.py` (with a
  self-test) fails when a transport module calls `FO3DPerformanceMetrics::Get()`. Test:
  `Open3DBroadcast.Transport.NNG.RecordsIntoConfigContext`.

- **Runtime context** (SHR-38, ADR 0012 PR 1): `FO3DRuntimeContext` owns one set of the
  data-path services: performance metrics (with their transport metrics registry), an audio bus
  and a control bus. Two contexts never see each other's audio, control or metrics.
  `FO3DRuntimeContext::Default()` is the process default, created when Open3DShared starts, and
  `FO3DAudioBus::OnPcm16()`/`PublishPcm16()`, the `FO3DControlBus` statics and
  `FO3DPerformanceMetrics::Get()` forward to it, so nothing changes for code that uses them. The
  buses gain instantiable `FO3DAudioBus::FInstance` and `FO3DControlBus::FInstance`, and
  `FO3DPerformanceMetrics` can be constructed. The control receive override stays process-wide.
  Nothing uses a non-default context yet; transports, receiver sources, sender components and
  the gameplay components follow in ADR 0012 PRs 2 to 4. Tests:
  `Open3DBroadcast.Shared.RuntimeContext.ContextsAreIsolated` and `.StaticsUseDefault`.

- **Sender capture console commands** (CORE-12): `o3d.Sender.Capture.Start [file]` records
  every payload the senders in the process serialize, verbatim, to a `.o3dscap` file (relative
  paths go under `Saved/O3DCaptures`), and `o3d.Sender.Capture.Stop` closes it. The input for
  `apps/QuantEval` and replay; record takes with the default (legacy) encoding so every payload
  is a full frame. One atomic load per payload while off. Test:
  `Open3DBroadcast.Sender.Capture.RecordsEveryPayload`.

- **Archived: the MotionBuilder and Maya plugins, `python/` and the Sphinx site** (WP-A7,
  CORE-28; maintainer, 2026-10-03). `plugins/mobu`, `plugins/maya`, `python/` (two stale
  scripts, not bindings) and `sphinx/` are removed from the tree, `plugins/mobu` from the root
  CMake build, and the manual `Documentation` workflow (`doc.yml`, which only built and
  published `sphinx/`) is gone. They are kept, unchanged, at the git tag
  `archive/dcc-plugins-python-sphinx`. The apps in `apps/` are unchanged.

- **A new receiver gets a full Subject on the next frame** (ADR 0005 (vi)). `IOpen3DSender`
  gained `SetPeerJoinedCallback(FO3DPeerJoinedCallback)` (default: no-op), called on any thread
  when the sender gains a peer that has seen nothing yet. The sender pipeline sets the callback
  when it attaches a sender; it only sets an atomic flag, which the worker consumes before the
  next frame and answers with a full sync of every subject
  (`FO3DSenderSerializer::RequestFullSyncAll`). A receiver joining mid-stream no longer holds
  the subject until the periodic full sync (`FullSyncIntervalSeconds`).
  - **TCP** calls it when it accepts a receiver; **NNG** for each added pipe (a subscriber, the
    pair peer, a pull socket). Both now report `bPeerJoinSignal`. UDP and MoQ have no join
    event; WebRTC (participant join) waits for verification against the LiveKit FFI (ADR 0005
    Q4).
  - Transport API: stays `O3D_TRANSPORT_API_VERSION` 5 (no release since v0.9.6 carried it).
    A third-party sender needs no change; one that can detect peers overrides the new method
    and sets `bPeerJoinSignal`.
  - Tests: `Open3DBroadcast.Sender.Pipeline.PeerJoinedForcesFullSync`,
    `Open3DBroadcast.Transport.Sockets.Tcp.PeerJoinedOnAccept`, the NNG data round trip (the
    subscriber's pipe is reported), and the capability expectations for TCP and NNG.

- **Residual coding is used only on transports that deliver reliably and in order** (ADR 0005
  (iii)). With `bEnableResidualCoding` on a transport whose capabilities report `Unreliable`
  or `Unknown` (UDP, NNG pub, MoQ, WebRTC with `webrtc.prefer_lossy`), the sender sends
  what it would with residual coding off (full snapshots, or quantized updates only when
  `bEnableQuantization` is set itself) and logs one Warning per capture and transport. An
  earlier version of this change fell back to quantized frames, which switched quantization on
  without the user enabling it; that was changed before release because quantization has known
  rotation artifacts (CORE-12, #247). The decision uses the running sender's `GetCapabilities()`, so a
  transport attached or switched mid-capture changes the mode, and the encoding fingerprint
  makes the next frame a full sync. Loopback, TCP, NNG pair or push, and WebRTC's reliable
  channel keep residual coding.
  - **Details panel:** the Residual category shows the same warning while residual coding is
    on and the selected transport, with its current options, is not `ReliableOrdered`
    (`UO3DSenderComponent::GetConfiguredResidualFallbackWarning`, from the transport
    registry's capabilities; no secrets are read). The Residual and quantization tooltips now
    describe this and the receivers' hold until the next full sync.
  - API: `UO3DSenderComponent::ResolveEncodingMode`, `GetResidualFallbackWarning`,
    `GetConfiguredDeliveryGuarantee`, `GetConfiguredResidualFallbackWarning`.
  - Tests: `Open3DBroadcast.Sender.Encoding.ResidualFallsBackOnUnreliableTransports` (the
    decision table, the configured warning, and a capture on the fake transport made
    unreliable by the new `fake.delivery` option: quantized updates and one warning).

- **Receivers hold a subject instead of applying an update they cannot decode correctly**
  (ADR 0005 (ix); CORE-5, CORE-6). For sequenced frames (every UE sender since #341), an update
  relative to a full Subject the receiver missed, or a residual update after a lost frame, is
  dropped, and the subject is not pushed to LiveLink until its next full Subject (at most
  `FullSyncIntervalSeconds`, 1 s by default; concealment or LiveLink's hold covers the gap).
  Before, such updates were applied to the wrong anchors or residual history and the pose was
  wrong until the next full Subject. A receiver that joins mid-stream also waits for a full
  Subject. New receiver metric `UpdatesAwaitingFullSync` counts the dropped updates.
  - Residual streams recover only at a full Subject, not at a residual cadence keyframe: a
    cadence keyframe does not reset the predictor history on either end, so decoding from it
    after a loss would still diverge (a deviation from ADR 0005 (ix), recorded in its
    implementation notes).
  - **The sender sends a full Subject on the next frame after a full Subject or residual update
    it did not deliver** (refused by the transport for any reason, or serialized with no
    transport attached; before, only a full Subject refused with `DroppedBackpressure` was
    followed by one), so a hold caused by the sender lasts one frame instead of up to
    `FullSyncIntervalSeconds`. A refused quantized update stays applicable across the gap and
    changes nothing. Network loss and a receiver joining mid-stream still wait for the next
    periodic full Subject (until the peer-joined trigger, ADR 0005 (vi)).
  - Unsequenced residual streams (parsed without a context) have no safe resync point either
    except a full Subject: the decoder refuses updates it has no history for, but rebuilds
    history from later cadence keyframes, which does not match the sender. No current sender
    writes unsequenced residual frames.
  - Tests: core `resync_contract_tests` (missed full Subject, residual gap with the pose
    matching the sender on every frame after the resync, new epoch, unset `ref_seq`, decoder
    without history, gap detection); `Open3DBroadcast.Receiver.Correctness.
    ResidualGapHoldsUntilFullSync` through the real receiver source;
    `Open3DBroadcast.Sender.Pipeline.RefusedResidualUpdateForcesFullSync` and
    `.UndeliveredFullSyncIsSentAgain`. The decoder tests
    that asserted the zero-reference fallback now assert the drop.

- **The UE sender stamps its frames** (SND-15, CORE-29; ADR 0005 (iv)). `FO3DSenderSerializer`
  writes every frame through a per-subject `O3DS::StreamWriter`, in the legacy, residual and
  quantized encodings, so frames carry `tx_seq`, `tx_wallclock_us` and `frame_epoch`. Receivers
  now take UE senders' frames through the reorder gate (reordering, duplicate drop), map their
  clock from `tx_wallclock_us`, and can conceal starved subjects; before, only the legacy
  timestamp check ran. The counter is per subject because a receiver keys streams by subject
  names and each frame carries one subject. Stop clears a subject's writer with its cache; the
  next frame starts a newer epoch, which the gate takes as a restart. A payload serialized while
  no transport is attached is not sent, so the receiver sees that `tx_seq` as lost. Test:
  `Open3DBroadcast.Sender.Wire.FramesTakeTheGatedPath`; `LegacyReuseKeepsBytes` now builds its
  expected frame with the same stamp and checks the per-subject numbering.

- Editor categories renamed from Open3DStream to Open3DBroadcast; CreatedBy updated. The Details panel, Blueprint action menu and Add Component list now group the plugin's properties, functions and components under **Open3DBroadcast** (for example `Open3DBroadcast|Sender|Control`) instead of **Open3DStream**. Only display categories changed: property names, config sections and ini keys are the same, so saved levels, Blueprints, LiveLink presets and project settings load unchanged. The LiveLink source is still listed as "Open3DStream Receiver". Both `.uplugin` files now say `"CreatedBy": "Lifelike & Believable and Open3DStream Contributors"`; `CreatedByURL` is unchanged.
- The largest reassembled UDP message the receiver accepts drops from 50 MiB to 4 MiB by default; set the new `udp.maxframe` receiver option to raise it (up to 50 MiB).
- Core API: `UdpMapper::addFragment` now takes `(sourceKey, data, size, nowMs)`, and `UdpMapper` takes an optional `UdpReassemblyConfig`.
- Core API: `SubjectList::Parse()` takes an optional `std::vector<ParsedSubjectInfo>*` that reports the subjects a packet touched and whether each got a full descriptor. `ParseUpdate()` and `ParseUpdateResidual()` return `bool` (applied or not) instead of `void`. A node with a null entry in a subject's node list is rejected.
- Core API: new `src/o3ds/receiver_streams.h` with `PeekPacketMeta`, `SkeletonFingerprint`, `LegacyOrdering` and `ReceiverStreamTable`, the UE-independent receiver state used by `FO3DReceiverSource`.
- Core API: `ConcealmentEngine::TryRenderAhead()` returns true at most once per `ObserveRealFrame()`.
- Receiver: legacy (no `tx_seq`) timestamp ordering now runs before the packet is parsed, so a dropped duplicate or out-of-order frame no longer changes parse state. A packet that fails verification is rejected before either path.
- WebRTC: new `webrtc.room` option, shown as **Room** in the sender and receiver panels. Auto-fetch mode requests tokens for this room on both sides and fails to initialize when it is empty. `StreamId` is no longer used as the room name, so existing auto-fetch setups must set a room (TRF-25).
- WebRTC: the transports call LiveKit through a per-instance function table (`FLkFfiApi`, ADR 0006 option F2) and take an optional token fetcher factory, so tests can run them against a fake. The mock token server takes a `LIVEKIT_API_KEY` issuer so its tokens work with `livekit-server --dev`. Manual test steps are in `docs/testing/webrtc-manual-test.md`.

- UE sender: new `FullSyncIntervalSeconds` property (default 1.0 s, 0.25 to
  10 s). In residual and quantized modes a full skeleton and pose is sent at
  least this often, and also on start, rename, and any change to the
  skeleton, the curve list or the encoding settings (SND-13, ADR 0005 (ii)).
- UE sender: per-frame curve epsilon/delta filtering is off in residual and
  quantized modes; include/exclude patterns still apply.
- UE sender: a NaN or Inf curve value is sent as 0 when "Drop NaN and
  Infinity" is on, as the property describes. It used to drop the curve for
  that frame.
- UE sender: `FO3DSenderSerializer` no longer listens to `OnDescriptorReady`
  and no longer reads component properties. Frames carry the descriptor and
  an `FO3DSenderEncodingSettings` snapshot; `SerializePoseFrame()` is public.

- TCP transport options (documented in `Transport_Module_Comparison.md`): new receiver options `tcp.connecttimeout` (default 5 s), `tcp.maxframe` (default 4 MiB, up to 50 MiB), `tcp.backoff` (default 500 ms) and `tcp.maxbackoff` (default 5000 ms); new sender options `tcp.maxqueue` (default 4 MiB, the old fixed cap), `tcp.maxqueueage` (default 1000 ms), `tcp.stalltimeout` (default 2000 ms) and `tcp.keepalive` (default 1000 ms) (TRB-9, TRB-14).
- The largest TCP frame the receiver accepts drops from 50 MiB to 4 MiB by default; raise it with `tcp.maxframe`.
- TCP sender: frames that waited in the send queue longer than `tcp.maxqueueage` are dropped before sending and counted in `DroppedFrames`, so a slow link no longer builds up seconds of stale mocap (TRB-14). Set it to 0 to keep every frame. The queue byte accounting uses the atomic queue from WP-S5 (TRB-3); WP-A1 replaces it with the shared `FO3DSendQueue`.
- TCP receiver: each `Poll()` handles up to 256 frames or 8 MiB, up from 16 frames.
- MoQ: new `connect_timeout` (alias `moq.connect_timeout`) transport option,
  in seconds, default 15, clamped to 1-120 (WP-S8).
- MoQ: library validation checks every moq-ffi export the module binds,
  and `moq_version` is required. A missing version used to be treated as
  optional and then fail the Draft 07 check anyway (TRF-29).
- MoQ: every moq-ffi call goes through a per-instance function table,
  `FMoQFfiApi` (ADR 0006 option F2). The session wrapper, sender and
  receiver accept a table at construction, which the new fake-FFI tests use.

- Shared audio API (WP-S10): `O3DAudio::FFrameEncoder::BuildEncodedFrame` is
  replaced by `EncodeBuffer`, which appends zero or more frames.
  `FO3DSinkAudioEncoder::Encode` now returns `TArray<O3DAudio::FEncodedFrame>`
  and `EncodeUnified` returns `TArray<TArray<uint8>>`; each message carries its
  own frame's timestamp.
- `FO3DOnAudioPcm16` (the audio bus delegate) passes `TConstArrayView<uint8>`
  instead of `const TArray<uint8>&`. The view is valid only during the
  broadcast; listeners that keep the bytes must copy them.
- `O3DAudio::DeserializePcm16Frame` and `DeserializeEncodedAudioFrame` take an
  optional `EAudioParseError*` that says why a buffer was rejected. New
  `ValidateAudioMeta`, `IsSupportedSampleRate` and
  `SerializeEncodedAudioFrameAfterPrefix`; new `O3DS::WriteUnifiedHeaderInPlace`.
- `FO3DPerformanceMetrics`: transports get a stable handle with
  `AcquireTransportMetrics(FName)` and update it without a lock (the MoQ, NNG
  and WebRTC senders now do). `GetOrCreateTransportMetrics` and
  `GetAllTransportMetrics` are removed; use `AcquireTransportMetrics`,
  `FindTransportMetrics` (returns a shared pointer) and
  `GetTransportMetricsSnapshot`. `GetAllocationRecords` returns a copy. The
  metric fields are `std::atomic`, and the unused `LastCaptureTime` and
  `LastApplyTime` fields are removed.
- `FO3DAudioOpusEncoder` and `FO3DAudioOpusDecoder` are no longer copyable.
  New `GetFrameSizeSamples`, `GetLookaheadSamples` and
  `FO3DAudioOpusDecoder::DecodeLost` (packet-loss concealment).
- New `FO3DAudioResampler` (Open3DShared), used by the sender's capture path.
- `EO3DSenderAudioSource::GameAndMic` was never implemented; it is now hidden
  in the editor. The capture source always follows the capture mode.

### Credentials (WP-S9, ADR 0004)

Transport credentials are no longer saved with levels, Blueprints, `GameUserSettings.ini` or LiveLink connection strings and presets, and are no longer logged (SND-10, RCV-3, TRF-21, TRF-22, SHR-11, LIC-1).

- Each transport customization declares its secret option keys (`SecretOptionKeys`) and, optionally, an environment variable per key (`SecretEnvVars`). WebRTC declares `webrtc.token` and the new `webrtc.tokenEndpointAuth`.
- A secret is resolved when the transport starts, in this order: the value set in this session (editor panel, or the new Blueprint node **Set Transport Secret**), then an environment variable, then a value remembered on this machine (editor only). The variables are `O3DB_WEBRTC_TOKEN` and `O3DB_WEBRTC_TOKEN_ENDPOINT_AUTH`; for a credential profile other than `default`, `<NAME>__<PROFILE>` is tried first.
- New `<transport>.credentialProfile` option (for WebRTC, `webrtc.credentialProfile`, default `default`). It is saved with the component or source and selects which stored credentials apply.
- "Remember on this machine" stores the value in the per-user `EditorPerProjectUserSettings.ini` under `Saved/Config`, Base64-encoded but not encrypted. It is never written to the project's `Config/` folder and is not available in packaged games.
- WebRTC panels: the Access Token and the new Token Endpoint Credential are password fields that open empty. Each shows where its value comes from ("Not set", "Set for this session", "Remembered on this machine", "From environment variable ..."), with a **Clear** button and a "Remember on this machine" checkbox. A warning appears when Auto Token Fetch is off and no token is available. There is a new Credential Profile field.
- New `UO3DCredentialLibrary` with `SetTransportSecret` and `ClearTransportSecret` for Blueprints and C++ in packaged games. There is no getter.
- New C++ API in Open3DShared: `FO3DSecretStore`, `O3DRedact::Value`, `O3DRedact::Url` and `O3DHelpers::IsHttpsOrLoopbackHttpUrl`; `FO3DTransportConfig::Secrets` carries resolved secrets to the transport. `UO3DSenderComponent` gains `SetTransportSecret`, `ClearTransportSecret`, `SetTransportSecretPersistence`, `GetTransportSecretStatus`, `IsTransportSecretKey` and `GetCredentialProfile`. Open3DShared now contains a `UCLASS` and runs UHT.
- `FO3DTransportConfig::ToDebugString()` prints secrets as key and `<set>` only, redacts values whose key looks sensitive (`token`, `secret`, `password`, `auth`, `apikey` and similar), and prints URLs without query values, user-info or fragment.
- MoQ relay, NNG, WebRTC and receiver source URLs are logged through `O3DRedact::Url`. The WebRTC token fetcher no longer logs response bodies; it logs the status code and response length.
- WebRTC token requests send `Authorization: Bearer <value>` when `webrtc.tokenEndpointAuth` resolves, and no longer send a `grants` object. The token endpoint must authenticate callers and decide grants itself; see "Token endpoint requirements" in the WebRTC `USER_GUIDE.md`.
- `Tests/mock-token-server.py` (WebRTC module) exits unless `API_SECRET` is set, ignores grants sent by the client, rejects roles other than `publisher` and `subscriber`, and computes token times in UTC (TRF-35).
- `FO3DTransportConfig::bPersistToken` is deprecated. Nothing reads or sets it; WP-A1 removes it.

**Breaking changes**

- **Migration warning and resave.** When a level, Blueprint, `GameUserSettings.ini` or LiveLink connection string saved by an older version still contains a declared secret, it is moved into this session's store and removed from the loaded data, and one Warning names the asset or source and the key (never the value). The file on disk still contains the secret until you resave the asset or recreate the LiveLink source. Nothing is saved automatically. Migration only happens when the transport module is loaded.
- **Tokens no longer survive an editor restart by default.** Tick "Remember on this machine", set an environment variable, or use Auto Token Fetch.
- **Plain `http://` token endpoints are refused** unless the host is `localhost`, `127.0.0.1` or `::1`. Use `https://` for any other host.
- **Token endpoints no longer receive `grants`.** A token server that relied on client-sent grants must decide them from the caller's role or identity.
- **The mock token server needs `API_SECRET`.** It no longer defaults to `test-secret`.
- `UO3DSenderComponent::GetTransportOption` returns an empty string for a declared secret key, and `SetTransportOption` stores such a key in the secret store instead of `TransportOptions`. `webrtc.token` is no longer copied into `FO3DTransportConfig::AdvancedParams`; read it from `Secrets` (or `Token`, filled by the WebRTC customization).
- `FO3DTokenFetchRequest::AdditionalGrants` is removed.

### Binaries, symbols and DLL loading (WP-F3)

- The committed `moq_ffi.pdb` and `livekit_ffi.pdb` are removed from the
  plugin, and `Open3DTransportMoQ.Build.cs` no longer stages `moq_ffi.pdb`
  into packaged games (FAB-4). Symbols go to release assets; see
  "Debug symbols" in `Build/README.md`, which also shows how to get the
  removed files from git history. `fab-package.py` now fails when git tracks
  a `.pdb` anywhere under the plugin, including in an excluded module; the
  `**/*.pdb` exclude rule that used to drop them silently is gone.
- New `FO3DFfiLibrary` in Open3DShared (`O3DFfiLibrary.h`, ADR 0007 item 7).
  The MoQ and WebRTC modules load `moq_ffi.dll` and `livekit_ffi.dll` through
  it; the three separate loaders are gone, including the WebRTC receiver's,
  which probed two paths that do not exist (TRF-28). The DLL locations are
  unchanged.
- WebRTC no longer registers its transport (factories and editor panels) when
  `livekit_ffi.dll` fails to load. It used to register anyway, and the first
  LiveKit call then failed on delay-load (TRF-14). MoQ already behaved this
  way.
- Module shutdown in MoQ and WebRTC stops every live transport instance
  before unloading the FFI DLL. If a component or LiveLink source still holds
  an instance after that, the DLL stays loaded until process exit instead of
  being freed under it, and a warning names the count (TRF-14).
- Third-party includes (o3ds core, moq_ffi, livekit_ffi, nng, opus) are
  wrapped in `THIRD_PARTY_INCLUDES_START`/`END`, and the o3ds, moq_ffi and
  livekit_ffi include directories are `PublicSystemIncludePaths` (BUILD-3).
- New tests `Open3DBroadcast.Shared.FfiLibrary.*` cover path lookup, load
  failures and the shutdown sequence with a live (fake) transport instance.

### Developer material out of the plugin (WP-F6)

- Planning, review and analysis notes move from the plugin's `Source/` to
  `docs/dev/<Module>/` (HYG-1): five MoQ documents and three WebRTC
  documents. The WebRTC mock token server and its README move to
  `docs/dev/Open3DTransportWebRTC/Tests/`; run it from there
  (`docs/testing/webrtc-manual-test.md` is updated). The module READMEs and
  the WebRTC USER_GUIDE stay in `Source/`.
- The root-level `MOQ_TRANSPORT_IMPLEMENTATION_PLAN.md`,
  `MOQ_PLAN_SUMMARY.txt` and `PRODUCTION_READINESS_JWT_TOKEN_AUTO_FETCH.md`
  move to `docs/dev/` (HYG-4).
- `fab-package.py` fails when git tracks a `.py`/`.pyc` anywhere under the
  plugin, or a Markdown file under `Source/` other than a `README.md` or
  `USER_GUIDE.md` outside `ThirdParty/`, including in an excluded module.
  The `.py`, `.pyc` and `Source/*/Tests/**` exclude rules are gone.
- The `o3d.ProfileGuide` console command is removed. It printed internal
  investigation notes at Warning level (SHR-27). `o3d.DumpMetrics` and
  `o3d.ResetMetrics` are unchanged.
- The NNG README no longer contains a public IP address; the repeater
  example uses `<repeater-host>` (TRB-44, IP part).
- ProjectSandbox opens `ReceiverTest` in the editor instead of the missing
  `O3DBroadcastMap`, its `.uproject` is strict JSON, its `.gitignore` no
  longer ignores the tracked `Content/`, and `.ignore` drops the old
  `Open3DStream` paths (HYG-3).
- Deleted, as nothing uses them (CI-7): `package.py`, `o3ds.nsi`,
  `usr/UE_5.4` and `usr/UE_5.5` plugin stubs, `scripts/test_package_layout.py`,
  `build.bat`, `build_env.bat`, `build_doc.bat`, `thirdparty/build.bat`,
  `update_protocol.bat`, and the `create-webrtc-audio-issues.yml` workflow
  with its script. `Setup-UE.ps1` defaults to UE 5.7; `windows.yml`,
  `linux.yml` and `doc.yml` use `actions/checkout@v4`; `doc.yml` installs
  `breathe` and deploys with `GITHUB_TOKEN`.

### One transport registry (WP-A1 PR 1, ADR 0007 step 1)

- **Interfaces moved to Open3DShared.** `IOpen3DSender`, `IOpen3DReceiver`,
  their audio sinks, `ISerializedFrameConsumer` and `FO3DTransportConfig` now
  live in `Open3DShared/Public/Transport/` (`O3DSenderInterface.h`,
  `O3DReceiverInterface.h`, `O3DSerializedFrameConsumer.h`,
  `O3DTransportTypes.h`) and are exported by Open3DShared. Class layouts and
  virtual function tables are unchanged.
- **One registry (SHR-12, SND-23, RCV-28).** New
  `Transport/O3DTransportRegistry.h`: a transport registers one immutable
  `FO3DTransportDescriptor` (sender and receiver factories, the configure
  functions, and per-role secret keys and option schema, which is the WP-F7
  `FO3DTransportOptionSchema`) with `FO3DTransportRegistry::Get().Register()`
  and keeps the returned `FO3DTransportRegistration`, whose destructor
  unregisters. A second registration under a taken name is refused (it used
  to override silently), and so is a descriptor built for another
  `O3D_TRANSPORT_API_VERSION`. `OnTransportsChanged` fires after each change.
  Every transport (TCP, UDP, NNG, MoQ, Loopback, and WebRTC in the add-on)
  now registers once instead of four times.
- **Pickers match what can be created (RCV-28).** The sender component's and
  the LiveLink source's transport lists, the Details panel and the "Add
  Source" panel list exactly the names that have a factory for that role,
  from the same entries `CreateSender` and `CreateReceiver` use. A transport
  that registered only a customization is no longer listed.
- **No pointer into the registry (RCV-27).** `Find()` returns a
  `TSharedPtr<const FO3DTransportDescriptor>` that stays valid after the
  transport unregisters; the component and source call the configure
  function through it, outside the lock.
- **Deleted:** `FSerializedFrameConsumerRegistry` and
  `SerializedFrameConsumerRegistry.cpp`, which nothing ever populated
  (SHR-24). The Loopback and WebRTC receivers no longer fall back to it; a
  receiver without `SetConsumer` drops frames as before.
- **Deprecated, removed in the next minor release** (with an
  `O3D_TRANSPORT_API_VERSION` bump): `O3DSenderInterface.h`,
  `O3DReceiverInterface.h`, `O3DSenderRegistry.h`, `O3DReceiverRegistry.h`,
  `O3DSenderTransportCustomization.h`, the customization part of
  `O3DReceiverTransportCustomization.h`, `Open3DShared/Public/O3DTransportTypes.h`
  and `SerializedFrameConsumerRegistry.h`. They are forwarding shims:
  `O3DTransport::RegisterSender`/`RegisterReceiver` and
  `O3DSender::`/`O3DReceiver::RegisterTransportCustomization` each fill part
  of one legacy descriptor, so an out-of-tree transport still compiles and
  registers. `FindTransportCustomization` returns a copy that stays valid
  until the transport registers again or unregisters. The receiver secret
  helpers in `O3DReceiverTransportCustomization.h` (`IsSecretOptionKey`,
  `ResolveSecrets`, ...) are not deprecated.
- **Compatibility.** `O3D_TRANSPORT_API_VERSION` stays 1 while the shims
  exist (the control channel later raised it to 2; see Schema/Protocol). The interface classes are now exported by Open3DShared instead of
  Open3DSender and Open3DReceiver, so the WebRTC add-on (or any out-of-tree
  transport) must be rebuilt against this release, as for every release.
- **Tests.** New `Open3DBroadcast.Shared.TransportRegistry.*` (register and
  unregister, invalid descriptors, duplicate names, a lookup that survives
  unregister, concurrent lookups while registering, picker list equals the
  creatable set, deprecated functions forward). The fake transports and the
  conformance suite use the new registry.

### Transport lifetime: drain on unregister (WP-A1 PR 2, ADR 0007 step 2)

- **Live instances are tracked (SHR-13).** `FO3DTransportRegistry::CreateSender`
  and `CreateReceiver` keep a weak reference to every instance they hand out,
  per transport name. `GetNumLiveInstances(Name)` counts the ones still
  referenced, including leaks left by an earlier unregister of that name.
- **Unregistering drains the transport (TRF-14).** Resetting a
  `FO3DTransportRegistration` (or the last deprecated unregister call of a
  legacy entry) removes the name, so nothing new can be created, then
  broadcasts the new `OnTransportUnregistering(FName)`. The sender component's
  transport controller and the LiveLink receiver source subscribe while they
  hold an instance: they stop it and release it, together with the audio
  sink, control publisher, consumer and control sink that go with it. The
  registry then stops anything still referenced (a receiver also loses its
  consumer and control sink) and logs an Error naming the transport and its
  module for what is left. A factory call that races its own unregister has
  its new instance stopped and returns null.
- **Module shutdown order.** Every transport module resets its registration
  first (which drains), then frees its FFI handles. `FO3DFfiLibrary` no longer
  tracks instances itself: its descriptor names its transports
  (`FO3DFfiLibraryDesc::TransportNames`) and `Unload()` asks the registry,
  keeping the DLL loaded until process exit while an instance of one of them
  is still referenced. `TrackInstance` and `StopLiveInstances` are removed.
  MoQ and the WebRTC add-on use the new order; TCP, UDP, NNG and Loopback have
  no FFI handle and drain through their registration.
- **Game thread only.** `Register`, unregistering and the deprecated register
  functions now `check(IsInGameThread())`, as ADR 0007 item 4 requires.
- **Compatibility.** `O3D_TRANSPORT_API_VERSION` is now 3:
  `FO3DFfiLibrary` and `FO3DFfiLibraryDesc` changed layout and the add-on
  constructs them, and the registry gained a documented drain contract. A
  WebRTC add-on built for version 2 logs the mismatch and registers nothing;
  rebuild it against this release. A transport that keeps its own references
  to instances it created through the registry must release them on
  `OnTransportUnregistering`, or it is reported as a leak.
- **Tests.** New `Open3DBroadcast.Shared.TransportLifetime.*`: unregister with
  no instances, unregister during a live session (stops and releases, no leak
  logged), a leaked instance is stopped and reported, 200 register/unregister
  cycles, an instance created during its own unregister is discarded, and the
  sender component and receiver source releasing their instance when a fake
  transport unregisters mid-session. `Open3DBroadcast.Shared.FfiLibrary.*`
  now checks that a fake FFI library is not freed while the registry counts a
  live instance, and is freed after a clean drain.

### Results, connection state and capabilities (WP-A1 PR 3, ADR 0007 step 3)

- **Results instead of bools (SHR-14).** `IOpen3DSender::Initialize`/`Start`
  and `IOpen3DReceiver::Initialize`/`Start` return `FO3DTransportResult`: a
  code (`InvalidConfig`, `NoConsumer`, `NotRunning`, `ResourceUnavailable`,
  `AddressInUse`, `ConnectFailed`, `AuthFailed`, `Timeout`, `Unsupported`,
  `Internal`) and a message. It converts to `bool` explicitly, so
  `if (!Sender->Start())` still compiles. The same failure maps to the same
  code on every transport: Start before a successful Initialize is
  `NotRunning`, a config the transport cannot use is `InvalidConfig`, a
  receiver started without a consumer is `NoConsumer` (it used to start and
  drop every frame), a TCP or NNG port already bound is `AddressInUse`, and a
  WebRTC config without a token source is `AuthFailed`. The sender component
  and the LiveLink receiver source log the code and message.
- **Send results.** `SendSerialized` takes one `FO3DSendPayload` (bytes,
  subject, capture time, full-sync flag) by rvalue and returns
  `EO3DSendResult`: `Queued`, `DroppedBackpressure`, `NotRunning`,
  `NotConnected`, `Invalid` (empty or malformed), `TooLarge` (above the
  transport's limit) or `Unsupported`. It is pure virtual. `SendControl`
  returns the same enum (`Unsupported` by default); the control publisher
  retries anything but `Queued`, as before. A TCP sender with no receiver
  connected returns `NotConnected`. Only `DroppedBackpressure`, and the
  not-running and not-connected cases where a transport counted them before,
  move `DroppedFrames`.
- **Connection state (ADR 0007 item 3).** New `EO3DConnectionState` (`Idle`,
  `Connecting`, `Connected`, `Reconnecting`, `Failed`),
  `GetConnectionState()` and `SetStateChangedCallback()` on both interfaces,
  and `FO3DTransportStats::State`. Every in-tree transport keeps an
  `FO3DConnectionStateTracker` (exported from Open3DShared): reads are
  lock-free; a change runs the callback on the thread that made it, in order,
  never two at once; after `Stop()` returns no late change from a worker or
  FFI thread is applied or reported. TCP sender: `Connecting` while
  listening, `Connected` with a receiver, `Reconnecting` when it leaves (worker
  thread). NNG sender: by pipe count (worker thread). MoQ, WebRTC, TCP and NNG
  receivers: on the game thread (session callbacks, `Tick` or `Poll`).
  Loopback and UDP are `Connected` from `Start`. A failed `Start` leaves
  `Failed`; a precondition failure (`NotRunning`, `NoConsumer`) leaves the
  state unchanged. `FO3DTransportStats` also gained `SendErrors`,
  `ReceiveErrors`, `PendingFrames` and `PendingBytes` (zero where a transport
  does not count them yet).
- **Capabilities (ADR 0007 item 4).** New `FO3DTransportCapabilities`
  (`bSend`, `bReceive`, `bAudioSend`, `bAudioReceive`, `bControl`,
  `bBidirectional`, `bPeerJoinSignal`, `Delivery`, `MaxPayloadBytes`) from
  `GetCapabilities()` on both interfaces, and before any instance exists from
  the descriptor's new `GetCapabilities(Config)` through
  `FO3DTransportRegistry::GetCapabilities(Name, Config, Out)`. It absorbs ADR
  0005's delivery guarantee (`EO3DDeliveryGuarantee`: Loopback, TCP, NNG
  pair and push/pull, WebRTC `ReliableOrdered`; UDP, NNG pub/sub, MoQ and
  WebRTC with `webrtc.prefer_lossy` `Unreliable`) and ADR 0011's
  `SupportsControl`. `SupportsAudio()` and `SupportsControl()` remain as
  non-virtual forwarders to `GetCapabilities()`.
- **Upgrade note for add-on and out-of-tree transport authors.**
  `O3D_TRANSPORT_API_VERSION` is now 4, and a transport built for 3 is
  refused at registration. To port a transport:
  1. Return `FO3DTransportResult::Ok()` or
     `FO3DTransportResult::Error(Code, Message)` from `Initialize` and
     `Start`; return `NoConsumer` from a receiver's `Start` when no consumer
     is set (after the `NotRunning` check).
  2. Replace `SendSerialized(const uint8*, int32, const FString&, double)`
     with `EO3DSendResult SendSerialized(FO3DSendPayload&& Payload)`; take
     ownership of `Payload.Bytes` instead of copying.
  3. Return `EO3DSendResult` from `SendControl`.
  4. Implement `GetCapabilities()`, `GetConnectionState()` and
     `SetStateChangedCallback()` (an `FO3DConnectionStateTracker` member
     does the last two), and remove any `SupportsAudio()` or
     `SupportsControl()` override: they are no longer virtual.
  5. Optionally fill `FO3DTransportDescriptor::GetCapabilities` so pickers
     and the registry know the delivery guarantee before an instance exists.

  The deprecated `Open3DSender`/`Open3DReceiver` forwarding headers and
  register functions still compile; removing them moves to API version 5 or
  later.
- **Tests.** New `Open3DBroadcast.Shared.TransportResult.*`,
  `Open3DBroadcast.Shared.ConnectionState.*` (tracker rules, callback thread),
  `Open3DBroadcast.Shared.TransportCapabilities.*` (registry query, every
  built-in transport's values, NNG per mode) and
  `Open3DBroadcast.Transport.Results.*` (NotRunning, InvalidConfig and
  NotConnected per transport). The conformance suite gained
  ReceiverStartWithoutConsumer, SendEmptyPayloadInvalid, CapabilitiesMatch,
  ConnectionStateLifecycle and ConnectionStateConnected, and every profile
  states its expected capabilities. The TCP tests check the
  Connecting/Connected/Reconnecting sequence; the WebRTC add-on tests check
  its send results, state transitions and `prefer_lossy` delivery. Tests
  that asserted bools now assert the exact result.

### Shared transport building blocks; Loopback migrated (WP-A1 PR 4a, ADR 0007 step 4)

- **New in Open3DShared (`Public/Transport/`, exported):**
  - `FO3DSendQueue` (`O3DSendQueue.h`): one bounded MPSC queue of typed items
    (mocap, audio, control) with lock-free `fetch_add`/`fetch_sub` item and
    byte accounting (TRB-3) and limits per kind, so no kind takes another's
    room. Mocap either drops the oldest frames above a soft cap, with
    producers refused at twice the cap (the ADR 0007 default), or refuses the
    newest frame at the cap (for reliable transports). Audio and control are
    never discarded to make room for mocap (ADR 0011); control has its own
    cap (1,024 envelopes by default). An optional age limit discards stale
    mocap and audio, never control (TRB-14).
  - `FO3DTransportWorker` (`O3DTransportWorker.h`): a transport's background
    thread that runs a body in a loop and wakes on an enqueue, `Wake()` or
    `Stop()`; and `FO3DReconnectPolicy`: exponential backoff with jitter,
    reset on success, optional attempt limit (TRB-4, TRF-6, TRF-20).
  - `FO3DUnifiedReceiveDemux` (`O3DUnifiedReceiveDemux.h`): classifies a
    received buffer once and routes mocap to the consumer, audio to the audio
    sink (one Opus decoder per stream, SHR-15), control to the control sink
    through `O3DS::TryGetControlPayload`, and counts keepalives, malformed,
    oversize, unknown-kind and rejected-audio buffers (TRB-38, TRB-37). An
    envelope whose header does not fit its buffer is now malformed, not
    legacy raw mocap. It holds the consumer and sinks until `ReleaseSinks()`
    (TRF-38).
  - `FO3DAudioPublishState` and `FO3DQueuedSenderAudioSink`
    (`O3DSenderAudioSinkBase.h`): the WP-S5 lifetime gate, the transport's
    send queue and the last-subject slot, shared with the audio sinks, which
    encode on the audio thread and enqueue audio items; a sink never
    references its sender and never enqueues after `Stop()` or into a later
    session. `FO3DSenderAudioSinkBase` and `FO3DGatedSenderAudioSink` moved
    here from Open3DSender; `O3DSenderAudioSinkBase.h` in Open3DSender
    forwards for one release.
  - `O3DTransportOptions` (`O3DTransportOptions.h`): strict typed option
    getters (`80abc` is no longer port 80) and `ParseHostPort` (scheme, path
    and query tolerated, bracketed IPv6, ports 1 to 65535, optional default
    port), plus `ResolveHostPort`, which resolves host names through the
    socket subsystem on a worker thread (TRB-26).
  - `O3DAudio::TryGetAudioPayloadCodec`: reads the codec of a bare audio
    payload from its header, beside the shared audio (de)serializers (SHR-35).
- **Removed:** `O3DHelpers::NormalizeTcpUrlHostPort`, which rewrote
  `tcp://192.168.1.10` to `tcp://192.168.1:10` and had no callers (SHR-9).
- **Loopback runs on the shared pieces.** Its channel is one
  `FO3DSendQueue` (mocap refuses the newest frame when full, as before;
  `loopback.maxqueue`, `loopback.maxaudioqueue` and the 1,024-envelope
  control cap keep their meaning), the receiver's `Poll` feeds an
  `FO3DUnifiedReceiveDemux`, and its audio sink is `FO3DQueuedSenderAudioSink`.
  Mocap, audio and control now leave the channel in the order they were sent
  (control used to be delivered before the frames of the same `Poll`); each
  kind keeps its own limit. Audio travels through the channel as a unified
  audio envelope, so Loopback exercises the network audio format, and the
  receiver's `BytesReceived` counts the envelope. The sender's
  `GetStats()` fills `PendingBytes`. The module no longer depends on
  Open3DSender or Open3DReceiver: its configure functions read the channel
  and queue options from the transport config. The queue option's tooltip
  now says that a full channel refuses new frames, which is what it always
  did. Net transport source lines: -311.
- **API version stays 4.** Only standalone types were added and two classes
  no add-on uses changed module; no interface layout, vtable or threading
  rule changed.
- **Tests.** New `Open3DBroadcast.Shared.SendQueue.*` (limits, both mocap
  policies, control and audio never dropped for mocap, age limit, FIFO across
  kinds, four producers against a live consumer),
  `.TransportWorker.*`, `.ReconnectPolicy.*`, `.ReceiveDemux.*` (raw and
  enveloped mocap, control, malformed, oversize, unknown, keepalive, audio,
  sink release), `.AudioSinkBase.*` (wire formats, lifetime gate, 1,000
  close cycles under a fake audio thread), `.HostPort.*` (IPv6 brackets,
  missing and bad ports, bad hosts, resolution) and
  `.TransportOptions.TypedGetters`; `Open3DBroadcast.Transport.Loopback.Audio.IndependentOfFrameQueue`
  and `.Lifetime.StopWhileSending` (four send threads and an audio thread,
  1,000 Stop cycles).

### TCP on the shared transport blocks (WP-A1 PR 4b, ADR 0007 step 4)

- **Wire format unchanged.** Same frame header, keepalive, envelopes, option keys and defaults.
- **Sender.** Frames, audio and control are items on one `FO3DSendQueue`, and an
  `FO3DTransportWorker` writes each one as a TCP frame (the header is written on the worker,
  so the payload is no longer copied on the calling thread). TCP is ReliableOrdered, so a full
  queue refuses the newest frame (`DroppedBackpressure`) and never discards a queued one.
  Changes:
  - `tcp.maxqueue` now bounds the payload bytes of frames and, separately, of audio. Control
    has its own cap of 1,024 envelopes, so a full frame budget no longer refuses audio or control.
  - `tcp.maxqueueage` discards stale frames and audio; control no longer expires there (its
    TTL and snapshots handle staleness, ADR 0011).
  - `DroppedFrames` counts frames only; audio discarded without a client is no longer counted.
  - `PendingFrames` and `PendingBytes` are filled.
  - The audio sink is the shared `FO3DQueuedSenderAudioSink`. It still refuses PCM while no
    receiver is connected, through the new `FO3DAudioPublishState::SetPeerReady`.
  - The bind address must be an IP address or a wildcard, so `Start` never resolves a name on
    the game thread; a host name was never usable there.
- **Receiver.** The socket moved to an `FO3DTransportWorker`. It resolves the host with
  `O3DTransportOptions::ResolveHostPort`, so host names now work (`tcp://mocap-pc.local:17700`)
  without blocking the game thread, and IPv6 senders are reachable (TRB-26). It connects,
  reconnects with `FO3DReconnectPolicy`, reads and frames the stream. Payloads go through a
  bounded hand-off queue (8 MiB, or one `tcp.maxframe` if larger) to `Poll`. When that queue is
  full the worker stops reading, so TCP flow control holds the sender back. `Poll` feeds
  `FO3DUnifiedReceiveDemux` with the same per-call bounds (256 payloads or 8 MiB). Changes:
  - Connection state changes after `Start` are reported from the worker thread, as the TCP
    sender's already were.
  - The receiver connects even when nothing calls `Poll`.
  - `Start` no longer fails with `ConnectFailed` for a host it cannot reach or resolve; it
    keeps retrying with backoff. A malformed endpoint is still `InvalidConfig` at `Initialize`.
  - The reconnect delay has ±20% jitter.
  - The consumer is held strongly and released in `Stop` (TRF-38); it used to be held weakly.
  - A damaged envelope (magic present, header does not fit) is dropped instead of being passed
    on as raw mocap.
  - `ReceiveErrors`, `PendingFrames` and `PendingBytes` are filled.
- **Options.** The endpoint is parsed with `O3DTransportOptions::ParseHostPort` (ports 1 to
  65535 in digits only, bracketed IPv6), and every `tcp.*` value with the strict getters, so
  `8000abc` is no longer port 8000. The TCP configure functions read the config only.
  `SocketsTcpAudio.*` and `O3DSockets::BuildTcpUri` are deleted. `Open3DTransportSockets`
  still depends on Open3DSender and Open3DReceiver for UDP's configure functions; that goes
  with the UDP migration (PR 4c). Net transport source lines: -195.
- **API version stays 4.** `FO3DAudioPublishState` gained `SetPeerReady`/`IsPeerReady`; the
  add-on does not use it.
- **Tests.** New `Open3DBroadcast.Transport.Sockets.Tcp.AudioIndependentOfFrameQueue`,
  `.ReceiverBacksOffWithoutSender` (the worker connects and backs off without `Poll`, and data
  resets the backoff) and `.StopWhileSending` (four send threads and an audio thread, 1,000 Stop
  cycles, 50 of them with a connected client). `SocketsTesting.h` gained
  `TcpReceiverGetFailedConnectAttempts`. The existing TCP, sockets and conformance tests are
  unchanged.

### Metrics, helpers and a console command cleaned up (WP-A6 PR 2: SHR-25, SHR-34, SND-32)

- **`o3d.DumpMetrics` logs at `Display`** instead of `Warning` (about 60 lines of informational
  output), and so does `o3d.ResetMetrics` (SHR-25).
- **`o3d.ResetMetrics` clears everything**: the receiver's per-operation timings (parse, pose
  extraction, LiveLink push, total) and active subject count were left behind (SHR-25).
- **Metrics that nothing recorded are gone** (SHR-25), so the dump no longer prints zeros for
  them. **API removal for C++ users:** `FSenderMetrics::FramesQueued`, `SerializationErrors`,
  `AvgSerializationTimeMs`, `ActiveSubjectCount`, `AllocationCount`, `AllocationBytes` and
  `FrameIntervalMs`; `FReceiverMetrics::AvgDeserializationTimeMs`;
  `FO3DTransportMetrics::AvgPacketLossPercent`, `AvgLatencyMs` and `AvgBandwidthMbps`;
  `RecordFrameQueued`, `RecordSerializationError`, `RecordAllocation`, `SetActiveSubjectCount`,
  `UpdateFrameInterval`, `RecordAllocationsForContext`, `GetAllocationRecords` and
  `FAllocationRecord`; and the unused `O3D_RECORD_*` / `O3D_SET_SUBJECT_COUNT` macros. The CSV
  row `FramesQueued` is gone.
- **`SkeletonUpdates` is recorded now**: one per static data push (a subject new to LiveLink, or
  with new bone or curve names). The dump shows sender `Transport Frames Dropped`.
- **`GetMetricsAsCSV` covers more**: transport rows (`Transport.<name>.FramesSent` and the other
  counters), the per-operation timings, the peak receive-to-apply latency, deserialization
  errors, skeleton and pose updates, and sender transport drops.
- **Unused URL helpers deleted** (SHR-34): `O3DHelpers::UrlSplitQuery` (which lowercased query
  values), `O3DHelpers::StripQuery`, and the `O3DSHelpers` compatibility namespace.
  `SanitizeSubjectName`'s comment now says what it does (spaces become `_`, every other character
  outside `[-._A-Za-z0-9/]`, tabs included, is dropped); its behaviour is unchanged.
- **`o3ds.Sender.DumpStats` is registered for the module's lifetime** (SND-32): the first
  serializer registered it and nothing unregistered it, which left a delegate into unloaded code
  after a module unload. The command now exists from module load.
- **Tests.** New `Open3DBroadcast.Shared.Metrics.ResetClearsEverythingAndCsvListsTransports`.

### Quieter receiver logs; receive-to-apply latency (WP-A6 PR 1: RCV-25, RCV-26, RCV-33)

- **`o3ds.Receiver.DebugParse` defaults to 0** (was 1), so the receiver's per-packet parse logs
  are off unless asked for (RCV-26).
- **Slow LiveLink pushes are logged at most once per 5 s per receiver source**, with the number of
  slow pushes not logged since, instead of a `Warning` on every slow frame; the "PRIMARY SUSPECT"
  wording is gone (RCV-26).
- **`UO3DRemoteAudioComponent` logs per component** (RCV-25): the "Subscribed" line (now naming
  the owner) on every BeginPlay and the first PCM frame of every component, instead of only the
  first component in the process; the debug log counters are per component too.
- **The receiver's "round-trip latency" metric is now named for what it measures** (RCV-33):
  receive-to-apply latency on this machine. It is now recorded on the gated path as well (from the
  packet's local receive time, so the reorder gate's wait is included), not only the legacy path.
  **Rename for C++ and CSV users:** `FReceiverMetrics::AvgRoundTripLatencyMs` is now
  `AvgReceiveToApplyLatencyMs`, and the CSV row `AvgRoundTripLatencyMs` is now
  `AvgReceiveToApplyLatencyMs`; the dump says "Receive-to-Apply Latency".
- **Tests.** New `Open3DBroadcast.Receiver.LiveLinkPublisher.ThrottlesSlowPushWarnings`.

### Sender transport options and secrets split out (WP-A3 step 8, SND-22)

- `UO3DSenderComponent`'s transport option and credential handling moved into
  `FO3DSenderTransportSettings` (private): option reads and writes that route declared secret keys
  to the secret store (ADR 0004), the credential profile, moving secrets out of old saved data,
  switching options between transports (SND-35), the options and secrets a transport config gets,
  and which property edits restart capture in the editor. The option maps stay properties of the
  component, which passes them in with a callback that records the change for undo, so `Modify()`
  is called exactly where it was. Every `UFUNCTION` keeps its signature; output is unchanged.
- **Tests.** New `Open3DBroadcast.Sender.TransportSettings.RoutesSecretsOutOfOptions` and
  `.MigratesAndSwitchesOptions`, through the exported `FO3DSenderTransportSettingsProbe`. Existing
  tests, including the secrets tests, are unchanged.

### Sender audio binding split out (WP-A3 step 7, SND-22)

- `UO3DSenderComponent`'s audio binding moved into `FO3DSenderAudioBinding` (private): the capture
  and transport audio configs built from the audio properties, keeping the capture config's source
  and device index in step with the mode, finding or creating the audio capture component, and
  handing it the transport's sink with the throttled "no sink" log. The capture component stays a
  property of the sender component; no `UPROPERTY` or `UFUNCTION` moved. Output is unchanged
  (the transport audio config the binding update built and never used is no longer built).
- **Tests.** New `Open3DBroadcast.Sender.AudioBinding.BuildsConfigsFromProperties` and
  `.FindsCaptureAndBindsSink`, through the exported `FO3DSenderAudioBindingProbe`. Existing tests
  are unchanged.

### Sender pose sampler split out (WP-A3 step 6, SND-22)

- `UO3DSenderComponent`'s pose sampling moved into `FO3DSenderPoseSampler` (private): the skeleton
  descriptor cache, the subject name (override or World/Actor/Component), the frame index, and
  filling a sampled frame's shell and bones. What reaches outside (the `OnDescriptorReady`
  delegate, the audio stream label, forgetting a renamed subject in the pipeline) goes through two
  callbacks the component sets, in the same order as before. Output is unchanged; no `UPROPERTY`
  or `UFUNCTION` moved. The curve capture stays with the component.
- The test accessor's descriptor, subject name and bone-transform functions are now defined in the
  module (`FO3DSenderComponentTestAccess`, test-only), since they reach the private class.
- **Tests.** New `Open3DBroadcast.Sender.PoseSampler.CachesDescriptorPerMesh` and
  `.NamesSubjectsAndFillsFrames`, through the exported `FO3DSenderPoseSamplerProbe`, on a mesh
  built in code. Existing tests are unchanged.

### Receiver transforms keep double precision; dropped poses are counted (WP-A3 step 5, RCV-13)

- **Behaviour change.** The receiver's frame decoder now passes the core's translation, rotation
  and scale to LiveLink as doubles, instead of casting each component to float first (UE's
  `FVector` and `FQuat` are double). The wire carries floats, so a full-sync value comes through
  exactly as before; what changes is a quantized or residual-coded update, which the core
  rebuilds in double (a quantized translation as anchor plus delta, a quantized rotation
  dequantized, a residual as reference plus residual) and which the float cast used to round (a
  translation by up to about 0.004 units at 100,000 units from the origin). Concealment predicts
  from the decoded transforms, so its synthesized frames carry the same precision. A value that is finite in double but too large for float is
  no longer turned into infinity and rejected; the wire cannot carry one.
- **New metric `InvalidPosesDropped`** (`FO3DPerformanceMetrics::FReceiverMetrics`,
  `RecordInvalidPoseDropped()`, in the metrics dump and CSV as `ReceiverInvalidPosesDropped`): a
  subject whose pose is skipped because a transform is not finite, has a zero rotation or is
  missing. Such a pose used to be dropped without a trace. A subject without transforms is still
  skipped and is not counted.
- **Tests.** New `Open3DBroadcast.Receiver.FrameDecoder.KeepsDoublePrecision` (fails with the old
  float casts) and `.CountsDroppedPoses`; `FO3DReceiverFrameDecoderProbe` gained `DecodeSubject` to
  decode a subject built in memory. Existing tests are unchanged.

### Receiver header without core headers; control routing split out (WP-A3 step 4, RCV-29)

- **`O3DReceiverSource.h` includes no `o3ds/` header any more**, and `Open3DStreamCore` is a
  private dependency of Open3DReceiver: modules that depend on the receiver (the editor module, a
  game module) no longer get the Open3DStream core's include paths. The header forward-declares
  the few core types its private member functions name. **Build note for C++ users:** a module
  that included a core header (`o3ds/...`) only through `O3DReceiverSource.h`, or that relied on
  the receiver's public dependency for the core's include path, must now depend on
  `Open3DStreamCore` itself. Nothing in this repository did.
- The receiver side of the control channel moved into `FO3DReceiverControlRouter` (private):
  parsing control payloads, holding changes for alignment with the presented mocap pose,
  publishing to `FO3DControlBus`, and forgetting sources when control is turned off. Behaviour is
  unchanged.
- `Public/Testing/O3DReceiverTesting.h` (test-only) includes `o3ds/control.h` for the aligner
  stats its accessor returns.
- **Tests.** New `Open3DBroadcast.Receiver.ControlRouter.RoutesAlignsAndDiscards`, through the
  exported `FO3DReceiverControlRouterProbe`. Existing tests are unchanged.

### Receiver stream scheduler and concealment split out (WP-A3 step 3, RCV-29)

- `FO3DReceiverSource`'s packet ordering moved into `FO3DReceiverStreamScheduler` (private): the
  per-sender stream table (RCV-5), the legacy timestamp ordering, the reorder gate's push and
  flush, idle pruning and the gate metric deltas. Released packets come back to the source, which
  parses them, maps the gated path's clock and publishes (`ApplyReleasedFrame`, which replaces the
  two near-identical legacy and gated apply functions).
- Receiver-side concealment moved into `FO3DReceiverConcealment` (private): one engine per subject,
  the starvation poll and its metric deltas; its synthesized-frame arrays are reused across ticks.
- Output is unchanged. The legacy ordering decision now reads the same "now" as the rest of the
  packet's handling (it read the clock a few microseconds later before).
- **Tests.** New `Open3DBroadcast.Receiver.StreamScheduler.LegacyOrderingDropsStaleFrames`,
  `.GateReordersPerSender` and `Open3DBroadcast.Receiver.Concealment.SynthesizesOnlyWhenStarved`,
  through exported probes. Existing tests are unchanged.

### Receiver LiveLink publisher split out (WP-A3 step 2, RCV-29)

- `FO3DReceiverSource`'s LiveLink side moved into `FO3DLiveLinkPublisher` (private): creating a
  subject once per session (RCV-7), re-pushing static data when bone or curve names change,
  pushing real and concealed frames, and removing subjects that stopped sending. Output and the
  order of pushes are unchanged; the WP-S4 test hooks now live in the publisher (the test
  accessor sets them through the source).
- **Tests.** New `Open3DBroadcast.Receiver.LiveLinkPublisher.StaticDataOncePerSessionAndOnChange`
  and `.FramesAndInactiveSubjects`, through the exported `FO3DLiveLinkPublisherProbe`. Existing
  tests are unchanged.

### Receiver frame decoder split out (WP-A3 step 1, RCV-29, RCV-11, RCV-12)

- `FO3DReceiverSource`'s conversion of parsed subjects into LiveLink bone names, parents,
  transforms and curves moved into `FO3DReceiverFrameDecoder` (private). Output is unchanged.
- **Fewer allocations per frame (RCV-11, RCV-12).** Curve `FName`s are built only when a subject's
  curve name strings change (they were built for every curve on every frame), the subject `FName`
  is cached, the skeleton and curve hashes are computed only when the names change, and the
  transform and curve value arrays are reused across frames instead of being copied from the
  cache or allocated per packet.
- **Tests.** New `Open3DBroadcast.Receiver.FrameDecoder.ConvertsPoseAndCurves`,
  `.ReusesTopologyUntilItChanges`, `.RejectsUnusablePoses`, through the exported
  `FO3DReceiverFrameDecoderProbe`. Existing tests are unchanged.

### Sender worker cost within ADR 0008's budget (WP-A2 follow-up)

- **Legacy encoding keeps its core Subject.** The default encoding no longer builds a new
  `SubjectList`, 250 transforms and every bone and curve name as UTF-8 for every frame: the Subject
  is kept per subject and rebuilt only when the skeleton changes (compared by bone names,
  case-sensitive, and parents), curve names are rewritten only when they change, and the core's
  output buffer is reused. The unused `CalcMatrices` call is gone. The bytes on the wire are
  unchanged (tested against a Subject built from scratch for every frame).
- **Curve filter** builds a curve name's text only for a verbose log or an uncached pattern match,
  not for every curve every frame.
- **Result** (250 bones, 250 curves, median per frame on the worker): 0.25 to 0.12 ms with one UDP
  sender, 0.37 to 0.16 ms with ten, within the 0.2 ms budget; the synchronous path's game-thread
  time fell from 0.26 to 0.14 ms. New trace scopes (`O3D.Sender.Pipeline.Filter`,
  `O3D.Sender.Serializer.*`) split a frame's worker time; `Run-SenderBenchmark.py` reports them.
- **Tests.** New `Open3DBroadcast.Sender.Wire.LegacyReuseKeepsBytes`.

### Sender pipeline benchmark and its first numbers (WP-A2 follow-up, ADR 0008 item 11)

- **Benchmark.** `Open3DBroadcast.Bench.SenderPipeline` (test module; registers nothing unless
  `O3DB_BENCH=1`, so CI never runs it) and `Build/Scripts/Run-SenderBenchmark.py`, which runs it
  with Unreal Insights tracing and exports the sender timers per case: 1 and 10 senders of 250
  bones and 250 curves (the code-built test mesh), Loopback and UDP, `o3d.Sender.AsyncPipeline` 0
  and 1, 600 frames at 60 Hz.
- **First numbers** (editor, `-NullRHI`, one workstation; full table in the ADR 0008 addendum
  "Insights numbers"): game-thread time per sender went from about 0.22-0.27 ms median (pipeline
  off, which includes serialization and the send) to about 0.025 ms (pipeline on); the worker
  takes 0.24 ms per frame with one sender and 0.36-0.37 ms with ten (median); capture-to-send p99
  0.6-2.2 ms; no pipeline drops. The worker misses ADR 0008's 0.2 ms budget; the others are met.
  The Loopback cases have no receiver, so their sends are refusals; the UDP cases send.

### Root-bone pose test with a skeletal mesh built in code (WP-A2 follow-up, ADR 0008 Verification)

- **Test mesh.** The test module builds a skeletal mesh in code
  (`O3DTestSkeletalMesh.h`: a bone chain with curve metadata on its skeleton,
  and render data with one LOD and no geometry), because the automation host
  project carries no mesh asset. Its test anim instance moves the root bone to a
  position derived from `GFrameCounter`, so every frame's evaluated pose is known.
  The test module now also depends on RenderCore and RHI (editor-only module; the
  runtime modules and the Fab package are unchanged).
- **Test.** New `Open3DBroadcast.Sender.TickOrder.CapturedRootEqualsEvaluatedPose`:
  in a ticking world, for 30 frames, the root bone the sender captures equals the
  pose the mesh evaluated in the same frame (ADR 0008's acceptance test for the
  tick-order change). With the sender ticking before the mesh it fails, capturing
  the previous frame's pose every frame (checked).

### Sender audio on the sender clock; capture devices enumerated once per start (WP-A2d, ADR 0008 outline item 5)

Fourth step of the asynchronous sender (WP-A2). Audio still does not go through the pose pipeline.
The interface version (`O3D_TRANSPORT_API_VERSION`) stays 5: the transport interface did not
change.

- **One clock for pose and audio (SND-17, ADR 0008 item 7, ADR 0009 item 7).** Audio timestamps
  used to be on the audio source's own clock: the mixer's `AudioClock` (seconds since audio
  rendering started) for the submix tap, the device's stream time for the microphone. They are now
  on the sender clock (`FPlatformTime::Seconds()`), the clock pose frames are stamped with, so a
  receiver can line audio up with the pose. Each capture stream maps its clock with
  `FO3DAudioClockMapper` (new public header): the offset is set by the first buffer, follows
  device drift through a low-pass filter (5 s time constant), and is reset when the source clock
  jumps by more than 100 ms (at once when it goes backwards or gets ahead of the sender clock;
  after 0.5 s when it falls behind, so one late callback does not move the stamps). The stamp
  includes the mean delivery delay (about one buffer) as a constant bias. **Behaviour change:** the
  audio envelope's `timestamp_us` now carries sender-clock time; receivers did not use it to align
  anything yet. `UO3DSenderAudioCaptureComponent::PushFrames` passes its timestamp through
  unchanged; callers give it on the sender clock.
- **Capture devices enumerated once per start (SND-18, ADR 0008 item 8).** Device enumeration used
  to run on construction, load, register, `BeginPlay` and twice per `StartCapture`, and every time
  the Details panel asked for the device list. It now runs into one cached list
  (`FO3DAudioInputDevices`, new public header): once per `StartCapture` that captures from an input
  device, once in the editor after engine init, and on request
  (`UO3DSenderComponent::RefreshAudioInputDevices`, Blueprint-callable, or the console command
  `o3d.Sender.Audio.RefreshDevices`, which also logs the list). The device pickers and the
  name-to-index lookups read the cache. After plugging in a microphone while the editor is open,
  refresh to see it in the picker.
- **The capture device is opened once per start.** `StartCapture` used to configure the audio
  capture component twice (once after the transport started, once more after), closing and opening
  the microphone each time, and a capture component created during play opened the default device
  in its `BeginPlay` as well. It now opens the device once per start; the capture component's
  `BeginPlay` opens it only when a sink is already bound, and binding a sink later opens it if
  nothing has tried to since the capture last started (a failed open is not retried until the next
  start).
- **Tests.** New `Open3DBroadcast.Sender.AudioClock.MapsOntoSenderClock`, `.DriftDoesNotAccumulate`,
  `.JitterBarelyMovesStamps`, `.DiscontinuitiesReset` (a hitch, a restarted and a leaping source
  clock, a lasting offset change; stamps never go backwards), and
  `Open3DBroadcast.Sender.AudioDevices.LookupsReadTheCache`, `.StartEnumeratesAndOpensOnce` (a
  fake device list; one enumeration and one device open per Input start, none in Mix) and
  `.SinkBindOpensAtMostOnce` (in a game world: binding and rebinding a sink after a start, or on a
  standalone capture component, opens the device at most once). Existing
  tests are unchanged, except that a port helper in `SocketsLifetimeTests.cpp` was renamed: the
  new files regrouped the unity build and its name collided with another file's.

### Sender pose pipeline: serialization and sends leave the game thread (WP-A2c, ADR 0008 outline item 4)

Third step of the asynchronous sender (WP-A2). The interface version (`O3D_TRANSPORT_API_VERSION`)
stays 5: the transport interface did not change. `IOpen3DSender::SendSerialized` was already
documented as callable from any thread (ADR 0007); it is now called from a worker.

- **Pipeline (SND-8, TRB-20).** Each `UO3DSenderComponent` owns a pose pipeline
  (`FO3DSenderPipeline`, private). The game thread only samples the pose into a pooled frame and
  hands it over; a `UE::Tasks` task (`ETaskPriority::BackgroundHigh`) filters the curves,
  serializes the frame and calls `SendSerialized`, moving the serializer's buffer into the payload
  instead of copying it. One task runs per sender at a time, so frames and control items are
  processed in order. The worker never touches a UObject.
- **Bounded queue, drop oldest.** At most `o3d.Sender.PipelineDepth` frames (default 2, 1 to 8) wait
  for the worker. When another arrives, the oldest waiting frame goes back to the pool before it is
  serialized, so no full sync is lost and the payloads that are sent are numbered without a gap.
  Stop, start and rename reach the worker through the same queue and are never dropped.
- **Stop and destruction.** `StopCapture` discards frames still waiting and does not wait for the
  network. It waits only for a frame the worker is processing at that moment (one serialize and one
  non-blocking send), so `OnSerializedFrame` never fires after it returns and the transport is never
  stopped during a send. A component destroyed with a task in flight is safe: the task holds the
  pipeline, not the component. `Open3DSender`'s module shutdown waits up to 1 s for running tasks
  and logs an error if any remain.
- **A refused full sync is sent again.** When a transport refuses a full sync with
  `DroppedBackpressure`, the next frame of that subject is a full sync (ADR 0007 item 3).
  `FO3DSendPayload::bFullSync` is now set.
- **Behaviour changes for C++ listeners.** `OnSerializedFrame` now fires on the worker thread (kept
  for one release, then removed if unused; bind it only while capture is stopped).
  `OnPoseFrameReady` still fires on the game thread, but with the sampled frame: raw curves in
  `CurveList`/`RawCurveValues`, and `CurveNames`/`CurveValues` empty, because filtering now runs on
  the worker.
- **Fallback.** `o3d.Sender.AsyncPipeline 0` (read at `StartCapture`) keeps everything on the game
  thread in the WP-A2b order, for one release, so a regression can be isolated.
- **Stats.** `UO3DSenderComponent::GetPipelineStats()` and the console command
  `o3d.Sender.DumpPipelineStats` report submitted, dropped and sent frames, queue high-water mark,
  worker time per frame and capture-to-send latency. Trace scopes `O3D.Sender.Sample`,
  `O3D.Sender.Pipeline.Serialize` and `O3D.Sender.Pipeline.Send` show up in Unreal Insights.
  `o3ds.Sender.DumpStats` now reads each serializer under its lock, so it no longer races with a
  worker.
- **Tests.** New `Open3DBroadcast.Sender.Pipeline.SlowTransportDropsOldest`,
  `.RefusedFullSyncIsSentAgain`, `.StopDiscardsQueuedFrames`, `.StopStartAndRenameUnderLoad`,
  `.QuantizationChangeForcesOneFullSync`, `.OwnerReleasedWithTaskInFlight` (1,000 cycles) and
  `.ComponentDestroyedWithTaskInFlight` (200 components, garbage-collected). The component tests
  run with the console variable on and off. Existing tests are unchanged. The Unreal Insights
  numbers ADR 0008 asks for are not recorded yet; see the ADR 0008 addendum "implementation notes
  (WP-A2c)".

### Sender capture ticks after the target mesh (WP-A2b, ADR 0008 outline item 3)

Second step of the asynchronous sender (WP-A2), still synchronous on the game thread. The interface
version (`O3D_TRANSPORT_API_VERSION`) stays 5: the transport interface did not change.

- **Tick group (SND-12).** `UO3DSenderComponent` now ticks in `TG_PostUpdateWork` (it used to tick
  in the default group, `TG_PrePhysics`, the same group as a skeletal mesh by default, in no fixed
  order), so it samples the target mesh after animation evaluation and physics for that frame.
  Before, a captured pose could be the previous frame's. The transport's `Tick` and the control publisher run in the same tick,
  so they also move later in the frame: control values and events set earlier in a frame now go
  out in that frame.
- **Tick prerequisite.** Starting capture makes the target skeletal mesh's tick a prerequisite of
  the sender's tick (`AddTickPrerequisiteComponent`); stopping removes it. Exactly one mesh is a
  prerequisite at a time. A `TargetMesh` written while capturing (Blueprint) or destroyed while
  capturing moves or removes the prerequisite on the next tick. Prerequisites added by other code
  are not touched.
- **Tests.** New `Open3DBroadcast.Sender.TickOrder.TickGroupIsPostUpdateWork`,
  `.PrerequisiteFollowsTargetMesh` (bind, unbind, unbind when not bound, rebind, a mesh written
  while capturing, a destroyed mesh) and `.SamplesAfterTargetMeshEachFrame` (a ticking game world
  in which the mesh and the sender share a tick group; every frame the sender samples after the
  mesh's tick). ADR 0008's root-bone acceptance test needs a skeletal mesh asset, which the plugin
  does not have; see the ADR 0008 addendum "implementation notes (WP-A2b)". Existing tests are
  unchanged.

### Sender settings snapshot, frame pool and sampling clock (WP-A2a, ADR 0008 outline item 2)

First step of the asynchronous sender (WP-A2). Capture is still synchronous: sampling, curve
filtering, serialization and `SendSerialized` all run on the game thread, in the component's tick,
as before. The interface version (`O3D_TRANSPORT_API_VERSION`) stays 5: the transport interface did
not change.

- **The serializer holds no component (SND-22).** `FO3DSenderSerializer::Attach` and `Detach` are
  gone, with the raw `UO3DSenderComponent*` they kept and the `OnPoseFrameReady` subscription. The
  component now calls `SerializePoseFrame` itself after sampling. The serializer works from the
  frame and its settings snapshot only, so it can be constructed and used without any UObject.
  `SetStatsLabel` names an instance for `o3ds.Sender.DumpStats`, which now lists every live
  serializer.
- **Settings snapshot.** `FO3DSenderEncodingSettings` (carried by every frame as
  `FO3DSPoseFrame::Encoding`) now also holds the curve filtering settings: morph clamp, NaN
  handling, the filtering switch, epsilon and delta, and the include and exclude patterns as shared,
  immutable arrays. The component refreshes it for each sampled frame and copies a pattern list only
  when it changed, so copying the snapshot onto a frame allocates nothing.
- **Curve filtering after sampling.** Sampling now stores raw curve values
  (`FO3DSPoseFrame::RawCurveValues`) against a shared, immutable curve list
  (`FO3DSPoseFrame::CurveList`, type `FO3DSCurveList`). A new `FO3DSenderCurveFilter` (private)
  turns them into `CurveNames`/`CurveValues` with the frame's own settings. The rules and their
  results are unchanged; `OnPoseFrameReady` still fires after filtering, on the game thread.
- **Frame pool (SND-9).** New `FO3DSPoseFramePool` (`Open3DSender/Public/O3DSPoseFramePool.h`):
  frames are reused with their arrays' capacity, and at most `Capacity` frames (default 4) ever
  exist. The component no longer builds a new `FO3DSPoseFrame` and new curve arrays per capture.
- **Sampling-time clock (ADR 0008 item 7).** The time written on the wire, and passed to
  `OnSerializedFrame` and `SendSerialized`, is now the frame's sampling time
  (`FPlatformTime::Seconds()` when the pose was sampled), not the time the serializer ran. The two
  differ by the serialization cost (well under a millisecond). Engine timecode is not used.
- **Tests.** New `Open3DBroadcast.Sender.EncodingSnapshot.SerializerWorksWithoutComponent`,
  `Open3DBroadcast.Sender.FramePool.ReusesFramesAndIsBounded`,
  `Open3DBroadcast.Sender.CurveFilter.AfterSamplingMatchesBefore` and
  `Open3DBroadcast.Sender.Wire.SerializedTimeIsSamplingTime`. The WP-S3 sender tests are unchanged.

### Deprecated transport shims removed (WP-A1 step 6, ADR 0007 item 9)

This completes WP-A1. Runtime behaviour is unchanged. Saved data needs nothing: no property or
option key changed.

- **Interface version stays 5.** ADR 0007 kept the shims for one release. The maintainer decided to
  remove them now instead, because no release has carried them (the last tag, v0.9.6, predates
  5a, and no tag contains c98c92c) and no third-party add-on or project builds from this
  codebase. Step 6 therefore joins version 5, with 5a, 5b and 5c.

#### Removed

Each deleted API, with what to use instead:

- **Sender registry** (`Open3DSender/Public/O3DSenderRegistry.h`):
  - `O3DTransport::RegisterSender` and `UnregisterSender`: register one `FO3DTransportDescriptor`
    with `FO3DTransportRegistry::Get().Register(...)` and keep the returned
    `FO3DTransportRegistration`.
  - `O3DTransport::CreateSender`: `FO3DTransportRegistry::Get().CreateSender(Name)`.
  - `O3DTransport::GetRegisteredSenders`: `FO3DTransportRegistry::Get().GetNames(EO3DTransportRole::Sender)`.
- **Receiver registry** (`Open3DReceiver/Public/O3DReceiverRegistry.h`): `RegisterReceiver`,
  `UnregisterReceiver`, `CreateReceiver` and `GetRegisteredReceivers`. The replacements are the same
  as for the sender registry, with `EO3DTransportRole::Receiver`.
- **Sender transport customization** (`Open3DSender/Public/O3DSenderTransportCustomization.h`):
  - `FO3DSenderTransportCustomization`, `O3DSender::RegisterTransportCustomization` and
    `UnregisterTransportCustomization`: set `FO3DTransportDescriptor::ConfigureSender` and
    `SenderOptions` on the registered descriptor.
  - `O3DSender::FindTransportCustomization`: `FO3DTransportRegistry::Get().Find(Name)`.
  - `O3DSender::GetRegisteredTransportNames`: `GetNames(EO3DTransportRole::Sender)`.
  - `O3DSender::GetTransportSecretDeclaration`:
    `FO3DTransportRegistry::Get().GetSecretDeclaration(Name, EO3DTransportRole::Sender, ...)`.
  - `O3DSender::GetTransportOptionSchema`:
    `FO3DTransportRegistry::Get().GetOptionSchema(Name, EO3DTransportRole::Sender, ...)`.
- **Receiver transport customization:**
  - Removed from `O3DReceiverTransportCustomization.h`: `FO3DReceiverTransportCustomization`,
    `O3DReceiver::RegisterTransportCustomization`, `UnregisterTransportCustomization`,
    `FindTransportCustomization`, `GetRegisteredTransportNames`, `GetTransportSecretDeclaration`
    and `GetTransportOptionSchema`. The replacements are the same as for the sender, with
    `ConfigureReceiver`, `ReceiverOptions` and the Receiver role.
  - The receiver's secret and switching helpers stay in that header: `IsSecretOptionKey`,
    `GetCredentialProfile`, `StripSecretOptions`, `MigrateLegacySecretOptions`,
    `ExportConnectionString`, `ResolveSecrets` and `SwitchTransport`.
- **The legacy configure scopes.** `O3DSenderLegacyShims` (`FScopedConfiguringComponent`) and
  `O3DReceiverLegacyShims` (`FScopedConfiguringSettings`) are removed, together with the
  customization caches the modules started. A configure function gets the options view only (WP-A1
  PR 5a), so it no longer receives the component or the settings.
- **`FO3DTransportRegistry::EditLegacyDescriptor`**, the path the deprecated functions used to edit
  one part of a factory-less descriptor. Register one complete descriptor instead. Every registered
  entry now comes from `Register`.
- **`FO3DTransportRoleOptions::SecretOptionKeys` and `SecretEnvVars`.** Declare each secret with a
  `Secret` entry in the role's `OptionSchema`, and put its environment variable in the entry's
  `SecretEnvVar` (WP-A1 PR 5c). `GetSecretDeclaration` now lists exactly those entries. Nothing in
  the repository filled the lists any more. ADR 0004 behaviour is unchanged: the store, resolution,
  persistence, redaction, and the migration of secrets found in saved data.
- **`IOpen3DSender::SupportsAudio`/`SupportsControl` and `IOpen3DReceiver::SupportsAudio`/`SupportsControl`:**
  - sender: `GetCapabilities().bAudioSend` and `GetCapabilities().bControl`;
  - receiver: `GetCapabilities().bAudioReceive` and `GetCapabilities().bControl`.
- **Forwarding headers.** Include the Open3DShared path instead:

  | Removed header | Use instead |
  |---|---|
  | `Open3DSender/Public/O3DSenderInterface.h` | `Transport/O3DSenderInterface.h` |
  | `Open3DReceiver/Public/O3DReceiverInterface.h` | `Transport/O3DReceiverInterface.h` |
  | `Open3DSender/Public/O3DSenderAudioSinkBase.h` | `Transport/O3DSenderAudioSinkBase.h` |
  | `Open3DSender/Public/Testing/O3DLifetimeTestUtils.h` | `Testing/O3DTransportLifetimeTestUtils.h` |
  | `Open3DShared/Public/O3DTransportTypes.h` | `Transport/O3DTransportTypes.h` |
  | `Open3DShared/Public/SerializedFrameConsumerRegistry.h` | `Transport/O3DSerializedFrameConsumer.h` |

#### Tests

- **Deleted**, because they tested only removed API:
  - `Open3DBroadcast.Shared.TransportRegistry.DeprecatedFunctionsForward`
  - `Open3DBroadcast.Sender.TypedConfig.DeprecatedConfigureGetsComponent`
  - `Open3DBroadcast.Receiver.TypedConfig.DeprecatedConfigureGetsSettings`
- **Assertions removed** that covered only removed API:
  - In `DuplicateNameKeepsFirst`: the legacy edit of a handle-owned name.
  - In `PickersListCreatableSet`: the options-only legacy entry. `Register` refuses such a
    descriptor, and `RejectsInvalidDescriptors` covers that.
  - In the conformance `CapabilitiesMatch` case (`Open3DBroadcast.Conformance.<Transport>.CapabilitiesMatch`) and
    `Open3DBroadcast.Transport.WebRTC.Capabilities.DeliveryFollowsPreferLossy`: the "SupportsX forwards
    to GetCapabilities" checks. The capabilities themselves are still asserted.
  - In `WebRTC.Secrets.SchemaEntriesCarryEnvVars`: the "deprecated lists are empty" checks.
  - In `Shared.OptionSchema.SecretEntryCarriesEnvVar`: the merge-with-lists rules. They became
    schema-only rules: each key once, and an entry's variable.
- **Moved to `FO3DTransportRegistry::Register`, with their assertions unchanged.** These tests
  used the shims only as setup: they now register one descriptor with a fake factory, and declare
  their secrets with `Secret` entries.
  - the typed-config and transport-switch tests (sender and receiver);
  - the WP-S9 secrets tests (sender and receiver);
  - the options-panel tests;
  - `MakeDescriptor` in the registry tests.
- **Moved to the current API, with their assertions unchanged:**
  - The Loopback, MoQ relay and lifetime tests call `FO3DTransportRegistry::Get().CreateSender`
    and `CreateReceiver`, and include the Open3DShared headers.
  - Tests that asked `SupportsAudio()`/`SupportsControl()` ask `GetCapabilities()`.

### Typed config, part 2: registered names, typed secrets, Float, restart-on-change, Validate (WP-A1 PR 5c, ADR 0007 step 5)

This completes ADR 0007 item 8 and with it step 5. Saved data is unchanged: no saved property,
option key or value changed, and nothing needs migrating.

- **Interface version stays 5.** 5a, 5b and 5c ship in the same release (the last tag is v0.9.6,
  which predates 5a), so one number covers them. The WebRTC add-on is built against the change.
  Removing the deprecated shims (step 6) joined version 5 as well (see the step 6 entry).
- **`FO3DTransportConfig::Transport` is an `FName` and `Role` an `EO3DTransportRole`** (TRB-27).
  `Transport` holds the registered name ("TCP", "UDP", "NNG", "MoQ", "Loopback", "WebRTC") and
  `Role` the side, `Sender` or `Receiver`. A new constructor takes both:
  `FO3DTransportConfig Config(TEXT("TCP"), EO3DTransportRole::Sender)`. The sender component and the
  receiver source build their configs with it, and every built-in transport's configure functions
  set both. Before, the config carried free text: TCP's tests used "sockets.tcp", NNG put its
  socket's listen or dial side in `Role`, and WebRTC "publisher" or "subscriber". Nothing read
  `Role`; NNG's socket side stays where the transport reads it, the `nng.role` option. Source
  change for transport code: `*Config.Transport` in a format string becomes
  `*Config.Transport.ToString()`, `Transport.IsEmpty()` becomes `Transport.IsNone()`, and a role
  string becomes `EO3DTransportRole::Sender` or `::Receiver` (`LexToString` gives "Sender" or
  "Receiver").
- **Secret schema entries carry their environment variable** (ADR 0004, ADR 0007 item 8). New
  `FO3DTransportOptionField::SecretEnvVar`. A `Secret` entry now declares its key secret by itself;
  `FO3DTransportRoleOptions::SecretOptionKeys` and `SecretEnvVars` are deprecated inputs that still
  count. `FO3DTransportRegistry::GetSecretDeclaration` returns the union (new
  `FO3DTransportRoleOptions::GetSecretDeclaration`), and an entry's variable wins over
  `SecretEnvVars`. The WebRTC add-on declares `webrtc.token` (`O3DB_WEBRTC_TOKEN`) and
  `webrtc.tokenEndpointAuth` (`O3DB_WEBRTC_TOKEN_ENDPOINT_AUTH`) in its schema entries only. The
  keys, variables, store, persistence and redaction are exactly as before.
- **`Float` options.** New `EO3DTransportOptionType::Float` (appended), a number stored as decimal
  text. `Min` and `Max` are now `double` (they were `int32`; every int is exact, and assigning an
  int still compiles) and bound a Float when `Max > Min`:
  `FO3DTransportOptionsView::GetDouble` clamps the value, and the default, of a Float field to
  them. The editor panels show a number box with that range and clamp what they write. No built-in
  transport has a Float option yet.
- **`bRestartOnChange`.** A schema entry can say that a running transport only picks up a change
  when it restarts. The editor panel then restarts the sender's transport after such a commit (only
  while the component captures in a game world, the way the component's own restart properties do)
  and says so in the field's tooltip. New `IO3DOptionTarget::RestartTransport`. Every built-in field
  leaves it off, so behaviour is unchanged.
- **`Validate`.** A schema entry can carry `TFunction<bool(const FString& Value, FText& OutError)>`.
  - The sender's transport controller and the receiver source check the options with
    `O3DTransportOptions::ValidateOptions` before they create the transport. A refused value fails
    the start with `InvalidConfig`, whose message names the key and the error (never the value).
    New `UO3DSenderComponent::GetLastTransportResult()` returns it; the receiver shows it in the
    source status.
  - The editor panel shows the error under the row and does not write the value.
  - Only set, visible values are checked; unset keys use their default. A value's type and range
    are not rejected: they keep falling back to the default or being clamped, as before.
  - No built-in transport declares a `Validate` yet.
- **Removed: `FO3DSenderSerializer::OnSubjectListReady`** and its `FOnO3DSubjectListReady`
  delegate type. Nothing broadcast or bound it.
- **Tests.**
  - New: `Open3DBroadcast.Shared.TypedConfig.ConfigCarriesTransportAndRole`,
    `Open3DBroadcast.Shared.OptionSchema.SecretEntryCarriesEnvVar`, `.FloatHonoursMinAndMax` and
    `.ValidateGivesInvalidConfig`, `Open3DBroadcast.Editor.OptionsPanel.RestartOnChangeRestartsTransport`,
    `.ValidateShowsErrorAndRefuses` and `.FloatIsClampedToRange`, and
    `Open3DBroadcast.Transport.WebRTC.Secrets.SchemaEntriesCarryEnvVars`.
  - Existing tests that build a config now set the registered name and an `EO3DTransportRole` (for
    example "TCP" instead of "sockets.tcp", "NNG" instead of "nng"). No assertion changed.

### Consumer API: SubmitFrame view and owned forms, Send(SubjectList) deleted (WP-A1 PR 5b, ADR 0007 step 5)

- **Interface version stays 5.** 5a and 5b ship in the same release (no release has carried
  version 5), so one number covers both. The WebRTC add-on is built against both in this change.
- **`ISerializedFrameConsumer`** (SHR-16, ADR 0007 item 3):
  - `SubmitFrame(const FString& Subject, TConstArrayView<uint8> Bytes, double TimestampSeconds)`
    is the view form: the bytes belong to the caller and are valid only for the call.
  - `SubmitFrameOwned(const FString& Subject, TArray<uint8>&& Bytes, double TimestampSeconds)` is
    the owned form: the consumer may keep the buffer without a copy. Its default passes a view to
    `SubmitFrame`, so a consumer that implements only the view form gets every frame.
  - The subject stays a case-sensitive `FString` (not the `FName` the ADR sketched), like
    `FO3DSendPayload::Subject`.
  - Source change for a consumer: override `SubmitFrame` with `TConstArrayView<uint8>` instead of
    `const TArray<uint8>&`, and copy the bytes if you keep them (`TArray<uint8>(Bytes.GetData(),
    Bytes.Num())`); override `SubmitFrameOwned` too to keep a handed-over buffer without a copy.
- **Receivers.** The demux hands mocap to the consumer as a view of the received message
  (enveloped or raw) instead of copying it into a scratch buffer first, so TCP, UDP and NNG
  deliver each frame without a copy. Loopback, MoQ and the WebRTC add-on already hold each frame
  in its own buffer (their hand-off queue items) and give it away with the owned form. New
  `FO3DUnifiedReceiveDemux::DeliverMocapOwned`; `DeliverMocap` takes a view (a TArray converts).
- **LiveLink source.** Unchanged for users. It implements both forms; a frame that arrives off
  the game thread is moved into the game-thread task when it comes in the owned form, and copied
  once when it comes as a view.
- **`IOpen3DSender::Send(const O3DS::SubjectList&)` is deleted**, with every transport's
  implementation and the sender component's `OnSubjectListReady` handler, which nothing invoked
  (the serializer never broadcasts it). Use `SendSerialized` with the serialized bytes. The
  transport interface no longer mentions the o3ds core, and the WebRTC add-on's runtime code no
  longer includes it; the add-on keeps the `Open3DStreamCore` dependency only for its tests.
- **Tests.** New `Open3DBroadcast.Shared.FrameConsumer.ViewFormHasNoCopy`, `.OwnedFormMovesTheBuffer`,
  `.ViewOnlyConsumerGetsOwnedFrames` and `Open3DBroadcast.Transport.Loopback.FrameReachesConsumerWithoutCopy`.
  Existing consumer test doubles now override the view form; tests that sent a `SubjectList`
  use a helper that serializes it and calls `SendSerialized`, as the deleted `Send` did.

### Typed config: options view, one configure signature, LiveKit fields removed (WP-A1 PR 5a, ADR 0007 step 5)

- **Interface version 5.** `O3D_TRANSPORT_API_VERSION` is now 5: the descriptor's configure
  functions, `FO3DTransportConfig`'s layout and the `O3DTransportOptions` getters changed. A
  WebRTC add-on built for 4 registers nothing and logs the version error; install the add-on
  build made for this release.
- **`FO3DTransportOptionsView`** (`Transport/O3DTransportOptionsView.h`, new): read access to a
  role's options with the transport's schema. `GetString`/`GetInt`/`GetDouble`/`GetBool` use the
  schema's `Default` when a value is unset or does not parse, `IsVisible` evaluates `VisibleWhen`,
  `FindField`, `IsSet`. A view does not own its data. The `O3DTransportOptions` getters take a view
  (a plain map still converts, so calls with `AdvancedParams` compile unchanged and keep the
  caller's default). New `O3DTransportOptions::TryParseBool`.
- **Configure functions.** `FO3DTransportDescriptor::ConfigureSender` and `ConfigureReceiver` are
  both `TFunction<void(const FO3DTransportOptionsView&, FO3DTransportConfig&)>`
  (`FO3DTransportConfigureFunction`); they no longer receive the sender component or the receiver
  source settings. Source change for a transport: take the view instead and read the options from
  it (they are also in `Config.AdvancedParams`, as before). The deprecated
  `RegisterTransportCustomization` functions keep their old signatures and still receive the
  component or the settings through an adapter, until step 6 removes them.
- **`FO3DTransportConfig`.** Removed: `Token`, `bPersistToken`, `bUseAutoTokenFetch`,
  `TokenEndpointUrl`, `TokenRefreshLeadTimeSec` (SHR-36) and the unused `Backend`. Added:
  `SubjectName` (the sender component's Subject Name, empty for a receiver), `OptionSchema` (the
  role's schema, shared) and `GetOptions()`. `AdvancedParams` keeps its name and meaning. The
  struct was never saved, so no saved data is affected; `ToDebugString` no longer prints a
  `Token=` or `Backend=` part.
- **WebRTC add-on.** The token settings are options again end to end: the sender and receiver read
  `webrtc.useAutoTokenFetch`, `webrtc.tokenEndpointUrl` and `webrtc.tokenRefreshLeadTimeSec` from
  the options and the token from `Config.Secrets` (`WebRTCUtils::ReadTokenSettings`), with the same
  parsing and defaults as before. Keys, defaults and the editor panel are unchanged. Code that
  built a config with `Config.Token = ...` puts the token in
  `Config.Secrets.Add(TEXT("webrtc.token"), ...)` instead. The add-on no longer depends on
  Open3DSender or Open3DReceiver.
- **MoQ.** The default stream id (and so the default track name) is still the sender's Subject
  Name, now read from `Config.SubjectName`; `Open3DTransportMoQ` no longer depends on Open3DSender.
- **Switching transports keeps options (SND-35).** Changing a sender's or a receiver source's
  transport no longer clears the options: the outgoing transport's options are kept (new saved
  property `InactiveTransportOptions` on `UO3DSenderComponent` and `FO3DReceiverSourceConfig`) and
  come back when you switch back. Option keys are not renamed. The kept options never hold a
  secret, and a LiveLink connection string carries only the selected transport's options. Undo
  restores both. New `O3DReceiver::SwitchTransport`. Options of a transport that is not registered
  when you switch away (for example its plugin is not loaded) are dropped, as before, because its
  secret keys are unknown.
- **Saved data.** Nothing to migrate: the LiveKit values users saved were always the namespaced
  `webrtc.*` keys of the component's or source's option map, which load and reach the transport
  unchanged. Assets saved before this release load with no inactive options. The ADR 0004 legacy
  secret migration is unchanged.
- **Test helpers.** `Testing/O3DLifetimeTestUtils.h` moved to Open3DShared as
  `Testing/O3DTransportLifetimeTestUtils.h`; Open3DSender keeps a forwarding header until step 6.
- **Tests.** New `Open3DBroadcast.Shared.TransportOptionsView.TypedGettersAndDefaults`,
  `.VisibleWhen`, `.ConfigCarriesSchema`, `Open3DBroadcast.Shared.TransportOptions.SwitchKeepsOtherTransportsOptions`,
  `Open3DBroadcast.Shared.TransportApiVersion.TypedConfigIsVersion5`,
  `Open3DBroadcast.Sender.TypedConfig.SavedOptionsReachConfigureFunction`,
  `.DeprecatedConfigureGetsComponent`, `Open3DBroadcast.Sender.TransportSwitch.KeepsOtherTransportsOptions`,
  `Open3DBroadcast.Receiver.TypedConfig.SavedOptionsReachConfigureFunction`,
  `.DeprecatedConfigureGetsSettings`, `Open3DBroadcast.Receiver.TransportSwitch.KeepsOtherTransportsOptions`
  and `Open3DBroadcast.Transport.WebRTC.TypedConfig.SavedOptionsReachTransport`. Existing tests were
  changed only where they used a removed field or the old configure signature.

### WebRTC add-on on the shared transport blocks (WP-A1 PR 4f, ADR 0007 step 4)

- **Wire format unchanged.** Same data-channel labels (the subject, `__o3d.ctl` for control),
  reliability (reliable by default, lossy with `webrtc.prefer_lossy`), ordered delivery, audio
  tracks named after the subject, option keys and defaults.
- **Receiver.** Frames and control go from LiveKit's data callback to `Poll` through two
  `FO3DSendQueue` hand-offs instead of locked containers, and `Poll` delivers them through
  `FO3DUnifiedReceiveDemux` (`DeliverMocap`, the label as the subject; `DeliverControlEnvelope`).
  Audio is unchanged: LiveKit hands decoded PCM16 to the audio callback, which calls the audio
  sink on LiveKit's thread. Changes:
  - Frames waiting for `Poll` are now bounded at 16 MiB; a frame over that is refused and
    counted in `DroppedFrames` (they used to queue without a limit). `PendingFrames` and
    `PendingBytes` report what waits. Control keeps its cap of 1,024 envelopes.
  - `Poll` delivers frames in arrival order across subjects; it used to deliver them grouped by
    subject. Each subject's frames are still in order.
  - The consumer and the control sink are held by the demux and released in `Stop`, as before.
- **Sender.** Unchanged: `SendSerialized` and `SendControl` still hand each message to LiveKit on
  the caller's thread, and LiveKit's refusal (`DroppedBackpressure`) is the backpressure. The
  audio sink still publishes PCM16 to a LiveKit track per subject behind the lifetime gate.
  Neither `FO3DSendQueue` nor `FO3DQueuedSenderAudioSink` fits (see the ADR addendum).
- **Reconnect.** Unchanged: the sender relies on LiveKit's own reconnect; the receiver keeps its
  no-data watchdog. `FO3DReconnectPolicy` is not used, so no second loop runs against LiveKit's.
- **Options.** Read with `O3DTransportOptions` (keys case-insensitive, values trimmed):
  - `webrtc.prefer_lossy` and `webrtc.useAutoTokenFetch` accept true/false, 1/0, yes/no and
    on/off; `webrtc.useAutoTokenFetch` used to treat any non-zero number as true.
  - `webrtc.reconnect_timeout` must be a number (it used to accept `2s` as 2); anything else is
    the default, 2 s. `webrtc.tokenRefreshLeadTimeSec` must be an integer; anything else is the
    default, 300 s.
  - `webrtc.url` and `webrtc.room` are trimmed.
  - `WebRTCUtils::ParseBoolOption` and the receiver's `ParseDoubleOption` are deleted.
- **Module dependencies.** The runtime code includes only Open3DShared and Open3DStreamCore
  headers: `ConfigureSender`/`ConfigureReceiver` read `Config.AdvancedParams`, not the sender
  component or the source settings. `Open3DTransportWebRTC.Build.cs` keeps Open3DSender and
  Open3DReceiver for two test files only. Net runtime lines in the add-on: -85 (153 added, 238 removed; tests not counted).
- **API version stays 4.** The add-on uses `FO3DSendQueue`, `FO3DUnifiedReceiveDemux` and
  `O3DTransportOptions`, exported since 4; nothing in Open3DBroadcast changed.
- **Tests.** New `Open3DBroadcast.Transport.WebRTC.SharedBlocks.ReceiverQueuePolicy`,
  `.ReceiverAudioIndependentOfFrameQueue`, `.SenderAudioIndependentOfDataChannel`,
  `.SenderStopWhileSending` and `.ReceiverStopWhileReceiving` (200 cycles each), on a fake LiveKit
  that, like the real one, makes no callback after the call that clears it has returned. None
  needs a LiveKit server. The existing add-on tests are unchanged.

### MoQ on the shared transport blocks (WP-A1 PR 4e, ADR 0007 step 4)

- **Wire format unchanged.** Same tracks (`mocap/`, `audio/`, `control/` namespaces, track name
  as before), the same bytes on each (a bare O3DS frame, a bare audio payload, a control
  envelope), relay URL handling, option keys and defaults.
- **Sender.** Frames, audio and control are items on one `FO3DSendQueue`, and an
  `FO3DTransportWorker` publishes each on its track. The frame policy is `RefuseNewest` with
  `queue_bytes` as the byte limit, as before: a full queue refuses the newest frame and never
  discards a queued one. The worker still drops an item whose publisher is not ready (not
  connected, or the track not announced yet), so a reconnect never replays a stale backlog.
  Changes:
  - Control has its own cap of 1,024 envelopes; it used to share `queue_bytes` with the frames.
    Audio keeps its own 1 MiB.
  - The audio sink is the shared `FO3DQueuedSenderAudioSink` (bare audio payloads, as before).
  - `FramesSent` counts frames only; audio adds to `BytesSent`. Audio used to count as a frame.
  - `DroppedFrames` counts frames only: audio refused by its queue or dropped at the worker is no
    longer counted there. `SendErrors` (failed publishes) and `PendingFrames` are filled.
  - The worker thread runs at normal priority (it was above normal).
  - Reconnecting is unchanged: driven from `Tick` and the session's state callbacks on the game
    thread, with the existing jittered backoff and connect timeout. moq-ffi does not reconnect by
    itself, so there is one loop; `FO3DReconnectPolicy` is not used (see the ADR addendum).
- **Receiver.** moq-ffi's data callbacks still reach the game thread through the session's
  dispatcher, then a bounded hand-off queue (an `FO3DSendQueue`, 16 MiB per kind) that `Poll`
  drains into `FO3DUnifiedReceiveDemux` (`DeliverMocap`, `DeliverAudioPayload`,
  `DeliverControlEnvelope`). Changes:
  - The consumer is held strongly and released in `Stop` (TRF-38); it used to be held weakly.
  - `FramesReceived`/`BytesReceived` count mocap only; audio used to count as a frame.
  - Rejected audio and malformed control count in `ReceiveErrors`, not `DroppedFrames`.
  - The hand-off limit is per kind (mocap, audio, control) instead of one shared 16 MiB.
- **Options.** `queue_bytes` must be digits (anything else is the default, as before) and
  `connect_timeout` a strict number (`O3DTransportOptions::TryParseInt`/`TryParseDouble`); keys
  are read with `O3DTransportOptions::GetString`. `MoQHelpers::GetAdvancedOption`, `ParseUInt64`
  and `TryGetAudioCodecFromFrame` are deleted (the receiver uses `O3DAudio::TryGetAudioPayloadCodec`).
- **Module dependencies.** `Open3DTransportMoQ` no longer depends on Open3DReceiver. It keeps
  Open3DSender for one field: `ConfigureSender` defaults the stream id to the sender component's
  `SubjectName`, which no generic config field carries until ADR 0007 step 5. The relay URL is
  read from the config. `FO3DMoQSenderAudioSink`, `FMoQSenderAudioState` and MoQ's
  `FO3DEncodedPayloadQueue` use are deleted. Net lines under `Open3DTransportMoQ`: -386.
- **API version stays 4.** Nothing the add-on uses changed.
- **Tests.** New `Open3DBroadcast.Transport.MoQ.QueueRefusesNewestUnderBackpressure`,
  `.AudioIndependentOfFrameQueue` and `.StopWhileSending` (four send threads and an audio thread,
  1,000 Stop cycles, every one connected). All run on the fake moq-ffi; none needs a relay.
  `MoQTesting.h` gained `SenderSetWorkerPaused`. The existing MoQ, network-gated relay and
  conformance tests are unchanged.

### NNG on the shared transport blocks (WP-A1 PR 4d, ADR 0007 step 4)

- **Fix: `FO3DSendQueue` pending counters never read above a limit.** `Enqueue` used to add to
  the item and byte counters first and subtract again on overflow, so `GetStats` could briefly
  report pending bytes over the cap (seen as an intermittent
  `Open3DBroadcast.Shared.SendQueue.ConcurrentAccounting` failure). It now reserves with a
  compare-exchange that only succeeds when the result fits. Admission and refusal are unchanged.
- **Wire format unchanged.** Same NNG protocols (pub/sub, pair, push/pull), URL schemes
  (`nng+<mode>://`, `tcp://`), envelopes, option keys and defaults.
- **Sender.** Frames, audio and control are items on one `FO3DSendQueue`, and an
  `FO3DTransportWorker` hands each to `nng_send` with `NNG_FLAG_NONBLOCK`. The frame policy is
  `RefuseNewest` with `nng.qmax` as the byte limit, in every mode, as before: a full queue refuses
  the newest frame and never discards a queued one. The worker still drops the oldest frame when
  NNG cannot take it at once (no peer, or NNG's send buffer full), so pub/sub stays lossy and the
  queue holds no stale backlog. Changes:
  - `nng.qmax` now bounds frames and, separately, audio; control has its own cap of 1,024
    envelopes. Before, all three shared one byte cap, so a full frame queue refused audio and
    control.
  - `FramesSent` counts frames only; audio adds to `BytesSent`. Audio used to count as a frame.
  - `DroppedFrames` counts frames only: audio refused by the queue or dropped at the worker is no
    longer counted there. `SendErrors`, `PendingFrames` and `PendingBytes` are filled.
  - The audio sink is the shared `FO3DQueuedSenderAudioSink`.
  - Reopening a socket that failed to open, listen or dial, or that NNG reported closed, is paced
    by `FO3DReconnectPolicy` (0.1 s doubling to 5 s, as before, now with ±20% jitter). NNG still
    redials a dropped connection by itself; the two never run at once.
- **Receiver.** Still read by `Poll` on the game thread: NNG's own threads do the socket I/O, so
  `Poll` only takes what NNG already received. Each message goes to `FO3DUnifiedReceiveDemux`.
  Changes:
  - The consumer is held strongly and released in `Stop` (TRF-38); it used to be held weakly.
  - A damaged envelope (magic present, header does not fit) is dropped instead of being passed on
    as raw mocap.
  - `FramesReceived` and `BytesReceived` count mocap only; audio used to count as a frame.
  - Rejected audio, malformed and oversize messages and receive errors count in `ReceiveErrors`
    instead of `DroppedFrames`; a control envelope is no longer counted as a dropped frame.
  - A listening receiver whose socket failed to open is retried with the same backoff instead of
    on every `Poll`.
- **Options.** Hosts and ports go through `O3DTransportOptions` (ports 1 to 65535 in digits only,
  bracketed IPv6), so `6000abc` is no longer port 6000: a malformed `host` or `port` option, Uri
  authority, `?host=` or `?port=` is now `InvalidConfig` instead of being read as far as it parses.
  `nng.qmax` must be digits (0 still means the default). A StreamId that is not `host:port` is
  still ignored. The configure functions read the config only.
- **Module dependencies.** `Open3DTransportNNG` no longer depends on Open3DSender or
  Open3DReceiver, and none of its files includes their headers. The NNG publish state, audio sink
  and `FO3DEncodedPayloadQueue` use, the receiver's demux branches and audio decoder, and the
  module's own integer and host:port parsers are deleted. Net lines under `Open3DTransportNNG`:
  -349.
- **API version stays 4.** Nothing the add-on uses changed.
- **Tests.** New `Open3DBroadcast.Transport.NNG.QueueRefusesNewestUnderBackpressure`,
  `.AudioIndependentOfFrameQueue` and `.StopWhileSending` (four send threads and an audio thread,
  1,000 Stop cycles, every 50th with a connected peer). `NngTesting.h` gained
  `SenderSetWorkerPaused`. The existing NNG and conformance tests are unchanged.

### UDP on the shared transport blocks (WP-A1 PR 4c, ADR 0007 step 4)

- **Wire format unchanged.** Same datagrams, the same fragment header and reassembly
  (`o3ds/udp_fragment`), the same envelopes, option keys and defaults.
- **Sender.** Frames, audio and control are items on one `FO3DSendQueue`, and an
  `FO3DTransportWorker` sends each one (fragmenting above `udp.maxdatagram`), so no caller's
  thread calls `SendTo` any more (TRB-20). UDP is Unreliable, so the frame policy is
  `DropOldest`: while the worker is behind, at most 4 frames (16 MiB) wait and older ones are
  discarded so the newest go out; callers are refused (`DroppedBackpressure`) only at twice that.
  Changes:
  - `SendSerialized` returns `Queued` instead of reporting the socket result. A failed `SendTo`
    is counted afterwards in `DroppedFrames` and `SendErrors`.
  - `FramesSent` and `BytesSent` count what was actually sent; audio adds the bytes sent, not
    the bytes queued.
  - `DroppedFrames` also counts frames the queue discarded as too old in the backlog.
    `SendErrors`, `PendingFrames` and `PendingBytes` are filled.
  - Audio has a 1 MiB budget and control a cap of 1,024 envelopes of their own, so neither is
    refused or dropped because frames are waiting. Control is still one datagram per envelope
    and still refused with `TooLarge` above `udp.maxdatagram`.
  - A host name (`udp://mocap-pc.local:17800`) is resolved on the worker with
    `O3DTransportOptions::ResolveHostPort`, retried with `FO3DReconnectPolicy`; the state is
    `Connecting` until it resolves. It used to fail `Initialize` with `InvalidConfig`. IPv6
    destinations work. An IP literal is still checked in `Initialize`.
  - The audio sink is the shared `FO3DQueuedSenderAudioSink`; it refuses PCM while there is no
    socket, as before.
- **Receiver.** Still read by `Poll` on the game thread (ADR 0007 leaves UDP receive threading
  open), with the same per-call bounds and reassembly. Complete messages go to
  `FO3DUnifiedReceiveDemux`. Changes:
  - The consumer is held strongly and released in `Stop` (TRF-38); it used to be held weakly.
  - A damaged envelope (magic present, header does not fit) is dropped instead of being passed
    on as raw mocap. Rejected audio, malformed and oversize messages count in `ReceiveErrors`.
  - The bind address may be an IPv6 literal (`udp://[::]:17800`). A host name other than
    `localhost` is still refused (`InvalidConfig`, now from `Start`), so binding never resolves
    a name on the game thread.
- **Options.** The endpoint is parsed with `O3DTransportOptions::ParseHostPort` (ports 1 to
  65535 in digits only, bracketed IPv6) and every `udp.*` value with the strict getters, so
  `17800abc` is no longer port 17800 and `udp.broadcast=yes` is no longer read as false without
  notice. The UDP configure functions read the config only.
- **Module dependencies.** `Open3DTransportSockets` no longer depends on Open3DSender or
  Open3DReceiver, and none of its files includes their headers. `SocketsTransportConfigCommon.cpp`,
  the `O3DSockets` option parsers and `BuildUdpUri` are deleted. Net lines under
  `Open3DTransportSockets`: -441.
- **API version stays 4.** `O3DTransportOptions::IsIpLiteral` is new; nothing the add-on uses
  changed.
- **Tests.** New `Open3DBroadcast.Transport.Sockets.Udp.QueueDropsOldestUnderBackpressure`,
  `.AudioIndependentOfFrameQueue` and `.StopWhileSending` (four send threads and an audio thread,
  1,000 Stop cycles), and `Open3DBroadcast.Shared.HostPort.IsIpLiteral`. `SocketsTesting.h`
  gained `UdpSenderSetWorkerPaused`. The existing UDP, sockets and conformance tests are
  unchanged.

### WebRTC becomes the Open3DBroadcastWebRTC add-on plugin (WP-F11, ADR 0002)

- **WebRTC is no longer part of Open3DBroadcast.** The `Open3DTransportWebRTC`
  module (same module name), `livekit_ffi` and their notices moved to a new
  plugin, `ProjectSandbox/Plugins/Open3DBroadcastWebRTC/` (Beta, Win64,
  Server and Program excluded, plugin dependency on Open3DBroadcast). It is a
  free add-on installed in a project's `Plugins/` folder next to
  Open3DBroadcast, including a Fab-installed one. Open3DBroadcast alone
  contains no WebRTC module and no livekit file, so its whole tree passes
  `check-no-video-codecs.sh`.
- **Upgrade:** projects that use the WebRTC transport must also install
  Open3DBroadcastWebRTC (the build made for the same Open3DBroadcast
  release) and enable it. Components and LiveLink sources keep their WebRTC
  settings; without the add-on they report that the transport is not
  registered. ProjectSandbox enables both plugins.
- **Transport API version.** New
  `Open3DShared/Public/Transport/O3DTransportApiVersion.h`:
  `O3D_TRANSPORT_API_VERSION` (1), the exported
  `O3DTransport::GetHostApiVersion()` and the inline
  `O3DTransport::CheckApiVersion()` (ADR 0007 item 2, minimal SHR-14). The
  add-on checks it first in `StartupModule` and, on a mismatch, logs
  `WebRTC transport not registered: Open3DBroadcastWebRTC was built for
  Open3DBroadcast transport API version ...` and registers nothing. Raise the
  number with any change to the exported transport interface.
- **Add-on blockers from ADR 0002 fixed.** `livekit_ffi.dll` is loaded from
  the add-on's own plugin folder through `FO3DFfiLibrary` (TRF-28); the
  module's `Build.cs` uses the `Open3DStreamCore` module and no path into
  Open3DBroadcast (BUILD-1); if the version check or the DLL load fails
  nothing is registered, and shutdown stops live instances before the DLL is
  freed and undoes only what startup did (TRF-14).
- **Build flags and console variables (SHR-19).** `O3D_WITH_TRANSPORT_WEBRTC`
  is read by the add-on's own `O3DWebRtcBuildFlags`, no longer by
  Open3DBroadcast's `O3DBuildFlags`; the add-on also reports the ignored
  `O3D_WEBRTC_BACKEND_*` flags. The ten unused WebRTC console variables
  (`o3ds.WebRTC.*`, `o3ds.Broadcast.WebRTC.*`) and both copies of
  `O3DConsoleVars.h` are removed from Open3DShared; nothing read them. The
  LiveKit fields of `FO3DTransportConfig` stay until WP-A1 (SHR-36).
- **Tests.** The WebRTC tests moved with the module (still
  `Open3DBroadcast.Transport.WebRTC.*`), plus
  `Open3DBroadcast.Transport.WebRTC.AddOn.*` (version check, livekit_ffi
  found in the add-on and not in Open3DBroadcast, transport registered) and
  `Open3DBroadcast.Shared.TransportApiVersion.*`. `Open3DBroadcastTests` does
  not depend on the add-on. The WebRTC conformance profile is still deferred
  (now to WP-T2e).
- **Scripts and CI.** `Build/Fab/exclude-modules.txt` no longer lists WebRTC;
  `fab-package.py` instead fails if a WebRTC module folder, `.uplugin` entry
  or livekit file appears anywhere in Open3DBroadcast. The Fab workflow also
  runs `check-no-video-codecs.sh` on the plugin tree (`--addon` scans the
  add-on, which still fails by design). The copyright-header and
  runtime-editor-deps checks cover both plugins. New
  `Build/Scripts/Build-WebRTCAddOn.ps1` builds the add-on against an
  Open3DBroadcast package; PR CI and the nightly run it after the
  main-plugin tests, upload the add-on
  (`Open3DBroadcastWebRTC-Win64-<sha>`) and run every test again with both
  plugins enabled. The release workflow builds it with the same version and
  attaches it to the release only when `O3D_PUBLISH_WEBRTC_ADDON` is `true`
  (counsel question L1). The flag-combination nightly drops `no-webrtc`.
- **Docs.** The WebRTC user guide moved to the add-on (`USER_GUIDE.md`, with
  installation, version matching and removal), which also has a README and
  its own `THIRD_PARTY_LICENSES.md` with the livekit_ffi entries. The main
  USER_GUIDE and README say WebRTC is a free add-on, with a download-link
  placeholder until the support-site URL exists.

### Control channel on WebRTC (CTL-6, ADR 0011)

- The WebRTC add-on now carries control (events and values from
  `UO3DSenderComponent`'s `FireControlEvent` / `SetControlValue`):
  `SupportsControl()` is true on its sender and receiver. It needs no
  API change of its own; with WP-A1 PR 2 the add-on builds against
  transport API version 3.
- **Sender.** `SendControl` sends each control envelope with
  `lk_send_data_ex` on a data channel labelled `__o3d.ctl`, reliable and
  ordered, never through `SendSerialized`. It refuses anything that is not
  exactly one well-formed control envelope of at most 1,100 bytes, and any
  call while not connected (before `Start`, after `Stop`, while LiveKit
  reconnects); the control publisher retries. It enters the sender's
  lifetime gate, so `Stop` never destroys the LiveKit client under a send.
  Control never moves a frame, byte or drop counter, and its failures have
  their own log throttle (one Warning per 2 s).
- **Receiver.** The data callback checks for a control envelope (envelope
  magic and kind Control) **before** the "label = subject" mocap path,
  whatever the label, including the unlabeled fallback callback. A
  well-formed envelope is queued (at most 1,024) and handed to the control
  sink on the game thread in `Poll`; a malformed one, or one that arrives
  with no sink, is dropped. Control never reaches the frame consumer and
  moves no frame, byte or drop counter. Plain mocap bytes on a data channel
  labelled `__o3d.ctl` (a subject with that name) are still mocap, as ADR
  0011 requires. The sink is held strongly and released in `Stop`.
- **Upgrade WebRTC receivers before using control:** a receiver built
  before this release reads control as a malformed mocap frame and logs a
  warning for it (ADR 0011 item 10).
- **Tests.** `Open3DBroadcast.Transport.WebRTC.Control.*` (fake LiveKit
  FFI): round trip interleaved with mocap, label classification, sender
  refusals (oversize, not an envelope, not running, FFI failure), sink
  released on `Stop`, and `Stop` while four threads send. They cover the
  control conformance cases for WebRTC, whose conformance profile is still
  deferred to an add-on test module (WP-T2e). Manual check: case 12 in
  `docs/testing/webrtc-manual-test.md`.

### Editor module split (WP-F7, ADR 0010)

- **New `Open3DBroadcastEditor` module** (Type `Editor`, `PostEngineInit`,
  Win64; ships in the Fab package). It owns the `UO3DSenderComponent`
  Details customization, the LiveLink "Add Source" panel of the receiver and
  one generic transport settings panel (`SO3DTransportOptionsPanel`). The
  runtime modules (Shared, Sender, Receiver and every transport) no longer
  depend on `Slate`, `SlateCore`, `PropertyEditor`, `EditorStyle`,
  `AppFramework`, `ApplicationCore` or `InputCore` (FAB-7, SND-34, TRB-46).
- **Transports declare their options as data.** `FO3DSenderTransportCustomization`
  and `FO3DReceiverTransportCustomization` lose the `WITH_EDITOR`
  `BuildTransportWidget` member and gain `OptionSchema`
  (`FO3DTransportOptionSchema`, `Open3DShared/Public/O3DTransportOptionSchema.h`),
  read with `O3DSender::GetTransportOptionSchema` /
  `O3DReceiver::GetTransportOptionSchema`. Source change for any code that
  set `BuildTransportWidget`: declare the fields in `OptionSchema` instead.
  The per-transport Slate panels of Loopback, Sockets, NNG, MoQ and WebRTC
  are deleted.
- `SO3DTransportConfigPanelBase` moves from Open3DReceiver
  (`OPEN3DRECEIVER_API`) to Open3DBroadcastEditor
  (`OPEN3DBROADCASTEDITOR_API`). `UO3DReceiverSourceFactory` stays in
  Open3DReceiver; its creation panel comes from
  `O3DReceiver::SetSourceFactoryPanelBuilder`, which the editor module sets.
- **Panel behaviour (TRB-45, SND-35).** Opening a panel no longer writes
  defaults into the component or source settings; defaults show as hints.
  Values are written on commit only, not on every spin-box drag step. Each
  commit is one undo step, and changing the sender's or receiver's transport
  is one undo step together with the option clear. The panels hold their
  object weakly. A user's port that equals the other Sockets protocol's
  default is no longer reset. NNG shows Mode and Role as two fields; an
  empty Role uses the default role for the mode.
- Switching transports still clears the option map, because most keys
  (`host`, `port`, `channel`) are not namespaced per transport yet. ADR 0007
  item 8 (WP-A1) namespaces them and removes the clear.
- CI: `Build/Scripts/check-runtime-editor-deps.py` fails when a runtime
  module's `Build.cs` names an editor-only module or its sources include an
  editor-only header; it runs in the new "Runtime modules free of editor
  code" PR job. The nightly packages ProjectSandbox as a Win64 Shipping game
  (`Build/Scripts/Build-ShippingGame.ps1`).
- Tests: `Open3DBroadcast.Editor.OptionsPanel.*` (construction does not
  modify the object, one commit is one undoable transaction, secrets never
  enter the option map, a missing object is harmless, every registered
  transport's schema is well formed and its panel opens clean).

### Platforms and build flags (WP-F2, ADR 0001)

- **The plugin declares Win64 as its only platform.** Every module entry in
  `Open3DBroadcast.uplugin` has `"PlatformAllowList": [ "Win64" ]` and the
  plugin has `"SupportedTargetPlatforms": [ "Win64" ]` (FAB-3, SND-11,
  RCV-30, TRB-41, SHR-21). A target for another platform is meant to leave
  the modules out instead of failing in their `Build.cs`; this has not been
  verified on a Linux target yet (see `Build/README.md`, "Platforms").
- **Target types (FAB-8).** The runtime modules support Editor, Game and
  Client targets: `[SupportedTargetTypes]` now lists Client, and the
  `.uplugin` entries have `"TargetDenyList": [ "Server", "Program" ]`.
  Server was and stays excluded; the plugin README says why.
- **No more platform `throw`s in NNG, WebRTC and MoQ.** Their transport flag
  is forced to 0 on any platform other than Win64 and the module builds as a
  stub (TRB-41, TRF-27). The dead Linux/Mac branches in
  `Open3DTransportMoQ.Build.cs` and `MoQFfiSupport.cpp`, and the
  `#error "Unsupported platform"` in the WebRTC module, are gone (BUILD-2).
  Open3DSender and Open3DReceiver still stop with a `BuildException` on
  other platforms, now with a message pointing at the allow list, until
  WP-F1 compiles the core from source.
- **Transport flags now leave the transport out (TRB-24, TRF-27).**
  With `O3D_WITH_TRANSPORT_SOCKETS`, `_NNG`, `_WEBRTC` or `_MOQ` set to 0,
  every source file of that module is inside `#if O3D_WITH_TRANSPORT_<X>`
  and the module compiles to a stub that registers nothing. It used to
  return early from `Build.cs` and then fail to compile its sources.
- **`O3DBuildFlags` moved** from `Open3DShared.Build.cs` to
  `Source/Open3DBroadcastBuildFlags/Open3DBroadcastBuildFlags.Build.cs`
  and no longer caches anything, so each target in one UBT run gets its own
  platform decision (SHR-22, BUILD-4).
- **Removed flags.** `O3D_BUILD_SENDER=0` and `O3D_BUILD_RECEIVER=0` now
  fail with a clear message; they always failed the build before, because
  both modules are always built. `O3D_WEBRTC_BACKEND_LIVEKIT`,
  `O3D_WEBRTC_BACKEND_LIBDC` and `O3D_ENABLE_LEGACY` are ignored, and their
  preprocessor definitions are gone (no source read them) (BUILD-4).
- **Exceptions only where needed (BUILD-5).** `bEnableExceptions` is set in
  the modules that compile the o3ds core headers (Sender, Receiver,
  Loopback, enabled transports, tests), not in Open3DShared or in a
  transport stub. RTTI stays off.
- **Dependencies (SHR-20, RCV-30).** The transports' public dependencies are
  `Core` only; the rest are private. Open3DReceiver's `LiveLink` and
  `LiveLinkAnimationCore` are private, and its unused `AudioMixer`
  dependency is removed. Open3DShared keeps `CoreUObject` and `Engine`
  public because `O3DCredentialLibrary.h` declares a
  `UBlueprintFunctionLibrary`.
- **Paths (BUILD-1).** The WebRTC and MoQ `Build.cs` no longer add
  `<PluginDirectory>/../../ThirdParty/open3dstream/include`, which pointed
  outside the plugin and was never found; the o3ds headers come from
  Open3DSender and Open3DReceiver.
- The empty umbrella header `Open3DShared/Public/O3DTransportRegistry.h`,
  which tried to include Sender and Receiver headers from the base module,
  is deleted (SHR-4 layering).
- Open3DShared prints a build warning when it is built without Opus
  (SHR-21).
- CI: `fab-package.py` fails when a module has no `PlatformAllowList` or the
  plugin has no `SupportedTargetPlatforms`. The nightly workflow builds each
  transport flag combination (`Build/Scripts/Build-FlagCombinations.ps1`)
  and runs `Build/Scripts/Test-LinuxExclusion.ps1`, which builds the
  ProjectSandbox game for Linux when the runner has the Linux toolchain and
  skips with a notice otherwise. PR CI is unchanged.

### Packaging layout: the core compiled from source (WP-F1, ADR 0003)

- **A clean clone builds with `RunUAT BuildPlugin` alone** (FAB-2, FAB-6).
  The o3ds core is no longer a prebuilt `open3dstreamstatic.lib` produced by
  `Sync-O3DSCore.ps1` before every build. A new `Open3DStreamCore` module
  (listed first in the `.uplugin`, Win64, no Server/Program) compiles it from
  `Source/ThirdParty/Open3DStreamCore/`, a committed copy of the part of
  `src/o3ds` the plugin uses, plus `o3ds_generated.h`, the FlatBuffers 2.0.6
  runtime headers and CRC++'s `CRC.h`. `flatbuffers.lib` is no longer
  linked; the plugin never needed it.
- **The copy is generated and checked.** `Build/Scripts/sync_o3ds_core.py`
  writes it from the headers in `Build/o3ds-core-manifest.txt` and their
  include closure, with a `SYNC_STAMP.txt` (pins, versions, hashes).
  `core-tests.yml` runs it with `--check` on every PR, so a core change
  without a re-sync, or a hand edit of the copy, fails CI (#203). The same
  workflow now also fails when the committed `src/o3ds_generated.h` differs
  from what the pinned `flatc` generates from `src/o3ds.fbs` (CORE-21). The
  module `static_assert`s FlatBuffers 2.0.6.
- **Core warnings.** Each core `.cpp` is compiled through a generated
  `Private/Core/O3DSCore_*.cpp` that switches compiler warnings off for the
  core, which has its own warning checks in `core-tests.yml`. The module is
  built without PCH, unity, exceptions or RTTI.
- **Core source changes (`src/o3ds`).** New `o3ds_export.h` with `O3DS_API`
  (empty in the CMake build; `OPEN3DSTREAMCORE_API` in the plugin) on the
  classes and functions the plugin uses across modules.
  `ReceiverStreamTable` declares its copy operations deleted and its moves
  defaulted, which MSVC needs for an exported class that owns
  `std::unique_ptr`s. `GetTime()` uses `std::chrono::steady_clock` instead of
  `<windows.h>`/`clock_gettime`. `src/CMakeLists.txt`: `FATAL` is now
  `FATAL_ERROR`, and the duplicated `o3ds_version.h` entry is gone.
- **Build.cs.** Sender and Receiver depend publicly on `Open3DStreamCore`;
  Loopback, Sockets, NNG, WebRTC, MoQ and the test module privately. The
  `ThirdParty/open3dstream` and `ThirdParty/flatbuffers` include paths and
  libraries, the missing-library `throw`s and the Sender/Receiver
  `BuildException` on non-Win64 platforms are gone; `PlatformAllowList`
  still limits every module to Win64 (ADR 0001).
- **Everything the build needs is under `Source/`.** The plugin-root
  `ThirdParty/` is gone: `open3dstream/` (its licences are now in the
  copy's `LICENSES/`; the CML licence is dropped because nothing links CML),
  `flatbuffers/` (the library and the compiler-only headers, SHR-23) and the
  orphaned `Include/` Opus headers (SHR-23) are deleted, and `opus/` moved
  to `Source/ThirdParty/opus/`. NNG stays a prebuilt library in its module.
- **`Config/FilterPlugin.ini`** lists the root `README.md`, `USER_GUIDE.md`,
  `Transport_Module_Comparison.md`, `LICENSE` and `THIRD_PARTY_LICENSES.md`,
  which BuildPlugin used to leave out of the package (FAB-2).
- **`CanContainContent` is `false`**: the plugin has no `Content/` folder
  (HYG-2). WP-U5 sets it back when it adds sample content.
- **CI.** The plugin CI, nightly, test and release workflows no longer
  install CMake, set up MSVC or run `Sync-O3DSCore.ps1`, which is deleted.
  The PR CI UE job checks out without submodules, and its path filter no
  longer lists `src/`, `thirdparty/`, `apps/` or CMake files.
  `Build-FabZip.ps1` no longer copies a core into the extracted Fab zip;
  CI passes `-RequireStandalone`, which checks the zip holds the core module
  and its copy. `fab-package.py` fails on a top-level file or folder that is
  neither standard nor listed in `FilterPlugin.ini`, on a prebuilt core or
  FlatBuffers library, and when the core copy or `FilterPlugin.ini` is
  missing.

### Tests

- UE automation tests moved out of the Runtime modules into a new editor-only
  module, `Open3DBroadcastTests` (Type `Editor`, Win64; ADR 0006, WP-T2). The
  Fab package leaves it out (`Build/Fab/exclude-modules.txt`). WebRTC tests
  stay in their module until the WebRTC add-on gets its own test module
  (WP-F11).
- Tests reach private code only through exported `Public/Testing/*.h`
  headers: `O3DSenderTesting.h`, `O3DReceiverTesting.h`, `SocketsTesting.h`,
  `NngTesting.h` and `MoQTesting.h` (`CreateSenderForTest`,
  `CreateReceiverForTest`, the `FMoQTestSession` façade). They compile only
  with `WITH_DEV_AUTOMATION_TESTS`. `MoQFfiApi.h` moved to the MoQ module's
  `Public` folder.
- Open3DShared no longer adds the core include paths and libraries "for
  tests" or the Open3DSender include path (SHR-4, SHR-20).
- New transport conformance suite,
  `Open3DBroadcast.Conformance.<Transport>.<Case>`, over every registered
  transport: lifecycle, sends rejected when not running, backpressure,
  concurrent sends, monotonic stats, byte-exact round trip of recorded
  frames, and callbacks after destroy (fake FFI). Profiles exist for Fake,
  Loopback, TCP, UDP, NNG and MoQ. A registered transport without a profile
  gets a failing `HasProfile` test. It replaces three placeholders that
  asserted `TestTrue(..., true)` (SHR-5).
- New fakes: `FO3DFakeSender`, `FO3DFakeReceiver` and
  `FO3DFakeTransportScope`, which registers them under a unique name per
  test. The fake moq-ffi table now routes published data to subscribers.
- New Shared parser tests for the unified envelope and the audio frame
  formats (SHR-6).
- NNG (WP-S11): one localhost integration test per mode and role pair,
  `Open3DBroadcast.Transport.NNG.ModeRole.*` (pub/sub, pair both ways,
  push/pull both ways), with default settings apart from the role. They use
  127.0.0.1 and an OS-chosen port, and run in the default filter. New option
  parser tests (`Options.UriHostHonoured`, `Options.DefaultRoles`) and
  `Demux.AudioNotCountedTwice`.
- Test names follow `Open3DBroadcast.<Area>.<Unit>.<Case>`; the
  `Open3DBroadcast.Open3DTransport*`, `O3DSender`, `O3DShared` and
  `O3DReceiver` prefixes are gone. Every test file uses
  `WITH_DEV_AUTOMATION_TESTS`. Run everything with the filter
  `Open3DBroadcast`.
- Relay tests moved to `Open3DBroadcast.Network.MoQ.*`. They register only
  when `O3DB_NETWORK_TESTS=1`, take the relay from `O3D_MOQ_RELAY_URL` only,
  and fail when it is unset. The hard-coded public relay is gone (UX-4).
- Fixed tests: `FinalizeAudioMeta` asserts the stream-label fallback (RCV-2);
  `BackpressureByteLimit` runs a started sender and overflows the byte cap
  (TRF-34); the MoQ `SupportsAudio` and `CreateAudioSink` tests assert the
  audio support that shipped; the TCP audio round trip expects the submitted
  stream label, as the Loopback audio test does;
  `AudioSinkOutlivesSource` marks the frame format as unknown before
  expecting the snapshot's rate and channels.
- Gauntlet is retired: `Tests/Gauntlet/` and `Build/Scripts/Run-Gauntlet.ps1`
  are deleted (ADR 0006 Q5). Nothing called them, and their filter matched no
  test.

- WP-S10 audio and metrics tests:
  `Open3DBroadcast.Shared.Audio.Encoder.OpusFraming512` and `.OpusFraming1024`
  (512- and 1024-frame buffers produce exact Opus packets that decode to a
  continuous stream, or labelled PCM16 without Opus),
  `.OpusUnavailableSendsLabelledPcm16`, `.SinkEncoderUnifiedMessages`,
  `Open3DBroadcast.Shared.Audio.Opus.SettingsValidation`,
  `Open3DBroadcast.Shared.Audio.Resampler.ChunkInvariantNoDrift` and
  `.AntiAliasing`, `Open3DBroadcast.Shared.Parsers.AudioMeta.RejectsOutOfRange`
  and `.RandomBytes`, `Open3DBroadcast.Shared.Metrics.ConcurrentRegistrationAndUpdates`
  and `.AtomicMaxAndAverage`, `Open3DBroadcast.Sender.Audio.StreamLabelMatchesSubject`
  and `.ResampledBuffersAddUp`.
- `Open3DBroadcast.Shared.Audio.Opus.RoundTrip` compensates for the encoder
  lookahead and requires an SNR above 20 dB and an average error below 0.02
  (it used to compare phase-shifted samples against a 0.15 average error). A
  decoded frame-count mismatch is now an error, and the debug dumps are gone
  (SHR-32).

### Build and CI

- `Build/Scripts/check-third-party-binaries.py` (Python standard library, with `--self-test`) fails when a tracked prebuilt `.dll`/`.lib` under a `ThirdParty/` folder has no row in its library's `README.md`, or the row's SHA256 differs from the file. It runs in the plugin CI as "Third-party binaries match their READMEs" (issue #204). `nng` and `opus` now have READMEs with an inventory table and provenance. The tracked binaries were compared with the GitHub release assets of their source repositories: `opus.lib` is the `opus-win-v.1.0.0` release of `lifelike-and-believable/opus` (its headers are older than the library), `moq_ffi.dll` is `moq-ffi` `v0.1.7` (the recorded commit and the DLL and PDB hashes were wrong and are corrected), and `livekit_ffi.dll` is `livekit-ffi` `v0.2.7` (the README's TBD tag and commit are filled in). `nng`'s source commit and flags are still not recorded.
- `docs/product-management/` (market research, frameworks and templates, out of date) moved to `docs/archive/product-management/` with an archive note, and the product manager agent descriptor moved there from `.github/agents/` (issue #206).
- The generated licence texts in `Source/ThirdParty/Open3DStreamCore/LICENSES/` are named `Open3DStream_LICENSE.txt`, `FlatBuffers_LICENSE.txt` and `CRCpp_LICENSE.txt` (underscores instead of hyphens, Fab TR 4.3.7.1.c; issue #381). `sync_o3ds_core.py` writes the new names and the mirror and `SYNC_STAMP.txt` were regenerated. The `moq-ffi` folder keeps its name until Fab review objects.
- `.gitignore` ignores `CMakeFiles/` in any directory, not only `/Build/CMakeFiles` (issue #204).
- The root `README.md` is titled Open3DBroadcast and says Open3DStream names the protocol and core library; the bare legacy `README` file is removed (issue #206).
- Workflows pin their non-GitHub actions to commit SHAs (the version stays in a trailing comment), including `lukka/get-cmake`, which followed `@latest` and is now pinned to v4.4.4 (issue #205). `windows.yml` and `linux.yml` publish their release asset with `softprops/action-gh-release` instead of the deprecated `actions/create-release` and `actions/upload-release-asset`; the asset names are unchanged. These two legacy core release flows have not been run since the change.
- `Build/Scripts/Build-Plugin.ps1` now fails when `RunUAT BuildPlugin` fails, with UAT's exit code (CI-1).
  It used to fall back to a ProjectSandbox UBT build and exit 0, so plugin CI
  could report success for a plugin that does not build. The fallback is still
  available for local troubleshooting behind the new `-AllowFallback` switch,
  which no workflow passes.
- Plugin PR CI runs the UE automation tests (CI-2). They run on the
  self-hosted UE runner after BuildPlugin, against the package that build
  produced, with the filter `Open3DBroadcast` and `O3DB_NETWORK_TESTS=0`. The
  manual Plugin Tests workflow compared a boolean input with the string
  `'true'`, so its tests never ran; that is fixed, and the workflow no longer
  runs on pushes to feature branches.
- `Build/Scripts/Run-AutomationTests.ps1` reads the automation report (CI-3).
  It fails when a test fails, no test runs, the report is missing or
  unreadable, or the editor exits non-zero. It used to pass whenever the
  editor exited 0. The new `-PluginPackageDir` option runs the tests in a
  throwaway host project that holds only a BuildPlugin package. The nightly
  uses it, so it now tests the binaries it just built instead of a
  ProjectSandbox it never compiled.
- Compiler warnings in plugin sources fail the plugin build (CI-4), through
  the new `-FailOnWarnings` switch of `Build-Plugin.ps1`. PR CI and the
  nightly also run one strict build: BuildPlugin `-StrictIncludes` (no
  precompiled headers, no unity build) with warnings as errors. The two
  existing warnings, uses of the deprecated `EKeys::Virtual_Accept` in the
  receiver's editor UI, now use `EKeys::Virtual_Gamepad_Accept.GetVirtualKey()`.
- New Fab source package job (CI-5, ADR 0002). `Build/Scripts/fab-package.py`
  builds a zip from the git-tracked plugin files without the modules in
  `Build/Fab/exclude-modules.txt` (WebRTC, and the future
  `Open3DBroadcastTests`) or the files in `Build/Fab/exclude-files.txt`
  (`.py`, module-level developer notes; a tracked `.pdb` fails the job, see
  WP-F3 above), and checks its contents. PR
  CI uploads it as `Open3DBroadcast-Fab-Source-<sha>` and runs BuildPlugin on
  its contents. Until WP-F1, that build copies in the o3ds core library built
  for the same commit and reports that the zip does not build on its own.
- `check-no-video-codecs.sh` runs on every binary in the Fab package as a
  required step (CI-8).
- The release notes say the plugin is built for UE 5.7 and Win64 only. They
  used to claim compatibility with UE 5.6 and later.
- The libwebrtc source build (`o3ds-webrtc-windows-native.yaml`, up to six
  hours) runs only when started by hand (CI-6). It ran on every push and PR
  to develop, on the same runner pool as the UE plugin CI.
- Plugin CI's path filter includes the o3ds core and everything else
  `Sync-O3DSCore.ps1` compiles (`src/`, `thirdparty/`, `CMakeLists.txt`,
  `apps/`, `plugins/mobu/`). Core-only PRs used to skip the UE build.
- Draft PRs (CI-9): the GitHub-hosted jobs (path filter, Fab package,
  core tests) run on every commit; the UE build and tests run once the PR is
  ready for review, or on a manual run. See `Build/README.md`.
- Copyright headers (WP-F4: FAB-5, FAB-9). The rights holder is Lifelike &
  Believable. Every `.h`, `.cpp` and `.cs` file under the plugin's `Source/`,
  other than `ThirdParty/` and generated files, now starts with
  a copyright line. The 97 files that had none now start with
  `// Copyright Lifelike & Believable. All Rights Reserved.` The 117 files
  that carried `// Copyright (c) Open3DStream Contributors` keep it
  unchanged. The change is comment-only. The new
  `Build/Scripts/check-copyright-headers.py` enforces it in a "Copyright
  headers" job of plugin CI on every PR, drafts included. Third-party code
  outside `ThirdParty/` goes in `Build/Fab/copyright-allowlist.txt` with a
  reason; the list is empty.

### Plugin descriptor (WP-F9)

- The plugin is marked Beta (`"IsBetaVersion": true`, ADR 0002). The MoQ
  transport is Experimental: UE has no per-module maturity key, so the
  descriptor `Description`, the plugin README and the USER_GUIDE say so and
  name the draft (draft-ietf-moq-transport-07) (FAB-12).
- The plugin's display name (`FriendlyName`) is now **Open3DBroadcast**,
  matching the plugin, README and USER_GUIDE names. It was "Open3D
  Broadcast Suite" (UX-5, partial).
- `SupportURL` points at this repository's GitHub issues instead of
  open3dstream.com (FAB-13). `DocsURL` points at `USER_GUIDE.md` on the
  `develop` branch; the old link used a `main` branch that does not exist
  (FAB-14).
- README and USER_GUIDE state the requirements: Unreal Engine 5.7, Win64
  only, editor and game targets (DOC-6, partial).

### Control channel (WP-CTL, ADR 0011)

- New one-way control stream from a sender to its receivers, beside mocap
  and audio: **values** (keyed, last writer wins, re-sent as a snapshot every
  `ControlSnapshotIntervalSeconds`) and **events** (fire once, de-duplicated,
  2 s time-to-live, `ControlEventRedundancy` copies). See USER_GUIDE
  "Control Channel".
- Sender: `UO3DSenderComponent::FireControlEvent`, `SetControlValue`,
  `ClearControlValue`, `ClearAllControlValues` and `GetControlValue`;
  properties `bAllowControlOnly`, `ControlSnapshotIntervalSeconds`,
  `ControlEventRedundancy` and `ControlMaxValueRateHz`.
- Receiver: off by default. Turn it on with Project Settings > Plugins >
  Open3DBroadcast Control (`UO3DControlSettings`, saved to
  `DefaultGame.ini`), at runtime with
  `UO3DControlLibrary::SetControlReceiveEnabled`, or per source with
  `ControlAccept`. Allowlist and per-sender byte and key limits. Control
  never sets properties by reflection or runs console commands.
- Gameplay: `UO3DRemoteControlComponent` (filters, `OnControlEvent`,
  `OnControlValueChanged`, `OnControlValueCleared`) and the game-thread
  `FO3DControlBus`. Events and value changes are held to play with the
  matching mocap (`bAlignControlToMocap`, on by default).
- Transports: TCP, UDP, NNG, Loopback, MoQ and, in the add-on, WebRTC
  (CTL-6).
- Core: `src/o3ds_control.fbs`, `src/o3ds/control.{h,cpp}`
  (`ControlPublisher`, `ControlReceiver`, `ControlAligner`), limits in
  `src/o3ds/parse_limits.h` (`ControlLimits`); CTest suites
  `control_codec_tests` and `control_state_tests`, and a `fuzz_control`
  target.

### Schema/Protocol

- **Control envelope kind (ADR 0011).** New `EUnifiedKind::Control = 2`, always paired with the new `EUnifiedCodec::O3DControl = 3`; a reader drops any other codec with kind Control. The payload is a new FlatBuffers root, `O3DS.Control.ControlMessage` (`src/o3ds_control.fbs`, `file_identifier "O3DC"`, generated `src/o3ds_control_generated.h`), with its own `protocol_version` (1). Readers reject a higher version. The schema is append-only; a new value type is skipped and counted by older readers, not rejected. `SubjectList` (`src/o3ds.fbs`) is unchanged, and no mocap frame's reader requirements change. A control envelope is at most 1,100 bytes including its header and its payload is never empty, so it is never fragmented and never mistaken for the TCP keepalive. It rides envelope version 1 (`O3DA`). Compatibility: receivers built before this change ignore control silently on TCP, UDP and NNG, and never subscribe to the MoQ `control/<session>` track; their mocap is unaffected. A sender sends no control bytes unless gameplay calls the control API. WebRTC carries control from CTL-6 on; WebRTC receivers built before CTL-6 log a (now throttled) warning per control message, so update WebRTC receivers before using control there. `O3DS_VERSION_TAG` is unchanged (1.0.4).
- **`O3D_TRANSPORT_API_VERSION` 1 → 2 (add-on authors).** `IOpen3DSender` gains `SupportsControl()` and `SendControl(const uint8* Envelope, int32 Len)`; `IOpen3DReceiver` gains `SupportsControl()` and `SetControlSink(...)`, with the new `IO3DReceiverControlSink`. All are appended with defaults (`false`), so a transport that does not carry control needs no code change, but the virtual function tables changed: rebuild every out-of-tree transport and the Open3DBroadcastWebRTC add-on against this release. A transport built for version 1 is refused at registration. Removing the WP-A1 forwarding shims will take version 3.

- No change to the TCP frame format (14-byte magic, little-endian length, payload; ADR 0009 item 6). The TCP sender now also writes a keepalive frame when idle: its payload is a 20-byte unified-envelope header (`O3DA`, version 1, kind Audio, payload size 0). Receivers built before this change parse it as an audio message, reject the empty payload without logging, and count it as received data, so it also stops their idle reconnects. Current receivers recognise it and ignore it. No other sender produces an audio envelope with an empty payload. Set `tcp.keepalive` to 0 to turn it off, for example for a third-party receiver that does not accept it. Protocol version and `O3DS_VERSION_TAG` are unchanged.

- No wire change. The 16-byte UDP fragment header is now read and written as explicit little-endian, which is byte-for-byte identical to what existing little-endian senders and receivers produce. The versioned `O3DF` header (ADR 0009, TRB-17) follows separately.

- No schema change. Behaviour change for D1 quantization: both ends now
  re-anchor at every full sync, and the UE sender sends a full sync at
  least once per `FullSyncIntervalSeconds`. A receiver built before this
  change that parses with `clearInactive=false` keeps its old anchors and
  misdecodes quantized translations after the first periodic full sync.
  D1 has not been released, and ADR 0009 versions the wire. Until
  `SubjectUpdate.ref_seq` lands (WP-A4a), a receiver that misses a full sync
  decodes quantized translations against its previous anchor until the next
  full sync reaches it.
