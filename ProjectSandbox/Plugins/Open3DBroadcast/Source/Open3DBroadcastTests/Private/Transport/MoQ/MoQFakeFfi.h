// Copyright 2026 Lifelike & Believable. All Rights Reserved.
// Portions Copyright (c) Open3DStream Contributors
//
// Fake moq-ffi (ADR 0006 option F2). It builds an FMoQFfiApi whose functions act on
// per-instance state, so tests need no relay, no network and no global mutation. The MoQ
// transport is reached through Testing/MoQTesting.h (CreateSenderForTest and friends).
//
// WP-T2 generalised it for the conformance suite: publishers remember their namespace, track and
// delivery mode, and moq_publish_data delivers the bytes to every live subscriber on the same
// namespace and track, on the publishing thread, as a relay would. That gives the MoQ profile an
// offline sender-to-receiver round trip.

#pragma once

#if WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ

#include "CoreMinimal.h"
#include "Async/Async.h"
#include "HAL/CriticalSection.h"
#include "HAL/PlatformTLS.h"
#include "HAL/UnrealMemory.h"
#include "Misc/ScopeLock.h"
#include "MoQFfiApi.h"
#include "Testing/MoQTesting.h"

#include <cstring>

class FMoQFakeFfi : public TSharedFromThis<FMoQFakeFfi, ESPMode::ThreadSafe>
{
public:
	enum class EConnectBehavior : uint8
	{
		/** CONNECTING, CONNECTED callbacks, then MOQ_OK. */
		Succeed,
		/** CONNECTING, FAILED callbacks, then an error result with a message. */
		Fail,
		/** Error result with a message and a thread-local last error, but no callback at all. */
		FailWithoutCallback,
		/**
		 * As FailWithoutCallback, with the URL it was given in the thread-local last error. The
		 * draft-07 and draft-14 builds do this for a URL that does not start with https://
		 * (moq_ffi/src/backend_moq.rs, moq_connect: "Invalid URL scheme: {url}"). The Draft 18 build
		 * no longer does: moq_ffi.h (v0.2.3, moq_connect) says the text of a failed connect or a
		 * session end has the URL's path, path segments, query and userinfo replaced by
		 * "<redacted>". This is the worst case the plugin's own redaction is tested against.
		 */
		FailEchoingUrl,
	};

	struct FClient
	{
		int32 Id = 0;
		bool bDestroyed = false;
		bool bConnected = false;
		int32 DisconnectCalls = 0;
		MoqConnectionCallback Callback = nullptr;
		void* UserData = nullptr;
		TArray<FString> Announced;
		/** Namespaces the relay refused on this client; cleared for one that is announced again. */
		TSet<FString> RefusedNamespaces;
		/** Set by EndSession: this client's publishers and subscribers are dead. */
		bool bSessionEnded = false;
	};

	struct FPublisher
	{
		int32 ClientId = 0;
		FString Namespace;
		FString Track;
		MoqDeliveryMode DeliveryMode = MOQ_DELIVERY_STREAM;
		bool bDestroyed = false;
	};

	struct FSubscriber
	{
		int32 ClientId = 0;
		FString Namespace;
		FString Track;
		MoqDataCallback Callback = nullptr;
		void* UserData = nullptr;
		bool bDestroyed = false;
	};

	static TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Create()
	{
		return MakeShared<FMoQFakeFfi, ESPMode::ThreadSafe>();
	}

	// ── Scenario controls (set from the test's game thread) ──────────────────────────────
	EConnectBehavior ConnectBehavior = EConnectBehavior::Succeed;
	/** When true, LaunchBlocking stores the work instead of running it: a connect that never returns. */
	bool bHoldBlockingWork = false;
	bool bSubscribeFails = false;
	/**
	 * When true, moq_create_publisher_ex and moq_subscribe return null without setting a new last
	 * error, so moq_last_error() still returns whatever an earlier call on the thread left there.
	 * moq-ffi documents its last error as thread-local and not cleared by successful calls
	 * (moq_ffi.h, moq_last_error: "A later successful call does not clear it"). The same header
	 * (v0.2.3) says both calls set it whenever they return NULL, so this models a breach of that
	 * contract: the worst case the session wrapper's redaction of a stale error guards against.
	 */
	bool bHandlesFailWithoutLastError = false;
	/** When true (default), moq_publish_data hands the bytes to matching live subscribers. */
	bool bRoutePublishedData = true;
	/**
	 * When true, a namespace the relay refused (RefuseNamespace) fails at moq_create_publisher_ex:
	 * null, with the refusal as the last error. When false the refusal is not known yet when the
	 * publisher is created, and shows at moq_publish_data instead (see RefuseNamespace).
	 */
	bool bRefusalKnownAtCreate = false;

