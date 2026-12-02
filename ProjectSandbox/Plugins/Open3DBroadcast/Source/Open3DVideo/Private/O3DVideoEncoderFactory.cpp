// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoEncoderFactory.h"

#include "AMF/O3DVideoEncoderAMF.h"
#include "LibVpx/O3DVideoEncoderLibVpx.h"
#include "MediaFoundation/O3DVideoEncoderMediaFoundation.h"
#include "Misc/ScopeLock.h"
#include "NVENC/O3DVideoEncoderNVENC.h"
#include "O3DEngineCompat.h"
#include "O3DVideoAccessUnits.h"
#include "O3DVideoLogs.h"
#include "Testing/O3DVideoTesting.h"

namespace
{
	/** A table row for an encoder class with a static IsCodecSupported(EO3DVideoCodec). */
	template <typename TEncoder>
	FO3DVideoEncoderBackendEntry MakeEntry(EO3DVideoEncoderBackend Backend)
	{
		FO3DVideoEncoderBackendEntry Entry;
		Entry.Backend = Backend;
		Entry.IsCodecSupported = [](EO3DVideoCodec Codec) { return TEncoder::IsCodecSupported(Codec); };
		Entry.Create = []() -> TUniquePtr<IO3DVideoEncoder> { return MakeUnique<TEncoder>(); };
		return Entry;
	}
}

TArray<FO3DVideoEncoderBackendEntry> FO3DVideoEncoderFactory::DefaultBackends()
{
	return {
		MakeEntry<FO3DVideoEncoderNVENC>(EO3DVideoEncoderBackend::NVENC),
		MakeEntry<FO3DVideoEncoderAMF>(EO3DVideoEncoderBackend::AMF),
		// After the vendors' own encoders in Auto; the MFT catches Intel and the rest.
		MakeEntry<FO3DVideoEncoderMediaFoundation>(EO3DVideoEncoderBackend::MediaFoundation),
		// Last: the software fallback.
		MakeEntry<FO3DVideoEncoderLibVpx>(EO3DVideoEncoderBackend::LibVpx),
	};
}

FO3DVideoEncoderFactory::FO3DVideoEncoderFactory(TArray<FO3DVideoEncoderBackendEntry> InBackends)
	: Backends(MoveTemp(InBackends))
{
}

TArray<FO3DVideoEncoderCapability> FO3DVideoEncoderFactory::GetCapabilities() const
{
	TArray<FO3DVideoEncoderCapability> Capabilities;
	for (const EO3DVideoCodec Codec : { EO3DVideoCodec::H264, EO3DVideoCodec::AV1, EO3DVideoCodec::VP8, EO3DVideoCodec::VP9 })
	{
		FO3DVideoEncoderCapability Capability;
		Capability.Codec = Codec;
		for (const FO3DVideoEncoderBackendEntry& Entry : Backends)
		{
			if (Entry.IsCodecSupported(Codec))
			{
				Capability.Backends.Add(Entry.Backend);
			}
		}
		if (Capability.Backends.Num() > 0)
		{
			Capabilities.Add(MoveTemp(Capability));
		}
	}
	return Capabilities;
}

TUniquePtr<IO3DVideoEncoder> FO3DVideoEncoderFactory::Create(const FO3DVideoEncoderConfig& Config) const
{
	// ADR 0016 item 3: a picture is 1 to 8192 pixels on each side.
	constexpr int32 MaxDimension = 8192;
	if (Config.Width < 1 || Config.Height < 1 || Config.Width > MaxDimension || Config.Height > MaxDimension)
	{
		return nullptr;
	}
	if (Config.PreferredBackend.IsSet())
	{
		const EO3DVideoEncoderBackend Preferred = Config.PreferredBackend.GetValue();
		const FO3DVideoEncoderBackendEntry* Entry = Backends.FindByPredicate(
			[Preferred](const FO3DVideoEncoderBackendEntry& Candidate) { return Candidate.Backend == Preferred; });
		if (Entry && Entry->IsCodecSupported(Config.Codec))
		{
			return Entry->Create();
		}
		WarnForcedUnavailable(Preferred, Config.Codec);
		return nullptr;
	}
	for (const FO3DVideoEncoderBackendEntry& Entry : Backends)
	{
		if (Entry.IsCodecSupported(Config.Codec))
		{
			return Entry.Create();
		}
	}
	return nullptr;
}

void FO3DVideoEncoderFactory::WarnForcedUnavailable(EO3DVideoEncoderBackend Backend, EO3DVideoCodec Codec) const
{
	const uint16 Key = static_cast<uint16>((static_cast<uint16>(Backend) << 8) | static_cast<uint8>(Codec));
	{
		FScopeLock Lock(&WarnedMutex);
		bool bAlreadyWarned = false;
		WarnedUnavailable.Add(Key, &bAlreadyWarned);
		if (bAlreadyWarned)
		{
			return;
		}
	}
	O3D_LOG(LogO3DVideo, Warning, "The %ls video encoder backend was chosen but cannot encode %ls on this machine; no other backend is tried (set Encoder Backend to Auto to let one be picked)",
		O3DVideo::EncoderBackendName(Backend), O3DVideo::CodecName(Codec));
}

#if WITH_DEV_AUTOMATION_TESTS

FO3DVideoEncoderFactoryPtr FO3DVideoEncoderFactoryTestAccess::MakeFactory(TArray<FO3DVideoEncoderBackendEntry> Backends)
{
	return MakeShared<FO3DVideoEncoderFactory, ESPMode::ThreadSafe>(MoveTemp(Backends));
}

TArray<EO3DVideoEncoderBackend> FO3DVideoEncoderFactoryTestAccess::DefaultBackendOrder()
{
	TArray<EO3DVideoEncoderBackend> Order;
	for (const FO3DVideoEncoderBackendEntry& Entry : FO3DVideoEncoderFactory::DefaultBackends())
	{
		Order.Add(Entry.Backend);
	}
	return Order;
}

bool FO3DVideoEncoderFactoryTestAccess::DefaultBackendSupports(EO3DVideoEncoderBackend Backend, EO3DVideoCodec Codec)
{
	for (const FO3DVideoEncoderBackendEntry& Entry : FO3DVideoEncoderFactory::DefaultBackends())
	{
		if (Entry.Backend == Backend)
		{
			return Entry.IsCodecSupported(Codec);
		}
	}
	return false;
}

#endif // WITH_DEV_AUTOMATION_TESTS
