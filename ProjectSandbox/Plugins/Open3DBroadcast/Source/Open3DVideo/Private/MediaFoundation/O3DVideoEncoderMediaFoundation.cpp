// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "MediaFoundation/O3DVideoEncoderMediaFoundation.h"

#include "Containers/Map.h"
#include "DynamicRHI.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/Optional.h"
#include "Misc/ScopeLock.h"
#include "O3DEngineCompat.h"
#include "O3DVideoAccessUnits.h"
#include "O3DVideoLogs.h"
#include "O3DVideoMediaFoundation.h"
#include "RHIResources.h"
#include "Testing/O3DVideoTesting.h"

#include "Windows/AllowWindowsPlatformTypes.h"
// As MoviePipelineMP4Encoder.cpp includes Media Foundation and the codec API.
THIRD_PARTY_INCLUDES_START
#include <windows.h>
#include <objbase.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mftransform.h>
#include <codecapi.h>
#include <strmif.h>
THIRD_PARTY_INCLUDES_END
#include "Microsoft/COMPointer.h"
#include "Windows/HideWindowsPlatformTypes.h"

static_assert(O3DVideo::MftEnumFlagHardware == static_cast<uint32>(MFT_ENUM_FLAG_HARDWARE), "O3DVideoMediaFoundation.h mirrors mfapi.h");
static_assert(O3DVideo::MftRateControlCbr == static_cast<uint32>(eAVEncCommonRateControlMode_CBR), "O3DVideoMediaFoundation.h mirrors codecapi.h");
static_assert(O3DVideo::MftRateControlPeakConstrainedVbr == static_cast<uint32>(eAVEncCommonRateControlMode_PeakConstrainedVBR), "O3DVideoMediaFoundation.h mirrors codecapi.h");
static_assert(O3DVideo::MftH264ProfileMain == static_cast<uint32>(eAVEncH264VProfile_Main), "O3DVideoMediaFoundation.h mirrors codecapi.h");

namespace
{
	/** How long Encode waits for the MFT (an input request, a free surface, the colour conversion) before it reports an error. */
	constexpr double StallTimeoutSec = 0.25;
	/** NV12 surfaces the MFT may hold at once; Encode reuses one only after its frame came out. */
	constexpr int32 NumInputSurfaces = 4;
	/** Opened capture textures kept; the capture has three (UO3DSenderVideoCaptureComponent::MaxFramesInFlight). */
	constexpr int32 MaxOpenedTextures = 8;
	/** Media Foundation time unit: 100 ns. */
	constexpr int64 MfTicksPerSecond = 10000000;

	/** The private-data key under which a session tags the RHI textures it has opened (see GetInputView). */
	const GUID OpenedTextureTagGuid = { 0x7d3a1f6e, 0x2c48, 0x4b9a, { 0x9e, 0x51, 0x6f, 0x0b, 0x8c, 0x2d, 0x4a, 0x13 } };

	FString HResultText(HRESULT Result)
	{
		return FString::Printf(TEXT("0x%08X"), static_cast<uint32>(Result));
	}

	void WaitBriefly()
	{
		FPlatformProcess::SleepNoStats(0.001f);
	}

	/**
	 * COM on the calling thread for the length of one call into Media Foundation, in the
	 * multithreaded apartment, since the encoder's calls may come from different threads (libwebrtc's
	 * create and encode callbacks). A thread already in a single-threaded apartment (the game
	 * thread asking for capabilities) keeps it: the MF objects used here are free-threaded.
	 */
	class FScopedComApartment
	{
	public:
		FScopedComApartment()
			: bInitialized(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
		{
		}
		~FScopedComApartment()
		{
			if (bInitialized)
			{
				CoUninitialize();
			}
		}

	private:
		const bool bInitialized;
	};

	/** MFStartup for as long as this lives (counted by Media Foundation). */
	class FScopedMediaFoundation
	{
	public:
		FScopedMediaFoundation()
			: bStarted(SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)))
		{
		}
		~FScopedMediaFoundation()
		{
			if (bStarted)
			{
				MFShutdown();
			}
		}
		bool IsStarted() const { return bStarted; }