	/** The reason moq-ffi gives for a namespace a subscribe-only connection announced (backend_moq.rs, describe_announce_refusal). */
	static const TCHAR* RefusalText()
	{
		return TEXT("Relay refused the namespace: UNINTERESTED (0x20); this connection may not be allowed to publish");
	}

	/** moq_ffi.h, moq_publish_data: the Draft 18 build refuses a datagram payload above this many bytes. */
	static constexpr size_t DatagramPayloadLimit = 1127;

	/**
	 * Makes the relay refuse Namespace the next time it is announced, as it does for a connection
	 * whose token may only subscribe. Modelled on the Draft 18 moq-ffi (backend_moq.rs:
	 * announce_in_background, namespace_problem, forget_ended_namespace):
	 * moq_announce_namespace does not wait for the relay and returns MOQ_OK; the refusal then
	 * shows at moq_create_publisher_ex (null, last error) if it is known by then, otherwise at
	 * moq_publish_data (MOQ_ERROR_CONNECTION_FAILED carrying the reason); a refused namespace may
	 * be announced again, and the relay is asked again.
	 */
	void RefuseNamespace(const FString& Namespace)
	{
		FScopeLock Lock(&Mutex);
		RefusedByRelay.Add(Namespace);
	}

	/** The relay accepts Namespace again, from its next announce on. */
	void AcceptNamespace(const FString& Namespace)
	{
		FScopeLock Lock(&Mutex);
		RefusedByRelay.Remove(Namespace);
	}

	/**
	 * Makes moq_publish_data refuse everything on Namespace, as the Draft 18 moq-ffi after v0.2.3
	 * does while a payload of that publisher has waited more than 500 ms to be sent
	 * (backend_moq.rs, StreamGroups::is_backlogged): MOQ_ERROR_BACKLOGGED, the payload is not
	 * taken, and the publisher and the session stay good.
	 */
	void SetBacklogged(const FString& Namespace, bool bBacklogged)
	{
		FScopeLock Lock(&Mutex);
		if (bBacklogged)
		{
			BackloggedNamespaces.Add(Namespace);
		}
		else
		{
			BackloggedNamespaces.Remove(Namespace);
		}
	}

	/**
	 * Ends client ClientId's session on its own, on the calling thread, which plays the library
	 * thread. moq_ffi.h (moq_connect, moq_last_error): the connection callback gets FAILED (session
	 * error) or DISCONNECTED (clean close) on a library thread, with "Session ended: <reason>" set
	 * as that thread's last error immediately before the callback; the session's publishers and
	 * subscribers are dead afterwards. Returns false when the client has no callback.
	 */
	bool EndSession(int32 ClientId, MoqConnectionState State, const FString& Reason)
	{
		MoqConnectionCallback Callback = nullptr;
		void* UserData = nullptr;
		{
			FScopeLock Lock(&Mutex);
			for (const TUniquePtr<FClient>& Client : Clients)
			{
				if (Client->Id == ClientId)
				{
					Client->bConnected = false;
					Client->bSessionEnded = true;
					Callback = Client->Callback;
					UserData = Client->UserData;
				}
			}
			SetLastErrorLocked(FString::Printf(TEXT("Session ended: %s"), *Reason));
		}
		if (!Callback)
		{
			return false;
		}
		Callback(UserData, State);
		return true;
	}

