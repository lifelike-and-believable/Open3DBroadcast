// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Misc/Variant.h"
#include "Templates/SharedPointer.h"

class IElectraDecoder;

/*
 * Creates decoders through Electra's factory API: SupportsDecoding,
 * IElectraCodecFactoryModule::GetBestDecoderFactoryForFormat and
 * CreateDecoder(Electra::FCodecTypeFormat) (5.8 IElectraCodecFactory.h:53,58;
 * IElectraCodecFactoryModule.h:30). Private to Open3DVideo: only this module may depend on Electra
 * (ADR 0016 item 2).
 */
namespace O3DElectraCompat
{
	/**
	 * Creates Electra's best H.264 decoder for a stream (on Windows its Media Foundation decoder;
	 * ElectraDecoders.bDoNotUseD3D12Video keeps the D3D12 decoder out). CodecString is the RFC 6381
	 * string (O3DVideo::H264CodecString), Sps and Pps the parameter sets without start codes,
	 * Width and Height the stream's display size. The decoder is asked for CPU output
	 * (force_cpu_output), so each picture keeps its IMFSample. OutDecodeOptions receives the
	 * options to pass to every DecodeAccessUnit. nullptr, with OutError set, when Electra has no
	 * decoder for the stream. Any thread but the game and render threads (it may load a Media
	 * Foundation transform).
	 */
	TSharedPtr<IElectraDecoder, ESPMode::ThreadSafe> CreateH264Decoder(const FString& CodecString, TConstArrayView<uint8> Sps, TConstArrayView<uint8> Pps,
		int32 Width, int32 Height, TMap<FString, FVariant>& OutDecodeOptions, FString& OutError);

	/**
	 * Creates Electra's AV1 decoder for a stream: the AV1DecoderElectra plugin's dav1d decoder.
	 * nullptr, with OutError set, when Electra has none. CodecString is the RFC 6381
	 * string (O3DVideo::AV1CodecString), Width and Height the stream's display size.
	 * OutDecodeOptions receives the options to pass to every DecodeAccessUnit. Any thread but the
	 * game and render threads.
	 */
	TSharedPtr<IElectraDecoder, ESPMode::ThreadSafe> CreateAV1Decoder(const FString& CodecString, int32 Width, int32 Height,
		TMap<FString, FVariant>& OutDecodeOptions, FString& OutError);
}
