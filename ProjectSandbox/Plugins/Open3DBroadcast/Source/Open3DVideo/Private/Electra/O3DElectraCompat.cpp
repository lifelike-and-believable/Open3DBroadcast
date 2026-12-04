// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "Electra/O3DElectraCompat.h"

#include "IElectraCodecFactory.h"
#include "IElectraCodecFactoryModule.h"
#include "IElectraDecoder.h"
#include "Misc/EngineVersionComparison.h"
#include "HAL/IConsoleManager.h"
#include "Modules/ModuleManager.h"
#include "O3DEngineCompat.h"
#include "O3DVideoLogs.h"

#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 8, 0)
#include "CodecTypeFormat.h"
#include "ElectraDecodersUtils.h"
#include "Utils/MPEG/ElectraUtilsMPEGVideo_H264.h"
#endif

namespace
{
	/** The parameter sets as Annex B codec specific data: a start code before each. */
	TArray<uint8> MakeAnnexBCsd(TConstArrayView<uint8> Sps, TConstArrayView<uint8> Pps)
	{
		static constexpr uint8 StartCode[] = { 0x00, 0x00, 0x00, 0x01 };
		TArray<uint8> Csd;
		Csd.Reserve(8 + Sps.Num() + Pps.Num());
		Csd.Append(StartCode, UE_ARRAY_COUNT(StartCode));
		Csd.Append(Sps.GetData(), Sps.Num());
		Csd.Append(StartCode, UE_ARRAY_COUNT(StartCode));
		Csd.Append(Pps.GetData(), Pps.Num());
		return Csd;
	}

	/** Decoder, or nullptr with OutError set when Electra gave none or one that is not a video decoder. */
	TSharedPtr<IElectraDecoder, ESPMode::ThreadSafe> CheckVideoDecoder(TSharedPtr<IElectraDecoder, ESPMode::ThreadSafe> Decoder, const FString& CodecString, FString& OutError)
	{
		if (!Decoder.IsValid())
		{
			OutError = FString::Printf(TEXT("Electra has no decoder for %s"), *CodecString);
			return nullptr;
		}
		if (Decoder->GetType() != IElectraDecoder::EType::Video)
		{
			Decoder->Close();
			OutError = FString::Printf(TEXT("Electra returned a decoder that is not a video decoder for %s"), *CodecString);
			return nullptr;
		}
		return Decoder;
	}
}

TSharedPtr<IElectraDecoder, ESPMode::ThreadSafe> O3DElectraCompat::CreateH264Decoder(const FString& CodecString, TConstArrayView<uint8> Sps, TConstArrayView<uint8> Pps,
	int32 Width, int32 Height, TMap<FString, FVariant>& OutDecodeOptions, FString& OutError)
{
	OutDecodeOptions.Reset();
	// Loaded at PostEngineInit (ElectraCodecs.uplugin); absent in commandlets (RuntimeNoCommandlet).
	IElectraCodecFactoryModule* FactoryModule = FModuleManager::Get().GetModulePtr<IElectraCodecFactoryModule>(TEXT("ElectraCodecFactory"));
	if (FactoryModule == nullptr)
	{
		OutError = TEXT("the ElectraCodecFactory module is not loaded");
		return nullptr;
	}

	// The options as the engine's RTSP decoder passes them (5.8 RTSPMedia RtpDecoder.cpp:298-320):
	// the parameter sets, the stream's size, and CPU output, which keeps each picture's IMFSample
	// reachable through GetPlatformOutputHandle (5.8 VideoDecoderH264_DX.cpp:405, 1227-1262).
	const TArray<uint8> Csd = MakeAnnexBCsd(Sps, Pps);
	OutDecodeOptions.Emplace(TEXT("csd"), FVariant(Csd));
	OutDecodeOptions.Emplace(TEXT("max_width"), FVariant(static_cast<int64>(Width)));
	OutDecodeOptions.Emplace(TEXT("max_height"), FVariant(static_cast<int64>(Height)));
	OutDecodeOptions.Emplace(TEXT("force_cpu_output"), FVariant(static_cast<int64>(1)));

	TMap<FString, FVariant> FormatInfo;
	TSharedPtr<IElectraDecoder, ESPMode::ThreadSafe> Decoder;

#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 8, 0)
	// 5.8 describes the format with Electra::FCodecTypeFormat, which PrepareCodecTypeFormat fills
	// from the RFC 6381 string and the avcC record (5.8 IElectraCodecFactory.h:43-44).
	ElectraDecodersUtil::MPEG::H264::FAVCDecoderConfigurationRecord Record;
	if (!Record.CreateFromCodecSpecificData(Csd))
	{
		OutError = TEXT("the SPS and PPS do not form an avcC record");
		return nullptr;
	}
	OutDecodeOptions.Emplace(TEXT("dcr"), FVariant(Record.GetRawData()));
	Electra::FCodecTypeFormat Format;
	Format.RFC6381 = CodecString;
	Format.DCR = Record.GetRawData();
	if (!ElectraDecodersUtil::PrepareCodecTypeFormat(Format) || !Format.Properties.IsType<Electra::FCodecTypeFormat::FVideo>())
	{
		OutError = FString::Printf(TEXT("Electra does not recognise the format %s"), *CodecString);
		return nullptr;
	}
	const TSharedPtr<IElectraCodecFactory, ESPMode::ThreadSafe> Factory = FactoryModule->GetBestDecoderFactoryForFormat(FormatInfo, Format, OutDecodeOptions);
	if (Factory.IsValid())
	{
		Decoder = Factory->CreateDecoder(Format, OutDecodeOptions);
	}
#else
	// UE 5.7 finds the factory by codec string (5.7 IElectraCodecFactoryModule.h:30,
	// IElectraCodecFactory.h:54). It ignores force_cpu_output; EnableCpuOutput covers that.
	const TSharedPtr<IElectraCodecFactory, ESPMode::ThreadSafe> Factory = FactoryModule->GetBestFactoryForFormat(FormatInfo, CodecString, false, OutDecodeOptions);
	if (Factory.IsValid())
	{
		Decoder = Factory->CreateDecoderForFormat(CodecString, OutDecodeOptions);
	}
#endif

	return CheckVideoDecoder(Decoder, CodecString, OutError);
}

