// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoDecoderBackends.h"

#include "Electra/O3DVideoDecoderElectra.h"
#include "NVDEC/O3DVideoDecoderNVDEC.h"

FO3DAV1DecoderAvailability O3DVideo::ProbeAV1Decoders()
{
	FO3DAV1DecoderAvailability Available;
	Available.bNvdec = FO3DVideoDecoderNVDEC::IsAV1Available();
	Available.bElectra = FO3DVideoDecoderElectra::IsAV1Available();
	return Available;
}

EO3DAV1DecoderBackend O3DVideo::ChooseAV1Decoder(const FO3DAV1DecoderAvailability& Available)
{
	if (Available.bNvdec)
	{
		return EO3DAV1DecoderBackend::NVDEC;
	}
	if (Available.bElectra)
	{
		return EO3DAV1DecoderBackend::Electra;
	}
	return EO3DAV1DecoderBackend::None;
}