	private:
		const bool bStarted;
	};

	/**
	 * mfplat.dll is delay-loaded (Open3DVideo.Build.cs), so a Windows N edition without the Media
	 * Feature Pack still loads the module; nothing here calls into it unless this is true.
	 */
	bool IsMediaFoundationPresent()
	{
		static const bool bPresent = FPlatformProcess::GetDllHandle(TEXT("mfplat.dll")) != nullptr;
		return bPresent;
	}

	bool GetAdapterByLuid(const LUID& Luid, TComPtr<IDXGIAdapter>& OutAdapter, DXGI_ADAPTER_DESC& OutDesc)
	{
		TComPtr<IDXGIFactory4> Factory;
		if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&Factory))) || FAILED(Factory->EnumAdapterByLuid(Luid, IID_PPV_ARGS(&OutAdapter))))
		{
			return false;
		}
		return SUCCEEDED(OutAdapter->GetDesc(&OutDesc));
	}

	/** The DXGI adapter the RHI renders on. False without a D3D11 or D3D12 RHI (NullRHI, commandlets). */
	bool GetRhiAdapter(TComPtr<IDXGIAdapter>& OutAdapter, DXGI_ADAPTER_DESC& OutDesc)
	{
		if (!GDynamicRHI)
		{
			return false;
		}
		const ERHIInterfaceType InterfaceType = RHIGetInterfaceType();
		if (InterfaceType != ERHIInterfaceType::D3D12 && InterfaceType != ERHIInterfaceType::D3D11)
		{
			return false;
		}
		void* const NativeDevice = GDynamicRHI->RHIGetNativeDevice();
		if (!NativeDevice)
		{
			return false;
		}
		if (InterfaceType == ERHIInterfaceType::D3D12)
		{
			return GetAdapterByLuid(static_cast<ID3D12Device*>(NativeDevice)->GetAdapterLuid(), OutAdapter, OutDesc);
		}
		TComPtr<IDXGIDevice> DxgiDevice;
		TComPtr<IDXGIAdapter> Adapter;
		DXGI_ADAPTER_DESC Desc;
		if (FAILED(static_cast<ID3D11Device*>(NativeDevice)->QueryInterface(IID_PPV_ARGS(&DxgiDevice)))
			|| FAILED(DxgiDevice->GetAdapter(&Adapter)) || FAILED(Adapter->GetDesc(&Desc)))
		{
			return false;
		}
		return GetAdapterByLuid(Desc.AdapterLuid, OutAdapter, OutDesc);
	}

	FString GetStringAttribute(IMFAttributes* Attributes, REFGUID Key)
	{
		WCHAR* Value = nullptr;
		UINT32 Length = 0;
		if (FAILED(Attributes->GetAllocatedString(Key, &Value, &Length)) || !Value)
		{
			return FString();
		}
		FString Result(Value);
		CoTaskMemFree(Value);
		return Result;
	}

	/**
	 * The hardware H.264 encoder MFTs the backend may use on an adapter of VendorId, best first
	 * (O3DVideo::SelectHardwareH264Encoders), with their names. NV12 input: the video processor
	 * converts to it, and every hardware encoder MFT takes it. Needs MFStartup.
	 */
	TArray<TComPtr<IMFActivate>> FindHardwareH264Encoders(uint32 VendorId, TArray<FString>& OutNames)
	{
		OutNames.Reset();
		MFT_REGISTER_TYPE_INFO InputType = { MFMediaType_Video, MFVideoFormat_NV12 };
		MFT_REGISTER_TYPE_INFO OutputType = { MFMediaType_Video, MFVideoFormat_H264 };
		IMFActivate** Activates = nullptr;
		UINT32 NumActivates = 0;
		if (FAILED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, &InputType, &OutputType, &Activates, &NumActivates)))
		{
			return {};
		}

		TArray<TComPtr<IMFActivate>> All;
		TArray<FO3DMftEncoderCandidate> Candidates;
		for (UINT32 Index = 0; Index < NumActivates; ++Index)
		{
			TComPtr<IMFActivate>& Activate = All.AddDefaulted_GetRef();
			// MFTEnumEx's reference, released with the array entry.
			Activate.Attach(Activates[Index]);

			FO3DMftEncoderCandidate& Candidate = Candidates.AddDefaulted_GetRef();
			Candidate.FriendlyName = GetStringAttribute(Activate, MFT_FRIENDLY_NAME_Attribute);
			GUID Clsid;
			if (SUCCEEDED(Activate->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &Clsid)))
			{
				WCHAR ClsidText[64] = {};
				if (StringFromGUID2(Clsid, ClsidText, UE_ARRAY_COUNT(ClsidText)) > 0)
				{
					Candidate.Clsid = ClsidText;
				}
			}
			Candidate.EnumFlags = MFGetAttributeUINT32(Activate, MF_TRANSFORM_FLAGS_Attribute, 0);
			UINT32 UrlLength = 0;
			Candidate.bHasHardwareUrl = SUCCEEDED(Activate->GetStringLength(MFT_ENUM_HARDWARE_URL_Attribute, &UrlLength));
			Candidate.VendorId = GetStringAttribute(Activate, MFT_ENUM_HARDWARE_VENDOR_ID_Attribute);
		}
		CoTaskMemFree(Activates);

		TArray<TComPtr<IMFActivate>> Selected;
		for (const int32 Index : O3DVideo::SelectHardwareH264Encoders(Candidates, VendorId))
		{
			Selected.Add(All[Index]);
			OutNames.Add(Candidates[Index].FriendlyName.IsEmpty() ? Candidates[Index].Clsid : Candidates[Index].FriendlyName);
		}
		return Selected;
	}

	HRESULT SetCodecValue(ICodecAPI* CodecApi, const GUID& Property, uint32 Value)
	{
		VARIANT Variant = {};
		Variant.vt = VT_UI4;
		Variant.ulVal = Value;
		return CodecApi->SetValue(&Property, &Variant);
	}

	HRESULT SetCodecBool(ICodecAPI* CodecApi, const GUID& Property, bool bValue)
	{
		VARIANT Variant = {};
		Variant.vt = VT_BOOL;
		Variant.boolVal = bValue ? VARIANT_TRUE : VARIANT_FALSE;
		return CodecApi->SetValue(&Property, &Variant);
	}
}

/**
 * One open hardware H.264 encoder MFT and the D3D11 device it encodes on: the colour conversion,
 * the NV12 surfaces, and the asynchronous MFT's event loop. Not thread-safe; one caller at a time.
 */
class FO3DMftH264Session
{
public:
	~FO3DMftH264Session();

	/** Opens Activate's MFT on a new D3D11 device of Adapter. False, with OutError, when it cannot. */
	bool Open(IDXGIAdapter* Adapter, IMFActivate* Activate, const FO3DMftH264Settings& InSettings, FString& OutError);

	ID3D11Device* GetDevice() const { return Device.Get(); }

	/** A video processor input view of a BGRA texture of GetDevice(). */
	bool CreateInputView(ID3D11Texture2D* Texture, TComPtr<ID3D11VideoProcessorInputView>& OutView) const;

	/**
	 * The input view of an RHI texture (FRHITexture::GetNativeResource of a D3D12 or D3D11 RHI,
	 * created Shared), opened on this session's device the first time it is seen.
	 */
	bool GetInputView(void* NativeResource, bool bD3D12, TComPtr<ID3D11VideoProcessorInputView>& OutView, FString& OutError);

	/**
	 * Converts Input to NV12 and gives it to the MFT, then appends what the MFT has produced:
	 * normally this frame's access unit, after a wait of up to two frame intervals. Width and
	 * Height are the size the access units report.
	 */
	bool Encode(ID3D11VideoProcessorInputView* Input, double CaptureTimeSec, int32 Width, int32 Height, bool bKeyframe, TArray<FO3DVideoAccessUnit>& OutAccessUnits, FString& OutError);

	/** Handles what the MFT has signalled so far, without waiting. */
	bool PumpEvents(TArray<FO3DVideoAccessUnit>& OutAccessUnits, FString& OutError);

	/** New mean bitrate and frame rate from SetRates. */
	void ApplyRates(const FO3DMftH264Settings& NewSettings, double FrameRate);

private:
	struct FInputSurface
	{
		TComPtr<ID3D11Texture2D> Texture;
		TComPtr<ID3D11VideoProcessorOutputView> View;
		TComPtr<IMFSample> Sample;
		bool bBusy = false;
	};

	/** A frame given to the MFT whose access unit has not come out yet. */
	struct FPendingFrame
	{
		int64 SampleTime = 0;
		double CaptureTimeSec = 0.0;
		int32 Width = 0;
		int32 Height = 0;
		int32 Surface = 0;
	};

	struct FOpenedTexture
	{
		TComPtr<ID3D11Texture2D> Texture;
		TComPtr<ID3D11VideoProcessorInputView> View;
	};

	bool OpenDevice(IDXGIAdapter* Adapter, FString& OutError);
	bool OpenTransform(IMFActivate* Activate, FString& OutError);
	void ApplyCodecSettings();
	bool SetMediaTypes(FString& OutError);
	bool CreateConverter(FString& OutError);
	bool ProcessOneOutput(TArray<FO3DVideoAccessUnit>& OutAccessUnits, FString& OutError);
	bool RenegotiateOutput(FString& OutError);
	void ReadSequenceHeader();
	bool HasPendingSample(int64 SampleTime) const;

	// Declared first, so Media Foundation shuts down after everything else here is released.
	TOptional<FScopedMediaFoundation> MediaFoundation;

	FO3DMftH264Settings Settings;
	int64 FrameDuration = MfTicksPerSecond / 30;
	int64 NextSampleTime = 0;

	TComPtr<ID3D11Device> Device;
	TComPtr<ID3D11DeviceContext> Context;
	TComPtr<ID3D11VideoDevice> VideoDevice;
	TComPtr<ID3D11VideoContext> VideoContext;
	TComPtr<ID3D11VideoProcessorEnumerator> ProcessorEnumerator;
	TComPtr<ID3D11VideoProcessor> Processor;
	TComPtr<ID3D11Query> ConversionDone;
	UINT ResetToken = 0;
	TComPtr<IMFDXGIDeviceManager> DeviceManager;

