// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

//
// The fake LiveKit function table (FLkFfiApi, ADR 0006 F2) the WebRTC tests run against: the
// livekit_ffi 0.4 calls (WebRTCSharedBlocksTests.cpp says what it models) and, through
// MakeVideoApi, the ABI 1.1 video calls of livekit_ffi 0.6.0 (WR-5, WR-6). The video part follows
// livekit-ffi branch claude/wr4-host-encoder at ada6a65 (PR #21): livekit_ffi/src/backend_livekit.rs,
// video_common.rs and include/livekit_ffi.h; each function cites the lines it models. The functions
// are inline, not static, so MakeApi refers to the same functions in every file that includes this.
//

#if WITH_DEV_AUTOMATION_TESTS

#include "../Shared/LiveKitFfiApi.h"

#include "Containers/Set.h"
#include "Containers/StringConv.h"
#include "HAL/CriticalSection.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTLS.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeLock.h"
#include "Templates/UniquePtr.h"

#include <atomic>

namespace WebRTCSharedBlocksTest
{
	/** A fake LkAudioTrackHandle. Owned by FSbtFakeLiveKit, so it outlives lk_audio_track_destroy. */
	struct FSbtFakeTrack
	{
		FString Name;
		int32 SampleRate = 0;
		int32 Channels = 0;
		std::atomic<int32> PublishCalls{ 0 };
		std::atomic<bool> bDestroyed{ false };
	};

	/**
	 * State behind one fake LkClientHandle; owned by FSbtFakeLiveKit, so it outlives
	 * lk_client_destroy. CallbackMutex is held while a callback runs and while one is set or
	 * cleared, so a callback never runs after the call that cleared it has returned (the
	 * livekit_ffi.h contract). Callbacks never call back into the fake, so this cannot deadlock.
	 */
	struct FSbtFakeClient
	{
		FCriticalSection CallbackMutex;
		LkConnectionCallback ConnectionCallback = nullptr;
		void* ConnectionUser = nullptr;
		LkDataCallbackEx DataCallbackEx = nullptr;
		void* DataUserEx = nullptr;
		LkAudioCallbackEx AudioCallbackEx = nullptr;
		void* AudioUserEx = nullptr;
		LkVideoFrameCallback VideoCallback = nullptr;
		void* VideoUser = nullptr;
		std::atomic<bool> bDestroyed{ false };
		/**
		 * The room's connection state as livekit_ffi sees it (-1 before any). FireConnection sets it
		 * before the callback runs; a test may set it alone to model the SDK's state changing before
		 * its event reaches the callback.
		 */
		std::atomic<int32> RoomState{ -1 };

		void FireConnection(LkConnectionState State)
		{
			RoomState.store(static_cast<int32>(State));
			FScopeLock Lock(&CallbackMutex);
			if (ConnectionCallback)
			{
				ConnectionCallback(ConnectionUser, State, 0, nullptr);
			}
		}

		/** Calls the labelled data callback as LiveKit would. False when none is registered. */
		bool DeliverData(const char* LabelUtf8, const uint8* Bytes, size_t Len)
		{
			FScopeLock Lock(&CallbackMutex);
			if (!DataCallbackEx || bDestroyed.load())
			{
				return false;
			}
			DataCallbackEx(DataUserEx, LabelUtf8, LkReliable, Bytes, Len);
			return true;
		}

		/** Calls the video callback as LiveKit would after decoding a frame. False when none is registered. */
		bool DeliverVideo(const char* TrackNameUtf8, const LkVideoFrameI420& Frame)
		{
			FScopeLock Lock(&CallbackMutex);
			if (!VideoCallback || bDestroyed.load())
			{
				return false;
			}
			VideoCallback(VideoUser, "sbt-participant", TrackNameUtf8, &Frame);
			return true;
		}

		bool HasVideoCallback()
		{
			FScopeLock Lock(&CallbackMutex);
			return VideoCallback != nullptr;
		}

		/** Calls the audio callback as LiveKit would after decoding Opus. False when none is registered. */
		bool DeliverAudio(const char* TrackNameUtf8, const int16* Pcm, size_t FramesPerChannel, int32 Channels, int32 SampleRate)
		{
			FScopeLock Lock(&CallbackMutex);
			if (!AudioCallbackEx || bDestroyed.load())
			{
				return false;
			}
			AudioCallbackEx(AudioUserEx, Pcm, FramesPerChannel, Channels, SampleRate, "sbt-participant", TrackNameUtf8);
			return true;
		}
	};

	/** One lk_send_data_ex call, recorded when it returns. */
	struct FSbtSend
	{
		/** The first four bytes of the payload (SbtMakeFrame's index). */
		int32 Index = -1;
		FString Label;
		LkReliability Reliability = LkReliable;
		uint32 ThreadId = 0;
		int32 Code = 0;
	};

	/** Stands for LkEncoderSink and LkDecoderSink: whether the library still takes deliveries. */
	struct FSbtFakeCodecSink
	{
		std::atomic<bool> bReleased{ false };
	};

