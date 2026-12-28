// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DSenderVideoCaptureComponent.h"

#include "Engine/Texture.h"
#include "Engine/TextureRenderTarget.h"
#include "GameFramework/Actor.h"
#include "GlobalShader.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "O3DEngineCompat.h"
#include "O3DRuntimeContext.h"
#include "O3DRuntimeSubsystem.h"
#include "O3DSenderComponent.h"
#include "O3DVideoAccessUnits.h"
#include "O3DVideoEncodingSink.h"
#include "O3DVideoLogs.h"
#include "RHIGPUReadback.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "TextureResource.h"
#include "Transport/O3DSenderInterface.h"

#include <atomic>

namespace
{
	/** One capture the game thread asked for. */
	struct FO3DVideoCaptureRequest
	{
		TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> Sink;
		FString StreamLabel;
		double CaptureTimeSec = 0.0;
		TOptional<FQualifiedFrameTime> Timecode;
		EO3DVideoFrameStorage Storage = EO3DVideoFrameStorage::GpuTexture;
		/** The source is a render target whose display gamma is not 1, so what is drawn into it is gamma encoded. */
		bool bGammaEncodedTarget = false;
	};

	/** The video payload's size limit (ADR 0016 item 3). */
	constexpr int32 MaxVideoDimension = 8192;

	EO3DVideoCodec ToVideoCodec(EO3DVideoCaptureCodec Codec)
	{
		switch (Codec)
		{
		case EO3DVideoCaptureCodec::AV1: return EO3DVideoCodec::AV1;
		case EO3DVideoCaptureCodec::VP8: return EO3DVideoCodec::VP8;
		case EO3DVideoCaptureCodec::VP9: return EO3DVideoCodec::VP9;
		default: return EO3DVideoCodec::H264;
		}
	}

	EO3DVideoCaptureCodec ToCaptureCodec(EO3DVideoCodec Codec)
	{
		switch (Codec)
		{
		case EO3DVideoCodec::AV1: return EO3DVideoCaptureCodec::AV1;
		case EO3DVideoCodec::VP8: return EO3DVideoCaptureCodec::VP8;
		case EO3DVideoCodec::VP9: return EO3DVideoCaptureCodec::VP9;
		default: return EO3DVideoCaptureCodec::H264;
		}
	}

	TOptional<EO3DVideoEncoderBackend> ToEncoderBackend(EO3DVideoCaptureEncoderBackend Backend)
	{
		switch (Backend)
		{
		case EO3DVideoCaptureEncoderBackend::NVENC: return EO3DVideoEncoderBackend::NVENC;
		case EO3DVideoCaptureEncoderBackend::AMF: return EO3DVideoEncoderBackend::AMF;
		case EO3DVideoCaptureEncoderBackend::MediaFoundation: return EO3DVideoEncoderBackend::MediaFoundation;
		case EO3DVideoCaptureEncoderBackend::LibVpx: return EO3DVideoEncoderBackend::LibVpx;
		default: return {};
		}
	}

	EO3DVideoCaptureEncoderBackend FromEncoderBackend(EO3DVideoEncoderBackend Backend)
	{
		switch (Backend)
		{
		case EO3DVideoEncoderBackend::NVENC: return EO3DVideoCaptureEncoderBackend::NVENC;
		case EO3DVideoEncoderBackend::AMF: return EO3DVideoCaptureEncoderBackend::AMF;
		case EO3DVideoEncoderBackend::MediaFoundation: return EO3DVideoCaptureEncoderBackend::MediaFoundation;
		case EO3DVideoEncoderBackend::LibVpx: return EO3DVideoCaptureEncoderBackend::LibVpx;
		default: return EO3DVideoCaptureEncoderBackend::Auto;
		}
	}
}

/**
 * The render-thread half of the capture: a few BGRA textures, each in use until the sink lets
 * go of the frame that references it (its reference count drops back to the pool's one), and for
 * the CPU path a readback per texture. Every member except the counters is touched only on the
 * render thread.
 */
