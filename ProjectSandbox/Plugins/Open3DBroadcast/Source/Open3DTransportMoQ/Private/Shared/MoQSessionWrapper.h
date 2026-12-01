// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

#include "Containers/Array.h"
#include "Containers/Set.h"
#include "HAL/CriticalSection.h"
#include "HAL/ThreadSafeBool.h"
#include "Misc/ScopeLock.h"
#include "Templates/Atomic.h"
#include "Templates/Function.h"
#include "MoQFfiApi.h"
#include "Shared/MoQHandles.h"
#include "Shared/MoQTypes.h"

#include <atomic>

struct FMoQPublisherConfig
{
    FString Namespace;
    FString TrackName;
    MoqDeliveryMode DeliveryMode = MOQ_DELIVERY_STREAM;
};

struct FMoQSubscriptionConfig
{
    FString Namespace;
    FString TrackName;
    TFunction<void(const TArray64<uint8>&)> OnData;
};

class FMoQSessionWrapper;

/**
 * Connection state shared with FFI threads (WP-S5, TRF-12). Holds plain data, atomics and a
 * weak wrapper reference only, so any thread can drop the last reference safely.
 */
struct FMoQConnectionContext
{
    TAtomic<MoqConnectionState> CurrentState{MOQ_STATE_DISCONNECTED};
    /** Id of the connect attempt whose callbacks are current; 0 when none is (WP-S8). */
    std::atomic<uint64> ActiveAttemptId{0};
    /** Serialises "is this attempt current?" with the state write it guards. */
    FCriticalSection StateMutex;
    /** Error text of the last failed connect attempt, copied on the thread that failed. */
    FString LastConnectError;
    /** Set on the game thread in Initialize() before any connect; not changed afterwards. */
    TWeakPtr<FMoQSessionWrapper, ESPMode::ThreadSafe> Wrapper;
};

/**
 * One moq_connect call (WP-S8, TRF-8/TRF-11). The FFI receives an opaque token that resolves
 * to this object. Once the wrapper abandons the attempt (timeout, Disconnect, a newer Connect)
 * the token is unregistered and the attempt id is no longer current, so its late callbacks do
 * nothing.
 */
enum class EMoQAttemptPhase : uint8
{
    /** moq_connect has not reported CONNECTED, FAILED or DISCONNECTED yet. */
    Connecting,
    /** CONNECTED was reported; the session is up. */
    Connected,
    /** FAILED or DISCONNECTED was reported; nothing more is reported for this attempt. */
    Ended,
};

struct FMoQConnectAttempt
{
    uint64 AttemptId = 0;
    TWeakPtr<FMoQConnectionContext, ESPMode::ThreadSafe> Connection;
    /**
     * An attempt reports CONNECTED at most once and exactly one end, FAILED or DISCONNECTED, from
     * either earlier phase: moq-ffi reports a session that ends on its own after CONNECTED on a
     * library thread (moq_ffi.h, moq_connect), and that end must reach the owner.
     */
    std::atomic<EMoQAttemptPhase> Phase{EMoQAttemptPhase::Connecting};
    /**
     * For the session-end reason, which is read and redacted on the library thread that reports
     * the end. Set before the attempt's token is registered and not changed afterwards.
     */
    TSharedPtr<const FMoQFfiApi, ESPMode::ThreadSafe> Api;
    FString ConnectUrl;
    FString RelayToken;
};

class FMoQSessionWrapper : public TSharedFromThis<FMoQSessionWrapper, ESPMode::ThreadSafe>
{
public:
    /** Uses the production moq-ffi table. */
    FMoQSessionWrapper();
    /** Uses the given table (tests pass a fake, ADR 0006 F2). */
    explicit FMoQSessionWrapper(FMoQFfiApiRef InApi);
    ~FMoQSessionWrapper();

    FMoQSessionWrapper(const FMoQSessionWrapper&) = delete;
    FMoQSessionWrapper& operator=(const FMoQSessionWrapper&) = delete;

    /**
     * Game thread. InRelayUrl is the relay as configured, and the only URL this wrapper logs.
     * InRelayToken, when not empty, is appended as the path of the URL moq_connect receives
     * (MoQHelpers::BuildConnectUrl) and is never logged. InvalidArgument when they cannot be joined.
     */
    FMoQResult Initialize(const FString& InRelayUrl, const FString& InRelayToken);

    /**
     * Game thread. Starts a new connect attempt on a fresh MoqClient and returns at once; the
     * outcome arrives through OnConnectionStateChanged. Any earlier attempt is abandoned first.
     * Every attempt ends in CONNECTED or FAILED unless it is abandoned (TRF-11).
     */
    FMoQResult Connect();

    /**
     * Game thread. Gives up on the in-flight connect attempt (for example after a timeout):
     * its callbacks are ignored from now on and its client is closed and released when its
     * blocking moq_connect returns. The session reads as disconnected afterwards.
     */
    void AbandonConnect();

    void Disconnect();

    bool IsConnected() const;

    /**
     * Why the current attempt failed to connect, or why its session ended ("Session ended: ..."
     * from moq-ffi, redacted); empty if neither happened or moq-ffi gave no reason. Any thread.
     */
    FString GetLastConnectError() const;

    const FMoQFfiApi& GetApi() const { return *Api; }

    using FMoQConnectionStateDelegate = TMulticastDelegate<void(MoqConnectionState)>;
    FMoQConnectionStateDelegate& OnConnectionStateChanged() { return ConnectionStateDelegate; }