	/** A fake LkVideoTrackHandle (ABI 1.1). Owned by FSbtFakeLiveKit, so it outlives lk_video_track_destroy. */
	struct FSbtFakeVideoTrack
	{
		FSbtFakeClient* Client = nullptr;
		FString Name;
		uint32 Width = 0;
		uint32 Height = 0;
		LkVideoCodec Codec = LkVideoCodecVP8;
		int32 Simulcast = 0;
		std::atomic<bool> bDestroyed{ false };
		/** lk_disconnect closed the track: captures return 605. */
		std::atomic<bool> bClosed{ false };
		/** The frame waiting in the track's mailbox after lk_video_track_capture_native. Guarded by the fake's Mutex. */
		void* PendingNative = nullptr;
		/** The host encoder libwebrtc made for this track (RunHostEncoder), and its sink. */
		void* HostEncoder = nullptr;
		FSbtFakeCodecSink EncoderSink;
	};

	/** One accepted lk_video_track_capture_bgra or _native call. */
	struct FSbtVideoCapture
	{
		FString Track;
		uint32 Width = 0;
		uint32 Height = 0;
		uint32 Stride = 0;
		bool bNative = false;
		/** The first byte of the BGRA data (a frame index in these tests); 0 for a native frame. */
		uint8 FirstByte = 0;
		uint32 ThreadId = 0;
	};

	/** One lk_encoder_deliver call. */
	struct FSbtEncoded
	{
		uint32 RtpTimestamp = 0;
		int64 CaptureTimeUs = 0;
		int32 Keyframe = 0;
		TArray<uint8> Bytes;
	};

	/** One lk_decoder_deliver call. */
	struct FSbtDecoded
	{
		uint32 RtpTimestamp = 0;
		uint32 Width = 0;
		uint32 Height = 0;
		uint8 FirstY = 0;
		uint32 ThreadId = 0;
	};

	/** A host decoder libwebrtc made through the registered callbacks (CreateHostDecoder). */
	struct FSbtHostDecoderInstance
	{
		LkVideoDecoderCallbacks Callbacks{};
		void* Decoder = nullptr;
		FSbtFakeCodecSink Sink;
	};

	/**
	 * Fake LiveKit for these tests. lk_client_create has no user-data argument, so the fake
	 * functions find the test's fake through a pointer that exists only while one test runs.
	 * Clients and tracks are created under Mutex because audio tracks are created on send threads.
	 */
	class FSbtFakeLiveKit
	{
	public:
		FSbtFakeLiveKit()
		{
			check(Active == nullptr);
			Active = this;
		}

		~FSbtFakeLiveKit()
		{
			Active = nullptr;
		}

		FSbtFakeLiveKit(const FSbtFakeLiveKit&) = delete;
		FSbtFakeLiveKit& operator=(const FSbtFakeLiveKit&) = delete;

		FCriticalSection Mutex;
		TArray<TUniquePtr<FSbtFakeClient>> Clients;
		TArray<TUniquePtr<FSbtFakeTrack>> Tracks;

		/** lk_send_data_ex result; non-zero is LiveKit refusing the message (its buffer is full). */
		std::atomic<int32> SendDataResult{ 0 };
		std::atomic<int32> SendCalls{ 0 };
		std::atomic<int32> AudioPublishCalls{ 0 };
		/**
		 * While true, lk_audio_track_create blocks, as it does while the server answers the publish
		 * request (backend_livekit.rs, publish_audio_track: up to 10 s).
		 */
		std::atomic<bool> bBlockAudioTrackCreates{ false };
		std::atomic<int32> AudioTrackCreateCalls{ 0 };
		/** lk_audio_track_create result; non-zero is the server refusing the track. */
		std::atomic<int32> AudioTrackCreateResult{ 0 };
		/** A send on a destroyed client, or a publish on a destroyed track or client (must stay 0). */
		std::atomic<int32> CallsAfterDestroy{ 0 };
		/** While true, lk_send_data_ex on a connected room blocks, as a slow real send does. */
		std::atomic<bool> bBlockSends{ false };
		/** Sends blocked on bBlockSends right now. */
		std::atomic<int32> SendsBlocked{ 0 };
		/** Every lk_send_data_ex call, guarded by Mutex. */
		TArray<FSbtSend> Sends;

		TArray<FSbtSend> GetSends()
		{
			FScopeLock Lock(&Mutex);
			return Sends;
		}

		/** The indices of the frames LiveKit took (code 0) for Label, in send order. */
		TArray<int32> SentIndices(const FString& Label)
		{
			TArray<int32> Indices;
			for (const FSbtSend& Send : GetSends())
			{
				if (Send.Code == 0 && Send.Label == Label)
				{
					Indices.Add(Send.Index);
				}
			}
			return Indices;
		}

		FSbtFakeClient* LastClient()
		{
			FScopeLock Lock(&Mutex);
			return Clients.Num() > 0 ? Clients.Last().Get() : nullptr;
		}

		int32 NumTracks()
		{
			FScopeLock Lock(&Mutex);
			return Tracks.Num();
		}

		// ---- Video (livekit_ffi ABI 1.1, WR-5 and WR-6) ----

