// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DRemoteVideoComponent.h"

#include "Engine/Texture2D.h"
#include "O3DEngineCompat.h"
#include "O3DRemoteVideoMailbox.h"
#include "O3DRuntimeContext.h"
#include "O3DRuntimeSubsystem.h"
#include "O3DVideoDecodingSink.h"
#include "O3DVideoLogs.h"
#include "RHITypes.h"
#include "Tasks/Task.h"

UO3DRemoteVideoComponent::UO3DRemoteVideoComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
}

FO3DRemoteVideoStats UO3DRemoteVideoComponent::GetVideoStats() const
{
	FO3DRemoteVideoStats Stats;
	Stats.FramesShown = FramesShown;
	if (Mailbox.IsValid())
	{
		Stats.FramesSuperseded = Mailbox->GetStats().FramesSuperseded;
	}
	if (DecodingSink.IsValid())
	{
		const FO3DVideoDecodingStats Decoding = DecodingSink->GetStats();
		Stats.DroppedToKeyframe = Decoding.Gate.DroppedToKeyframe;
		Stats.Gaps = Decoding.Gate.Gaps;
		Stats.OutOfOrder = Decoding.Gate.OutOfOrder;
		Stats.DecodeErrors = Decoding.DecodeErrors;
	}
	return Stats;
}

void UO3DRemoteVideoComponent::BeginPlay()
{
	Super::BeginPlay();
	Bind();
}

void UO3DRemoteVideoComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	Unbind();
	Super::EndPlay(EndPlayReason);
}

void UO3DRemoteVideoComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!Mailbox.IsValid())
	{
		return;
	}
	if (TUniquePtr<FO3DRemoteVideoPicture> Picture = Mailbox->TakePicture())
	{
		ShowPicture(MoveTemp(*Picture));
	}
	// The conversion takes milliseconds at 1080p, so it runs on a task, one at a time; the task
	// holds the mailbox, so it may outlive this component.
	if (Mailbox->HasFrame() && Mailbox->TryBeginConvert())
	{
		UE::Tasks::Launch(TEXT("O3DRemoteVideoConvert"), [Mailbox = Mailbox]()
		{
			Mailbox->ConvertLatest();
		});
	}
}

void UO3DRemoteVideoComponent::Bind()
{
	const FO3DRuntimeContextRef Context = UO3DRuntimeSubsystem::Resolve(ContextName);
	Mailbox = MakeShared<FO3DRemoteVideoMailbox, ESPMode::ThreadSafe>(StreamLabelFilter, SubjectNameFilter);
	FO3DVideoBus& Bus = Context->GetVideoBus();
	// Frames a transport decoded itself (WebRTC) go straight to the mailbox.
	Bus.AddDecodedListener(Mailbox.ToSharedRef());

	TSharedPtr<IO3DVideoDecoderFactory, ESPMode::ThreadSafe> Factory = Context->GetVideoDecoderFactory();
	if (!Factory.IsValid())
	{
		// Open3DVideo registers its factory on the default context; a named context may have none.
		Factory = FO3DRuntimeContext::Default()->GetVideoDecoderFactory();
	}
	if (Factory.IsValid())
	{
		FO3DVideoDecodingSettings Settings;
		Settings.StreamLabelFilter = StreamLabelFilter;
		Settings.SubjectFilter = SubjectNameFilter;
		Settings.Output = EO3DVideoDecodeOutput::CpuI420;
		DecodingSink = MakeShared<FO3DVideoDecodingSink, ESPMode::ThreadSafe>(Factory.ToSharedRef(), Mailbox.ToSharedRef(), Settings);
		if (DecodingSink->Start())
		{
			Bus.AddEncodedListener(DecodingSink.ToSharedRef());
		}
		else
		{
			O3D_LOG(LogO3DVideo, Error, "%ls: could not start the video decode worker", *GetPathName());
			DecodingSink.Reset();
		}
	}
	else
	{
		O3D_LOG(LogO3DVideo, Warning, "%ls: no video decoder factory is registered; only video a transport decodes itself is shown", *GetPathName());
	}
	BoundContext = Context;
}

void UO3DRemoteVideoComponent::Unbind()
{
	if (BoundContext.IsValid())
	{
		FO3DVideoBus& Bus = BoundContext->GetVideoBus();
		if (DecodingSink.IsValid())
		{
			Bus.RemoveEncodedListener(DecodingSink.ToSharedRef());
		}
		if (Mailbox.IsValid())
		{
			Bus.RemoveDecodedListener(Mailbox.ToSharedRef());
		}
	}
	if (DecodingSink.IsValid())
	{
		DecodingSink->Stop();
	}
	DecodingSink.Reset();
	Mailbox.Reset();
	BoundContext.Reset();
}

void UO3DRemoteVideoComponent::ShowPicture(FO3DRemoteVideoPicture&& Picture)
{
	const int32 Width = Picture.Width;
	const int32 Height = Picture.Height;
	if (Width <= 0 || Height <= 0 || Picture.Bgra.Num() < Width * Height * 4)
	{
		return;
	}
	if (VideoTexture == nullptr || VideoTexture->GetSizeX() != Width || VideoTexture->GetSizeY() != Height)
	{
		UTexture2D* NewTexture = UTexture2D::CreateTransient(Width, Height, PF_B8G8R8A8);
		if (NewTexture == nullptr)
		{
			return;
		}
		// The decoder's RGB is gamma encoded (BT.709), so the sampler linearizes it.
		NewTexture->SRGB = true;
		// UpdateTextureRegions skips a streamable texture without calling the cleanup
		// (Texture2D.cpp:1447-1450), which would leak each frame's pixels.
		NewTexture->NeverStream = true;
		NewTexture->UpdateResource();
		VideoTexture = NewTexture;
		O3D_LOG(LogO3DVideo, Log, "%ls: video texture %dx%d", *GetPathName(), Width, Height);
		OnVideoTextureChanged.Broadcast(VideoTexture);
	}
	if (VideoTexture->GetResource() == nullptr)
	{
		// UpdateTextureRegions would neither copy nor call the cleanup (Texture2D.cpp:1446-1452).
		return;
	}

	// UpdateTextureRegions copies on the render thread and calls the cleanup there, so the
	// region and the pixels live on the heap until then (Texture2D.h:298, Texture2D.cpp:1474-1502).
	FUpdateTextureRegion2D* Region = new FUpdateTextureRegion2D(0, 0, 0, 0, Width, Height);
	TArray<uint8>* Pixels = new TArray<uint8>(MoveTemp(Picture.Bgra));
	VideoTexture->UpdateTextureRegions(0, 1, Region, Width * 4, 4, Pixels->GetData(),
		[Pixels, Region](uint8*, const FUpdateTextureRegion2D*)
		{
			delete Pixels;
			delete Region;
		});
	++FramesShown;
}