	FMoQFfiApiRef MakeApi()
	{
		TWeakPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Weak = AsShared();
		TSharedRef<FMoQFfiApi, ESPMode::ThreadSafe> Api = MakeShared<FMoQFfiApi, ESPMode::ThreadSafe>();

		Api->Init = []() { return true; };
		Api->ClientCreate = [Weak]() -> MoqClient*
		{
			const TSharedPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Self = Weak.Pin();
			return Self.IsValid() ? Self->CreateClient() : nullptr;
		};
		Api->ClientDestroy = [Weak](MoqClient* Client)
		{
			if (const TSharedPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Self = Weak.Pin())
			{
				FScopeLock Lock(&Self->Mutex);
				if (FClient* Found = Self->FindClient(Client))
				{
					Found->bDestroyed = true;
				}
			}
		};
		Api->Connect = [Weak](MoqClient* Client, const char* Url, MoqConnectionCallback Callback, void* UserData) -> MoqResult
		{
			const TSharedPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Self = Weak.Pin();
			return Self.IsValid() ? Self->Connect(Client, Url, Callback, UserData) : MoqResult{MOQ_ERROR_INTERNAL, nullptr};
		};
		Api->Disconnect = [Weak](MoqClient* Client) -> MoqResult
		{
			const TSharedPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Self = Weak.Pin();
			if (!Self.IsValid())
			{
				return MoqResult{MOQ_OK, nullptr};
			}
			MoqConnectionCallback Callback = nullptr;
			void* UserData = nullptr;
			{
				FScopeLock Lock(&Self->Mutex);
				if (FClient* Found = Self->FindClient(Client))
				{
					++Found->DisconnectCalls;
					Found->bConnected = false;
					Callback = Found->Callback;
					UserData = Found->UserData;
				}
			}
			// Like moq-ffi, report DISCONNECTED from inside the call.
			if (Callback)
			{
				Callback(UserData, MOQ_STATE_DISCONNECTED);
			}
			return MoqResult{MOQ_OK, nullptr};
		};
		Api->AnnounceNamespace = [Weak](MoqClient* Client, const char* Namespace) -> MoqResult
		{
			if (const TSharedPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Self = Weak.Pin())
			{
				FScopeLock Lock(&Self->Mutex);
				if (FClient* Found = Self->FindClient(Client))
				{
					const FString NamespaceText = UTF8_TO_TCHAR(Namespace);
					// backend_moq.rs, moq_announce_namespace: a namespace that is announced and that
					// the relay has not refused or ended is "Namespace already announced" (MoqErrorInternal).
					if (Found->Announced.Contains(NamespaceText) && !Found->RefusedNamespaces.Contains(NamespaceText))
					{
						Self->SetLastErrorLocked(FString::Printf(TEXT("Namespace already announced: %s"), *NamespaceText));
						return MoqResult{MOQ_ERROR_INTERNAL, Self->AllocMessageLocked("Namespace already announced")};
					}
					Found->Announced.Add(NamespaceText);
					Self->AnnounceLog.Add(FString::Printf(TEXT("%d:%s"), Found->Id, *NamespaceText));
					// The relay's answer to this announce (see RefuseNamespace).
					if (Self->RefusedByRelay.Contains(NamespaceText))
					{
						Found->RefusedNamespaces.Add(NamespaceText);
					}
					else
					{
						Found->RefusedNamespaces.Remove(NamespaceText);
					}
				}
			}
			return MoqResult{MOQ_OK, nullptr};
		};
		Api->CreatePublisherEx = [Weak](MoqClient* Client, const char* Namespace, const char* Track, MoqDeliveryMode DeliveryMode) -> MoqPublisher*
		{
			const TSharedPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Self = Weak.Pin();
			if (!Self.IsValid())
			{
				return nullptr;
			}
			FScopeLock Lock(&Self->Mutex);
			if (Self->bHandlesFailWithoutLastError)
			{
				return nullptr;
			}
			const FClient* Found = Self->FindClient(Client);
			if (Self->bRefusalKnownAtCreate && Found && Namespace && Found->RefusedNamespaces.Contains(FString(UTF8_TO_TCHAR(Namespace))))
			{
				Self->SetLastErrorLocked(RefusalText());
				return nullptr;
			}
			++Self->PublishersCreated;
			FPublisher& Publisher = Self->Publishers.AddDefaulted_GetRef();
			Publisher.ClientId = Found ? Found->Id : 0;
			Publisher.Namespace = Namespace ? UTF8_TO_TCHAR(Namespace) : TEXT("");
			Publisher.Track = Track ? UTF8_TO_TCHAR(Track) : TEXT("");
			Publisher.DeliveryMode = DeliveryMode;
			// 0x1000 + index + 1: unique, non-null and never dereferenced.
			return reinterpret_cast<MoqPublisher*>(static_cast<UPTRINT>(0x1000 + Self->Publishers.Num()));
		};
		Api->PublisherDestroy = [Weak](MoqPublisher* Publisher)
		{
			if (const TSharedPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Self = Weak.Pin())
			{
				FScopeLock Lock(&Self->Mutex);
				++Self->PublishersDestroyed;
				const int32 Index = static_cast<int32>(reinterpret_cast<UPTRINT>(Publisher)) - 0x1001;
				if (Self->Publishers.IsValidIndex(Index))
				{
					Self->Publishers[Index].bDestroyed = true;
				}
			}
		};
		Api->PublishData = [Weak](MoqPublisher* Publisher, const uint8_t* Data, size_t NumBytes, MoqDeliveryMode) -> MoqResult
		{
			const TSharedPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Self = Weak.Pin();
			if (!Self.IsValid())
			{
				return MoqResult{MOQ_OK, nullptr};
			}

			TArray<TPair<MoqDataCallback, void*>> Targets;
			{
				FScopeLock Lock(&Self->Mutex);
				++Self->PublishCalls;
				const int32 Index = static_cast<int32>(reinterpret_cast<UPTRINT>(Publisher)) - 0x1001;
				if (Self->Publishers.IsValidIndex(Index))
				{
					const FPublisher& Source = Self->Publishers[Index];
					const FClient* Owner = Self->FindClientById(Source.ClientId);
					if (Owner && Owner->bSessionEnded)
					{
						// moq_ffi.h (v0.2.3), moq_publish_data: once the publisher's session has
						// ended it returns MOQ_ERROR_NOT_CONNECTED; a publisher does not outlive its session.
						Self->SetLastErrorLocked(TEXT("Not connected: the publisher's session has ended"));
						return MoqResult{MOQ_ERROR_NOT_CONNECTED, Self->AllocMessageLocked("Not connected: the publisher's session has ended")};
					}
					if (Owner && Owner->RefusedNamespaces.Contains(Source.Namespace))
					{
						Self->SetLastErrorLocked(RefusalText());
						return MoqResult{MOQ_ERROR_CONNECTION_FAILED, Self->AllocMessageLocked(RefusalText())};
					}
					if (Self->BackloggedNamespaces.Contains(Source.Namespace))
					{
						++Self->BacklogRefusals;
						return MoqResult{static_cast<MoqResultCode>(8), Self->AllocMessageLocked("The connection cannot keep up")};
					}
					if (Source.DeliveryMode == MOQ_DELIVERY_DATAGRAM && NumBytes > DatagramPayloadLimit)
					{
						// moq_ffi.h, moq_publish_data; the text is backend_moq.rs check_datagram_payload's.
						const FString TooLarge = FString::Printf(TEXT("Payload of %llu bytes exceeds the datagram limit of %llu bytes; use stream mode"),
							static_cast<uint64>(NumBytes), static_cast<uint64>(DatagramPayloadLimit));
						Self->SetLastErrorLocked(TooLarge);
						return MoqResult{MOQ_ERROR_INVALID_ARGUMENT, Self->AllocMessageLocked(*TooLarge)};
					}
				}
				Self->PublishedBytes += static_cast<int64>(NumBytes);
				if (Self->bRoutePublishedData && Self->Publishers.IsValidIndex(Index))
				{
					const FPublisher& Source = Self->Publishers[Index];
					for (const FSubscriber& Sub : Self->Subscribers)
					{
						const FClient* SubOwner = Self->FindClientById(Sub.ClientId);
						if (SubOwner && SubOwner->bSessionEnded)
						{
							continue; // a subscriber does not outlive its session either
						}
						if (!Sub.bDestroyed && Sub.Callback && Sub.Namespace == Source.Namespace && Sub.Track == Source.Track)
						{
							Targets.Emplace(Sub.Callback, Sub.UserData);
						}
					}
				}
			}
			// Outside the lock, on the publishing thread, like a relay delivering to moq-ffi's
			// own callback threads.
			for (const TPair<MoqDataCallback, void*>& Target : Targets)
			{
				Target.Key(Target.Value, Data, NumBytes);
			}
			return MoqResult{MOQ_OK, nullptr};
		};
		Api->Subscribe = [Weak](MoqClient* Client, const char* Namespace, const char* Track, MoqDataCallback Callback, void* UserData) -> MoqSubscriber*
		{
			const TSharedPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Self = Weak.Pin();
			if (!Self.IsValid())
			{
				return nullptr;
			}
			FScopeLock Lock(&Self->Mutex);
			++Self->SubscribeCalls;
			if (Self->bHandlesFailWithoutLastError)
			{
				return nullptr;
			}
			if (Self->bSubscribeFails)
			{
				Self->SetLastErrorLocked(TEXT("fake: track not announced"));
				return nullptr;
			}
			FSubscriber& Sub = Self->Subscribers.AddDefaulted_GetRef();
			const FClient* Found = Self->FindClient(Client);
			Sub.ClientId = Found ? Found->Id : 0;
			Sub.Namespace = UTF8_TO_TCHAR(Namespace);
			Sub.Track = UTF8_TO_TCHAR(Track);
			Sub.Callback = Callback;
			Sub.UserData = UserData;
			// Index + 1 so the handle is never null.
			return reinterpret_cast<MoqSubscriber*>(static_cast<UPTRINT>(Self->Subscribers.Num()));
		};
		Api->SubscriberDestroy = [Weak](MoqSubscriber* Subscriber)
		{
			if (const TSharedPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Self = Weak.Pin())
			{
				FScopeLock Lock(&Self->Mutex);
				const int32 Index = static_cast<int32>(reinterpret_cast<UPTRINT>(Subscriber)) - 1;
				if (Self->Subscribers.IsValidIndex(Index))
				{
					Self->Subscribers[Index].bDestroyed = true;
				}
			}
		};
		Api->FreeStr = [Weak](const char* Str)
		{
			if (const TSharedPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Self = Weak.Pin())
			{
				{
					FScopeLock Lock(&Self->Mutex);
					++Self->StringsFreed;
				}
				FMemory::Free(const_cast<char*>(Str));
			}
		};
		// The build the module accepts (FMoQFfiSupport::IsSupportedVersion).
		Api->Version = []() -> const char* { return "moq_ffi fake (IETF Draft 18)"; };
		Api->LastError = [Weak]() -> const char*
		{
			const TSharedPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Self = Weak.Pin();
			if (!Self.IsValid())
			{
				return nullptr;
			}
			FScopeLock Lock(&Self->Mutex);
			++Self->LastErrorCalls;
			Self->LastErrorCallerThreads.Add(FPlatformTLS::GetCurrentThreadId());
			// Thread-local like moq-ffi: each thread sees only its own last error.
			const TArray<ANSICHAR>* Found = Self->LastErrorByThread.Find(FPlatformTLS::GetCurrentThreadId());
			return (Found && Found->Num() > 0) ? Found->GetData() : nullptr;
		};
		Api->LaunchBlocking = [Weak](TUniqueFunction<void()>&& Work)
		{
			const TSharedPtr<FMoQFakeFfi, ESPMode::ThreadSafe> Self = Weak.Pin();
			if (!Self.IsValid())
			{
				return;
			}
			{
				FScopeLock Lock(&Self->Mutex);
				++Self->BlockingLaunches;
				if (Self->bHoldBlockingWork)
				{
					Self->HeldWork.Add(MoveTemp(Work));
					return;
				}
			}
			// Inline: the "blocking" call finishes before Connect() returns.
			Work();
		};

		return Api;
	}