	TComPtr<IMFActivate> Activate;
	TComPtr<IMFTransform> Transform;
	TComPtr<IMFMediaEventGenerator> Events;
	TComPtr<ICodecAPI> CodecApi;
	DWORD InputStreamId = 0;
	DWORD OutputStreamId = 0;
	bool bMftProvidesSamples = true;
	DWORD OutputBufferSize = 0;
	bool bStreaming = false;

	/** METransformNeedInput events not yet answered with ProcessInput. */
	int32 InputRequests = 0;
	TArray<FInputSurface> Surfaces;
	TArray<FPendingFrame> Pending;
	/** The last SPS and PPS seen (O3DVideo::PrepareMftH264AccessUnit). */
	TArray<uint8> ParameterSets;

	TMap<uint64, FOpenedTexture> OpenedTextures;
};

FO3DMftH264Session::~FO3DMftH264Session()
{
	FScopedComApartment Com;
	if (Transform && bStreaming)
	{
		Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
	}
	OpenedTextures.Empty();
	Surfaces.Empty();
	Events.Reset();
	CodecApi.Reset();
	Transform.Reset();
	// An asynchronous MFT is shut down through the object that created it before it goes (MFT docs, "Asynchronous MFTs").
	if (Activate)
	{
		Activate->ShutdownObject();
	}
	Activate.Reset();
	DeviceManager.Reset();
	ConversionDone.Reset();
	Processor.Reset();
	ProcessorEnumerator.Reset();
	VideoContext.Reset();
	VideoDevice.Reset();
	Context.Reset();
	Device.Reset();
	MediaFoundation.Reset();
}

bool FO3DMftH264Session::Open(IDXGIAdapter* Adapter, IMFActivate* InActivate, const FO3DMftH264Settings& InSettings, FString& OutError)
{
	Settings = InSettings;
	FrameDuration = FMath::Max<int64>(1, MfTicksPerSecond * Settings.FrameRateDenominator / FMath::Max<uint32>(1, Settings.FrameRateNumerator));
	MediaFoundation.Emplace();
	if (!MediaFoundation->IsStarted())
	{
		OutError = TEXT("MFStartup failed");
		return false;
	}
	if (!OpenDevice(Adapter, OutError) || !OpenTransform(InActivate, OutError))
	{
		return false;
	}
	ApplyCodecSettings();
	if (!SetMediaTypes(OutError) || !CreateConverter(OutError))
	{
		return false;
	}
	HRESULT Result = Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
	if (SUCCEEDED(Result))
	{
		Result = Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
	}
	if (FAILED(Result))
	{
		OutError = FString::Printf(TEXT("the MFT would not start streaming (%ls)"), *HResultText(Result));
		return false;
	}
	bStreaming = true;
	return true;
}

bool FO3DMftH264Session::OpenDevice(IDXGIAdapter* Adapter, FString& OutError)
{
	// Our own device, not the RHI's: the MFT locks and uses it from its own threads, which must
	// never contend with the renderer.
	const D3D_FEATURE_LEVEL FeatureLevels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
	HRESULT Result = D3D11CreateDevice(Adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
		D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
		FeatureLevels, UE_ARRAY_COUNT(FeatureLevels), D3D11_SDK_VERSION, &Device, nullptr, &Context);
	if (FAILED(Result))
	{
		OutError = FString::Printf(TEXT("D3D11CreateDevice failed (%ls)"), *HResultText(Result));
		return false;
	}
	TComPtr<ID3D11Multithread> Multithread;
	if (FAILED(Context->QueryInterface(IID_PPV_ARGS(&Multithread))))
	{
		OutError = TEXT("the D3D11 device has no ID3D11Multithread");
		return false;
	}
	// The MFT's threads and Encode share the device (IMFDXGIDeviceManager requires this).
	Multithread->SetMultithreadProtected(TRUE);
	if (FAILED(Device->QueryInterface(IID_PPV_ARGS(&VideoDevice))) || FAILED(Context->QueryInterface(IID_PPV_ARGS(&VideoContext))))
	{
		OutError = TEXT("the D3D11 device has no video support");
		return false;
	}
	Result = MFCreateDXGIDeviceManager(&ResetToken, &DeviceManager);
	if (SUCCEEDED(Result))
	{
		Result = DeviceManager->ResetDevice(Device, ResetToken);
	}
	if (FAILED(Result))
	{
		OutError = FString::Printf(TEXT("the DXGI device manager failed (%ls)"), *HResultText(Result));
		return false;
	}
	const D3D11_QUERY_DESC QueryDesc = { D3D11_QUERY_EVENT, 0 };
	Result = Device->CreateQuery(&QueryDesc, &ConversionDone);
	if (FAILED(Result))
	{
		OutError = FString::Printf(TEXT("CreateQuery failed (%ls)"), *HResultText(Result));
		return false;
	}
	return true;
}

bool FO3DMftH264Session::OpenTransform(IMFActivate* InActivate, FString& OutError)
{
	Activate = InActivate;
	HRESULT Result = Activate->ActivateObject(IID_PPV_ARGS(&Transform));
	if (FAILED(Result))
	{
		OutError = FString::Printf(TEXT("ActivateObject failed (%ls)"), *HResultText(Result));
		return false;
	}
	TComPtr<IMFAttributes> Attributes;
	if (FAILED(Transform->GetAttributes(&Attributes)))
	{
		OutError = TEXT("the MFT has no attributes");
		return false;
	}
	// Hardware MFTs are asynchronous; the event loop in Encode drives only that model.
	if (!MFGetAttributeUINT32(Attributes, MF_TRANSFORM_ASYNC, FALSE))
	{
		OutError = TEXT("the MFT is not asynchronous");
		return false;
	}
	Result = Attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
	if (FAILED(Result))
	{
		OutError = FString::Printf(TEXT("MF_TRANSFORM_ASYNC_UNLOCK was refused (%ls)"), *HResultText(Result));
		return false;
	}
	if (!MFGetAttributeUINT32(Attributes, MF_SA_D3D11_AWARE, FALSE))
	{
		OutError = TEXT("the MFT does not take D3D11 surfaces");
		return false;
	}
	Attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
	Result = Transform->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(DeviceManager.Get()));
	if (FAILED(Result))
	{
		OutError = FString::Printf(TEXT("the MFT refused the D3D11 device (%ls)"), *HResultText(Result));
		return false;
	}
	if (FAILED(Transform->QueryInterface(IID_PPV_ARGS(&Events))) || FAILED(Transform->QueryInterface(IID_PPV_ARGS(&CodecApi))))
	{
		OutError = TEXT("the MFT has no event generator or codec API");
		return false;
	}
	Result = Transform->GetStreamIDs(1, &InputStreamId, 1, &OutputStreamId);
	if (Result == E_NOTIMPL)
	{
		// Fixed stream counts: the IDs are 0 (IMFTransform::GetStreamIDs).
		InputStreamId = 0;
		OutputStreamId = 0;
	}
	else if (FAILED(Result))
	{
		OutError = FString::Printf(TEXT("GetStreamIDs failed (%ls)"), *HResultText(Result));
		return false;
	}
	return true;
}

