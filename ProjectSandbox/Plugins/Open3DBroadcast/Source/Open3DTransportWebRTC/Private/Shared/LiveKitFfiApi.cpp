// Copyright 2026 Lifelike & Believable. All Rights Reserved.
// Portions Copyright (c) Open3DStream Contributors

#if O3D_WITH_TRANSPORT_WEBRTC // Whole file: without the transport the module is a stub (O3DWebRtcBuildFlags).

#include "LiveKitFfiApi.h"
#include "WebRTCUtils.h"

bool FLkFfiApi::IsComplete() const
{
	return lk_free_str
		&& lk_client_create
		&& lk_client_destroy
		&& lk_client_set_data_callback_ex
		&& lk_client_set_audio_callback_ex
		&& lk_set_connection_callback
		&& lk_set_participant_callback
		&& lk_connect_with_role_async
		&& lk_disconnect
		&& lk_refresh_token
		&& lk_set_audio_publish_options
		&& lk_set_audio_output_format
		&& lk_audio_track_create
		&& lk_audio_track_destroy
		&& lk_audio_track_publish_pcm_i16
		&& lk_send_data_ex
		&& lk_set_default_data_labels
		&& lk_set_lossy_unreliable
		&& lk_set_log_level;
}

bool FLkFfiApi::HasVideo() const
{
	return lk_get_abi_version
		&& lk_video_track_create
		&& lk_video_track_capture_bgra
		&& lk_video_track_capture_native
		&& lk_video_track_destroy
		&& lk_client_set_video_callback
		&& lk_register_video_encoder
		&& lk_encoder_deliver
		&& lk_register_video_decoder
		&& lk_decoder_deliver;
}

FString FLkFfiApi::TakeMessage(const LkResult& Result) const
{
	if (!Result.message)
	{
		return FString();
	}

	const FString Message = WebRTCUtils::FromAnsi(Result.message);
	if (lk_free_str)
	{
		lk_free_str(const_cast<char*>(Result.message));
	}
	return Message;
}

namespace
{
	void ClearVideoEntries(FLkFfiApi& Api)
	{
		Api.lk_get_abi_version = nullptr;
		Api.lk_video_track_create = nullptr;
		Api.lk_video_track_capture_bgra = nullptr;
		Api.lk_video_track_capture_native = nullptr;
		Api.lk_video_track_destroy = nullptr;
		Api.lk_client_set_video_callback = nullptr;
		Api.lk_register_video_encoder = nullptr;
		Api.lk_encoder_deliver = nullptr;
		Api.lk_register_video_decoder = nullptr;
		Api.lk_decoder_deliver = nullptr;
	}

	/** Sets Target to the export named Name, cast to its own type; false when it is missing. */
	template <typename FunctionType>
	bool BindExport(FunctionType& Target, const TCHAR* Name, TFunctionRef<void*(const TCHAR*)> GetExport)
	{
		Target = reinterpret_cast<FunctionType>(GetExport(Name));
		return Target != nullptr;
	}
}