	/** Runs every held blocking call now (a connect that finally returns). */
	void RunHeldWork()
	{
		TArray<TUniqueFunction<void()>> Work;
		{
			FScopeLock Lock(&Mutex);
			Work = MoveTemp(HeldWork);
			HeldWork.Reset();
		}
		for (TUniqueFunction<void()>& Item : Work)
		{
			Item();
		}
	}

	/** Drops held blocking calls without running them. */
	void DiscardHeldWork()
	{
		TArray<TUniqueFunction<void()>> Work;
		{
			FScopeLock Lock(&Mutex);
			Work = MoveTemp(HeldWork);
			HeldWork.Reset();
		}
	}

	/** Fires the connection callback that client ClientId registered, as a moq-ffi thread would. */
	bool FireConnectionState(int32 ClientId, MoqConnectionState State)
	{
		MoqConnectionCallback Callback = nullptr;
		void* UserData = nullptr;
		{
			FScopeLock Lock(&Mutex);
			for (const TUniquePtr<FClient>& Client : Clients)
			{
				if (Client->Id == ClientId)
				{
					Callback = Client->Callback;
					UserData = Client->UserData;
				}
			}
		}
		if (!Callback)
		{
			return false;
		}
		Callback(UserData, State);
		return true;
	}

	/** Delivers bytes to the most recent live subscriber on Namespace. */
	bool DeliverData(const FString& Namespace, const TArray<uint8>& Bytes)
	{
		MoqDataCallback Callback = nullptr;
		void* UserData = nullptr;
		{
			FScopeLock Lock(&Mutex);
			for (int32 Index = Subscribers.Num() - 1; Index >= 0; --Index)
			{
				const FClient* Owner = FindClientById(Subscribers[Index].ClientId);
				if (!Subscribers[Index].bDestroyed && Subscribers[Index].Namespace == Namespace && !(Owner && Owner->bSessionEnded))
				{
					Callback = Subscribers[Index].Callback;
					UserData = Subscribers[Index].UserData;
					break;
				}
			}
		}
		if (!Callback)
		{
			return false;
		}
		Callback(UserData, Bytes.GetData(), static_cast<size_t>(Bytes.Num()));
		return true;
	}