void FO3DMftH264Session::ApplyCodecSettings()
{
	// Before the media types: some MFTs fix their rate control when the output type is set.
	TArray<const TCHAR*> Refused;
	if (FAILED(SetCodecValue(CodecApi, CODECAPI_AVEncCommonRateControlMode, Settings.RateControlMode)))
	{
		Refused.Add(TEXT("rate control mode"));
	}
	if (FAILED(SetCodecValue(CodecApi, CODECAPI_AVEncCommonMeanBitRate, Settings.MeanBitrateBps)))
	{
		Refused.Add(TEXT("mean bitrate"));
	}
	if (Settings.MaxBitrateBps > 0 && FAILED(SetCodecValue(CodecApi, CODECAPI_AVEncCommonMaxBitRate, Settings.MaxBitrateBps)))
	{
		Refused.Add(TEXT("max bitrate"));
	}
	if (Settings.GopSizeFrames > 0 && FAILED(SetCodecValue(CodecApi, CODECAPI_AVEncMPVGOPSize, Settings.GopSizeFrames)))
	{
		Refused.Add(TEXT("GOP size"));
	}
	if (FAILED(SetCodecValue(CodecApi, CODECAPI_AVEncMPVDefaultBPictureCount, Settings.BPictureCount)))
	{
		Refused.Add(TEXT("B-frame count"));
	}
	if (FAILED(SetCodecBool(CodecApi, CODECAPI_AVLowLatencyMode, Settings.bLowLatency)))
	{
		Refused.Add(TEXT("low latency mode"));
	}
	O3D_CLOG(Refused.Num() > 0, LogO3DVideo, Warning, "The Media Foundation H.264 encoder ignores these settings and uses its own: %ls",
		*FString::Join(Refused, TEXT(", ")));
}