class FO3DVideoCaptureRenderState
{
public:
	void Capture_RenderThread(FRHICommandListImmediate& RHICmdList, FTextureResource* Source, FO3DVideoCaptureRequest&& Request)
	{
		FRHITexture* SourceRHI = Source ? Source->TextureRHI.GetReference() : nullptr;
		if (!SourceRHI || !Request.Sink.IsValid())
		{
			return;
		}
		const FIntPoint Size(SourceRHI->GetDesc().Extent.X, SourceRHI->GetDesc().Extent.Y);
		if (Size.X <= 0 || Size.Y <= 0 || Size.X > MaxVideoDimension || Size.Y > MaxVideoDimension)
		{
			FramesDropped.fetch_add(1, std::memory_order_relaxed);
			return;
		}

		TArray<bool, TInlineAllocator<UO3DSenderVideoCaptureComponent::MaxFramesInFlight>> Busy;
		for (const FSlot& Slot : Slots)
		{
			// The pool holds one reference; a frame the sink still holds, or a copy RDG or the
			// RHI has not finished with, holds another.
			Busy.Add(Slot.bReadbackPending || (Slot.Texture.IsValid() && Slot.Texture->GetRefCount() > 1));
		}
		const int32 SlotIndex = O3DVideo::PickCaptureSlot(Busy, UO3DSenderVideoCaptureComponent::MaxFramesInFlight);
		if (SlotIndex == INDEX_NONE)
		{
			FramesDropped.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		if (SlotIndex == Slots.Num())
		{
			Slots.AddDefaulted();
		}
		FSlot& Slot = Slots[SlotIndex];
		if (!Slot.Texture.IsValid() || Slot.Texture->GetDesc().Extent != Size)
		{
			Slot.Texture = CreateCaptureTexture(RHICmdList, Size);
			// A readback keeps the staging texture of its first copy, whatever is copied later
			// (RHIGPUReadback.cpp, FRHIGPUTextureReadback::EnqueueCopy), so a new size needs a new
			// one. Media Textures do change size: they are 2 by 2 until their media opens.
			Slot.Readback.Reset();
		}

		const bool bReadBack = Request.Storage == EO3DVideoFrameStorage::CpuBgra;
		{
			FRDGBuilder GraphBuilder(RHICmdList, RDG_EVENT_NAME("O3DVideoCapture"));
			const FRDGTextureRef Input = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(SourceRHI, TEXT("O3DVideoCaptureSource")));
			const FRDGTextureRef Output = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(Slot.Texture, TEXT("O3DVideoCaptureFrame")));
			if (O3DVideo::NeedsSrgbEncode(SourceRHI->GetFormat() == PF_B8G8R8A8,
				EnumHasAnyFlags(SourceRHI->GetFlags(), ETextureCreateFlags::SRGB), Request.bGammaEncodedTarget))
			{
				AddSrgbEncodePasses(GraphBuilder, Input, Output, Size);
			}
			else
			{
				// A hardware copy when the source is already BGRA (a Media Texture), a draw that
				// converts otherwise (a render target of another format); RenderGraphUtils.cpp.
				AddDrawTexturePass(GraphBuilder, GetGlobalShaderMap(GMaxRHIFeatureLevel), Input, Output, FRDGDrawTextureInfo());
			}
			if (bReadBack)
			{
				if (!Slot.Readback.IsValid())
				{
					Slot.Readback = MakeUnique<FRHIGPUTextureReadback>(TEXT("O3DVideoCaptureReadback"));
				}
				AddEnqueueCopyPass(GraphBuilder, Slot.Readback.Get(), Output);
			}
			GraphBuilder.SetTextureAccessFinal(Output, ERHIAccess::CopySrc);
			GraphBuilder.Execute();
		}

		if (bReadBack)
		{
			Slot.bReadbackPending = true;
			Slot.Size = Size;
			Slot.Request = MoveTemp(Request);
			return;
		}