    FMoQResult AnnounceNamespace(const FString& Namespace);

    FMoQResult CreatePublisher(const FMoQPublisherConfig& Config, TSharedPtr<FMoQPublisherHandle>& OutPublisher);

    /**
     * Game thread. The relay refused or ended Namespace (a publish on it failed), so the next
     * CreatePublisher for it announces it again instead of trusting the announce cache.
     * moq_announce_namespace does not wait for the relay; the refusal shows only at
     * moq_create_publisher_ex or moq_publish_data, and a refused namespace may be announced
     * again (moq_ffi.h, moq_announce_namespace).
     */
    void MarkNamespaceRefused(const FString& Namespace);

    FMoQResult Subscribe(const FMoQSubscriptionConfig& Config, TSharedPtr<FMoQSubscriberHandle>& OutSubscriber);
    void Unsubscribe(const TSharedPtr<FMoQSubscriberHandle>& SubscriberHandle);

private:
    /** Reached from moq_subscribe callbacks through an opaque token (TRF-12). */
    struct FSubscriberBinding
    {
        TFunction<void(const TArray64<uint8>&)> DataHandler;
    };

    struct FSubscriberEntry
    {
        TSharedPtr<FSubscriberBinding, ESPMode::ThreadSafe> Binding;
        void* Token = nullptr;
    };

    static void HandleConnectionStateThunk(void* UserData, MoqConnectionState State);
    /**
     * Records State for Attempt if it is still current and queues the game-thread handling.
     * EndReason, when not empty, becomes the session's last connect error. Returns false if the
     * attempt is stale, already ended, or no wrapper is bound.
     */
    static bool ReportAttemptState(FMoQConnectAttempt& Attempt, MoqConnectionState State, const FString& EndReason);
    /** Body of the background connect task. */
    static void RunConnectAttempt(const FMoQFfiApi& InApi, const FMoQClientRef& InClient, FMoQConnectAttempt& Attempt, void* Token, const FString& Url, const FString& InRelayToken);
    /** Game thread: applies a state change of attempt AttemptId (0 = no attempt) and broadcasts it. */
    void HandleConnectionStateOnGameThread(uint64 AttemptId, MoqConnectionState State);
    /** Test entry point: records State for the current attempt and dispatches it. */
    void HandleConnectionStateInternal(MoqConnectionState State);

    static void HandleSubscriberDataThunk(void* UserData, const uint8_t* Data, size_t DataLen);
#if WITH_DEV_AUTOMATION_TESTS
    static void InvokeSubscriberThunkForTest(const TFunction<void(const TArray64<uint8>&)>& Callback, const TArray64<uint8>& Payload);
#endif

    /**
     * FfiText with the connect URL and the relay token redacted. Every moq-ffi message this
     * wrapper logs, stores or returns goes through it: moq_last_error() is thread-local and
     * outlives later successful calls, so text that quoted the connect URL can resurface in an
     * unrelated failure. Game thread, like the members it reads (set in Initialize).
     */
    FString RedactSecrets(const FString& FfiText) const;
    bool ValidateInitialized(FString& OutReason) const;
    FMoQClientRef GetClient() const;
    /** Makes the current attempt stale and unregisters its token. Game thread. */
    void InvalidateAttempt();
    /** Takes the current client out of the session; disconnects it first if bDisconnect. */
    void ReleaseClient(bool bDisconnect);
    FMoQResult AnnounceOnClient(const FMoQClientRef& ClientRef, const FString& Normalized);
    void RemoveSubscriberBinding(MoqSubscriber* Subscriber);
    void ClearSubscriberBindings();
    void ClearAnnouncedNamespaces();

    FMoQFfiApiRef Api;
    FString RelayUrl;
    /** Secret; never logged. */
    FString RelayToken;
    /** RelayUrl with RelayToken appended; what moq_connect receives. Never logged. */
    FString ConnectUrl;
    FThreadSafeBool bInitialized = false;

    /** Current client; swapped on the game thread, read (snapshot) from any thread. */
    FMoQClientRef Client;
    mutable FCriticalSection ClientMutex;

    TSharedRef<FMoQConnectionContext, ESPMode::ThreadSafe> ConnectionContext;
    /** Game thread only. */
    TSharedPtr<FMoQConnectAttempt, ESPMode::ThreadSafe> ActiveAttempt;
    void* ActiveAttemptToken = nullptr;
    uint64 NextAttemptId = 0;

    /** Namespaces announced on AnnouncedClient; a different client starts from an empty set (TRF-8). */
    TSet<FString> AnnouncedNamespaces;
    /** Announced namespaces to announce again on their next use (MarkNamespaceRefused). Same lock. */
    TSet<FString> ReannounceNamespaces;
    const FMoQSessionHandle* AnnouncedClient = nullptr;
    mutable FCriticalSection NamespaceMutex;

    TMap<MoqSubscriber*, FSubscriberEntry> SubscriberBindings;
    mutable FCriticalSection SubscriberMutex;

    FMoQConnectionStateDelegate ConnectionStateDelegate;
    TWeakPtr<FMoQSessionWrapper, ESPMode::ThreadSafe> SelfWeak;

    // Unconditional: a friend declaration must not depend on WITH_DEV_AUTOMATION_TESTS. Defined in
    // Private/Testing/MoQTesting.cpp; tests reach it through Public/Testing/MoQTesting.h (WP-T2).
    friend class FMoQSessionWrapperTestHelper;
};