bool FO3DMftH264Session::SetMediaTypes(FString& OutError)
{
	// Output first: an encoder MFT offers input types only once it knows its output (H.264 encoder MFT docs).
	TComPtr<IMFMediaType> Output;
	HRESULT Result = MFCreateMediaType(&Output);
	if (SUCCEEDED(Result))
	{
		Output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
		Output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
		Output->SetUINT32(MF_MT_AVG_BITRATE, Settings.MeanBitrateBps);
		MFSetAttributeSize(Output, MF_MT_FRAME_SIZE, Settings.Width, Settings.Height);
		MFSetAttributeRatio(Output, MF_MT_FRAME_RATE, Settings.FrameRateNumerator, Settings.FrameRateDenominator);
		MFSetAttributeRatio(Output, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
		Output->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
		Output->SetUINT32(MF_MT_MPEG2_PROFILE, Settings.Profile);
		Result = Transform->SetOutputType(OutputStreamId, Output, 0);
	}
	if (FAILED(Result))
	{
		OutError = FString::Printf(TEXT("the H.264 output type was refused at %ux%u (%ls)"), Settings.Width, Settings.Height, *HResultText(Result));
		return false;
	}

	bool bInputSet = false;
	for (DWORD TypeIndex = 0; !bInputSet; ++TypeIndex)
	{
		TComPtr<IMFMediaType> Input;
		if (FAILED(Transform->GetInputAvailableType(InputStreamId, TypeIndex, &Input)))
		{
			break;
		}
		GUID Subtype;
		if (FAILED(Input->GetGUID(MF_MT_SUBTYPE, &Subtype)) || Subtype != MFVideoFormat_NV12)
		{
			continue;
		}
		MFSetAttributeSize(Input, MF_MT_FRAME_SIZE, Settings.Width, Settings.Height);
		MFSetAttributeRatio(Input, MF_MT_FRAME_RATE, Settings.FrameRateNumerator, Settings.FrameRateDenominator);
		Input->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
		bInputSet = SUCCEEDED(Transform->SetInputType(InputStreamId, Input, 0));
	}
	if (!bInputSet)
	{
		OutError = TEXT("the MFT takes no NV12 input at this size");
		return false;
	}

	MFT_OUTPUT_STREAM_INFO StreamInfo = {};
	Result = Transform->GetOutputStreamInfo(OutputStreamId, &StreamInfo);
	if (FAILED(Result))
	{
		OutError = FString::Printf(TEXT("GetOutputStreamInfo failed (%ls)"), *HResultText(Result));
		return false;
	}
	bMftProvidesSamples = (StreamInfo.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
	OutputBufferSize = FMath::Max<DWORD>(StreamInfo.cbSize, Settings.Width * Settings.Height * 3 / 2);
	ReadSequenceHeader();
	return true;
}

bool FO3DMftH264Session::CreateConverter(FString& OutError)
{
	D3D11_VIDEO_PROCESSOR_CONTENT_DESC ContentDesc = {};
	ContentDesc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
	ContentDesc.InputFrameRate = { Settings.FrameRateNumerator, Settings.FrameRateDenominator };
	ContentDesc.InputWidth = Settings.Width;
	ContentDesc.InputHeight = Settings.Height;
	ContentDesc.OutputFrameRate = { Settings.FrameRateNumerator, Settings.FrameRateDenominator };
	ContentDesc.OutputWidth = Settings.Width;
	ContentDesc.OutputHeight = Settings.Height;
	ContentDesc.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;
	HRESULT Result = VideoDevice->CreateVideoProcessorEnumerator(&ContentDesc, &ProcessorEnumerator);
	if (SUCCEEDED(Result))
	{
		Result = VideoDevice->CreateVideoProcessor(ProcessorEnumerator, 0, &Processor);
	}
	UINT BgraSupport = 0;
	UINT Nv12Support = 0;
	if (FAILED(Result)
		|| FAILED(ProcessorEnumerator->CheckVideoProcessorFormat(DXGI_FORMAT_B8G8R8A8_UNORM, &BgraSupport))
		|| FAILED(ProcessorEnumerator->CheckVideoProcessorFormat(DXGI_FORMAT_NV12, &Nv12Support))
		|| !(BgraSupport & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT) || !(Nv12Support & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT))
	{
		OutError = FString::Printf(TEXT("the GPU's video processor cannot convert BGRA to NV12 (%ls)"), *HResultText(Result));
		return false;
	}

	// Full-range RGB in, BT.709 limited range out: the matrix the receivers convert back with (O3DVideoPixels.h).
	D3D11_VIDEO_PROCESSOR_COLOR_SPACE InputSpace = {};
	InputSpace.RGB_Range = 0;
	D3D11_VIDEO_PROCESSOR_COLOR_SPACE OutputSpace = {};
	OutputSpace.YCbCr_Matrix = 1;
	OutputSpace.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
	VideoContext->VideoProcessorSetStreamColorSpace(Processor, 0, &InputSpace);
	VideoContext->VideoProcessorSetOutputColorSpace(Processor, &OutputSpace);
	VideoContext->VideoProcessorSetStreamFrameFormat(Processor, 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
	VideoContext->VideoProcessorSetStreamAutoProcessingMode(Processor, 0, FALSE);
	// The capture's texture may be larger than the picture, and an odd picture loses its last row or column.
	const RECT Rect = { 0, 0, static_cast<LONG>(Settings.Width), static_cast<LONG>(Settings.Height) };
	VideoContext->VideoProcessorSetStreamSourceRect(Processor, 0, TRUE, &Rect);
	VideoContext->VideoProcessorSetStreamDestRect(Processor, 0, TRUE, &Rect);
	VideoContext->VideoProcessorSetOutputTargetRect(Processor, TRUE, &Rect);

	for (int32 Index = 0; Index < NumInputSurfaces; ++Index)
	{
		FInputSurface& Surface = Surfaces.AddDefaulted_GetRef();
		D3D11_TEXTURE2D_DESC TextureDesc = {};
		TextureDesc.Width = Settings.Width;
		TextureDesc.Height = Settings.Height;
		TextureDesc.MipLevels = 1;
		TextureDesc.ArraySize = 1;
		TextureDesc.Format = DXGI_FORMAT_NV12;
		TextureDesc.SampleDesc.Count = 1;
		TextureDesc.Usage = D3D11_USAGE_DEFAULT;
		TextureDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
		Result = Device->CreateTexture2D(&TextureDesc, nullptr, &Surface.Texture);

		D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ViewDesc = {};
		ViewDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
		ViewDesc.Texture2D.MipSlice = 0;
		if (SUCCEEDED(Result))
		{
			Result = VideoDevice->CreateVideoProcessorOutputView(Surface.Texture, ProcessorEnumerator, &ViewDesc, &Surface.View);
		}
		TComPtr<IMFMediaBuffer> Buffer;
		if (SUCCEEDED(Result))
		{
			Result = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), Surface.Texture, 0, FALSE, &Buffer);
		}
		if (SUCCEEDED(Result))
		{
			// Some MFTs read the buffer's current length, which a new DXGI buffer leaves at 0.
			TComPtr<IMF2DBuffer> Buffer2D;
			DWORD Length = 0;
			if (SUCCEEDED(Buffer->QueryInterface(IID_PPV_ARGS(&Buffer2D))) && SUCCEEDED(Buffer2D->GetContiguousLength(&Length)))
			{
				Buffer->SetCurrentLength(Length);
			}
			Result = MFCreateSample(&Surface.Sample);
		}
		if (SUCCEEDED(Result))
		{
			Result = Surface.Sample->AddBuffer(Buffer);
		}
		if (FAILED(Result))
		{
			OutError = FString::Printf(TEXT("could not create the NV12 surfaces (%ls)"), *HResultText(Result));
			return false;
		}
	}
	return true;
}

bool FO3DMftH264Session::CreateInputView(ID3D11Texture2D* Texture, TComPtr<ID3D11VideoProcessorInputView>& OutView) const
{
	OutView.Reset();
	D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ViewDesc = {};
	ViewDesc.FourCC = 0;
	ViewDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
	ViewDesc.Texture2D.MipSlice = 0;
	ViewDesc.Texture2D.ArraySlice = 0;
	return SUCCEEDED(VideoDevice->CreateVideoProcessorInputView(Texture, ProcessorEnumerator, &ViewDesc, &OutView));
}

bool FO3DMftH264Session::GetInputView(void* NativeResource, bool bD3D12, TComPtr<ID3D11VideoProcessorInputView>& OutView, FString& OutError)
{
	if (!NativeResource)
	{
		OutError = TEXT("the frame's texture has no native resource");
		return false;
	}
	// The capture's few textures are opened once each. A texture is recognised by a tag written
	// into its private data, not by its address, which a texture created later may reuse.
	uint64 Tag = 0;
	UINT TagSize = sizeof(Tag);
	const HRESULT TagResult = bD3D12
		? static_cast<ID3D12Resource*>(NativeResource)->GetPrivateData(OpenedTextureTagGuid, &TagSize, &Tag)
		: static_cast<ID3D11Resource*>(NativeResource)->GetPrivateData(OpenedTextureTagGuid, &TagSize, &Tag);
	if (SUCCEEDED(TagResult) && TagSize == sizeof(Tag))
	{
		if (const FOpenedTexture* Opened = OpenedTextures.Find(Tag))
		{
			OutView = Opened->View;
			return true;
		}
	}

	FOpenedTexture Opened;
	HRESULT Result = S_OK;
	if (bD3D12)
	{
		// An NT handle per resource, closed once opened (VideoEncoderInput.cpp, SetTexture for D3D12).
		ID3D12Resource* const Resource = static_cast<ID3D12Resource*>(NativeResource);
		TComPtr<ID3D12Device> Owner;
		TComPtr<ID3D11Device1> Device1;
		HANDLE Handle = nullptr;
		Result = Resource->GetDevice(IID_PPV_ARGS(&Owner));
		if (SUCCEEDED(Result))
		{
			Result = Owner->CreateSharedHandle(Resource, nullptr, GENERIC_ALL, nullptr, &Handle);
		}
		if (SUCCEEDED(Result))
		{
			Result = Device->QueryInterface(IID_PPV_ARGS(&Device1));
		}
		if (SUCCEEDED(Result))
		{
			Result = Device1->OpenSharedResource1(Handle, IID_PPV_ARGS(&Opened.Texture));
		}
		if (Handle)
		{
			CloseHandle(Handle);
		}
	}
	else
	{
		// The D3D11 RHI's Shared textures have a legacy handle, which is not closed (VideoEncoderInput.cpp, SetTexture for D3D11).
		TComPtr<IDXGIResource> DxgiResource;
		HANDLE Handle = nullptr;
		Result = static_cast<ID3D11Resource*>(NativeResource)->QueryInterface(IID_PPV_ARGS(&DxgiResource));
		if (SUCCEEDED(Result))
		{
			Result = DxgiResource->GetSharedHandle(&Handle);
		}
		if (SUCCEEDED(Result))
		{
			Result = Device->OpenSharedResource(Handle, IID_PPV_ARGS(&Opened.Texture));
		}
	}
	if (FAILED(Result) || !CreateInputView(Opened.Texture, Opened.View))
	{
		OutError = FString::Printf(TEXT("could not open the capture texture on the encoder's device (%ls); it must be created Shared"), *HResultText(Result));
		return false;
	}

	static std::atomic<uint64> NextTag{ 1 };
	Tag = NextTag.fetch_add(1, std::memory_order_relaxed);
	if (bD3D12)
	{
		static_cast<ID3D12Resource*>(NativeResource)->SetPrivateData(OpenedTextureTagGuid, sizeof(Tag), &Tag);
	}
	else
	{
		static_cast<ID3D11Resource*>(NativeResource)->SetPrivateData(OpenedTextureTagGuid, sizeof(Tag), &Tag);
	}
	if (OpenedTextures.Num() >= MaxOpenedTextures)
	{
		OpenedTextures.Empty();
	}
	OutView = Opened.View;
	OpenedTextures.Add(Tag, MoveTemp(Opened));
	return true;
}

bool FO3DMftH264Session::Encode(ID3D11VideoProcessorInputView* Input, double CaptureTimeSec, int32 Width, int32 Height, bool bKeyframe, TArray<FO3DVideoAccessUnit>& OutAccessUnits, FString& OutError)
{
	if (!PumpEvents(OutAccessUnits, OutError))
	{
		return false;
	}
	const double Deadline = FPlatformTime::Seconds() + StallTimeoutSec;

	int32 SurfaceIndex = Surfaces.IndexOfByPredicate([](const FInputSurface& Surface) { return !Surface.bBusy; });
	while (SurfaceIndex == INDEX_NONE)
	{
		if (FPlatformTime::Seconds() > Deadline)
		{
			OutError = TEXT("the MFT returned none of its input surfaces");
			return false;
		}
		WaitBriefly();
		if (!PumpEvents(OutAccessUnits, OutError))
		{
			return false;
		}
		SurfaceIndex = Surfaces.IndexOfByPredicate([](const FInputSurface& Surface) { return !Surface.bBusy; });
	}
	FInputSurface& Surface = Surfaces[SurfaceIndex];

	D3D11_VIDEO_PROCESSOR_STREAM Stream = {};
	Stream.Enable = TRUE;
	Stream.pInputSurface = Input;
	HRESULT Result = VideoContext->VideoProcessorBlt(Processor, Surface.View, 0, 1, &Stream);
	if (FAILED(Result))
	{
		OutError = FString::Printf(TEXT("the BGRA to NV12 conversion failed (%ls)"), *HResultText(Result));
		return false;
	}
	// Encode returns only once the conversion has read the source: the capture reuses its texture after that.
	Context->End(ConversionDone);
	Context->Flush();
	for (;;)
	{
		Result = Context->GetData(ConversionDone, nullptr, 0, 0);
		if (Result == S_OK)
		{
			break;
		}
		if (FAILED(Result) || FPlatformTime::Seconds() > Deadline)
		{
			OutError = FString::Printf(TEXT("the BGRA to NV12 conversion did not finish (%ls)"), *HResultText(Result));
			return false;
		}
		WaitBriefly();
	}

	while (InputRequests == 0)
	{
		if (FPlatformTime::Seconds() > Deadline)
		{
			OutError = TEXT("the MFT asked for no input");
			return false;
		}
		WaitBriefly();
		if (!PumpEvents(OutAccessUnits, OutError))
		{
			return false;
		}
	}

	if (bKeyframe)
	{
		SetCodecValue(CodecApi, CODECAPI_AVEncVideoForceKeyFrame, 1);
	}
	const int64 SampleTime = NextSampleTime;
	Surface.Sample->SetSampleTime(SampleTime);
	Surface.Sample->SetSampleDuration(FrameDuration);
	Result = Transform->ProcessInput(InputStreamId, Surface.Sample, 0);
	if (FAILED(Result))
	{
		OutError = FString::Printf(TEXT("ProcessInput failed (%ls)"), *HResultText(Result));
		return false;
	}
	--InputRequests;
	NextSampleTime += FrameDuration;
	Surface.bBusy = true;
	FPendingFrame& Frame = Pending.AddDefaulted_GetRef();
	Frame.SampleTime = SampleTime;
	Frame.CaptureTimeSec = CaptureTimeSec;
	Frame.Width = Width;
	Frame.Height = Height;
	Frame.Surface = SurfaceIndex;

	// Wait for this frame's access unit, so it leaves now and not a frame later; one that takes
	// longer leaves with the next Encode.
	const double OutputDeadline = FPlatformTime::Seconds()
		+ FMath::Clamp(2.0 * static_cast<double>(FrameDuration) / MfTicksPerSecond, 0.02, 0.1);
	while (HasPendingSample(SampleTime) && FPlatformTime::Seconds() < OutputDeadline)
	{
		WaitBriefly();
		if (!PumpEvents(OutAccessUnits, OutError))
		{
			return false;
		}
	}
	return true;
}

bool FO3DMftH264Session::HasPendingSample(int64 SampleTime) const
{
	return Pending.ContainsByPredicate([SampleTime](const FPendingFrame& Frame) { return Frame.SampleTime == SampleTime; });
}

bool FO3DMftH264Session::PumpEvents(TArray<FO3DVideoAccessUnit>& OutAccessUnits, FString& OutError)
{
	for (;;)
	{
		TComPtr<IMFMediaEvent> Event;
		HRESULT Result = Events->GetEvent(MF_EVENT_FLAG_NO_WAIT, &Event);
		if (Result == MF_E_NO_EVENTS_AVAILABLE)
		{
			return true;
		}
		MediaEventType Type = MEUnknown;
		HRESULT Status = S_OK;
		if (SUCCEEDED(Result))
		{
			Result = Event->GetType(&Type);
		}
		if (SUCCEEDED(Result))
		{
			Result = Event->GetStatus(&Status);
		}
		if (FAILED(Result) || FAILED(Status))
		{
			OutError = FString::Printf(TEXT("the MFT reported an error (%ls)"), *HResultText(FAILED(Result) ? Result : Status));
			return false;
		}
		if (Type == METransformNeedInput)
		{
			++InputRequests;
		}
		else if (Type == METransformHaveOutput && !ProcessOneOutput(OutAccessUnits, OutError))
		{
			return false;
		}
	}
}

bool FO3DMftH264Session::ProcessOneOutput(TArray<FO3DVideoAccessUnit>& OutAccessUnits, FString& OutError)
{
	TComPtr<IMFSample> OwnSample;
	MFT_OUTPUT_DATA_BUFFER OutputBuffer = {};
	OutputBuffer.dwStreamID = OutputStreamId;
	if (!bMftProvidesSamples)
	{
		TComPtr<IMFMediaBuffer> Memory;
		if (FAILED(MFCreateSample(&OwnSample)) || FAILED(MFCreateMemoryBuffer(OutputBufferSize, &Memory)) || FAILED(OwnSample->AddBuffer(Memory)))
		{
			OutError = TEXT("could not allocate an output sample");
			return false;
		}
		OutputBuffer.pSample = OwnSample.Get();
	}
	DWORD Status = 0;
	const HRESULT Result = Transform->ProcessOutput(0, 1, &OutputBuffer, &Status);
	if (OutputBuffer.pEvents)
	{
		OutputBuffer.pEvents->Release();
	}
	TComPtr<IMFSample> Sample;
	if (bMftProvidesSamples)
	{
		// The MFT's sample comes with a reference for us.
		Sample.Attach(OutputBuffer.pSample);
	}
	else
	{
		Sample = OwnSample;
	}
	if (Result == MF_E_TRANSFORM_STREAM_CHANGE)
	{
		return RenegotiateOutput(OutError);
	}
	if (FAILED(Result) || !Sample)
	{
		OutError = FString::Printf(TEXT("ProcessOutput failed (%ls)"), *HResultText(Result));
		return false;
	}

	TComPtr<IMFMediaBuffer> Contiguous;
	BYTE* Bytes = nullptr;
	DWORD Length = 0;
	if (FAILED(Sample->ConvertToContiguousBuffer(&Contiguous)) || FAILED(Contiguous->Lock(&Bytes, nullptr, &Length)))
	{
		OutError = TEXT("could not read an output sample");
		return false;
	}
	TArray<uint8> Data(Bytes, static_cast<int32>(FMath::Min<DWORD>(Length, MAX_int32)));
	Contiguous->Unlock();

	bool bKeyframe = MFGetAttributeUINT32(Sample, MFSampleExtension_CleanPoint, FALSE) != 0;
	O3DVideo::PrepareMftH264AccessUnit(Data, bKeyframe, ParameterSets);

	if (Pending.Num() == 0)
	{
		return true;
	}
	// The frame this came from; frames before it produced nothing, and the MFT is done with all their surfaces.
	LONGLONG SampleTime = 0;
	int32 Match = 0;
	if (SUCCEEDED(Sample->GetSampleTime(&SampleTime)))
	{
		Match = FMath::Max(0, Pending.IndexOfByPredicate([SampleTime](const FPendingFrame& Frame) { return Frame.SampleTime == SampleTime; }));
	}
	for (int32 Index = 0; Index <= Match; ++Index)
	{
		Surfaces[Pending[Index].Surface].bBusy = false;
	}
	const FPendingFrame Frame = Pending[Match];
	Pending.RemoveAt(0, Match + 1);
	if (Data.Num() > 0)
	{
		OutAccessUnits.Add(O3DVideo::MakeAccessUnit(EO3DVideoCodec::H264, bKeyframe, Data, Frame.Width, Frame.Height, Frame.CaptureTimeSec));
	}
	return true;
}

bool FO3DMftH264Session::RenegotiateOutput(FString& OutError)
{
	// The MFT changed its output format (MF_E_TRANSFORM_STREAM_CHANGE): take the one it offers.
	TComPtr<IMFMediaType> Type;
	HRESULT Result = Transform->GetOutputAvailableType(OutputStreamId, 0, &Type);
	if (SUCCEEDED(Result))
	{
		Result = Transform->SetOutputType(OutputStreamId, Type, 0);
	}
	MFT_OUTPUT_STREAM_INFO StreamInfo = {};
	if (SUCCEEDED(Result))
	{
		Result = Transform->GetOutputStreamInfo(OutputStreamId, &StreamInfo);
	}
	if (FAILED(Result))
	{
		OutError = FString::Printf(TEXT("the MFT's new output format was refused (%ls)"), *HResultText(Result));
		return false;
	}
	bMftProvidesSamples = (StreamInfo.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
	OutputBufferSize = FMath::Max<DWORD>(StreamInfo.cbSize, Settings.Width * Settings.Height * 3 / 2);
	ReadSequenceHeader();
	return true;
}

void FO3DMftH264Session::ReadSequenceHeader()
{
	TComPtr<IMFMediaType> Current;
	UINT32 Size = 0;
	if (FAILED(Transform->GetOutputCurrentType(OutputStreamId, &Current))
		|| FAILED(Current->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &Size)) || Size == 0)
	{
		return;
	}
	TArray<uint8> Blob;
	Blob.SetNumUninitialized(static_cast<int32>(Size));
	if (SUCCEEDED(Current->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, Blob.GetData(), Size, nullptr)))
	{
		O3DVideo::UpdateH264ParameterSets(Blob, ParameterSets);
	}
}

