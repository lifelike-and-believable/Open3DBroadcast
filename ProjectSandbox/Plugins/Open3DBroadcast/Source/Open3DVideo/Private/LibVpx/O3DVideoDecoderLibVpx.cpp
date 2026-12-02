// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "LibVpx/O3DVideoDecoderLibVpx.h"

#include "AVDevice.h"
#include "AVInstance.h"
#include "HAL/PlatformMisc.h"
#include "Video/Decoders/Configs/VideoDecoderConfigVP8.h"
#include "Video/Decoders/Configs/VideoDecoderConfigVP9.h"
#include "Video/VideoPacket.h"

namespace
{
	template <typename TAVConfig>
	bool IsSupportedOnCpu()
	{
		return FVideoDecoder::IsSupported<FVideoResourceCPU, TAVConfig>(FAVDevice::GetSoftwareDevice(), MakeShared<FAVInstance>());
	}

	template <typename TAVConfig>
	TSharedPtr<TVideoDecoder<FVideoResourceCPU>> CreateDecoder()
	{
		TAVConfig AVConfig;
		// Also what makes the VP8 wrapper open libvpx at all: it does so only when its config
		// differs from the one it applied last, which starts default-constructed with 0 cores
		// (VideoDecoderLibVpxVP8.hpp, ApplyConfig).
		AVConfig.NumberOfCores = FMath::Max(1, FPlatformMisc::NumberOfCores());
		return FVideoDecoder::Create<FVideoResourceCPU>(FAVDevice::GetSoftwareDevice(), AVConfig);
	}
}

bool FO3DVideoDecoderLibVpx::IsCodecSupported(EO3DVideoCodec InCodec)
{
	switch (InCodec)
	{
	case EO3DVideoCodec::VP8:
		return IsSupportedOnCpu<FVideoDecoderConfigVP8>();
	case EO3DVideoCodec::VP9:
		return IsSupportedOnCpu<FVideoDecoderConfigVP9>();
	default:
		return false;
	}
}

bool FO3DVideoDecoderLibVpx::Initialize()
{
	return IsCodecSupported(Codec);
}

bool FO3DVideoDecoderLibVpx::OpenSession()
{
	Decoder = Codec == EO3DVideoCodec::VP8 ? CreateDecoder<FVideoDecoderConfigVP8>() : CreateDecoder<FVideoDecoderConfigVP9>();
	return Decoder.IsValid();
}

bool FO3DVideoDecoderLibVpx::Decode(const FO3DVideoAccessUnit& AccessUnit, TArray<FO3DDecodedVideoFrame>& OutFrames)
{
	if (AccessUnit.Codec != Codec || AccessUnit.Data.Num() == 0)
	{
		return false;
	}
	if (!Decoder.IsValid() && (!AccessUnit.bKeyframe || !OpenSession()))
	{
		return false;
	}

	// libvpx reads the data only inside SendPacket, so the packet borrows the access unit's bytes.
	const FVideoPacket Packet(
		TSharedPtr<uint8>(const_cast<uint8*>(AccessUnit.Data.GetData()), [](uint8*) {}),
		static_cast<uint64>(AccessUnit.Data.Num()), PacketIndex, PacketIndex, 0, AccessUnit.bKeyframe);
	++PacketIndex;
	FAVResult Result = Decoder->SendPacket(Packet);
	// PendingOutput: libvpx took the data but has no picture for it.
	if (!Result.IsSuccess() && !Result.IsPending())
	{
		// The decoding sink logs the failure once; AVCodecs would log it again when the result is destroyed.
		Result.bHandled = true;
		Decoder.Reset();
		return false;
	}

	for (;;)
	{
		FResolvableVideoResourceCPU Resource;
		FAVResult Received = Decoder->ReceiveFrame(Resource);
		if (Received.IsNotSuccess())
		{
			// PendingInput: nothing more is ready.
			Received.bHandled = true;
			break;
		}
		const int32 Width = static_cast<int32>(Resource->GetWidth());
		const int32 Height = static_cast<int32>(Resource->GetHeight());
		const uint8* const Raw = Resource->GetRaw().Get();
		if (Raw == nullptr || Width <= 0 || Height <= 0)
		{
			continue;
		}
		const int32 ChromaWidth = (Width + 1) / 2;
		const int32 ChromaBytes = ChromaWidth * ((Height + 1) / 2);

		FO3DDecodedVideoFrame& Frame = OutFrames.AddDefaulted_GetRef();
		Frame.Format = EO3DDecodedVideoFormat::I420;
		Frame.Width = Width;
		Frame.Height = Height;
		Frame.StrideY = Width;
		Frame.StrideU = ChromaWidth;
		Frame.StrideV = ChromaWidth;
		Frame.PlaneY = TArray<uint8>(Raw, Width * Height);
		Frame.PlaneU = TArray<uint8>(Raw + Width * Height, ChromaBytes);
		Frame.PlaneV = TArray<uint8>(Raw + Width * Height + ChromaBytes, ChromaBytes);
		Frame.StreamLabel = AccessUnit.StreamLabel;
		Frame.SubjectName = AccessUnit.SubjectName;
		Frame.SourceGuid = AccessUnit.SourceGuid;
		Frame.CaptureTimeSec = AccessUnit.CaptureTimeSec;
		Frame.Timecode = AccessUnit.Timecode;
	}
	return true;
}
