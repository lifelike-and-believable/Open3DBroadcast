// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "AVDevice.h"
#include "AVInstance.h"
#include "Containers/Array.h"
#include "DynamicRHI.h"
#include "O3DVideoAccessUnits.h"
#include "O3DVideoEncoder.h"
#include "RHI.h"
#include "Templates/SharedPointer.h"
#include "Video/Resources/D3D/VideoResourceD3D.h"
#include "Video/Resources/VideoResourceRHI.h"
#include "Video/VideoEncoder.h"
#include "Video/VideoPacket.h"

/**
 * What the AVCodecs hardware encoders (FO3DVideoEncoderNVENC, FO3DVideoEncoderAMF) share: the
 * config mapping, the support check for the running RHI, and one frame through AVCodecs' RHI
 * encoder (FVideoEncoder::Create<FVideoResourceRHI>), which wraps the vendor's D3D12 or D3D11
 * encoder. Encode worker, except IsSupportedOnRHI (any thread).
 */
namespace O3DAVCodecs
{
	/** The settings every codec shares, in AVCodecs' terms (VideoEncoder.h, FVideoEncoderConfig). */
	void ApplyCommonConfig(FVideoEncoderConfig& Out, const FO3DVideoEncoderConfig& In);

	/** Whether an AVCodecs encoder for TAVConfig opens on Device with the running RHI: D3D12 or D3D11. */
	template <typename TAVConfig>
	bool IsSupportedOnRHI(TSharedRef<FAVDevice> const& Device)
	{
		const TSharedRef<FAVInstance> Instance = MakeShared<FAVInstance>();
		switch (RHIGetInterfaceType())
		{
#if AVCODECS_USE_D3D
		case ERHIInterfaceType::D3D12:
			return FVideoEncoder::IsSupported<FVideoResourceD3D12, TAVConfig>(Device, Instance);
		case ERHIInterfaceType::D3D11:
			return FVideoEncoder::IsSupported<FVideoResourceD3D11, TAVConfig>(Device, Instance);
#endif
		default:
			return false;
		}
	}

	/**
	 * Encodes Frame (a GPU texture whose fence has signalled) and adds the access units it gives
	 * to OutAccessUnits. Returns SendFrame's result; the caller logs a failure and marks it handled.
	 */
	template <typename TAVConfig>
	FAVResult EncodeFrame(TVideoEncoder<FVideoResourceRHI, TAVConfig>& AVEncoder, EO3DVideoCodec Codec, const FO3DVideoFrame& Frame,
		uint32 Timestamp, bool bForceKeyframe, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits)
	{
		// No AVCodecs fence: the capture's GPU fence has already signalled (FO3DVideoEncodingSink),
		// as SimpleVideoEncoder.cpp passes a texture without one.
		const TSharedPtr<FVideoResourceRHI> Resource = MakeShared<FVideoResourceRHI>(
			FAVDevice::GetHardwareDevice(),
			FVideoResourceRHI::FRawData{ Frame.Texture, nullptr, 0 });

		FAVResult Result = AVEncoder.SendFrame(Resource, Timestamp, bForceKeyframe);
		if (Result.IsNotSuccess())
		{
			return Result;
		}

		// NVENC and AMF encode inside SendFrame and queue the packet there (VideoEncoderNVENC.cpp,
		// FEncoderNVENC::SendFrame; VideoEncoderAMF.hpp, TVideoEncoderAMF::SendFrame), so what is
		// ready now belongs to this frame.
		FVideoPacket Packet;
		while (AVEncoder.ReceivePacket(Packet).IsSuccess())
		{
			if (Packet.IsEmpty() || Packet.DataSize > static_cast<uint64>(MAX_int32))
			{
				continue;
			}
			OutAccessUnits.Add(O3DVideo::MakeAccessUnit(Codec, Packet.bIsKeyframe != 0,
				TConstArrayView<uint8>(Packet.DataPtr.Get(), static_cast<int32>(Packet.DataSize)),
				Frame.Width, Frame.Height, CaptureTimeSec));
		}
		return Result;
	}
}