		// NVENC does not wait for this copy, so the sink polls the fence before it encodes
		// (ADR 0016, "What the spike showed"). A fence per frame, as PixelCaptureCapturerRHI.cpp.
		FO3DVideoFrame Frame;
		Frame.Storage = EO3DVideoFrameStorage::GpuTexture;
		Frame.Width = Size.X;
		Frame.Height = Size.Y;
		Frame.Texture = Slot.Texture;
		Frame.Fence = RHICreateGPUFence(TEXT("O3DVideoCaptureFence"));
		RHICmdList.WriteGPUFence(Frame.Fence);
		Submit(Request, MoveTemp(Frame));
	}

	/**
	 * Hands the readbacks that have landed to their sinks, oldest capture first. Mapping a
	 * staging texture is render-thread only (FRHIGPUTextureReadback::Lock maps through the
	 * immediate command list, RHIGPUReadback.cpp), so this runs here, once per engine frame.
	 */
	void PollReadbacks_RenderThread()
	{
		TArray<int32, TInlineAllocator<UO3DSenderVideoCaptureComponent::MaxFramesInFlight>> Ready;
		for (int32 Index = 0; Index < Slots.Num(); ++Index)
		{
			if (Slots[Index].bReadbackPending && Slots[Index].Readback->IsReady())
			{
				Ready.Add(Index);
			}
		}
		Ready.Sort([this](int32 A, int32 B) { return Slots[A].Request.CaptureTimeSec < Slots[B].Request.CaptureTimeSec; });

		for (const int32 Index : Ready)
		{
			FSlot& Slot = Slots[Index];
			Slot.bReadbackPending = false;
			FO3DVideoCaptureRequest Request = MoveTemp(Slot.Request);

			int32 RowPitchPixels = 0;
			const uint8* Mapped = static_cast<const uint8*>(Slot.Readback->Lock(RowPitchPixels));
			if (!Mapped || RowPitchPixels < Slot.Size.X)
			{
				if (Mapped)
				{
					Slot.Readback->Unlock();
				}
				FramesDropped.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			FO3DVideoFrame Frame;
			Frame.Storage = EO3DVideoFrameStorage::CpuBgra;
			Frame.Width = Slot.Size.X;
			Frame.Height = Slot.Size.Y;
			Frame.StrideBytes = Slot.Size.X * 4;
			Frame.Bgra.SetNumUninitialized(Frame.StrideBytes * Slot.Size.Y);
			const int32 SourcePitchBytes = RowPitchPixels * 4;
			for (int32 Row = 0; Row < Slot.Size.Y; ++Row)
			{
				FMemory::Memcpy(Frame.Bgra.GetData() + Row * Frame.StrideBytes, Mapped + Row * SourcePitchBytes, Frame.StrideBytes);
			}
			Slot.Readback->Unlock();
			Submit(Request, MoveTemp(Frame));
		}
	}

	/** Forgets the readbacks still pending (the sink they were for has gone). */
	void DiscardPending_RenderThread()
	{
		for (FSlot& Slot : Slots)
		{
			if (Slot.bReadbackPending)
			{
				Slot.bReadbackPending = false;
				Slot.Request = FO3DVideoCaptureRequest();
				FramesDropped.fetch_add(1, std::memory_order_relaxed);
			}
		}
	}

	std::atomic<int64> FramesCaptured{ 0 };
	std::atomic<int64> FramesDropped{ 0 };

private:
	struct FSlot
	{
		FTextureRHIRef Texture;
		TUniquePtr<FRHIGPUTextureReadback> Readback;
		bool bReadbackPending = false;
		FIntPoint Size = FIntPoint::ZeroValue;
		FO3DVideoCaptureRequest Request;
	};

	/** As PixelCaptureCapturerRHI.cpp creates NVENC's input on D3D: RenderTargetable, Shared, initially Present. */
	static FTextureRHIRef CreateCaptureTexture(FRHICommandListImmediate& RHICmdList, FIntPoint Size)
	{
		const FRHITextureCreateDesc Desc = FRHITextureCreateDesc::Create2D(TEXT("O3DVideoCaptureFrame"), Size.X, Size.Y, PF_B8G8R8A8)
			.SetClearValue(FClearValueBinding::None)
			.SetFlags(ETextureCreateFlags::RenderTargetable | ETextureCreateFlags::Shared)
			.SetInitialState(ERHIAccess::Present);
		return RHICmdList.CreateTexture(Desc);
	}

	/**
	 * Writes Input's linear values to Output sRGB encoded. The GPU encodes on a draw into an sRGB
	 * texture; Output is not one, because the encoders take plain BGRA, so the encoded bytes are
	 * copied over.
	 */
	static void AddSrgbEncodePasses(FRDGBuilder& GraphBuilder, FRDGTextureRef Input, FRDGTextureRef Output, FIntPoint Size)
	{
		const FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
		const ETextureCreateFlags Flags = ETextureCreateFlags::RenderTargetable | ETextureCreateFlags::ShaderResource;
		FRDGTextureRef Linear = Input;
		if (Input->Desc.Format == PF_B8G8R8A8)
		{
			// AddDrawTexturePass copies the bytes, unencoded, between textures of one format.
			Linear = GraphBuilder.CreateTexture(FRDGTextureDesc::Create2D(Size, PF_FloatRGBA, FClearValueBinding::None, Flags), TEXT("O3DVideoCaptureLinear"));
			AddDrawTexturePass(GraphBuilder, ShaderMap, Input, Linear, FRDGDrawTextureInfo());
		}
		const FRDGTextureRef Encoded = GraphBuilder.CreateTexture(
			FRDGTextureDesc::Create2D(Size, PF_B8G8R8A8, FClearValueBinding::None, Flags | ETextureCreateFlags::SRGB), TEXT("O3DVideoCaptureSrgb"));
		AddDrawTexturePass(GraphBuilder, ShaderMap, Linear, Encoded, FRDGDrawTextureInfo());
		AddCopyTexturePass(GraphBuilder, Encoded, Output);
	}

	void Submit(const FO3DVideoCaptureRequest& Request, FO3DVideoFrame&& Frame)
	{
		if (Request.Sink->SubmitFrame(Request.StreamLabel, MoveTemp(Frame), Request.CaptureTimeSec, Request.Timecode))
		{
			FramesCaptured.fetch_add(1, std::memory_order_relaxed);
		}
		else
		{
			FramesDropped.fetch_add(1, std::memory_order_relaxed);
		}
	}

	TArray<FSlot, TInlineAllocator<UO3DSenderVideoCaptureComponent::MaxFramesInFlight>> Slots;
};