		/** What lk_get_abi_version reports. */
		std::atomic<uint32> AbiVersion{ (1u << 16) | 1u };
		/** A connect has been made: host codec registration now fails with 607. */
		std::atomic<bool> bConnectedOnce{ false };
		/** LkVideoCodec values lk_video_track_create refuses with 602, as a build without the codec does. Guarded by Mutex. */
		TSet<int32> UnavailableCodecs;
		/** While true, a capture on a live track blocks, as a slow BGRA conversion would. */
		std::atomic<bool> bBlockCaptures{ false };
		std::atomic<int32> CapturesBlocked{ 0 };
		std::atomic<int32> NativeReleased{ 0 };
		/** Guarded by Mutex. */
		TArray<TUniquePtr<FSbtFakeVideoTrack>> VideoTracks;
		TArray<FSbtVideoCapture> VideoCaptures;
		TMap<int32, LkVideoEncoderCallbacks> Encoders;
		TMap<int32, LkEncoderInfo> EncoderInfos;
		TMap<int32, LkVideoDecoderCallbacks> Decoders;
		TArray<FSbtEncoded> Encoded;
		TArray<FSbtDecoded> Decoded;

		TArray<FSbtVideoCapture> GetVideoCaptures()
		{
			FScopeLock Lock(&Mutex);
			return VideoCaptures;
		}

		TArray<FSbtEncoded> GetEncoded()
		{
			FScopeLock Lock(&Mutex);
			return Encoded;
		}

		TArray<FSbtDecoded> GetDecoded()
		{
			FScopeLock Lock(&Mutex);
			return Decoded;
		}

		int32 NumVideoTracks()
		{
			FScopeLock Lock(&Mutex);
			return VideoTracks.Num();
		}

		FSbtFakeVideoTrack* LastVideoTrack()
		{
			FScopeLock Lock(&Mutex);
			return VideoTracks.Num() > 0 ? VideoTracks.Last().Get() : nullptr;
		}

		bool HasEncoder(LkVideoCodec Codec)
		{
			FScopeLock Lock(&Mutex);
			return Encoders.Contains(static_cast<int32>(Codec));
		}

		bool HasDecoder(LkVideoCodec Codec)
		{
			FScopeLock Lock(&Mutex);
			return Decoders.Contains(static_cast<int32>(Codec));
		}

		/** Releases a native frame through the registered callbacks, as dropping a NativeBuffer does. Outside Mutex. */
		void ReleaseNative(LkVideoCodec Codec, void* Frame)
		{
			if (!Frame)
			{
				return;
			}
			LkVideoEncoderCallbacks Callbacks{};
			{
				FScopeLock Lock(&Mutex);
				if (const LkVideoEncoderCallbacks* Found = Encoders.Find(static_cast<int32>(Codec)))
				{
					Callbacks = *Found;
				}
			}
			if (Callbacks.release_native)
			{
				Callbacks.release_native(Callbacks.user, Frame);
				NativeReleased.fetch_add(1);
			}
		}

		/**
		 * Plays libwebrtc's encoder queue for one host-encoded track: create the encoder on first use,
		 * then encode the frame waiting in the track's mailbox and release it, as the capture worker
		 * and libwebrtc do (backend_livekit.rs, spawn_capture_worker; livekit_ffi.h, "Host codecs").
		 * Returns encode's result, -100 without a waiting frame, -101 when create failed.
		 */
		int32 RunHostEncoder(FSbtFakeVideoTrack& Track, uint32 RtpTimestamp, int64 CaptureTimeUs, bool bKeyframeRequested)
		{
			LkVideoEncoderCallbacks Callbacks{};
			void* Frame = nullptr;
			{
				FScopeLock Lock(&Mutex);
				const LkVideoEncoderCallbacks* Found = Encoders.Find(static_cast<int32>(Track.Codec));
				if (!Found || !Track.PendingNative)
				{
					return -100;
				}
				Callbacks = *Found;
				Frame = Track.PendingNative;
				Track.PendingNative = nullptr;
			}
			if (!Track.HostEncoder)
			{
				LkEncoderSettings Settings{};
				Settings.struct_size = sizeof(LkEncoderSettings);
				Settings.codec = Track.Codec;
				Settings.width = Track.Width;
				Settings.height = Track.Height;
				Settings.max_framerate = 30.0;
				Settings.start_bitrate_bps = 2000000;
				Settings.min_bitrate_bps = 100000;
				Settings.max_bitrate_bps = 4000000;
				if (Callbacks.create(Callbacks.user, &Settings, reinterpret_cast<LkEncoderSink*>(&Track.EncoderSink), &Track.HostEncoder) != 0)
				{
					Track.HostEncoder = nullptr;
					ReleaseNative(Track.Codec, Frame);
					return -101;
				}
			}
			const int32 Result = Callbacks.encode(Track.HostEncoder, Frame, nullptr, RtpTimestamp, CaptureTimeUs, bKeyframeRequested ? 1 : 0);
			ReleaseNative(Track.Codec, Frame);
			return Result;
		}

		void SetHostEncoderRates(FSbtFakeVideoTrack& Track, uint64 BitrateBps, double FrameRate)
		{
			LkVideoEncoderCallbacks Callbacks{};
			{
				FScopeLock Lock(&Mutex);
				Callbacks = Encoders.FindRef(static_cast<int32>(Track.Codec));
			}
			if (Track.HostEncoder && Callbacks.set_rates)
			{
				Callbacks.set_rates(Track.HostEncoder, BitrateBps, FrameRate);
			}
		}