	// ── Observations ─────────────────────────────────────────────────────────────────────
	int32 GetClientsCreated() const { FScopeLock Lock(&Mutex); return Clients.Num(); }
	bool IsClientDestroyed(int32 ClientId) const
	{
		FScopeLock Lock(&Mutex);
		for (const TUniquePtr<FClient>& Client : Clients)
		{
			if (Client->Id == ClientId)
			{
				return Client->bDestroyed;
			}
		}
		return false;
	}
	int32 GetDisconnectCalls(int32 ClientId) const
	{
		FScopeLock Lock(&Mutex);
		for (const TUniquePtr<FClient>& Client : Clients)
		{
			if (Client->Id == ClientId)
			{
				return Client->DisconnectCalls;
			}
		}
		return 0;
	}
	TArray<FString> GetAnnounced(int32 ClientId) const
	{
		FScopeLock Lock(&Mutex);
		for (const TUniquePtr<FClient>& Client : Clients)
		{
			if (Client->Id == ClientId)
			{
				return Client->Announced;
			}
		}
		return TArray<FString>();
	}
	TArray<FString> GetAnnounceLog() const { FScopeLock Lock(&Mutex); return AnnounceLog; }
	/** Every URL moq_connect was given, in call order. */
	TArray<FString> GetConnectUrls() const { FScopeLock Lock(&Mutex); return ConnectUrls; }
	int32 GetBlockingLaunches() const { FScopeLock Lock(&Mutex); return BlockingLaunches; }
	int32 GetHeldWorkCount() const { FScopeLock Lock(&Mutex); return HeldWork.Num(); }
	int32 GetSubscribeCalls() const { FScopeLock Lock(&Mutex); return SubscribeCalls; }
	/** "Namespace|Track" of every subscriber that has not been destroyed. */
	TArray<FString> GetLiveSubscriptions() const
	{
		FScopeLock Lock(&Mutex);
		TArray<FString> Out;
		for (const FSubscriber& Sub : Subscribers)
		{
			if (!Sub.bDestroyed)
			{
				Out.Add(Sub.Namespace + TEXT("|") + Sub.Track);
			}
		}
		return Out;
	}
	int32 GetPublishersCreated() const { FScopeLock Lock(&Mutex); return PublishersCreated; }
	int32 GetPublishersDestroyed() const { FScopeLock Lock(&Mutex); return PublishersDestroyed; }
	int32 GetBacklogRefusals() const { FScopeLock Lock(&Mutex); return BacklogRefusals; }
	int32 GetPublishCalls() const { FScopeLock Lock(&Mutex); return PublishCalls; }
	/** Every publisher created so far, including destroyed ones, in creation order. */
	TArray<FPublisher> GetPublishers() const { FScopeLock Lock(&Mutex); return Publishers; }
	int32 GetStringsAllocated() const { FScopeLock Lock(&Mutex); return StringsAllocated; }
	int32 GetStringsFreed() const { FScopeLock Lock(&Mutex); return StringsFreed; }
	int32 GetLastErrorCalls() const { FScopeLock Lock(&Mutex); return LastErrorCalls; }
	TArray<uint32> GetLastErrorCallerThreads() const { FScopeLock Lock(&Mutex); return LastErrorCallerThreads; }

