// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "NVDEC/O3DVideoDecoderNVDEC.h"

#include "AVDevice.h"
#include "AVInstance.h"
#include "Misc/EngineVersionComparison.h"
#include "O3DEngineCompat.h"
#include "O3DVideoAccessUnits.h"
#include "O3DVideoLogs.h"
#include "O3DVideoPixels.h"
#include "Video/Decoders/Configs/VideoDecoderConfigAV1.h"
#include "Video/Resources/VideoResourceCUDA.h"
#include "Video/VideoDecoder.h"
#include "Video/VideoPacket.h"

/**
 * The picture AVCodecs' NVDEC decoder copies into: a CUDA array of one byte a sample, as wide as
 * the picture and 3/2 as tall, which holds the NV12 luma rows and then the interleaved chroma
 * rows. NVDEC asks for an NV12 descriptor of the coded size (VideoDecoderNVDEC.cpp ReceiveFrame)
 * and copies GetRawDescriptor's width by height bytes (VideoResourceCUDA.h CreateCopyFromParams),
 * so the raw descriptor names the whole picture; with NV12's own height only the luma would be
 * copied. The array is reused while the size stays the same (TResolvable::Resolve).
 */
class FO3DNvdecHostFrame final : public TResolvableVideoResource<FVideoResourceCUDA>
{
public:
	virtual ~FO3DNvdecHostFrame() override
	{
		Reset();
		DestroyArray();
	}

	/** Copies the NV12 picture to CPU memory, Width bytes a row. False on a CUDA error. */
	bool ReadNv12(TArray64<uint8>& OutBytes) const
	{
		const FVideoResourceCUDA* Resource = Get();
		if (Resource == nullptr || Array == nullptr)
		{
			return false;
		}
		const FVideoDescriptor& Raw = Resource->GetRawDescriptor();
		OutBytes.SetNumUninitialized(static_cast<int64>(Raw.Width) * Raw.Height);
		FCUDAContextScope const ContextGuard(Context);
		// Not FVideoResourceCUDA::ReadData: it leaves the host pitch at 0.
		CUDA_MEMCPY2D Copy = {};
		Copy.srcMemoryType = CU_MEMORYTYPE_ARRAY;
		Copy.srcArray = Array;
		Copy.dstMemoryType = CU_MEMORYTYPE_HOST;
		Copy.dstHost = OutBytes.GetData();
		Copy.dstPitch = Raw.Width;
		Copy.WidthInBytes = Raw.Width;
		Copy.Height = Raw.Height;
		return FCUDAModule::CUDA().cuMemcpy2D(&Copy) == CUDA_SUCCESS;
	}

protected:
	virtual TSharedPtr<FVideoResourceCUDA> TryResolve(TSharedPtr<FAVDevice> const& Device, FVideoDescriptor const& Descriptor) override
	{
		Reset();
		DestroyArray();
		// 8-bit 4:2:0 only (the sender's NVENC encodes AV1 Main, 8-bit); NV12's chroma follows
		// the luma directly only when the height is even.
		if (!Device.IsValid() || !Device->HasContext<FVideoContextCUDA>() || Descriptor.Format != EVideoFormat::NV12
			|| Descriptor.Width == 0 || Descriptor.Height == 0 || (Descriptor.Height % 2) != 0)
		{
			return nullptr;
		}
		Context = Device->GetContext<FVideoContextCUDA>()->Raw;
		const uint32 RawHeight = Descriptor.Height + Descriptor.Height / 2;

		FCUDAContextScope const ContextGuard(Context);
		CUDA_ARRAY_DESCRIPTOR ArrayDesc = {};
		ArrayDesc.Width = Descriptor.Width;
		ArrayDesc.Height = RawHeight;
		ArrayDesc.Format = CU_AD_FORMAT_UNSIGNED_INT8;
		ArrayDesc.NumChannels = 1;
		if (FCUDAModule::CUDA().cuArrayCreate(&Array, &ArrayDesc) != CUDA_SUCCESS)
		{
			Array = nullptr;
			return nullptr;
		}
		// FVideoResourceCUDA does not destroy an array it is given (its destructor frees only
		// what it imported), so this class does.
		// UE 5.9 adds FVideoDescriptor::ColorMatrix and takes it before the raw descriptor; the
		// picture keeps the matrix NVDEC asked for.
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)
		const FVideoDescriptor PictureDescriptor(EVideoFormat::NV12, Descriptor.Width, Descriptor.Height, Descriptor.ColorMatrix,
			FVideoDescriptor(EVideoFormat::R8, Descriptor.Width, RawHeight));
#else
		const FVideoDescriptor PictureDescriptor(EVideoFormat::NV12, Descriptor.Width, Descriptor.Height,
			FVideoDescriptor(EVideoFormat::R8, Descriptor.Width, RawHeight));
#endif
		return MakeShared<FVideoResourceCUDA>(Device.ToSharedRef(), Array, FAVLayout(Descriptor.Width, 0, Descriptor.Width * RawHeight),
			PictureDescriptor);
	}