void FO3DMftH264Session::ApplyRates(const FO3DMftH264Settings& NewSettings, double FrameRate)
{
	SetCodecValue(CodecApi, CODECAPI_AVEncCommonMeanBitRate, NewSettings.MeanBitrateBps);
	if (NewSettings.MaxBitrateBps > 0)
	{
		SetCodecValue(CodecApi, CODECAPI_AVEncCommonMaxBitRate, NewSettings.MaxBitrateBps);
	}
	Settings.MeanBitrateBps = NewSettings.MeanBitrateBps;
	Settings.MaxBitrateBps = NewSettings.MaxBitrateBps;
	// The media type keeps its frame rate (an MFT takes a new type only between streams); the
	// sample durations carry the new one.
	if (FrameRate > 0.0)
	{
		FrameDuration = FMath::Max<int64>(1, static_cast<int64>(FMath::RoundToDouble(MfTicksPerSecond / FrameRate)));
	}
}

bool FO3DVideoEncoderMediaFoundation::IsCodecSupported(EO3DVideoCodec Codec)
{
	if (Codec != EO3DVideoCodec::H264)
	{
		return false;
	}
	static FCriticalSection Mutex;
	static TOptional<bool> Cached;
	FScopeLock Lock(&Mutex);
	if (Cached.IsSet())
	{
		return Cached.GetValue();
	}
	TComPtr<IDXGIAdapter> Adapter;
	DXGI_ADAPTER_DESC Desc;
	// Not kept: an RHI may come up after a first question (an early capability query).
	if (!GetRhiAdapter(Adapter, Desc) || !IsMediaFoundationPresent())
	{
		return false;
	}
	FScopedComApartment Com;
	FScopedMediaFoundation MediaFoundation;
	if (!MediaFoundation.IsStarted())
	{
		return false;
	}
	TArray<FString> Names;
	Cached = FindHardwareH264Encoders(Desc.VendorId, Names).Num() > 0;
	O3D_LOG(LogO3DVideo, Log, "Media Foundation hardware H.264 encoders for the GPU: %ls",
		Names.Num() > 0 ? *FString::Join(Names, TEXT(", ")) : TEXT("none"));
	return Cached.GetValue();
}