	/** Sets the thread-local "last error" as moq-ffi does on a failing call. */
	void SetLastErrorForThisThread(const FString& Message)
	{
		FScopeLock Lock(&Mutex);
		SetLastErrorLocked(Message);
	}

private:
	MoqClient* CreateClient()
	{
		FScopeLock Lock(&Mutex);
		TUniquePtr<FClient>& Client = Clients.Add_GetRef(MakeUnique<FClient>());
		Client->Id = Clients.Num();
		// The fake client's address doubles as the opaque MoqClient pointer.
		return reinterpret_cast<MoqClient*>(Client.Get());
	}

	FClient* FindClient(MoqClient* Handle)
	{
		for (const TUniquePtr<FClient>& Client : Clients)
		{
			if (reinterpret_cast<MoqClient*>(Client.Get()) == Handle)
			{
				return Client.Get();
			}
		}
		return nullptr;
	}

	const FClient* FindClientById(int32 ClientId) const
	{
		for (const TUniquePtr<FClient>& Client : Clients)
		{
			if (Client->Id == ClientId)
			{
				return Client.Get();
			}
		}
		return nullptr;
	}

	const char* AllocMessageLocked(const TCHAR* Text)
	{
		return AllocMessageLocked(FTCHARToUTF8(Text).Get());
	}

