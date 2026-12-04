// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Containers/Ticker.h"
#include "O3DVideoCapturePacing.h"
#include "Transport/O3DVideoTypes.h"
#include "O3DSenderVideoCaptureComponent.generated.h"

class FO3DVideoEncodingSink;
struct FO3DVideoEncodingSettings;
class IO3DSenderVideoSink;
class UO3DSenderComponent;
class UTexture;
class FO3DVideoCaptureRenderState;

/** The codec a capture encodes with when the transport carries encoded video (MoQ). */
UENUM(BlueprintType)
enum class EO3DVideoCaptureCodec : uint8
{
	/** NVIDIA GPUs (NVENC), AMD GPUs (AMF), and GPUs with a hardware Media Foundation H.264 encoder (Intel Quick Sync and others). */
	H264 UMETA(DisplayName = "H.264"),
	/** NVIDIA GPUs whose NVENC reports AV1. */
	AV1 UMETA(DisplayName = "AV1"),
	/** Software (libvpx), any machine: the default, and the fallback when no encoder takes the chosen codec. */
	VP8 UMETA(DisplayName = "VP8"),
	/** Software (libvpx), any machine: better pictures than VP8 at the same bitrate, for more CPU. */
	VP9 UMETA(DisplayName = "VP9"),
};

/**
 * The encoder implementation a capture uses (ADR 0016 item 7). Each backend Open3DVideo gains adds
 * its enumerator here.
 */
UENUM(BlueprintType)
enum class EO3DVideoCaptureEncoderBackend : uint8
{
	/** The first backend on this machine that encodes the codec. */
	Auto,
	/** NVIDIA's hardware encoder: H.264, and AV1 where the GPU has it. */
	NVENC UMETA(DisplayName = "NVIDIA NVENC"),
	/** Software VP8 and VP9 through the engine's LibVpxCodecs, on any machine. */
	LibVpx UMETA(DisplayName = "libvpx (software)"),
	/** AMD's hardware encoder (AMF): H.264 only. */
	AMF UMETA(DisplayName = "AMD AMF"),
	/** A hardware H.264 encoder of Windows Media Foundation: Intel Quick Sync, and other GPUs whose driver has one. */
	MediaFoundation UMETA(DisplayName = "Media Foundation (hardware)"),
};

/** How the encoder spends bits. */
UENUM(BlueprintType)
enum class EO3DVideoCaptureRateControl : uint8
{
	/** Constant bitrate: the steady rate a live stream needs (ADR 0016 item 7). */
	CBR,
	/** Variable bitrate, peaking at twice the target. */
	VBR,
};

/** Counters of a video capture since BeginPlay. */
USTRUCT(BlueprintType)
struct OPEN3DVIDEO_API FO3DVideoCaptureStats
{
	GENERATED_BODY()

