// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "HAL/CriticalSection.h"
#include "O3DVideoEncoder.h"
#include "O3DVideoEncoderBackends.h"

/**
 * Open3DVideo's IO3DVideoEncoderFactory (ADR 0016 item 8), registered on the default
 * FO3DRuntimeContext by the module. It holds an ordered table of backends (DefaultBackends); Create
 * takes the first that supports the config, or only the config's PreferredBackend when one is set.
 * The backends, in table order: NVENC (FO3DVideoEncoderNVENC: H.264 and AV1 on an NVIDIA GPU with a
 * D3D RHI), then AMF (FO3DVideoEncoderAMF: H.264 on an AMD GPU with a D3D RHI), then the Media
 * Foundation hardware H.264 MFT (FO3DVideoEncoderMediaFoundation: Intel Quick Sync and other GPUs
 * whose driver has one), then LibVpx (FO3DVideoEncoderLibVpx: VP8 and VP9 in software, wherever the
 * engine's LibVpxCodecs plugin is loaded). A machine with no hardware H.264 encoder, or a run without
 * a D3D RHI (NullRHI, commandlets), reports VP8 and VP9 only. Any thread.
 */
class FO3DVideoEncoderFactory final : public IO3DVideoEncoderFactory
{
public:
	/** The backends this build has, in the order Auto tries them. */
	static TArray<FO3DVideoEncoderBackendEntry> DefaultBackends();

	explicit FO3DVideoEncoderFactory(TArray<FO3DVideoEncoderBackendEntry> InBackends = DefaultBackends());

	virtual TArray<FO3DVideoEncoderCapability> GetCapabilities() const override;
	virtual TUniquePtr<IO3DVideoEncoder> Create(const FO3DVideoEncoderConfig& Config) const override;

private:
	/** Logs, once per backend and codec, that a forced backend cannot encode the codec here. */
	void WarnForcedUnavailable(EO3DVideoEncoderBackend Backend, EO3DVideoCodec Codec) const;

	const TArray<FO3DVideoEncoderBackendEntry> Backends;

	mutable FCriticalSection WarnedMutex;
	mutable TSet<uint16> WarnedUnavailable;
};