	/** A moq_free_str-owned copy, counted so tests can check every message is freed once. */
	const char* AllocMessageLocked(const char* Text)
	{
		const SIZE_T Len = FCStringAnsi::Strlen(Text);
		char* Copy = static_cast<char*>(FMemory::Malloc(Len + 1));
		FMemory::Memcpy(Copy, Text, Len + 1);
		++StringsAllocated;
		return Copy;
	}

	void SetLastErrorLocked(const FString& Message)
	{
		const FTCHARToUTF8 Utf8(*Message);
		TArray<ANSICHAR>& Buffer = LastErrorByThread.FindOrAdd(FPlatformTLS::GetCurrentThreadId());
		Buffer.Reset();
		Buffer.Append(Utf8.Get(), Utf8.Length());
		Buffer.Add('\0');
	}

	MoqResult Connect(MoqClient* Handle, const char* Url, MoqConnectionCallback Callback, void* UserData)
	{
		// moq-ffi takes the URL as it is, path included (moq_connect parses it with url::Url and
		// opens the WebTransport session on it; a draft-18 relay reads its token from the path).
		const FString UrlText = Url ? FString(UTF8_TO_TCHAR(Url)) : FString();
		EConnectBehavior Behavior;
		{
			FScopeLock Lock(&Mutex);
			ConnectUrls.Add(UrlText);
			Behavior = ConnectBehavior;
			if (FClient* Found = FindClient(Handle))
			{
				Found->Callback = Callback;
				Found->UserData = UserData;
			}
		}

		switch (Behavior)
		{
		case EConnectBehavior::Succeed:
			if (Callback)
			{
				Callback(UserData, MOQ_STATE_CONNECTING);
			}
			{
				FScopeLock Lock(&Mutex);
				if (FClient* Found = FindClient(Handle))
				{
					Found->bConnected = true;
				}
			}
			if (Callback)
			{
				Callback(UserData, MOQ_STATE_CONNECTED);
			}
			return MoqResult{MOQ_OK, nullptr};

		case EConnectBehavior::Fail:
		{
			if (Callback)
			{
				Callback(UserData, MOQ_STATE_CONNECTING);
			}
			{
				// backend_moq.rs, moq_connect: set_last_error comes before the FAILED callback.
				FScopeLock Lock(&Mutex);
				SetLastErrorLocked(TEXT("fake: handshake refused"));
			}
			if (Callback)
			{
				Callback(UserData, MOQ_STATE_FAILED);
			}
			FScopeLock Lock(&Mutex);
			return MoqResult{MOQ_ERROR_CONNECTION_FAILED, AllocMessageLocked("fake connection failed")};
		}

		case EConnectBehavior::FailEchoingUrl:
		{
			FScopeLock Lock(&Mutex);
			SetLastErrorLocked(FString::Printf(TEXT("Invalid URL scheme: %s"), *UrlText));
			return MoqResult{MOQ_ERROR_INVALID_ARGUMENT, AllocMessageLocked("URL must start with https:// (WebTransport over QUIC)")};
		}

		case EConnectBehavior::FailWithoutCallback:
		default:
		{
			FScopeLock Lock(&Mutex);
			SetLastErrorLocked(TEXT("fake: invalid url scheme"));
			return MoqResult{MOQ_ERROR_INVALID_ARGUMENT, AllocMessageLocked("fake invalid argument")};
		}
		}
	}