UO3DSenderVideoCaptureComponent::UO3DSenderVideoCaptureComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	// Captures while active; Deactivate pauses it.
	bAutoActivate = true;
}

void UO3DSenderVideoCaptureComponent::SetSenderComponent(UO3DSenderComponent* InSender)
{
	if (SenderComponent == InSender)
	{
		return;
	}
	SenderComponent = InSender;
	ReleaseSink();
	NextSinkAttemptSec = 0.0;
}

FO3DVideoCaptureStats UO3DSenderVideoCaptureComponent::GetCaptureStats() const
{
	FO3DVideoCaptureStats Stats;
	if (RenderState.IsValid())
	{
		Stats.FramesCaptured = RenderState->FramesCaptured.load(std::memory_order_relaxed);
		Stats.FramesDropped = RenderState->FramesDropped.load(std::memory_order_relaxed);
	}
	Stats.Codec = Codec;
	if (EncodingSink.IsValid())
	{
		const FO3DVideoEncodingStats EncodingStats = EncodingSink->GetStats();
		Stats.FramesDropped += EncodingStats.FramesDropped;
		Stats.Codec = ToCaptureCodec(EncodingSink->GetCodec());
		if (EncodingStats.Backend.IsSet())
		{
			Stats.EncoderBackend = FromEncoderBackend(EncodingStats.Backend.GetValue());
		}
	}
	return Stats;
}