private:
	void DestroyArray()
	{
		if (Array != nullptr)
		{
			FCUDAContextScope const ContextGuard(Context);
			FCUDAModule::CUDA().cuArrayDestroy(Array);
			Array = nullptr;
		}
	}

	CUarray Array = nullptr;
	CUcontext Context = nullptr;
};

FO3DVideoDecoderNVDEC::FO3DVideoDecoderNVDEC() = default;

FO3DVideoDecoderNVDEC::~FO3DVideoDecoderNVDEC()
{
	CloseSession();
}

bool FO3DVideoDecoderNVDEC::IsAV1Available()
{
	TSharedRef<FAVDevice>& Device = FAVDevice::GetHardwareDevice();
	// NVDEC keeps its first answer per codec in a function-local static (NVDECModule.cpp), and
	// that answer is "no" until the CUDA context is set, so it is not asked before then.
	if (!Device->HasContext<FVideoContextCUDA>())
	{
		return false;
	}
	return FVideoDecoder::IsSupported<FVideoResourceCUDA, FVideoDecoderConfigAV1>(Device, MakeShared<FAVInstance>());
}

bool FO3DVideoDecoderNVDEC::Initialize()
{
	// The AVCodecs decoder is opened at the first keyframe, which carries the sequence header.
	return IsAV1Available();
}

bool FO3DVideoDecoderNVDEC::Decode(const FO3DVideoAccessUnit& AccessUnit, TArray<FO3DDecodedVideoFrame>& OutFrames)
{
	if (AccessUnit.Codec != EO3DVideoCodec::AV1 || AccessUnit.Data.Num() == 0)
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

	// NVDEC's parser copies the data inside SendPacket (cuvidParseVideoData), so the access unit
	// is lent, not copied.
	const FVideoPacket Packet(MakeShareable(const_cast<uint8*>(AccessUnit.Data.GetData()), [](uint8*) {}),
		static_cast<uint64>(AccessUnit.Data.Num()), NextTimestamp++, 0, 0, AccessUnit.bKeyframe);
	FAVResult Result = Decoder->SendPacket(Packet);
	if (Result.IsNotSuccess())
	{
		O3D_CLOG(!bLoggedError, LogO3DVideo, Warning, "NVDEC could not decode AV1 on stream '%ls': %ls", *AccessUnit.StreamLabel, *Result.Message);
		bLoggedError = true;
		// Logged here once; AVCodecs would log every failing frame when the result is destroyed.
		Result.bHandled = true;
		CloseSession();
		return false;
	}

	for (;;)
	{
		FAVResult Received = Decoder->ReceiveFrame(*Picture);
		if (Received.IsNotSuccess())
		{
			Received.bHandled = true;
			if (Received.IsError())
			{
				O3D_CLOG(!bLoggedError, LogO3DVideo, Warning, "NVDEC gave no AV1 picture on stream '%ls': %ls", *AccessUnit.StreamLabel, *Received.Message);
				bLoggedError = true;
				CloseSession();
				return false;
			}
			// PendingInput: nothing more until the next access unit.
			return true;
		}

		TArray64<uint8> Nv12Bytes;
		const FVideoResourceCUDA* Resource = Picture->Get();
		if (Resource == nullptr || !Picture->ReadNv12(Nv12Bytes))
		{
			O3D_CLOG(!bLoggedError, LogO3DVideo, Warning, "Could not copy an NVDEC picture to CPU memory (stream '%ls')", *AccessUnit.StreamLabel);
			bLoggedError = true;
			CloseSession();
			return false;
		}
		// NVDEC's picture is the coded size; the access unit's is the display size.
		O3DVideo::FNv12Picture Nv12;
		Nv12.Data = Nv12Bytes.GetData();
		Nv12.NumBytes = Nv12Bytes.Num();
		Nv12.Pitch = static_cast<int32>(Resource->GetWidth());
		Nv12.PlaneHeight = static_cast<int32>(Resource->GetHeight());
		FO3DDecodedVideoFrame Frame;
		if (!O3DVideo::Nv12ToI420(Nv12, 0, 0, FMath::Min(AccessUnit.Width, Nv12.Pitch), FMath::Min(AccessUnit.Height, Nv12.PlaneHeight), Frame))
		{
			CloseSession();
			return false;
		}
		// No reorder delay (ulMaxDisplayDelay 0, no B-frames from NVENC), so the picture is this
		// access unit's.
		Frame.StreamLabel = AccessUnit.StreamLabel;
		Frame.SubjectName = AccessUnit.SubjectName;
		Frame.SourceGuid = AccessUnit.SourceGuid;
		Frame.CaptureTimeSec = AccessUnit.CaptureTimeSec;
		Frame.Timecode = AccessUnit.Timecode;
		OutFrames.Add(MoveTemp(Frame));
	}
}

bool FO3DVideoDecoderNVDEC::PollFrames(TArray<FO3DDecodedVideoFrame>& OutFrames)
{
	return true;
}

bool FO3DVideoDecoderNVDEC::OpenSession(const FO3DVideoAccessUnit& Keyframe)
{
	// NVDEC's parser configures itself from the sequence header (HandleVideoSequence).
	if (!O3DVideo::HasCodecConfig(EO3DVideoCodec::AV1, Keyframe.Data))
	{
		O3D_LOG(LogO3DVideo, Warning, "AV1 keyframe of stream '%ls' carries no sequence header; waiting for the next keyframe", *Keyframe.StreamLabel);
		return false;
	}
	if (!IsAV1Available())
	{
		return false;
	}
	Decoder = FVideoDecoder::Create<FVideoResourceCUDA>(FAVDevice::GetHardwareDevice(), FVideoDecoderConfigAV1());
	if (!Decoder.IsValid())
	{
		O3D_LOG(LogO3DVideo, Warning, "NVDEC could not open an AV1 decoder for stream '%ls' (%dx%d)", *Keyframe.StreamLabel, Keyframe.Width, Keyframe.Height);
		return false;
	}
	Picture = MakeUnique<FO3DNvdecHostFrame>();
	SessionSize = FIntPoint(Keyframe.Width, Keyframe.Height);
	O3D_LOG(LogO3DVideo, Log, "NVDEC decoder open for stream '%ls': AV1 %dx%d", *Keyframe.StreamLabel, Keyframe.Width, Keyframe.Height);
	return true;
}

void FO3DVideoDecoderNVDEC::CloseSession()
{
	// The decoder first: it may still reference the picture's array.
	Decoder.Reset();
	Picture.Reset();
	SessionSize = FIntPoint::ZeroValue;
}