TSharedPtr<IElectraDecoder, ESPMode::ThreadSafe> O3DElectraCompat::CreateAV1Decoder(const FString& CodecString, int32 Width, int32 Height,
	TMap<FString, FVariant>& OutDecodeOptions, FString& OutError)
{
	OutDecodeOptions.Reset();
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 8, 0)
	IElectraCodecFactoryModule* FactoryModule = FModuleManager::Get().GetModulePtr<IElectraCodecFactoryModule>(TEXT("ElectraCodecFactory"));
	if (FactoryModule == nullptr)
	{
		OutError = TEXT("the ElectraCodecFactory module is not loaded");
		return nullptr;
	}
	// The AV1 decoder sizes its output pool from these (5.8 ElectraMediaAV1Decoder.cpp,
	// FVideoDecoderAV1Electra's constructor) and feeds each temporal unit to dav1d as it is, so
	// no configuration record is needed: the codec string's profile, level and bit depth pick
	// the decoder (SupportsDecoding).
	OutDecodeOptions.Emplace(TEXT("max_width"), FVariant(static_cast<int64>(Width)));
	OutDecodeOptions.Emplace(TEXT("max_height"), FVariant(static_cast<int64>(Height)));
	Electra::FCodecTypeFormat Format;
	Format.RFC6381 = CodecString;
	if (!ElectraDecodersUtil::PrepareCodecTypeFormat(Format) || !Format.Properties.IsType<Electra::FCodecTypeFormat::FVideo>())
	{
		OutError = FString::Printf(TEXT("Electra does not recognise the format %s"), *CodecString);
		return nullptr;
	}
	TMap<FString, FVariant> FormatInfo;
	TSharedPtr<IElectraDecoder, ESPMode::ThreadSafe> Decoder;
	const TSharedPtr<IElectraCodecFactory, ESPMode::ThreadSafe> Factory = FactoryModule->GetBestDecoderFactoryForFormat(FormatInfo, Format, OutDecodeOptions);
	if (Factory.IsValid())
	{
		Decoder = Factory->CreateDecoder(Format, OutDecodeOptions);
	}
	return CheckVideoDecoder(Decoder, CodecString, OutError);
#else
	// AV1DecoderElectra arrived in UE 5.8; 5.7 receives AV1 through NVDEC only.
	OutError = TEXT("Electra has no AV1 decoder before UE 5.8");
	return nullptr;
#endif
}

void O3DElectraCompat::EnableCpuOutput()
{
#if !UE_VERSION_NEWER_THAN_OR_EQUAL(5, 8, 0)
	// 5.7's H.264 decoder has no force_cpu_output. Under D3D12 it hands pictures out as GPU
	// buffers with no IMFSample unless this variable is 1 (5.7 VideoDecoderH264_DX.cpp:48-52,
	// 1141-1149, 1260-1268). It is process-wide, so Electra Media Player's H.264 also takes the
	// CPU path on 5.7.
	IConsoleVariable* OldOutputPath = IConsoleManager::Get().FindConsoleVariable(TEXT("Electra.Win.H264UseOldOutputPath"));
	if (OldOutputPath != nullptr && OldOutputPath->GetInt() == 0)
	{
		OldOutputPath->Set(1, ECVF_SetByCode);
		O3D_LOG(LogO3DVideo, Log, "Set Electra.Win.H264UseOldOutputPath=1 so received H.264 decodes to CPU memory (UE 5.7)");
	}
#endif
}