	/** Frames copied from the source and handed to the video sink. */
	UPROPERTY(BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	int64 FramesCaptured = 0;

	/** Frames not sent: the frames in flight were at their limit, the sink refused them, or the encoder dropped them. */
	UPROPERTY(BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	int64 FramesDropped = 0;

	/**
	 * The codec the encoder uses when the transport carries encoded video (MoQ): the component's
	 * Codec, or VP8 when this machine has no encoder for it. The component's Codec until a stream binds.
	 */
	UPROPERTY(BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	EO3DVideoCaptureCodec Codec = EO3DVideoCaptureCodec::VP8;

	/** The backend encoding the stream; Auto while no encoder runs, or when the transport encodes video itself (WebRTC). */
	UPROPERTY(BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	EO3DVideoCaptureEncoderBackend EncoderBackend = EO3DVideoCaptureEncoderBackend::Auto;
};

/**
 * Sends a texture as a video stream through the Open3DBroadcast sender on the same actor
 * (ADR 0016 item 8). Experimental and off unless this component is added: video needs the
 * engine's AVCodecs plugins and, for H.264, an NVIDIA (NVENC) or AMD (AMF) GPU or a GPU with a
 * hardware Media Foundation encoder (Intel Quick Sync and others); for AV1, NVENC. VP8 and VP9 are
 * encoded in software (LibVpx), and VP8 stands in when the machine cannot encode the chosen codec.
 *
 * Threading (ADR 0016 item 9): the game thread only enqueues. From the core ticker, which runs
 * after the engine tick and so after a Media Texture's conversion to BGRA has been enqueued, it
 * enqueues a render command that copies the source into a pooled PF_B8G8R8A8 texture created
 * RenderTargetable and Shared (the only input NVENC takes under D3D12; AMF takes BGRA too) and writes a GPU fence; the
 * frame goes to the sink from the render thread, and the sink waits for the fence and encodes on
 * its own worker. A sink that asks for CPU frames (GetFrameStorage: WebRTC Path A, or the encoding
 * sink in front of LibVpx) gets the copy
 * read back instead. At most MaxFramesInFlight frames are in flight; a newer one is dropped.
 */
UCLASS(ClassGroup = (Open3DBroadcast), meta = (BlueprintSpawnableComponent, DisplayName = "O3D Sender Video Capture (Experimental)"))
class OPEN3DVIDEO_API UO3DSenderVideoCaptureComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UO3DSenderVideoCaptureComponent();

	/** Frames copied but not yet released by the sink, at most; a frame captured beyond them is dropped. */
	static constexpr int32 MaxFramesInFlight = 3;

	/** The texture sent: a Media Texture (the output of a Media Player) or a Texture Render Target 2D. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Open3DBroadcast|Video", meta = (AllowedClasses = "/Script/MediaAssets.MediaTexture,/Script/Engine.TextureRenderTarget2D"))
	TObjectPtr<UTexture> SourceTexture;

	/** Names this video stream; receivers tell several streams of one sender apart by it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Open3DBroadcast|Video")
	FString StreamLabel = TEXT("video");

	/** The subject the video belongs to. Empty: the subject the sender last sent. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Open3DBroadcast|Video")
	FString SubjectName;

	/** Frames per second captured, at most; the engine frame rate also limits it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Open3DBroadcast|Video", meta = (ClampMin = "1", ClampMax = "120", Units = "Hz"))
	float TargetFrameRate = 30.0f;

	/**
	 * The codec, when the sender's transport carries encoded video (MoQ); a transport that encodes
	 * video itself (WebRTC) chooses its own. Read when the stream binds. When this machine has no
	 * encoder for it, VP8 (software) is sent instead and the Output Log says so once.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Open3DBroadcast|Video|Encoding")
	EO3DVideoCaptureCodec Codec = EO3DVideoCaptureCodec::VP8;

	/**
	 * The encoder that encodes Codec; applies as Codec does. Auto takes the first backend on this
	 * machine that can. A chosen backend is used or none: when it cannot encode Codec here, no
	 * video is sent and a warning is logged, rather than another backend being used.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Open3DBroadcast|Video|Encoding")
	EO3DVideoCaptureEncoderBackend EncoderBackend = EO3DVideoCaptureEncoderBackend::Auto;

	/** Rate control of the encoder; applies as Codec does. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Open3DBroadcast|Video|Encoding")
	EO3DVideoCaptureRateControl RateControl = EO3DVideoCaptureRateControl::CBR;

	/** Target bitrate in kbit/s; applies as Codec does. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Open3DBroadcast|Video|Encoding", meta = (ClampMin = "100", ClampMax = "200000"))
	int32 BitrateKbps = 6000;

	/**
	 * Seconds between keyframes; applies as Codec does. A receiver that joins, or loses a frame,
	 * waits up to this long for a picture (ADR 0016 item 7).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Open3DBroadcast|Video|Encoding", meta = (ClampMin = "0.1", ClampMax = "10", Units = "s"))
	float KeyframeIntervalSeconds = 1.0f;

	/** Sends the engine timecode (Timecode Provider) with each frame when there is one. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Open3DBroadcast|Video")
	bool bSendTimecode = true;

	/** The sender whose transport carries the video. Unset: the Open3DBroadcast sender on the same actor. Game thread. */
	UFUNCTION(BlueprintCallable, Category = "Open3DBroadcast|Video")
	void SetSenderComponent(UO3DSenderComponent* InSender);

	/** Frames captured and dropped since BeginPlay, and the encoder backend in use. */
	UFUNCTION(BlueprintPure, Category = "Open3DBroadcast|Video")
	FO3DVideoCaptureStats GetCaptureStats() const;

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	friend struct FO3DVideoCaptureTestAccess;

	/** The core ticker's callback. Game thread. */
	bool TickCapture();
	/** Keeps Sink bound to the sender's running transport; asks again at most once a second. */
	void RefreshSink(double NowSec);
	/** The transport's own sink, or an encoding sink in front of its access-unit sink; null when it has neither. */
	TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> CreateSink(UO3DSenderComponent& Sender);
	/** What an encoding sink this component creates encodes with, from its properties. */
	FO3DVideoEncodingSettings MakeEncodingSettings() const;
	/** Tells the sink the capture stopped and lets it go. */
	void ReleaseSink();
	UO3DSenderComponent* ResolveSender();

	UPROPERTY(Transient)
	TObjectPtr<UO3DSenderComponent> SenderComponent;

	/** The sink frames go to; null while the sender has no transport with video. Game thread. */
	TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink;
	/** What Sink asked for (IO3DSenderVideoSink::GetFrameStorage). */
	EO3DVideoFrameStorage FrameStorage = EO3DVideoFrameStorage::GpuTexture;
	/** Sink, when it is Open3DVideo's encoder (the transport takes access units); null otherwise. */
	TSharedPtr<FO3DVideoEncodingSink, ESPMode::ThreadSafe> EncodingSink;

	/** The capture textures and readbacks; the render thread owns its contents. */
	TSharedPtr<FO3DVideoCaptureRenderState, ESPMode::ThreadSafe> RenderState;

	FTSTicker::FDelegateHandle TickerHandle;
	FO3DVideoCapturePacer Pacer;
	double NextSinkAttemptSec = 0.0;
	/** The "no sink" warning was logged; cleared when a sink binds, so it logs once per change. */
	bool bWarnedNoSink = false;
	/** The codec fallback warning was logged; once per component. */
	bool bWarnedCodecFallback = false;
};
