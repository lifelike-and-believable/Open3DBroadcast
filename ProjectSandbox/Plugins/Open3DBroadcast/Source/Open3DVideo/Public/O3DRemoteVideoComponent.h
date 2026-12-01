// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "O3DRemoteVideoComponent.generated.h"

class FO3DRemoteVideoMailbox;
class FO3DRuntimeContext;
class FO3DVideoDecodingSink;
class UTexture2D;
struct FO3DRemoteVideoPicture;

/** Counters of a remote video component since BeginPlay. */
USTRUCT(BlueprintType)
struct OPEN3DVIDEO_API FO3DRemoteVideoStats
{
	GENERATED_BODY()

	/** Pictures uploaded to the video texture. */
	UPROPERTY(BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	int64 FramesShown = 0;

	/** Frames decoded (or delivered decoded by the transport) that a newer frame replaced before they were shown. */
	UPROPERTY(BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	int64 FramesSuperseded = 0;

	/** Access units dropped while waiting for a keyframe: after joining, after a gap or after a decoder error. */
	UPROPERTY(BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	int64 DroppedToKeyframe = 0;

	/** Holes in the stream given up on (lost access units). */
	UPROPERTY(BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	int64 Gaps = 0;

	/** Access units that arrived out of order and were put back in order. */
	UPROPERTY(BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	int64 OutOfOrder = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	int64 DecodeErrors = 0;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FO3DOnRemoteVideoTextureChanged, UTexture2D*, VideoTexture);

/**
 * Shows received video (ADR 0016 items 8 and 10). Experimental. Needs a LiveLink Open3DBroadcast
 * source with Enable Video on, in the same runtime context, whose transport carries video (MoQ).
 *
 * It listens on the context's video bus: access units go to its own decoding sink
 * (FO3DVideoDecodingSink, which decodes on a worker through the registered decoder factory, H.264
 * through Electra), frames a transport decoded itself (WebRTC) straight to its mailbox. The
 * newest frame is converted to BGRA on a background task and uploaded to a transient
 * PF_B8G8R8A8 UTexture2D (UpdateTextureRegions, which copies on the render thread). Latest frame
 * wins at every step; the game thread only swaps pointers and enqueues the upload.
 *
 * Use the texture in a material through Get Video Texture, or bind On Video Texture Changed: the
 * texture is created at the first frame and again when the video size changes.
 */
UCLASS(ClassGroup = (Open3DBroadcast), meta = (BlueprintSpawnableComponent, DisplayName = "O3D Remote Video (Experimental)"))
class OPEN3DVIDEO_API UO3DRemoteVideoComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UO3DRemoteVideoComponent();

	/**
	 * The runtime context whose video this component shows: receiver sources with the same
	 * Context Name. Empty: the default context. Case-insensitive. Read when play begins.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Open3DBroadcast")
	FName ContextName;

	/** Shows only the stream with this label (the sender's Stream Label; case-insensitive). Empty: the first stream that arrives. Read when play begins. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	FString StreamLabelFilter;

	/** Shows only video of this subject (case-insensitive). Empty: any subject. Read when play begins. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Open3DBroadcast|Video")
	FString SubjectNameFilter;

	/** Fires on the game thread when the video texture is created or replaced (a new video size). */
	UPROPERTY(BlueprintAssignable, Category = "Open3DBroadcast|Video")
	FO3DOnRemoteVideoTextureChanged OnVideoTextureChanged;

	/** The texture the video is shown in; null until the first frame arrives. */
	UFUNCTION(BlueprintPure, Category = "Open3DBroadcast|Video")
	UTexture2D* GetVideoTexture() const { return VideoTexture; }

	/** Counters since play began. */
	UFUNCTION(BlueprintPure, Category = "Open3DBroadcast|Video")
	FO3DRemoteVideoStats GetVideoStats() const;

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	friend struct FO3DRemoteVideoComponentTestAccess;

	/** Creates the mailbox and decoding sink and joins ContextName's video bus. */
	void Bind();
	void Unbind();
	/** Uploads Picture, creating the texture first when the size changed. Game thread. */
	void ShowPicture(FO3DRemoteVideoPicture&& Picture);

	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> VideoTexture;

	TSharedPtr<FO3DRemoteVideoMailbox, ESPMode::ThreadSafe> Mailbox;
	TSharedPtr<FO3DVideoDecodingSink, ESPMode::ThreadSafe> DecodingSink;
	/** The context whose bus this component joined, so Unbind leaves the same bus. */
	TSharedPtr<FO3DRuntimeContext, ESPMode::ThreadSafe> BoundContext;
	int64 FramesShown = 0;
};