FO3DVideoEncoderMediaFoundation::FO3DVideoEncoderMediaFoundation() = default;

FO3DVideoEncoderMediaFoundation::~FO3DVideoEncoderMediaFoundation() = default;

bool FO3DVideoEncoderMediaFoundation::Initialize(const FO3DVideoEncoderConfig& Config)
{
	Session.Reset();
	ActiveConfig = Config;
	bLoggedError = false;
	if (Config.Codec != EO3DVideoCodec::H264 || !IsMediaFoundationPresent())
	{
		return false;
	}
	TComPtr<IDXGIAdapter> Adapter;
	DXGI_ADAPTER_DESC Desc;
	if (!GetRhiAdapter(Adapter, Desc))
	{
		return false;
	}

	FScopedComApartment Com;
	FScopedMediaFoundation MediaFoundation;
	TArray<FString> Names;
	const TArray<TComPtr<IMFActivate>> Encoders = FindHardwareH264Encoders(Desc.VendorId, Names);
	const FO3DMftH264Settings Settings = O3DVideo::MakeMftH264Settings(Config);
	TArray<FString> Failures;
	for (int32 Index = 0; Index < Encoders.Num(); ++Index)
	{
		TUniquePtr<FO3DMftH264Session> Candidate = MakeUnique<FO3DMftH264Session>();
		FString Error;
		if (Candidate->Open(Adapter, Encoders[Index], Settings, Error))
		{
			Session = MoveTemp(Candidate);
			O3D_LOG(LogO3DVideo, Log, "Media Foundation encodes H.264 with %ls", *Names[Index]);
			return true;
		}
		Failures.Add(FString::Printf(TEXT("%ls: %ls"), *Names[Index], *Error));
	}
	O3D_LOG(LogO3DVideo, Warning, "No Media Foundation hardware H.264 encoder could be opened at %ux%u: %ls",
		Settings.Width, Settings.Height, Failures.Num() > 0 ? *FString::Join(Failures, TEXT("; ")) : TEXT("none is registered for the GPU"));
	return false;
}