void UO3DSenderVideoCaptureComponent::BeginPlay()
{
	Super::BeginPlay();

	RenderState = MakeShared<FO3DVideoCaptureRenderState, ESPMode::ThreadSafe>();
	Pacer.Reset();
	NextSinkAttemptSec = 0.0;
	// The core ticker runs after the engine tick, so a copy enqueued from it runs on the render
	// thread after the Media Texture's own conversion to BGRA, which a media sink enqueues from
	// TickPreEngine (ADR 0016, "What the spike showed").
	TickerHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(this, [this](float /*DeltaTime*/)
	{
		return TickCapture();
	}));
}

void UO3DSenderVideoCaptureComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
	TickerHandle.Reset();
	ReleaseSink();
	if (RenderState.IsValid())
	{
		// Let the render thread drop the last reference, after any capture still queued for it.
		ENQUEUE_RENDER_COMMAND(O3DVideoCaptureRelease)([State = MoveTemp(RenderState)](FRHICommandListImmediate&) mutable
		{
			State.Reset();
		});
	}

	Super::EndPlay(EndPlayReason);
}

bool UO3DSenderVideoCaptureComponent::TickCapture()
{
	if (!IsActive() || !SourceTexture || !RenderState.IsValid())
	{
		return true;
	}

	const double NowSec = FPlatformTime::Seconds();
	RefreshSink(NowSec);
	if (!Sink.IsValid())
	{
		return true;
	}

	if (FrameStorage == EO3DVideoFrameStorage::CpuBgra)
	{
		ENQUEUE_RENDER_COMMAND(O3DVideoPollReadbacks)([State = RenderState](FRHICommandListImmediate&)
		{
			State->PollReadbacks_RenderThread();
		});
	}

	Pacer.SetTargetFps(TargetFrameRate);
	if (!Pacer.TryCapture(NowSec))
	{
		return true;
	}

	// The resource is released through the render thread (UTexture::BeginDestroy), so it is
	// still valid when this command, enqueued first, runs.
	FTextureResource* Resource = SourceTexture->GetResource();
	if (!Resource)
	{
		return true;
	}

	FO3DVideoCaptureRequest Request;
	Request.Sink = Sink;
	Request.StreamLabel = StreamLabel;
	Request.CaptureTimeSec = NowSec;
	if (bSendTimecode)
	{
		Request.Timecode = FApp::GetCurrentFrameTime();
	}
	Request.Storage = FrameStorage;
	if (const UTextureRenderTarget* RenderTarget = Cast<UTextureRenderTarget>(SourceTexture))
	{
		Request.bGammaEncodedTarget = !FMath::IsNearlyEqual(RenderTarget->GetDisplayGamma(), 1.0f, UE_KINDA_SMALL_NUMBER);
	}
	ENQUEUE_RENDER_COMMAND(O3DVideoCapture)([State = RenderState, Resource, Request = MoveTemp(Request)](FRHICommandListImmediate& RHICmdList) mutable
	{
		State->Capture_RenderThread(RHICmdList, Resource, MoveTemp(Request));
	});
	return true;
}

void UO3DSenderVideoCaptureComponent::RefreshSink(double NowSec)
{
	// The transport's session ended under the encoder: bind to the next one.
	if (EncodingSink.IsValid() && EncodingSink->HasTargetStopped())
	{
		ReleaseSink();
	}
	if (Sink.IsValid() || NowSec < NextSinkAttemptSec)
	{
		return;
	}
	NextSinkAttemptSec = NowSec + 1.0;

	UO3DSenderComponent* Sender = ResolveSender();
	if (Sender)
	{
		Sink = CreateSink(*Sender);
	}

	if (!Sink.IsValid())
	{
		if (!bWarnedNoSink)
		{
			O3D_LOG(LogO3DVideo, Warning, "%ls: no video sink yet: %ls", *GetPathName(),
				Sender ? TEXT("the sender's transport is not running or carries no video") : TEXT("no Open3DBroadcast sender on this actor"));
			bWarnedNoSink = true;
		}
		return;
	}

	FrameStorage = Sink->GetFrameStorage();
	Pacer.Reset();
	bWarnedNoSink = false;
	O3D_LOG(LogO3DVideo, Log, "%ls: video stream '%ls' bound to the sender's transport (%ls frames)", *GetPathName(), *StreamLabel,
		FrameStorage == EO3DVideoFrameStorage::CpuBgra ? TEXT("CPU") : TEXT("GPU"));
}

TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> UO3DSenderVideoCaptureComponent::CreateSink(UO3DSenderComponent& Sender)
{
	if (TSharedPtr<IO3DSenderVideoSink, ESPMode::ThreadSafe> TransportSink = Sender.CreateTransportVideoSink())
	{
		return TransportSink;
	}

	const TSharedPtr<IO3DSenderEncodedVideoSink, ESPMode::ThreadSafe> Target = Sender.CreateTransportEncodedVideoSink();
	if (!Target.IsValid())
	{
		return nullptr;
	}
	TSharedPtr<IO3DVideoEncoderFactory, ESPMode::ThreadSafe> Factory = UO3DRuntimeSubsystem::Resolve(Sender.ContextName)->GetVideoEncoderFactory();
	if (!Factory.IsValid())
	{
		// Open3DVideo registers its factory on the default context; a named context may have none.
		Factory = FO3DRuntimeContext::Default()->GetVideoEncoderFactory();
	}
	if (!Factory.IsValid())
	{
		return nullptr;
	}

	const FO3DVideoEncodingSettings Settings = MakeEncodingSettings();
	const TSharedRef<FO3DVideoEncodingSink, ESPMode::ThreadSafe> NewSink = MakeShared<FO3DVideoEncodingSink, ESPMode::ThreadSafe>(
		Target.ToSharedRef(), Factory.ToSharedRef(), Settings);
	if (!NewSink->Start())
	{
		O3D_LOG(LogO3DVideo, Error, "%ls: could not start the video encode worker", *GetPathName());
		return nullptr;
	}
	if (NewSink->GetCodec() != Settings.Codec && !bWarnedCodecFallback)
	{
		O3D_LOG(LogO3DVideo, Warning, "%ls: no %ls encoder on this machine; sending %ls instead", *GetPathName(),
			O3DVideo::CodecName(Settings.Codec), O3DVideo::CodecName(NewSink->GetCodec()));
		bWarnedCodecFallback = true;
	}
	EncodingSink = NewSink;
	return NewSink;
}

FO3DVideoEncodingSettings UO3DSenderVideoCaptureComponent::MakeEncodingSettings() const
{
	FO3DVideoEncodingSettings Settings;
	Settings.Codec = ToVideoCodec(Codec);
	Settings.RateControl = RateControl == EO3DVideoCaptureRateControl::VBR ? EO3DVideoRateControl::VBR : EO3DVideoRateControl::CBR;
	Settings.BitrateBps = static_cast<int64>(FMath::Max(1, BitrateKbps)) * 1000;
	Settings.FrameRate = FMath::Clamp(static_cast<double>(TargetFrameRate), 1.0, 240.0);
	Settings.KeyframeIntervalSec = FMath::Max(0.1, static_cast<double>(KeyframeIntervalSeconds));
	Settings.SubjectName = SubjectName;
	Settings.PreferredBackend = ToEncoderBackend(EncoderBackend);
	return Settings;
}

void UO3DSenderVideoCaptureComponent::ReleaseSink()
{
	if (!Sink.IsValid())
	{
		return;
	}
	Sink->OnCaptureStopped();
	Sink.Reset();
	EncodingSink.Reset();
	if (RenderState.IsValid())
	{
		ENQUEUE_RENDER_COMMAND(O3DVideoCaptureDiscard)([State = RenderState](FRHICommandListImmediate&)
		{
			State->DiscardPending_RenderThread();
		});
	}
}

UO3DSenderComponent* UO3DSenderVideoCaptureComponent::ResolveSender()
{
	if (!SenderComponent)
	{
		if (AActor* Owner = GetOwner())
		{
			SenderComponent = Owner->FindComponentByClass<UO3DSenderComponent>();
		}
	}
	return SenderComponent;
}
