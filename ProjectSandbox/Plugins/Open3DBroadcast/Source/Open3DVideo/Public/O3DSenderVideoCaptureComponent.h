// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Containers/Ticker.h"
#include "O3DVideoCapturePacing.h"
#include "Transport/O3DVideoTypes.h"
#include "O3DSenderVideoCaptureComponent.generated.h"

class IO3DSenderVideoSink;
class UO3DSenderComponent;
class UTexture;
class FO3DVideoCaptureRenderState;

/** Counters of a video capture since BeginPlay. */
USTRUCT(BlueprintType)
struct OPEN3DVIDEO_API FO3DVideoCaptureStats
{
	GENERATED_BODY()

	/** Frames copied from the source and handed to the video sink. */
	UPROPERTY(BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	int64 FramesCaptured = 0;

	/** Frames not sent because the frames in flight were at their limit or the sink refused them. */
	UPROPERTY(BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	int64 FramesDropped = 0;
};

/**
 * Sends a texture as a video stream through the Open3DBroadcast sender on the same actor
 * (ADR 0016 item 8). Experimental and off unless this component is added: video needs the
 * engine's AVCodecs plugins and, for H.264 and AV1, an NVIDIA GPU (NVENC).
 *
 * Threading (ADR 0016 item 9): the game thread only enqueues. From the core ticker, which runs
 * after the engine tick and so after a Media Texture's conversion to BGRA has been enqueued, it
 * enqueues a render command that copies the source into a pooled PF_B8G8R8A8 texture created
 * RenderTargetable and Shared (the only input NVENC takes under D3D12) and writes a GPU fence; the
 * frame goes to the sink from the render thread, and the sink waits for the fence and encodes on
 * its own worker. A sink that asks for CPU frames (GetFrameStorage, WebRTC Path A) gets the copy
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

	/** Sends the engine timecode (Timecode Provider) with each frame when there is one. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Open3DBroadcast|Video")
	bool bSendTimecode = true;

	/** The sender whose transport carries the video. Unset: the Open3DBroadcast sender on the same actor. Game thread. */
	UFUNCTION(BlueprintCallable, Category = "Open3DBroadcast|Video")
	void SetSenderComponent(UO3DSenderComponent* InSender);

	/** Frames captured and dropped since BeginPlay. */
	UFUNCTION(BlueprintPure, Category = "Open3DBroadcast|Video")
	FO3DVideoCaptureStats GetCaptureStats() const;

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	/** The core ticker's callback. Game thread. */
	bool TickCapture();
	/** Keeps Sink bound to the sender's running transport; asks again at most once a second. */
	void RefreshSink(double NowSec);
	/** Tells the sink the capture stopped and lets it go. */
	void ReleaseSink();
	UO3DSenderComponent* ResolveSender();

	UPROPERTY(Transient)
	TObjectPtr<UO3DSenderComponent> SenderComponent;

	/** The sink frames go to; null while the sender has no transport with video. Game thread. */
	TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink;
	/** What Sink asked for (IO3DSenderVideoSink::GetFrameStorage). */
	EO3DVideoFrameStorage FrameStorage = EO3DVideoFrameStorage::GpuTexture;

	/** The capture textures and readbacks; the render thread owns its contents. */
	TSharedPtr<FO3DVideoCaptureRenderState, ESPMode::ThreadSafe> RenderState;

	FTSTicker::FDelegateHandle TickerHandle;
	FO3DVideoCapturePacer Pacer;
	double NextSinkAttemptSec = 0.0;
	/** The "no sink" warning was logged; cleared when a sink binds, so it logs once per change. */
	bool bWarnedNoSink = false;
};