		/** livekit_ffi.h: deliveries stop (608) before destroy is called. */
		void DestroyHostEncoder(FSbtFakeVideoTrack& Track)
		{
			LkVideoEncoderCallbacks Callbacks{};
			{
				FScopeLock Lock(&Mutex);
				Callbacks = Encoders.FindRef(static_cast<int32>(Track.Codec));
			}
			Track.EncoderSink.bReleased.store(true);
			if (Track.HostEncoder && Callbacks.destroy)
			{
				Callbacks.destroy(Track.HostEncoder);
			}
			Track.HostEncoder = nullptr;
		}

		/** Plays libwebrtc's decoder factory: create a host decoder for Codec. Null when none is registered or create fails. */
		TUniquePtr<FSbtHostDecoderInstance> CreateHostDecoder(LkVideoCodec Codec)
		{
			TUniquePtr<FSbtHostDecoderInstance> Instance = MakeUnique<FSbtHostDecoderInstance>();
			{
				FScopeLock Lock(&Mutex);
				const LkVideoDecoderCallbacks* Found = Decoders.Find(static_cast<int32>(Codec));
				if (!Found)
				{
					return nullptr;
				}
				Instance->Callbacks = *Found;
			}
			if (Instance->Callbacks.create(Instance->Callbacks.user, Codec, reinterpret_cast<LkDecoderSink*>(&Instance->Sink), &Instance->Decoder) != 0)
			{
				return nullptr;
			}
			return Instance;
		}

		int32 DecodeOnHost(FSbtHostDecoderInstance& Instance, const TArray<uint8>& AccessUnit, uint32 RtpTimestamp, bool bKeyframe)
		{
			return Instance.Callbacks.decode(Instance.Decoder, AccessUnit.GetData(), static_cast<size_t>(AccessUnit.Num()), RtpTimestamp, bKeyframe ? 1 : 0);
		}

		/** livekit_ffi.h: deliveries stop (608) before destroy is called. */
		void DestroyHostDecoder(FSbtHostDecoderInstance& Instance)
		{
			Instance.Sink.bReleased.store(true);
			Instance.Callbacks.destroy(Instance.Decoder);
			Instance.Decoder = nullptr;
		}

		/** The table without video, as livekit_ffi 0.4 offers it. */
		static FLkFfiApi MakeApi();
		/** MakeApi plus the ABI 1.1 video entries. */
		static FLkFfiApi MakeVideoApi();

		static inline FSbtFakeLiveKit* Active = nullptr;
	};

	inline LkResult SbtMakeResult(int32 Code)
	{
		LkResult Result;
		Result.code = Code;
		Result.message = nullptr;
		return Result;
	}

	inline FSbtFakeClient* SbtAsClient(LkClientHandle* Handle)
	{
		return reinterpret_cast<FSbtFakeClient*>(Handle);
	}

	inline void SbtFake_free_str(char*) {}

	inline LkClientHandle* SbtFake_client_create()
	{
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		if (!Fake)
		{
			return nullptr;
		}
		TUniquePtr<FSbtFakeClient> Client = MakeUnique<FSbtFakeClient>();
		FSbtFakeClient* Raw = Client.Get();
		FScopeLock Lock(&Fake->Mutex);
		Fake->Clients.Add(MoveTemp(Client));
		return reinterpret_cast<LkClientHandle*>(Raw);
	}

	inline void SbtFake_client_destroy(LkClientHandle* Handle)
	{
		if (FSbtFakeClient* Client = SbtAsClient(Handle))
		{
			// Waits for a running callback, like the real library.
			FScopeLock Lock(&Client->CallbackMutex);
			Client->bDestroyed.store(true);
			Client->ConnectionCallback = nullptr;
			Client->DataCallbackEx = nullptr;
			Client->AudioCallbackEx = nullptr;
			Client->VideoCallback = nullptr;
		}
	}