bool ResolveLkVideoExports(FLkFfiApi& Api, TFunctionRef<void*(const TCHAR* SymbolName)> GetExport)
{
	ClearVideoEntries(Api);

	// livekit_ffi.h, "ABI Version": a host built against ABI 1.1 can use a DLL with the same major
	// and an equal or later minor. DLLs before livekit_ffi 0.5.0 do not export the query at all.
	decltype(Api.lk_get_abi_version) GetAbiVersion = nullptr;
	if (!BindExport(GetAbiVersion, TEXT("lk_get_abi_version"), GetExport))
	{
		return false;
	}
	const uint32 Abi = GetAbiVersion();
	if ((Abi >> 16) != LkVideoAbiMajor || (Abi & 0xFFFFu) < LkVideoAbiMinor)
	{
		return false;
	}

	FLkFfiApi Video;
	Video.lk_get_abi_version = GetAbiVersion;
	const bool bAll = BindExport(Video.lk_video_track_create, TEXT("lk_video_track_create"), GetExport)
		&& BindExport(Video.lk_video_track_capture_bgra, TEXT("lk_video_track_capture_bgra"), GetExport)
		&& BindExport(Video.lk_video_track_capture_native, TEXT("lk_video_track_capture_native"), GetExport)
		&& BindExport(Video.lk_video_track_destroy, TEXT("lk_video_track_destroy"), GetExport)
		&& BindExport(Video.lk_client_set_video_callback, TEXT("lk_client_set_video_callback"), GetExport)
		&& BindExport(Video.lk_register_video_encoder, TEXT("lk_register_video_encoder"), GetExport)
		&& BindExport(Video.lk_encoder_deliver, TEXT("lk_encoder_deliver"), GetExport)
		&& BindExport(Video.lk_register_video_decoder, TEXT("lk_register_video_decoder"), GetExport)
		&& BindExport(Video.lk_decoder_deliver, TEXT("lk_decoder_deliver"), GetExport);
	if (!bAll)
	{
		return false;
	}

	Api.lk_get_abi_version = Video.lk_get_abi_version;
	Api.lk_video_track_create = Video.lk_video_track_create;
	Api.lk_video_track_capture_bgra = Video.lk_video_track_capture_bgra;
	Api.lk_video_track_capture_native = Video.lk_video_track_capture_native;
	Api.lk_video_track_destroy = Video.lk_video_track_destroy;
	Api.lk_client_set_video_callback = Video.lk_client_set_video_callback;
	Api.lk_register_video_encoder = Video.lk_register_video_encoder;
	Api.lk_encoder_deliver = Video.lk_encoder_deliver;
	Api.lk_register_video_decoder = Video.lk_register_video_decoder;
	Api.lk_decoder_deliver = Video.lk_decoder_deliver;
	return Api.HasVideo();
}

namespace
{
	FLkFfiApi BuildLinkedLkFfiApi()
	{
		// Taking a function's address does not load the delay-loaded DLL; the first call does.
		FLkFfiApi Api;
		Api.lk_free_str = &::lk_free_str;
		Api.lk_client_create = &::lk_client_create;
		Api.lk_client_destroy = &::lk_client_destroy;
		Api.lk_client_set_data_callback_ex = &::lk_client_set_data_callback_ex;
		Api.lk_client_set_audio_callback_ex = &::lk_client_set_audio_callback_ex;
		Api.lk_set_connection_callback = &::lk_set_connection_callback;
		Api.lk_set_participant_callback = &::lk_set_participant_callback;
		Api.lk_connect_with_role_async = &::lk_connect_with_role_async;
		Api.lk_disconnect = &::lk_disconnect;
		Api.lk_refresh_token = &::lk_refresh_token;
		Api.lk_set_audio_publish_options = &::lk_set_audio_publish_options;
		Api.lk_set_audio_output_format = &::lk_set_audio_output_format;
		Api.lk_audio_track_create = &::lk_audio_track_create;
		Api.lk_audio_track_destroy = &::lk_audio_track_destroy;
		Api.lk_audio_track_publish_pcm_i16 = &::lk_audio_track_publish_pcm_i16;
		Api.lk_send_data_ex = &::lk_send_data_ex;
		Api.lk_set_default_data_labels = &::lk_set_default_data_labels;
		Api.lk_set_lossy_unreliable = &::lk_set_lossy_unreliable;
		Api.lk_set_log_level = &::lk_set_log_level;
		return Api;
	}
}

namespace
{
	FLkFfiApi& LinkedLkFfiApi()
	{
		static FLkFfiApi Api = BuildLinkedLkFfiApi();
		return Api;
	}
}

const FLkFfiApi& GetLinkedLkFfiApi()
{
	return LinkedLkFfiApi();
}

bool SetLinkedLkVideoExports(TFunctionRef<void*(const TCHAR* SymbolName)> GetExport)
{
	return ResolveLkVideoExports(LinkedLkFfiApi(), GetExport);
}

#endif // O3D_WITH_TRANSPORT_WEBRTC