bool FO3DVideoEncoderMediaFoundation::Encode(const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits)
{
	if (!Session.IsValid() || Frame.Storage != EO3DVideoFrameStorage::GpuTexture || !Frame.Texture.IsValid()
		|| Frame.Width != ActiveConfig.Width || Frame.Height != ActiveConfig.Height)
	{
		return false;
	}
	FScopedComApartment Com;
	{
		FScopeLock Lock(&RatesMutex);
		if (bRatesPending)
		{
			bRatesPending = false;
			ActiveConfig.BitrateBps = PendingBitrateBps;
			ActiveConfig.FrameRate = PendingFrameRate;
			Session->ApplyRates(O3DVideo::MakeMftH264Settings(ActiveConfig), PendingFrameRate);
		}
	}

	const FO3DMftH264Settings Settings = O3DVideo::MakeMftH264Settings(ActiveConfig);
	const bool bKeyframe = bKeyframeRequested.exchange(false, std::memory_order_acq_rel);
	TComPtr<ID3D11VideoProcessorInputView> Input;
	FString Error;
	const bool bEncoded = Session->GetInputView(Frame.Texture->GetNativeResource(), RHIGetInterfaceType() == ERHIInterfaceType::D3D12, Input, Error)
		&& Session->Encode(Input, CaptureTimeSec, static_cast<int32>(Settings.Width), static_cast<int32>(Settings.Height), bKeyframe, OutAccessUnits, Error);
	if (!bEncoded)
	{
		if (bKeyframe)
		{
			bKeyframeRequested.store(true, std::memory_order_release);
		}
		O3D_CLOG(!bLoggedError, LogO3DVideo, Error, "Media Foundation could not encode a frame: %ls", *Error);
		bLoggedError = true;
	}
	return bEncoded;
}

void FO3DVideoEncoderMediaFoundation::SetRates(int64 BitrateBps, double FrameRate)
{
	FScopeLock Lock(&RatesMutex);
	bRatesPending = true;
	PendingBitrateBps = BitrateBps;
	PendingFrameRate = FrameRate > 0.0 ? FrameRate : ActiveConfig.FrameRate;
}

void FO3DVideoEncoderMediaFoundation::RequestKeyframe()
{
	bKeyframeRequested.store(true, std::memory_order_release);
}

#if WITH_DEV_AUTOMATION_TESTS

bool FO3DVideoMediaFoundationTestAccess::IsCodecSupported(EO3DVideoCodec Codec)
{
	return FO3DVideoEncoderMediaFoundation::IsCodecSupported(Codec);
}

bool FO3DVideoMediaFoundationTestAccess::EncodeSyntheticFrames(int32 Width, int32 Height, int32 NumFrames, TArray<FO3DVideoAccessUnit>& OutAccessUnits, FString& OutSkipReason, FString& OutError)
{
	OutAccessUnits.Reset();
	OutSkipReason.Reset();
	OutError.Reset();
	if (!IsMediaFoundationPresent())
	{
		OutSkipReason = TEXT("Media Foundation is not installed");
		return true;
	}
	FScopedComApartment Com;
	FScopedMediaFoundation MediaFoundation;
	TComPtr<IDXGIFactory1> Factory;
	if (!MediaFoundation.IsStarted() || FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&Factory))))
	{
		OutError = TEXT("MFStartup or CreateDXGIFactory1 failed");
		return false;
	}

	// The first adapter with a hardware H.264 encoder MFT, so the test needs no RHI (CI runs under NullRHI).
	for (UINT AdapterIndex = 0;; ++AdapterIndex)
	{
		TComPtr<IDXGIAdapter1> Adapter;
		if (Factory->EnumAdapters1(AdapterIndex, &Adapter) == DXGI_ERROR_NOT_FOUND)
		{
			break;
		}
		DXGI_ADAPTER_DESC1 Desc;
		if (FAILED(Adapter->GetDesc1(&Desc)) || (Desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
		{
			continue;
		}
		TArray<FString> Names;
		const TArray<TComPtr<IMFActivate>> Encoders = FindHardwareH264Encoders(Desc.VendorId, Names);
		if (Encoders.Num() == 0)
		{
			continue;
		}

		FO3DVideoEncoderConfig Config;
		Config.Width = Width;
		Config.Height = Height;
		Config.FrameRate = 30.0;
		Config.BitrateBps = 4000000;
		Config.KeyframeIntervalSec = 1.0;
		const FO3DMftH264Settings Settings = O3DVideo::MakeMftH264Settings(Config);
		FO3DMftH264Session Session;
		FString Error;
		if (!Session.Open(Adapter, Encoders[0], Settings, Error))
		{
			OutError = FString::Printf(TEXT("%ls: %ls"), *Names[0], *Error);
			return false;
		}

		// A horizontal gradient with a vertical bar, BGRA.
		TArray<uint8> Pixels;
		Pixels.SetNumUninitialized(Width * Height * 4);
		for (int32 Y = 0; Y < Height; ++Y)
		{
			for (int32 X = 0; X < Width; ++X)
			{
				uint8* Pixel = Pixels.GetData() + (Y * Width + X) * 4;
				Pixel[0] = static_cast<uint8>(X * 255 / FMath::Max(1, Width - 1));
				Pixel[1] = static_cast<uint8>(Y * 255 / FMath::Max(1, Height - 1));
				Pixel[2] = (X / 16) % 2 ? 255 : 0;
				Pixel[3] = 255;
			}
		}
		D3D11_TEXTURE2D_DESC TextureDesc = {};
		TextureDesc.Width = static_cast<UINT>(Width);
		TextureDesc.Height = static_cast<UINT>(Height);
		TextureDesc.MipLevels = 1;
		TextureDesc.ArraySize = 1;
		TextureDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		TextureDesc.SampleDesc.Count = 1;
		TextureDesc.Usage = D3D11_USAGE_DEFAULT;
		TextureDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		const D3D11_SUBRESOURCE_DATA InitialData = { Pixels.GetData(), static_cast<UINT>(Width * 4), 0 };
		TComPtr<ID3D11Texture2D> Texture;
		TComPtr<ID3D11VideoProcessorInputView> Input;
		if (FAILED(Session.GetDevice()->CreateTexture2D(&TextureDesc, &InitialData, &Texture)) || !Session.CreateInputView(Texture, Input))
		{
			OutError = TEXT("could not create the synthetic BGRA texture");
			return false;
		}
		for (int32 FrameIndex = 0; FrameIndex < NumFrames; ++FrameIndex)
		{
			if (!Session.Encode(Input, FrameIndex / 30.0, static_cast<int32>(Settings.Width), static_cast<int32>(Settings.Height), false, OutAccessUnits, Error))
			{
				OutError = FString::Printf(TEXT("%ls: frame %d: %ls"), *Names[0], FrameIndex, *Error);
				return false;
			}
		}
		// What the MFT still holds comes out within a few frame intervals.
		const double Deadline = FPlatformTime::Seconds() + StallTimeoutSec;
		while (OutAccessUnits.Num() < NumFrames && FPlatformTime::Seconds() < Deadline)
		{
			WaitBriefly();
			if (!Session.PumpEvents(OutAccessUnits, Error))
			{
				OutError = FString::Printf(TEXT("%ls: %ls"), *Names[0], *Error);
				return false;
			}
		}
		return true;
	}
	OutSkipReason = TEXT("no hardware H.264 encoder MFT on this machine");
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