	inline LkResult SbtFake_set_data_callback_ex(LkClientHandle* Handle, LkDataCallbackEx Cb, void* User)
	{
		FSbtFakeClient* Client = SbtAsClient(Handle);
		FScopeLock Lock(&Client->CallbackMutex);
		Client->DataCallbackEx = Cb;
		Client->DataUserEx = User;
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_set_audio_callback_ex(LkClientHandle* Handle, LkAudioCallbackEx Cb, void* User)
	{
		FSbtFakeClient* Client = SbtAsClient(Handle);
		FScopeLock Lock(&Client->CallbackMutex);
		Client->AudioCallbackEx = Cb;
		Client->AudioUserEx = User;
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_set_connection_callback(LkClientHandle* Handle, LkConnectionCallback Cb, void* User)
	{
		FSbtFakeClient* Client = SbtAsClient(Handle);
		FScopeLock Lock(&Client->CallbackMutex);
		Client->ConnectionCallback = Cb;
		Client->ConnectionUser = User;
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_connect_with_role_async(LkClientHandle*, const char*, const char*, LkRole)
	{
		// backend_livekit.rs (ABI 1.1, ada6a65) :1063, :1128: every connect freezes the host codecs.
		if (FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active)
		{
			Fake->bConnectedOnce.store(true);
		}
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_disconnect(LkClientHandle* Handle)
	{
		// backend_livekit.rs (ada6a65) :1225: lk_disconnect drops the client's video pipelines, which
		// closes their mailboxes (captures return 605) and drops a waiting native frame
		// (video_common.rs :389-397).
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		if (!Fake)
		{
			return SbtMakeResult(0);
		}
		TArray<TPair<LkVideoCodec, void*>> Released;
		{
			FScopeLock Lock(&Fake->Mutex);
			for (const TUniquePtr<FSbtFakeVideoTrack>& Track : Fake->VideoTracks)
			{
				if (Track->Client == SbtAsClient(Handle) && !Track->bClosed.exchange(true))
				{
					Released.Add(TPair<LkVideoCodec, void*>(Track->Codec, Track->PendingNative));
					Track->PendingNative = nullptr;
				}
			}
		}
		for (const TPair<LkVideoCodec, void*>& Entry : Released)
		{
			Fake->ReleaseNative(Entry.Key, Entry.Value);
		}
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_refresh_token(LkClientHandle*, const char*)
	{
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_set_audio_publish_options(LkClientHandle*, int32_t, int32_t, int32_t)
	{
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_set_audio_output_format(LkClientHandle*, int32_t, int32_t)
	{
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_audio_track_create(LkClientHandle* Handle, const LkAudioTrackConfig* Config, LkAudioTrackHandle** OutTrack)
	{
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		if (!Fake || !OutTrack || !Config)
		{
			return SbtMakeResult(1);
		}
		if (SbtAsClient(Handle)->bDestroyed.load())
		{
			Fake->CallsAfterDestroy.fetch_add(1);
		}
		Fake->AudioTrackCreateCalls.fetch_add(1);
		while (Fake->bBlockAudioTrackCreates.load())
		{
			FPlatformProcess::YieldThread();
		}
		if (const int32 Code = Fake->AudioTrackCreateResult.load())
		{
			return SbtMakeResult(Code);
		}
		TUniquePtr<FSbtFakeTrack> Track = MakeUnique<FSbtFakeTrack>();
		Track->Name = UTF8_TO_TCHAR(Config->track_name ? Config->track_name : "");
		Track->SampleRate = Config->sample_rate;
		Track->Channels = Config->channels;
		*OutTrack = reinterpret_cast<LkAudioTrackHandle*>(Track.Get());
		FScopeLock Lock(&Fake->Mutex);
		Fake->Tracks.Add(MoveTemp(Track));
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_audio_track_destroy(LkAudioTrackHandle* Handle)
	{
		if (Handle)
		{
			reinterpret_cast<FSbtFakeTrack*>(Handle)->bDestroyed.store(true);
		}
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_audio_track_publish_pcm_i16(LkAudioTrackHandle* Handle, const int16_t*, size_t)
	{
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		if (!Fake || !Handle)
		{
			return SbtMakeResult(1);
		}
		FSbtFakeTrack* Track = reinterpret_cast<FSbtFakeTrack*>(Handle);
		if (Track->bDestroyed.load())
		{
			Fake->CallsAfterDestroy.fetch_add(1);
		}
		Track->PublishCalls.fetch_add(1);
		Fake->AudioPublishCalls.fetch_add(1);
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_send_data_ex(LkClientHandle* Handle, const uint8_t* Bytes, size_t Len, LkReliability Reliability, int32_t, const char* Label)
	{
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		FSbtFakeClient* Client = SbtAsClient(Handle);
		if (!Fake || !Client)
		{
			return SbtMakeResult(1);
		}
		Fake->SendCalls.fetch_add(1);
		if (Client->bDestroyed.load())
		{
			Fake->CallsAfterDestroy.fetch_add(1);
		}

		int32 Code = 0;
		if (Client->RoomState.load() != static_cast<int32>(LkConnConnected))
		{
			// livekit_ffi v0.4.0 (backend_livekit.rs:1483-1493): refused at once, before anything
			// can block, while the room is not connected.
			Code = 204;
		}
		else
		{
			// :1568-1576: otherwise the call blocks until the data is handed to the transport, for
			// at most the send timeout. The bound here only keeps a failing test from hanging.
			Fake->SendsBlocked.fetch_add(1);
			const double Deadline = FPlatformTime::Seconds() + 10.0;
			while (Fake->bBlockSends.load() && FPlatformTime::Seconds() < Deadline)
			{
				FPlatformProcess::Sleep(0.001f);
			}
			Fake->SendsBlocked.fetch_sub(1);
			Code = Fake->SendDataResult.load();
		}

		FSbtSend Send;
		Send.Index = (Bytes && Len >= 4) ? *reinterpret_cast<const int32*>(Bytes) : -1;
		Send.Label = UTF8_TO_TCHAR(Label ? Label : "");
		Send.Reliability = Reliability;
		Send.ThreadId = FPlatformTLS::GetCurrentThreadId();
		Send.Code = Code;
		{
			FScopeLock Lock(&Fake->Mutex);
			Fake->Sends.Add(MoveTemp(Send));
		}
		return SbtMakeResult(Code);
	}

	inline LkResult SbtFake_set_participant_callback(LkClientHandle*, LkParticipantCallback, void*)
	{
		return SbtMakeResult(0); // no participants in these tests
	}

	inline LkResult SbtFake_set_lossy_unreliable(LkClientHandle*, int32_t)
	{
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_set_default_data_labels(LkClientHandle*, const char*, const char*)
	{
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_set_log_level(LkClientHandle*, LkLogLevel)
	{
		return SbtMakeResult(0);
	}

	// ---- Video (ABI 1.1). Modelled on livekit-ffi branch claude/wr4-host-encoder at ada6a65 (PR #21):
	// livekit_ffi/src/backend_livekit.rs and video_common.rs, and livekit_ffi.h. ----

	inline FSbtFakeVideoTrack* SbtAsVideoTrack(LkVideoTrackHandle* Handle)
	{
		return reinterpret_cast<FSbtFakeVideoTrack*>(Handle);
	}

	inline uint32_t SbtFake_get_abi_version()
	{
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		return Fake ? Fake->AbiVersion.load() : 0;
	}

	/** Blocks while bBlockCaptures is set; bounded so a failing test cannot hang. */
	inline void SbtBlockCaptureIfRequested(FSbtFakeLiveKit& Fake)
	{
		if (!Fake.bBlockCaptures.load())
		{
			return;
		}
		Fake.CapturesBlocked.fetch_add(1);
		const double Deadline = FPlatformTime::Seconds() + 10.0;
		while (Fake.bBlockCaptures.load() && FPlatformTime::Seconds() < Deadline)
		{
			FPlatformProcess::Sleep(0.001f);
		}
		Fake.CapturesBlocked.fetch_sub(1);
	}

	inline LkResult SbtFake_video_track_create(LkClientHandle* Handle, const LkVideoTrackConfig* Config, LkVideoTrackHandle** OutTrack)
	{
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		FSbtFakeClient* Client = SbtAsClient(Handle);
		if (!Fake || !Client)
		{
			return SbtMakeResult(1);
		}
		if (Client->bDestroyed.load())
		{
			Fake->CallsAfterDestroy.fetch_add(1);
		}
		// video_common.rs :170-220 (validate_video_config): 601 for a bad config, 602 for H.264 without
		// a host encoder or an unknown codec, 601 for simulcast with a host encoder.
		if (!OutTrack || !Config || Config->struct_size < sizeof(LkVideoTrackConfig) || Config->width == 0 || Config->height == 0
			|| Config->width > 16384 || Config->height > 16384)
		{
			return SbtMakeResult(601);
		}
		{
			FScopeLock Lock(&Fake->Mutex);
			const bool bHostEncoder = Fake->Encoders.Contains(static_cast<int32>(Config->codec));
			if (Fake->UnavailableCodecs.Contains(static_cast<int32>(Config->codec))
				|| (Config->codec == LkVideoCodecH264 && !bHostEncoder)
				|| Config->codec < LkVideoCodecVP8 || Config->codec > LkVideoCodecH264)
			{
				return SbtMakeResult(602);
			}
			if (Config->simulcast != 0 && bHostEncoder)
			{
				return SbtMakeResult(601);
			}
		}
		// backend_livekit.rs :2010-2019: 603 unless the room is connected.
		if (Client->RoomState.load() != static_cast<int32>(LkConnConnected))
		{
			return SbtMakeResult(603);
		}
		TUniquePtr<FSbtFakeVideoTrack> Track = MakeUnique<FSbtFakeVideoTrack>();
		Track->Client = Client;
		Track->Name = UTF8_TO_TCHAR(Config->track_name ? Config->track_name : "ue-video-track");
		Track->Width = Config->width;
		Track->Height = Config->height;
		Track->Codec = Config->codec;
		Track->Simulcast = Config->simulcast;
		*OutTrack = reinterpret_cast<LkVideoTrackHandle*>(Track.Get());
		FScopeLock Lock(&Fake->Mutex);
		Fake->VideoTracks.Add(MoveTemp(Track));
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_video_track_destroy(LkVideoTrackHandle* Handle)
	{
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		FSbtFakeVideoTrack* Track = SbtAsVideoTrack(Handle);
		if (!Fake || !Track)
		{
			return SbtMakeResult(0);
		}
		if (Track->bDestroyed.exchange(true))
		{
			Fake->CallsAfterDestroy.fetch_add(1);
		}
		// Dropping the pipeline drops a frame still in the mailbox (backend_livekit.rs :2095-2118).
		void* Pending = nullptr;
		{
			FScopeLock Lock(&Fake->Mutex);
			Pending = Track->PendingNative;
			Track->PendingNative = nullptr;
		}
		Fake->ReleaseNative(Track->Codec, Pending);
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_video_track_capture_bgra(LkVideoTrackHandle* Handle, const uint8_t* Data, uint32_t Stride, uint32_t Width, uint32_t Height, int64_t)
	{
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		FSbtFakeVideoTrack* Track = SbtAsVideoTrack(Handle);
		if (!Fake || !Track)
		{
			return SbtMakeResult(1);
		}
		if (Track->bDestroyed.load())
		{
			Fake->CallsAfterDestroy.fetch_add(1);
		}
		// backend_livekit.rs :2148-2172: the frame is checked against the track's size, then 605 once closed.
		if (!Data || Width != Track->Width || Height != Track->Height || Stride < Width * 4)
		{
			return SbtMakeResult(601);
		}
		if (Track->bClosed.load())
		{
			return SbtMakeResult(605);
		}
		SbtBlockCaptureIfRequested(*Fake);
		FSbtVideoCapture Capture;
		Capture.Track = Track->Name;
		Capture.Width = Width;
		Capture.Height = Height;
		Capture.Stride = Stride;
		Capture.FirstByte = Data[0];
		Capture.ThreadId = FPlatformTLS::GetCurrentThreadId();
		FScopeLock Lock(&Fake->Mutex);
		Fake->VideoCaptures.Add(MoveTemp(Capture));
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_video_track_capture_native(LkVideoTrackHandle* Handle, void* NativeFrame, uint32_t Width, uint32_t Height, int64_t)
	{
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		FSbtFakeVideoTrack* Track = SbtAsVideoTrack(Handle);
		if (!Fake || !Track)
		{
			return SbtMakeResult(1);
		}
		if (Track->bDestroyed.load())
		{
			Fake->CallsAfterDestroy.fetch_add(1);
		}
		// backend_livekit.rs :2194-2222: 601, 605, then 602 without a host encoder with the native
		// callbacks for the track's codec. On an error the frame stays the caller's.
		if (!NativeFrame || Width != Track->Width || Height != Track->Height)
		{
			return SbtMakeResult(601);
		}
		if (Track->bClosed.load())
		{
			return SbtMakeResult(605);
		}
		{
			FScopeLock Lock(&Fake->Mutex);
			const LkEncoderInfo* Info = Fake->EncoderInfos.Find(static_cast<int32>(Track->Codec));
			if (!Info || !Info->supports_native_handle)
			{
				return SbtMakeResult(602);
			}
		}
		SbtBlockCaptureIfRequested(*Fake);
		// video_common.rs :358-372: the mailbox keeps one frame; a frame still waiting is replaced
		// and released.
		void* Replaced = nullptr;
		{
			FScopeLock Lock(&Fake->Mutex);
			Replaced = Track->PendingNative;
			Track->PendingNative = NativeFrame;
			FSbtVideoCapture Capture;
			Capture.Track = Track->Name;
			Capture.Width = Width;
			Capture.Height = Height;
			Capture.bNative = true;
			Capture.ThreadId = FPlatformTLS::GetCurrentThreadId();
			Fake->VideoCaptures.Add(MoveTemp(Capture));
		}
		Fake->ReleaseNative(Track->Codec, Replaced);
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_set_video_callback(LkClientHandle* Handle, LkVideoFrameCallback Cb, void* User)
	{
		FSbtFakeClient* Client = SbtAsClient(Handle);
		FScopeLock Lock(&Client->CallbackMutex);
		Client->VideoCallback = Cb;
		Client->VideoUser = User;
		return SbtMakeResult(0);
	}

	inline LkResult SbtFake_register_video_encoder(LkVideoCodec Codec, const LkVideoEncoderCallbacks* Callbacks, const LkEncoderInfo* Info)
	{
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		if (!Fake)
		{
			return SbtMakeResult(1);
		}
		// video_common.rs (validate_encoder_registration, register_host_encoder :638-651): 601 for
		// missing callbacks or native support without the native callbacks, 602 for VP9 or an unknown
		// codec, 607 once a connect froze the registry.
		if (!Callbacks || !Info || Callbacks->struct_size < sizeof(LkVideoEncoderCallbacks) || Info->struct_size < sizeof(LkEncoderInfo)
			|| !Callbacks->create || !Callbacks->encode || !Callbacks->set_rates || !Callbacks->destroy
			|| (Info->supports_native_handle && (!Callbacks->native_to_i420 || !Callbacks->release_native)))
		{
			return SbtMakeResult(601);
		}
		if (Codec != LkVideoCodecVP8 && Codec != LkVideoCodecAV1 && Codec != LkVideoCodecH264)
		{
			return SbtMakeResult(602);
		}
		if (Fake->bConnectedOnce.load())
		{
			return SbtMakeResult(607);
		}
		FScopeLock Lock(&Fake->Mutex);
		Fake->Encoders.Add(static_cast<int32>(Codec), *Callbacks);
		Fake->EncoderInfos.Add(static_cast<int32>(Codec), *Info);
		return SbtMakeResult(0);
	}

	inline int32_t SbtFake_encoder_deliver(LkEncoderSink* Sink, const uint8_t* Data, size_t Len, const LkEncodedInfo* Info)
	{
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		// backend_livekit.rs :2286-2304: 601 for bad arguments, 608 once the encoder was released.
		if (!Fake || !Sink || !Data || Len == 0 || !Info || Info->struct_size < sizeof(LkEncodedInfo))
		{
			return 601;
		}
		if (reinterpret_cast<FSbtFakeCodecSink*>(Sink)->bReleased.load())
		{
			Fake->CallsAfterDestroy.fetch_add(1);
			return 608;
		}
		FSbtEncoded Encoded;
		Encoded.RtpTimestamp = Info->rtp_timestamp;
		Encoded.CaptureTimeUs = Info->capture_time_us;
		Encoded.Keyframe = Info->keyframe;
		Encoded.Bytes.Append(Data, static_cast<int32>(Len));
		FScopeLock Lock(&Fake->Mutex);
		Fake->Encoded.Add(MoveTemp(Encoded));
		return 0;
	}

	inline LkResult SbtFake_register_video_decoder(LkVideoCodec Codec, const LkVideoDecoderCallbacks* Callbacks)
	{
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		if (!Fake)
		{
			return SbtMakeResult(1);
		}
		// video_common.rs (register_host_decoder :653-666): as the encoder registration.
		if (!Callbacks || Callbacks->struct_size < sizeof(LkVideoDecoderCallbacks) || !Callbacks->create || !Callbacks->decode || !Callbacks->destroy)
		{
			return SbtMakeResult(601);
		}
		if (Codec != LkVideoCodecVP8 && Codec != LkVideoCodecAV1 && Codec != LkVideoCodecH264)
		{
			return SbtMakeResult(602);
		}
		if (Fake->bConnectedOnce.load())
		{
			return SbtMakeResult(607);
		}
		FScopeLock Lock(&Fake->Mutex);
		Fake->Decoders.Add(static_cast<int32>(Codec), *Callbacks);
		return SbtMakeResult(0);
	}

	inline int32_t SbtFake_decoder_deliver(LkDecoderSink* Sink, const LkI420Planes* Frame, uint32_t RtpTimestamp)
	{
		FSbtFakeLiveKit* Fake = FSbtFakeLiveKit::Active;
		// backend_livekit.rs :2307-2318: 601 for bad planes, 608 once the decoder was released.
		if (!Fake || !Sink || !Frame || Frame->struct_size < sizeof(LkI420Planes) || !Frame->y || !Frame->u || !Frame->v
			|| Frame->width == 0 || Frame->height == 0 || Frame->stride_y < Frame->width)
		{
			return 601;
		}
		if (reinterpret_cast<FSbtFakeCodecSink*>(Sink)->bReleased.load())
		{
			Fake->CallsAfterDestroy.fetch_add(1);
			return 608;
		}
		FSbtDecoded Decoded;
		Decoded.RtpTimestamp = RtpTimestamp;
		Decoded.Width = Frame->width;
		Decoded.Height = Frame->height;
		Decoded.FirstY = Frame->y[0];
		Decoded.ThreadId = FPlatformTLS::GetCurrentThreadId();
		FScopeLock Lock(&Fake->Mutex);
		Fake->Decoded.Add(MoveTemp(Decoded));
		return 0;
	}

	inline FLkFfiApi FSbtFakeLiveKit::MakeApi()
	{
		FLkFfiApi Api;
		Api.lk_free_str = &SbtFake_free_str;
		Api.lk_client_create = &SbtFake_client_create;
		Api.lk_client_destroy = &SbtFake_client_destroy;
		Api.lk_client_set_data_callback_ex = &SbtFake_set_data_callback_ex;
		Api.lk_client_set_audio_callback_ex = &SbtFake_set_audio_callback_ex;
		Api.lk_set_connection_callback = &SbtFake_set_connection_callback;
		Api.lk_set_participant_callback = &SbtFake_set_participant_callback;
		Api.lk_connect_with_role_async = &SbtFake_connect_with_role_async;
		Api.lk_disconnect = &SbtFake_disconnect;
		Api.lk_refresh_token = &SbtFake_refresh_token;
		Api.lk_set_audio_publish_options = &SbtFake_set_audio_publish_options;
		Api.lk_set_audio_output_format = &SbtFake_set_audio_output_format;
		Api.lk_audio_track_create = &SbtFake_audio_track_create;
		Api.lk_audio_track_destroy = &SbtFake_audio_track_destroy;
		Api.lk_audio_track_publish_pcm_i16 = &SbtFake_audio_track_publish_pcm_i16;
		Api.lk_send_data_ex = &SbtFake_send_data_ex;
		Api.lk_set_default_data_labels = &SbtFake_set_default_data_labels;
		Api.lk_set_lossy_unreliable = &SbtFake_set_lossy_unreliable;
		Api.lk_set_log_level = &SbtFake_set_log_level;
		return Api;
	}

	inline FLkFfiApi FSbtFakeLiveKit::MakeVideoApi()
	{
		FLkFfiApi Api = MakeApi();
		Api.lk_get_abi_version = &SbtFake_get_abi_version;
		Api.lk_video_track_create = &SbtFake_video_track_create;
		Api.lk_video_track_capture_bgra = &SbtFake_video_track_capture_bgra;
		Api.lk_video_track_capture_native = &SbtFake_video_track_capture_native;
		Api.lk_video_track_destroy = &SbtFake_video_track_destroy;
		Api.lk_client_set_video_callback = &SbtFake_set_video_callback;
		Api.lk_register_video_encoder = &SbtFake_register_video_encoder;
		Api.lk_encoder_deliver = &SbtFake_encoder_deliver;
		Api.lk_register_video_decoder = &SbtFake_register_video_decoder;
		Api.lk_decoder_deliver = &SbtFake_decoder_deliver;
		return Api;
	}
}

#endif // WITH_DEV_AUTOMATION_TESTS