	mutable FCriticalSection Mutex;
	TArray<TUniquePtr<FClient>> Clients;
	TArray<FSubscriber> Subscribers;
	TArray<FPublisher> Publishers;
	TArray<FString> AnnounceLog;
	TArray<FString> ConnectUrls;
	TSet<FString> RefusedByRelay;
	TSet<FString> BackloggedNamespaces;
	TArray<TUniqueFunction<void()>> HeldWork;
	/** Per-thread last error; a returned pointer stays valid until that thread's next error. */
	TMap<uint32, TArray<ANSICHAR>> LastErrorByThread;
	TArray<uint32> LastErrorCallerThreads;
	int32 BlockingLaunches = 0;
	int32 SubscribeCalls = 0;
	int32 PublishersCreated = 0;
	int32 PublishersDestroyed = 0;
	int32 PublishCalls = 0;
	int32 BacklogRefusals = 0;
	int64 PublishedBytes = 0;
	int32 StringsAllocated = 0;
	int32 StringsFreed = 0;
	int32 LastErrorCalls = 0;
};

namespace MoQFakeTest
{
	/** Delivers queued FFI callbacks on the game thread, as the dispatcher's ticker would. */
	inline int32 Pump()
	{
		return MoQTesting::PumpDispatcher();
	}

	/**
	 * FMoQFakeFfi::EndSession on a thread of its own, waited for: the session-end callback arrives
	 * on a thread that is not the game thread, as it does from moq-ffi. A dedicated thread, because
	 * a task-graph task waited on from the game thread can be run inline on it.
	 */
	inline bool EndSessionOnAnotherThread(const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe>& Fake, int32 ClientId, MoqConnectionState State, const FString& Reason)
	{
		TFuture<bool> Ended = Async(EAsyncExecution::Thread, [Fake, ClientId, State, Reason]()
		{
			return Fake->EndSession(ClientId, State, Reason);
		});
		return Ended.Get();
	}

	/** A manual clock: tests advance it instead of sleeping. */
	struct FManualClock
	{
		TSharedRef<double, ESPMode::ThreadSafe> Now = MakeShared<double, ESPMode::ThreadSafe>(1000.0);

		TFunction<double()> AsFunction() const
		{
			TSharedRef<double, ESPMode::ThreadSafe> Shared = Now;
			return [Shared]() { return *Shared; };
		}

		void Advance(double Seconds) { *Now += Seconds; }
		double Get() const { return *Now; }
	};
}

#endif // WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ
