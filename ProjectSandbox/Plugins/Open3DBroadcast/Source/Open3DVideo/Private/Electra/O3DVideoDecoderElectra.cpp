// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "Electra/O3DVideoDecoderElectra.h"

#include "Electra/O3DElectraCompat.h"
#include "IElectraDecoder.h"
#include "IElectraDecoderOutputVideo.h"
#include "Misc/EngineVersionComparison.h"
#include "Misc/ScopeExit.h"
#include "Modules/ModuleManager.h"
#include "O3DEngineCompat.h"
#include "O3DVideoAccessUnits.h"
#include "O3DVideoLogs.h"
#include "O3DVideoPixels.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
THIRD_PARTY_INCLUDES_START
#include <mfobjects.h>
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 8, 0)
#include <d3d12.h>
#endif
THIRD_PARTY_INCLUDES_END
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace
{
	/** Access units Electra may hold at once; Media Foundation keeps a few for reordering. */
	constexpr int32 MaxPicturesInFlight = 32;
	/**
	 * The time stamp step between access units. Media Foundation matches a picture to its input
	 * by PTS (5.8 VideoDecoderH264_DX.cpp ConvertDecoderOutput), so PTS only has to rise; the
	 * picture's real time travels in FPictureInfo.
	 */
	constexpr int64 PtsStepTicks = ETimespan::TicksPerSecond / 30;

#if PLATFORM_WINDOWS && UE_VERSION_NEWER_THAN_OR_EQUAL(5, 8, 0)
	/**
	 * Copies an AV1DecoderElectra picture as I420. Its one image buffer is NV12, Pitch bytes a
	 * row, the chroma rows after Align(height, 2) luma rows (5.8 ElectraMediaAV1Decoder.cpp,
	 * ConvertDecodedImageToNV12orP010): a CPU array, or under a D3D12 RHI an upload-heap buffer
	 * the decoder wrote from the CPU and then signalled.
	 */
	bool CopyImageBuffer(const IElectraDecoderVideoOutput& Picture, FO3DDecodedVideoFrame& OutFrame)
	{
		const IElectraDecoderVideoOutputImageBuffers* Buffers = static_cast<const IElectraDecoderVideoOutputImageBuffers*>(
			Picture.GetPlatformOutputHandle(EElectraDecoderPlatformOutputHandleType::ImageBuffers));
		if (Buffers == nullptr || Buffers->GetNumberOfBuffers() != 1 || Buffers->GetBufferFormatByIndex(0) != PF_NV12)
		{
			return false;
		}
		const FElectraVideoDecoderOutputCropValues Crop = Picture.GetCropValues();
		O3DVideo::FNv12Picture Nv12;
		Nv12.Pitch = Buffers->GetBufferPitchByIndex(0);
		Nv12.PlaneHeight = Align(Crop.Top + Picture.GetHeight() + Crop.Bottom, 2);

		const TSharedPtr<TArray64<uint8>, ESPMode::ThreadSafe> CpuBuffer = Buffers->GetBufferDataByIndex(0);
		if (CpuBuffer.IsValid())
		{
			Nv12.Data = CpuBuffer->GetData();
			Nv12.NumBytes = CpuBuffer->Num();
			return O3DVideo::Nv12ToI420(Nv12, Crop.Left, Crop.Top, Picture.GetWidth(), Picture.GetHeight(), OutFrame);
		}

		ID3D12Resource* Resource = static_cast<ID3D12Resource*>(Buffers->GetBufferTextureByIndex(0));
		if (Resource == nullptr || Resource->GetDesc().Dimension != D3D12_RESOURCE_DIMENSION_BUFFER)
		{
			return false;
		}
		FElectraDecoderOutputSync Sync;
		if (Buffers->GetBufferTextureSyncByIndex(0, Sync) && Sync.Sync.IsValid())
		{
			TRefCountPtr<ID3D12Fence> Fence;
			if (FAILED(Sync.Sync->QueryInterface(__uuidof(ID3D12Fence), reinterpret_cast<void**>(Fence.GetInitReference())))
				|| Fence->GetCompletedValue() < Sync.SyncValue)
			{
				return false;
			}
		}
		// Upload-heap memory is write-combined, slow to read piecemeal: one bulk copy out, then
		// the conversion from the copy.
		const uint64 NumBytes = Resource->GetDesc().Width;
		const D3D12_RANGE ReadRange = { 0, static_cast<SIZE_T>(NumBytes) };
		void* Mapped = nullptr;
		if (FAILED(Resource->Map(0, &ReadRange, &Mapped)) || Mapped == nullptr)
		{
			return false;
		}
		TArray64<uint8> Bytes;
		Bytes.SetNumUninitialized(static_cast<int64>(NumBytes));
		FMemory::Memcpy(Bytes.GetData(), Mapped, NumBytes);
		const D3D12_RANGE NothingWritten = { 0, 0 };
		Resource->Unmap(0, &NothingWritten);

		Nv12.Data = Bytes.GetData();
		Nv12.NumBytes = Bytes.Num();
		return O3DVideo::Nv12ToI420(Nv12, Crop.Left, Crop.Top, Picture.GetWidth(), Picture.GetHeight(), OutFrame);
	}
#endif

#if PLATFORM_WINDOWS && UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)
	/**
	 * Copies a UE 5.9 AV1DecoderElectra picture as I420. 5.9 replaced the NV12 image buffer with
	 * separate Y, U and V planes in CPU memory (5.9 ElectraMediaAV1Decoder.cpp,
	 * FVideoDecoderOutputAV1Electra::GetYUVAPlaneDesc; ElectraTextureSampleYUVAPlanes.h), each in
	 * its own buffer or all in one. 8-bit samples only: the sender encodes AV1 Main, 8-bit.
	 */
	bool CopyYuvaPlanes(const IElectraDecoderVideoOutput& Picture, FO3DDecodedVideoFrame& OutFrame)
	{
		IElectraDecoderVideoOutputYUVAPlanes* Planes = static_cast<IElectraDecoderVideoOutputYUVAPlanes*>(
			Picture.GetPlatformOutputHandle(EElectraDecoderPlatformOutputHandleType::YUVAPlanes));
		if (Planes == nullptr)
		{
			return false;
		}
		// The decoder moves the description out, so it is asked once per picture.
		const TOptional<FElectraTextureSampleYUVAPlaneDesc> Desc = Planes->GetYUVAPlaneDesc();
		const FElectraVideoDecoderOutputCropValues Crop = Picture.GetCropValues();
		const int32 Width = Picture.GetWidth();
		const int32 Height = Picture.GetHeight();
		if (!Desc.IsSet() || Width <= 0 || Height <= 0 || Crop.Left < 0 || Crop.Top < 0 || (Crop.Left % 2) != 0 || (Crop.Top % 2) != 0)
		{
			return false;
		}

		// Copies the Columns by Rows window at (Left, Top) of one plane; false when it is not inside
		// the plane or the plane's storage.
		const FElectraTextureSampleYUVAPlaneDesc& Description = Desc.GetValue();
		auto CopyPlane = [&Description](int32 Index, int32 Left, int32 Top, int32 Columns, int32 Rows, TArray<uint8>& Out) -> bool
		{
			const FElectraTextureSampleYUVAPlaneDesc::FPlane& Plane = Description.Planes[Index];
			const int64 Pitch = Plane.BytesPerRow;
			if (Plane.Address == nullptr || Plane.BytesPerPixel != 1 || Pitch < Plane.Dimension.X
				|| Left + Columns > Plane.Dimension.X || Top + Rows > Plane.Dimension.Y)
			{
				return false;
			}
			const uint8* Source = static_cast<const uint8*>(Plane.Address);
			const TSharedPtr<TArray64<uint8>, ESPMode::ThreadSafe>& Storage = Plane.Buffer.IsValid() ? Plane.Buffer : Description.Buffer;
			const int64 EndOfWindow = (Top + Rows - 1) * Pitch + Left + Columns;
			if (Storage.IsValid() && (Source < Storage->GetData() || (Source - Storage->GetData()) + EndOfWindow > Storage->Num()))
			{
				return false;
			}
			Out.SetNumUninitialized(Columns * Rows);
			for (int32 Row = 0; Row < Rows; ++Row)
			{
				FMemory::Memcpy(Out.GetData() + Row * Columns, Source + (Top + Row) * Pitch + Left, Columns);
			}
			return true;
		};

		const int32 ChromaWidth = (Width + 1) / 2;
		const int32 ChromaHeight = (Height + 1) / 2;
		TArray<uint8> PlaneY;
		TArray<uint8> PlaneU;
		TArray<uint8> PlaneV;
		if (!CopyPlane(FElectraTextureSampleYUVAPlaneDesc::Y, Crop.Left, Crop.Top, Width, Height, PlaneY)
			|| !CopyPlane(FElectraTextureSampleYUVAPlaneDesc::U, Crop.Left / 2, Crop.Top / 2, ChromaWidth, ChromaHeight, PlaneU)
			|| !CopyPlane(FElectraTextureSampleYUVAPlaneDesc::V, Crop.Left / 2, Crop.Top / 2, ChromaWidth, ChromaHeight, PlaneV))
		{
			return false;
		}
		OutFrame.Format = EO3DDecodedVideoFormat::I420;
		OutFrame.Width = Width;
		OutFrame.Height = Height;
		OutFrame.StrideY = Width;
		OutFrame.StrideU = ChromaWidth;
		OutFrame.StrideV = ChromaWidth;
		OutFrame.PlaneY = MoveTemp(PlaneY);
		OutFrame.PlaneU = MoveTemp(PlaneU);
		OutFrame.PlaneV = MoveTemp(PlaneV);
		return true;
	}
#endif
}

FO3DVideoDecoderElectra::~FO3DVideoDecoderElectra()
{
	CloseSession();
}

bool FO3DVideoDecoderElectra::IsAvailable()
{
#if PLATFORM_WINDOWS
	return FModuleManager::Get().IsModuleLoaded(TEXT("ElectraCodecFactory"));
#else
	return false;
#endif
}

bool FO3DVideoDecoderElectra::IsAV1Available()
{
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 8, 0)
	return IsAvailable() && FModuleManager::Get().IsModuleLoaded(TEXT("AV1DecoderElectra"));
#else
	return false;
#endif
}

bool FO3DVideoDecoderElectra::Initialize()
{
	// The Electra decoder itself needs the SPS and PPS or the sequence header, so it is created
	// at the first keyframe.
	switch (Codec)
	{
	case EO3DVideoCodec::H264:
		return IsAvailable();
	case EO3DVideoCodec::AV1:
		return IsAV1Available();
	default:
		return false;
	}
}

bool FO3DVideoDecoderElectra::Decode(const FO3DVideoAccessUnit& AccessUnit, TArray<FO3DDecodedVideoFrame>& OutFrames)
{
	if (AccessUnit.Codec != Codec || AccessUnit.Data.Num() == 0)
	{
		return false;
	}
	if (AccessUnit.bKeyframe && (!Decoder.IsValid() || SessionSize != FIntPoint(AccessUnit.Width, AccessUnit.Height)))
	{
		CloseSession();
		if (!OpenSession(AccessUnit))
		{
			return false;
		}
	}
	if (!Decoder.IsValid())
	{
		// Only a keyframe can open a session.
		return false;
	}

	const uint64 UserValue = NextUserValue++;
	FPictureInfo& Info = Pictures.Add(UserValue);
	Info.StreamLabel = AccessUnit.StreamLabel;
	Info.SubjectName = AccessUnit.SubjectName;
	Info.SourceGuid = AccessUnit.SourceGuid;
	Info.CaptureTimeSec = AccessUnit.CaptureTimeSec;
	Info.Timecode = AccessUnit.Timecode;
	while (Pictures.Num() > MaxPicturesInFlight)
	{
		// User values rise, so the smallest is the oldest: a picture Electra never returned.
		uint64 Oldest = UserValue;
		for (const TPair<uint64, FPictureInfo>& Pair : Pictures)
		{
			Oldest = FMath::Min(Oldest, Pair.Key);
		}
		Pictures.Remove(Oldest);
	}

	// NVENC's Annex B access units go in as they are (ADR 0016, "What the spike showed"), so no
	// bitstream processor, which converts length-prefixed input (5.8 RtpDecoder.cpp:560-567).
	IElectraDecoder::FInputAccessUnit Input;
	Input.Data = AccessUnit.Data.GetData();
	Input.DataSize = AccessUnit.Data.Num();
	Input.PTS = FTimespan(NextPtsTicks);
	Input.DTS = Input.PTS;
	Input.Duration = FTimespan(PtsStepTicks);
	Input.UserValue = UserValue;
	Input.Flags = AccessUnit.bKeyframe ? EElectraDecoderFlags::IsSyncSample : EElectraDecoderFlags::None;
	NextPtsTicks += PtsStepTicks;

	for (int32 Attempt = 0;; ++Attempt)
	{
		const IElectraDecoder::EDecoderError Result = Decoder->DecodeAccessUnit(Input, DecodeOptions);
		if (Result == IElectraDecoder::EDecoderError::None)
		{
			break;
		}
		// NoBuffer: a picture waits to be taken (IElectraDecoder.h:240-243); take it and retry once.
		if (Result == IElectraDecoder::EDecoderError::NoBuffer && Attempt == 0)
		{
			if (!DrainOutput(OutFrames))
			{
				return false;
			}
			continue;
		}
		const IElectraDecoder::FError Error = Decoder->GetError();
		O3D_LOG(LogO3DVideo, Verbose, "Electra decode failed (%d): %ls", static_cast<int32>(Result), *Error.GetMessage());
		CloseSession();
		return false;
	}
	return DrainOutput(OutFrames);
}

bool FO3DVideoDecoderElectra::PollFrames(TArray<FO3DDecodedVideoFrame>& OutFrames)
{
	return !Decoder.IsValid() || DrainOutput(OutFrames);
}

bool FO3DVideoDecoderElectra::OpenSession(const FO3DVideoAccessUnit& Keyframe)
{
	FString CodecString;
	FString Error;
	if (Codec == EO3DVideoCodec::AV1)
	{
		CodecString = O3DVideo::AV1CodecString(Keyframe.Data);
		if (CodecString.IsEmpty())
		{
			O3D_LOG(LogO3DVideo, Warning, "AV1 keyframe of stream '%ls' carries no sequence header; waiting for the next keyframe", *Keyframe.StreamLabel);
			return false;
		}
		Decoder = O3DElectraCompat::CreateAV1Decoder(CodecString, Keyframe.Width, Keyframe.Height, DecodeOptions, Error);
	}
	else
	{
		TArray<uint8> Sps;
		TArray<uint8> Pps;
		if (!O3DVideo::ExtractH264ParameterSets(Keyframe.Data, Sps, Pps))
		{
			O3D_LOG(LogO3DVideo, Warning, "H.264 keyframe of stream '%ls' carries no SPS and PPS; waiting for the next keyframe", *Keyframe.StreamLabel);
			return false;
		}
		CodecString = O3DVideo::H264CodecString(Sps);
		Decoder = O3DElectraCompat::CreateH264Decoder(CodecString, Sps, Pps, Keyframe.Width, Keyframe.Height, DecodeOptions, Error);
	}
	if (!Decoder.IsValid())
	{
		O3D_LOG(LogO3DVideo, Warning, "No Electra decoder for stream '%ls' (%ls %dx%d): %ls", *Keyframe.StreamLabel, *CodecString, Keyframe.Width, Keyframe.Height, *Error);
		return false;
	}
	SessionSize = FIntPoint(Keyframe.Width, Keyframe.Height);
	O3D_LOG(LogO3DVideo, Log, "Electra decoder open for stream '%ls': %ls %dx%d", *Keyframe.StreamLabel, *CodecString, Keyframe.Width, Keyframe.Height);
	return true;
}

void FO3DVideoDecoderElectra::CloseSession()
{
	if (Decoder.IsValid())
	{
		// Close before the last reference goes (IElectraDecoder.h:208-214).
		Decoder->Close();
		Decoder.Reset();
	}
	DecodeOptions.Reset();
	Pictures.Reset();
	SessionSize = FIntPoint::ZeroValue;
}

bool FO3DVideoDecoderElectra::DrainOutput(TArray<FO3DDecodedVideoFrame>& OutFrames)
{
	while (Decoder.IsValid())
	{
		const IElectraDecoder::EOutputStatus Status = Decoder->HaveOutput();
		if (Status == IElectraDecoder::EOutputStatus::Error)
		{
			const IElectraDecoder::FError Error = Decoder->GetError();
			O3D_LOG(LogO3DVideo, Verbose, "Electra output failed: %ls", *Error.GetMessage());
			CloseSession();
			return false;
		}
		if (Status != IElectraDecoder::EOutputStatus::Available)
		{
			// NeedInput, TryAgainLater, EndOfData: nothing more now; PollFrames asks again.
			return true;
		}

		// The decoder keeps the picture's buffer until this reference goes (IElectraDecoder.h:303-309).
		const TSharedPtr<IElectraDecoderOutput, ESPMode::ThreadSafe> Output = Decoder->GetOutput();
		if (!Output.IsValid() || Output->GetType() != IElectraDecoderOutput::EType::Video)
		{
			continue;
		}
		FPictureInfo Info;
		const bool bKnown = Pictures.RemoveAndCopyValue(Output->GetUserValue(), Info);
		const IElectraDecoderVideoOutput& Picture = static_cast<const IElectraDecoderVideoOutput&>(*Output);
		if (!bKnown || Picture.GetOutputType() == IElectraDecoderVideoOutput::EOutputType::DoNotOutput)
		{
			continue;
		}

		FO3DDecodedVideoFrame Frame;
		if (!CopyPicture(Picture, Frame))
		{
			O3D_CLOG(!bLoggedCopyError, LogO3DVideo, Error, "Electra gave a picture with no CPU buffer to read (stream '%ls'); later failures are counted, not logged", *Info.StreamLabel);
			bLoggedCopyError = true;
			CloseSession();
			return false;
		}
		Frame.StreamLabel = MoveTemp(Info.StreamLabel);
		Frame.SubjectName = MoveTemp(Info.SubjectName);
		Frame.SourceGuid = Info.SourceGuid;
		Frame.CaptureTimeSec = Info.CaptureTimeSec;
		Frame.Timecode = Info.Timecode;
		OutFrames.Add(MoveTemp(Frame));
	}
	return true;
}

bool FO3DVideoDecoderElectra::CopyPicture(const IElectraDecoderVideoOutput& Picture, FO3DDecodedVideoFrame& OutFrame)
{
#if PLATFORM_WINDOWS
	// With force_cpu_output the Media Foundation decoder keeps the IMFSample on every picture
	// (5.8 VideoDecoderH264_DX.cpp:1227-1262), read as the engine's RTSP player reads it
	// (5.8 RtpDecoderCpuBuffer_Windows.cpp:37-93). Lock2DSize gives the buffer's length, so the
	// copy is bounded by what Media Foundation says it holds.
	IMFSample* Sample = static_cast<IMFSample*>(Picture.GetPlatformOutputHandle(EElectraDecoderPlatformOutputHandleType::MFSample));
	if (Sample == nullptr)
	{
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)
		if (Picture.GetPlatformOutputHandle(EElectraDecoderPlatformOutputHandleType::YUVAPlanes) != nullptr)
		{
			return CopyYuvaPlanes(Picture, OutFrame);
		}
#endif
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 8, 0)
		return CopyImageBuffer(Picture, OutFrame);
#else
		return false;
#endif
	}
	TRefCountPtr<IMFMediaBuffer> MediaBuffer;
	if (FAILED(Sample->GetBufferByIndex(0, MediaBuffer.GetInitReference())))
	{
		return false;
	}
	TRefCountPtr<IMF2DBuffer2> Buffer2D;
	if (FAILED(MediaBuffer->QueryInterface(__uuidof(IMF2DBuffer2), reinterpret_cast<void**>(Buffer2D.GetInitReference()))))
	{
		return false;
	}
	BYTE* Scanline0 = nullptr;
	LONG Pitch = 0;
	BYTE* BufferStart = nullptr;
	DWORD BufferLength = 0;
	if (FAILED(Buffer2D->Lock2DSize(MF2DBuffer_LockFlags_Read, &Scanline0, &Pitch, &BufferStart, &BufferLength)))
	{
		return false;
	}
	ON_SCOPE_EXIT
	{
		Buffer2D->Unlock2D();
	};
	if (Scanline0 == nullptr || BufferStart == nullptr || Scanline0 < BufferStart || Pitch <= 0)
	{
		return false;
	}

	// The decoder crops at the bottom and right (VideoDecoderH264_DX.cpp:1131-1135): a 1080p
	// stream decodes to 1088 rows. GetDecodedHeight is not used: on the CPU path it is patched to
	// 3/2 of the rows to describe both planes as one (VideoDecoderH264_DX.cpp:1121-1129).
	const FElectraVideoDecoderOutputCropValues Crop = Picture.GetCropValues();
	O3DVideo::FNv12Picture Nv12;
	Nv12.Data = Scanline0;
	Nv12.NumBytes = static_cast<int64>(BufferLength) - (Scanline0 - BufferStart);
	Nv12.Pitch = static_cast<int32>(Pitch);
	Nv12.PlaneHeight = Crop.Top + Picture.GetHeight() + Crop.Bottom;
	return O3DVideo::Nv12ToI420(Nv12, Crop.Left, Crop.Top, Picture.GetWidth(), Picture.GetHeight(), OutFrame);
#else
	return false;
#endif
}
