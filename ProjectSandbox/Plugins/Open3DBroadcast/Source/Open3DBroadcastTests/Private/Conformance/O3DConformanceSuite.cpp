// Copyright 2026 Lifelike & Believable. All Rights Reserved.
// Portions Copyright (c) Open3DStream Contributors
//
// Transport conformance suite (ADR 0006 §4, WP-T2; replaces the SHR-5 placeholders
// Open3DBroadcast.Generic.Concurrency.MultipleSends, .Performance.Backpressure and
// .Stats.ConsistencyUnderLoad). One test per registered transport and case:
// Open3DBroadcast.Conformance.<Transport>.<Case>. Profiles are registered by
// O3DConformanceProfiles.cpp (built-in transports) and, once it has a test module, by the WebRTC
// add-on plugin (WP-T2e).
//
// Everything is offline: 127.0.0.1 sockets on ephemeral ports or a fake FFI table. Waits poll a
// condition against a deadline and never sleep.

#include "O3DConformance.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "HAL/Runnable.h"
#include "HAL/RunnableThread.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeLock.h"
#include "O3DTestFakes.h"
#include "O3DTestHarness.h"
#include "O3DPerformanceMetrics.h"
#include "O3DUnifiedMessage.h"
#include "Transport/O3DConnectionState.h"
#include "Transport/O3DTransportRegistry.h"

#include <atomic>

namespace O3DConformanceSuite
{
	constexpr int32 NumSendThreads = 4;
	constexpr int32 SendsPerThread = 250;
	constexpr int32 RoundTripFrames = 20;
	/** A send that takes longer than this counts as blocking (ADR 0007: SendSerialized never blocks). */
	constexpr double MaxNonBlockingSendSeconds = 0.5;
	constexpr double ProbeIntervalSeconds = 0.05;

	const TCHAR* const CommandSeparator = TEXT("|");

	/** Sends one payload repeatedly from its own thread and counts the results. */
	class FSendWorker final : public FRunnable
	{
	public:
		FSendWorker(IOpen3DSender& InSender, TArray<uint8> InPayload, int32 InSends)
			: Sender(InSender)
			, Payload(MoveTemp(InPayload))
			, Sends(InSends)
		{
		}

		virtual uint32 Run() override
		{
			for (int32 Index = 0; Index < Sends; ++Index)
			{
				if (Sender.SendSerialized(FO3DSendPayload::MakeCopy(Payload.GetData(), Payload.Num(), TEXT("conformance"), static_cast<double>(Index))) == EO3DSendResult::Queued)
				{
					Accepted.fetch_add(1);
				}
				else
				{
					Rejected.fetch_add(1);
				}
			}
			bDone.store(true);
			return 0;
		}

		IOpen3DSender& Sender;
		const TArray<uint8> Payload;
		const int32 Sends;
		std::atomic<int32> Accepted{0};
		std::atomic<int32> Rejected{0};
		std::atomic<bool> bDone{false};
	};

	/** Records every control payload a receiver delivers. Thread-safe: transports may call it on any thread. */
	class FRecordingControlSink final : public IO3DReceiverControlSink
	{
	public:
		virtual void SubmitControl(TConstArrayView<uint8> Payload, const FString& /*StreamId*/, double /*ReceiveTimeSec*/) override
		{
			FScopeLock Lock(&Mutex);
			Payloads.Emplace(Payload.GetData(), Payload.Num());
		}
		TArray<TArray<uint8>> Get() const
		{
			FScopeLock Lock(&Mutex);
			return Payloads;
		}
		int32 Num() const
		{
			FScopeLock Lock(&Mutex);
			return Payloads.Num();
		}

	private:
		mutable FCriticalSection Mutex;
		TArray<TArray<uint8>> Payloads;
	};

	/** A control payload whose bytes identify it; sizes vary up to the largest the envelope allows. */
	TArray<uint8> MakeControlPayload(int32 Index)
	{
		const int32 Size = (Index % 3 == 2) ? O3DS::UnifiedMaxControlPayloadSize : 16 + Index * 37;
		TArray<uint8> Payload;
		Payload.SetNumUninitialized(Size);
		for (int32 Byte = 0; Byte < Size; ++Byte)
		{
			Payload[Byte] = static_cast<uint8>((Index * 131 + Byte * 7 + 3) & 0xFF);
		}
		return Payload;
	}

	TArray<uint8> MakeControlEnvelope(int32 Index)
	{
		TArray<uint8> Envelope;
		O3DS::WriteControlEnvelope(MakeControlPayload(Index), static_cast<double>(Index), Envelope);
		return Envelope;
	}

	/** Upper bound on SendControl calls per worker, so a transport that records every send (the fake) stays small. */
	constexpr int32 MaxControlSendsPerThread = 20000;

	/** Calls SendControl in a loop until told to stop (or the cap), counting results. */
	class FControlSendWorker final : public FRunnable
	{
	public:
		FControlSendWorker(IOpen3DSender& InSender, TArray<uint8> InEnvelope)
			: Sender(InSender)
			, Envelope(MoveTemp(InEnvelope))
		{
		}

		virtual uint32 Run() override
		{
			for (int32 Sent = 0; Sent < MaxControlSendsPerThread && !bStop.load(); ++Sent)
			{
				const double Start = FPlatformTime::Seconds();
				const bool bAccepted = Sender.SendControl(Envelope.GetData(), Envelope.Num()) == EO3DSendResult::Queued;
				if (FPlatformTime::Seconds() - Start > MaxNonBlockingSendSeconds)
				{
					Blocked.fetch_add(1);
				}
				(bAccepted ? Accepted : Rejected).fetch_add(1);
			}
			return 0;
		}

		int32 Calls() const { return Accepted.load() + Rejected.load(); }

		IOpen3DSender& Sender;
		const TArray<uint8> Envelope;
		std::atomic<bool> bStop{false};
		std::atomic<int32> Accepted{0};
		std::atomic<int32> Rejected{0};
		std::atomic<int32> Blocked{0};
	};

	bool IsMonotonic(const FO3DTransportStats& Before, const FO3DTransportStats& After)
	{
		return After.FramesSent >= Before.FramesSent
			&& After.FramesReceived >= Before.FramesReceived
			&& After.BytesSent >= Before.BytesSent
			&& After.BytesReceived >= Before.BytesReceived
			&& After.DroppedFrames >= Before.DroppedFrames;
	}

	FString DescribeStats(const FO3DTransportStats& Stats)
	{
		return FString::Printf(TEXT("sent=%lld recv=%lld bytesSent=%lld bytesRecv=%lld dropped=%lld"),
			Stats.FramesSent, Stats.FramesReceived, Stats.BytesSent, Stats.BytesReceived, Stats.DroppedFrames);
	}

	TArray<uint8> MakePayload()
	{
		const TArray<TArray<uint8>> Frames = O3DTests::MakeRecordedFrames(TEXT("ConformanceActor"), 1);
		return Frames.Num() > 0 ? Frames[0] : TArray<uint8>();
	}

	TArray<uint8> MakePayloadOfSize(int32 Size)
	{
		TArray<uint8> Payload;
		Payload.SetNumUninitialized(FMath::Max(Size, 1));
		for (int32 Index = 0; Index < Payload.Num(); ++Index)
		{
			Payload[Index] = static_cast<uint8>((Index * 31 + 7) & 0xFF);
		}
		return Payload;
	}

	/** A started sender and receiver on one endpoint that have exchanged at least one frame. */
	struct FConnectedPair
	{
		TSharedPtr<IOpen3DSender> Sender;
		TSharedPtr<IOpen3DReceiver> Receiver;
		TSharedPtr<FO3DRecordingFrameConsumer> Consumer;
		TArray<uint8> Probe;
		FO3DConformanceFixture* Fixture = nullptr;

		void Pump() const
		{
			Fixture->Pump();
			if (Receiver.IsValid())
			{
				Receiver->Poll();
			}
			if (Sender.IsValid())
			{
				Sender->Tick(0.0f);
			}
		}

		~FConnectedPair()
		{
			if (Receiver.IsValid())
			{
				Receiver->Stop();
			}
			if (Sender.IsValid())
			{
				Sender->Stop();
			}
			if (Fixture)
			{
				Fixture->Pump();
			}
		}
	};

	/** Starts both sides and sends probe frames until one arrives or the profile's timeout passes. */
	bool Connect(FAutomationTestBase& Test, const FO3DConformanceProfile& Profile, FO3DConformanceFixture& Fixture, const FO3DTransportConfig& SenderConfig, FConnectedPair& Pair,
		const TSharedPtr<IO3DReceiverControlSink, ESPMode::ThreadSafe>& ControlSink = nullptr)
	{
		Pair.Fixture = &Fixture;
		Pair.Sender = Fixture.CreateSender();
		Pair.Receiver = Fixture.CreateReceiver();
		Pair.Consumer = MakeShared<FO3DRecordingFrameConsumer>();
		if (!Test.TestTrue(TEXT("Sender created"), Pair.Sender.IsValid()) || !Test.TestTrue(TEXT("Receiver created"), Pair.Receiver.IsValid()))
		{
			return false;
		}

		const TArray<TArray<uint8>> ProbeFrames = O3DTests::MakeRecordedFrames(TEXT("__o3d_conformance_probe__"), 1);
		if (!Test.TestEqual(TEXT("Probe frame built"), ProbeFrames.Num(), 1))
		{
			return false;
		}
		Pair.Probe = ProbeFrames[0];

		if (!Test.TestTrue(TEXT("Sender initializes"), Pair.Sender->Initialize(SenderConfig).IsOk())
			|| !Test.TestTrue(TEXT("Receiver initializes"), Pair.Receiver->Initialize(Fixture.MakeReceiverConfig()).IsOk()))
		{
			return false;
		}
		Pair.Receiver->SetConsumer(Pair.Consumer);
		if (ControlSink.IsValid())
		{
			Pair.Receiver->SetControlSink(ControlSink); // before Start, as the interface requires
		}
		if (!Test.TestTrue(TEXT("Sender starts"), Pair.Sender->Start().IsOk()) || !Test.TestTrue(TEXT("Receiver starts"), Pair.Receiver->Start().IsOk()))
		{
			return false;
		}

		double NextProbe = 0.0;
		const bool bConnected = O3DTests::PollUntil(Profile.ConnectTimeoutSeconds,
			[&Pair]() { return Pair.Consumer->Num() > 0; },
			[&Pair, &NextProbe]()
			{
				Pair.Pump();
				const double Now = FPlatformTime::Seconds();
				if (Now >= NextProbe)
				{
					NextProbe = Now + ProbeIntervalSeconds;
					Pair.Sender->SendSerialized(FO3DSendPayload::MakeCopy(Pair.Probe.GetData(), Pair.Probe.Num(), TEXT("probe"), Now));
				}
			});
		return Test.TestTrue(TEXT("Sender and receiver exchange a probe frame"), bConnected);
	}

	/** Checks a send result with a message that names both values. */
	void ExpectSendResult(FAutomationTestBase& Test, const TCHAR* What, EO3DSendResult Actual, EO3DSendResult Expected)
	{
		Test.TestTrue(*FString::Printf(TEXT("%s returns %s (got %s)"), What, LexToString(Expected), LexToString(Actual)), Actual == Expected);
	}

	/** Records every connection-state callback: the state, the reason and whether it ran on the game thread. Thread-safe. */
	struct FStateRecorder : public TSharedFromThis<FStateRecorder, ESPMode::ThreadSafe>
	{
		struct FEntry
		{
			EO3DConnectionState State = EO3DConnectionState::Idle;
			EO3DTransportError Code = EO3DTransportError::None;
			bool bOnGameThread = false;
		};

		FO3DConnectionStateCallback MakeCallback()
		{
			// Weak, so a callback that outlives the test cannot touch a destroyed recorder.
			const TWeakPtr<FStateRecorder, ESPMode::ThreadSafe> Weak = AsShared();
			return [Weak](EO3DConnectionState State, const FO3DTransportResult& Reason)
			{
				if (const TSharedPtr<FStateRecorder, ESPMode::ThreadSafe> Pinned = Weak.Pin())
				{
					FScopeLock Lock(&Pinned->Mutex);
					FEntry Entry;
					Entry.State = State;
					Entry.Code = Reason.Code;
					Entry.bOnGameThread = IsInGameThread();
					Pinned->Entries.Add(Entry);
				}
			};
		}

		TArray<FEntry> Get() const
		{
			FScopeLock Lock(&Mutex);
			return Entries;
		}

		int32 Num() const
		{
			FScopeLock Lock(&Mutex);
			return Entries.Num();
		}

		mutable FCriticalSection Mutex;
		TArray<FEntry> Entries;
	};

	/** The last recorded state matches GetConnectionState() and GetStats().State. */
	template <typename TInstance>
	void ExpectStateConsistent(FAutomationTestBase& Test, const TCHAR* Who, const TInstance& Instance, const FStateRecorder& Recorder)
	{
		const EO3DConnectionState Now = Instance.GetConnectionState();
		Test.TestTrue(*FString::Printf(TEXT("%s: Stats.State matches GetConnectionState (%s)"), Who, LexToString(Now)), Instance.GetStats().State == Now);
		const TArray<FStateRecorder::FEntry> Entries = Recorder.Get();
		if (Entries.Num() > 0)
		{
			Test.TestTrue(*FString::Printf(TEXT("%s: the last callback reported the current state (%s, last %s)"), Who, LexToString(Now), LexToString(Entries.Last().State)),
				Entries.Last().State == Now);
		}
	}

	// ── Cases ────────────────────────────────────────────────────────────────────────────

	bool RunStopIsIdempotent(FAutomationTestBase& Test, const FO3DConformanceProfile&, FO3DConformanceFixture& Fixture)
	{
		{
			// Stop on a sender that never started must be harmless.
			TSharedPtr<IOpen3DSender> Fresh = Fixture.CreateSender();
			if (!Test.TestTrue(TEXT("Sender created"), Fresh.IsValid()))
			{
				return false;
			}
			Fresh->Stop();
			Fresh->Stop();
		}

		TSharedPtr<IOpen3DSender> Sender = Fixture.CreateSender();
		if (!Test.TestTrue(TEXT("Sender created"), Sender.IsValid()))
		{
			return false;
		}
		Test.TestTrue(TEXT("Initialize"), Sender->Initialize(Fixture.MakeSenderConfig()).IsOk());
		Test.TestTrue(TEXT("Start"), Sender->Start().IsOk());
		Fixture.Pump();
		Sender->Stop();
		Sender->Stop();
		Fixture.Pump();

		const TArray<uint8> Payload = MakePayload();
		const FO3DTransportStats Before = Sender->GetStats();
		ExpectSendResult(Test, TEXT("SendSerialized after Stop"), Sender->SendSerialized(FO3DSendPayload::MakeCopy(Payload.GetData(), Payload.Num(), TEXT("stopped"), 0.0)), EO3DSendResult::NotRunning);
		Test.TestEqual(TEXT("No frame counted as sent after Stop"), Sender->GetStats().FramesSent, Before.FramesSent);
		Sender.Reset();
		Fixture.Pump();
		return true;
	}

	bool RunRestartAfterStop(FAutomationTestBase& Test, const FO3DConformanceProfile&, FO3DConformanceFixture& Fixture)
	{
		TSharedPtr<IOpen3DSender> Sender = Fixture.CreateSender();
		if (!Test.TestTrue(TEXT("Sender created"), Sender.IsValid()))
		{
			return false;
		}
		const FO3DTransportConfig Config = Fixture.MakeSenderConfig();
		Test.TestTrue(TEXT("Initialize"), Sender->Initialize(Config).IsOk());
		Test.TestTrue(TEXT("Start"), Sender->Start().IsOk());
		Fixture.Pump();
		Sender->Stop();
		Fixture.Pump();

		Test.TestTrue(TEXT("Start after Stop without Initialize"), Sender->Start().IsOk());
		Fixture.Pump();
		Sender->Stop();
		Fixture.Pump();

		Test.TestTrue(TEXT("Initialize after Stop"), Sender->Initialize(Config).IsOk());
		Test.TestTrue(TEXT("Start after re-Initialize"), Sender->Start().IsOk());
		Fixture.Pump();
		Sender->Stop();
		Sender.Reset();
		Fixture.Pump();
		return true;
	}

	bool RunReceiverLifecycle(FAutomationTestBase& Test, const FO3DConformanceProfile&, FO3DConformanceFixture& Fixture)
	{
		TSharedPtr<IOpen3DReceiver> Receiver = Fixture.CreateReceiver();
		if (!Test.TestTrue(TEXT("Receiver created"), Receiver.IsValid()))
		{
			return false;
		}
		const TSharedPtr<FO3DRecordingFrameConsumer> Consumer = MakeShared<FO3DRecordingFrameConsumer>();
		Receiver->Stop(); // before Initialize: harmless
		Test.TestTrue(TEXT("Initialize"), Receiver->Initialize(Fixture.MakeReceiverConfig()).IsOk());
		Receiver->SetConsumer(Consumer);
		Test.TestEqual(TEXT("Poll before Start delivers nothing"), Receiver->Poll(), 0);
		Test.TestTrue(TEXT("Start"), Receiver->Start().IsOk());
		Fixture.Pump();
		Receiver->Poll();
		Receiver->Stop();
		Receiver->Stop();
		Fixture.Pump();
		Test.TestEqual(TEXT("Poll after Stop delivers nothing"), Receiver->Poll(), 0);
		Test.TestEqual(TEXT("No frame reached the consumer without a sender"), Consumer->Num(), 0);
		Receiver.Reset();
		Fixture.Pump();
		return true;
	}

	bool RunSendRejectedWhenNotRunning(FAutomationTestBase& Test, const FO3DConformanceProfile&, FO3DConformanceFixture& Fixture)
	{
		TSharedPtr<IOpen3DSender> Sender = Fixture.CreateSender();
		if (!Test.TestTrue(TEXT("Sender created"), Sender.IsValid()))
		{
			return false;
		}
		const TArray<uint8> Payload = MakePayload();
		ExpectSendResult(Test, TEXT("SendSerialized before Initialize"), Sender->SendSerialized(FO3DSendPayload::MakeCopy(Payload.GetData(), Payload.Num(), TEXT("early"), 0.0)), EO3DSendResult::NotRunning);
		Test.TestTrue(TEXT("Initialize"), Sender->Initialize(Fixture.MakeSenderConfig()).IsOk());
		ExpectSendResult(Test, TEXT("SendSerialized before Start"), Sender->SendSerialized(FO3DSendPayload::MakeCopy(Payload.GetData(), Payload.Num(), TEXT("early"), 0.0)), EO3DSendResult::NotRunning);
		Test.TestEqual(TEXT("No frame counted as sent"), Sender->GetStats().FramesSent, static_cast<int64>(0));
		Sender->Stop();
		Sender.Reset();
		Fixture.Pump();
		return true;
	}

	bool RunBackpressure(FAutomationTestBase& Test, const FO3DConformanceProfile& Profile, FO3DConformanceFixture& Fixture)
	{
		if (!Test.TestTrue(TEXT("Profile sets a backpressure payload size"), Profile.BackpressurePayloadBytes > 0))
		{
			return false;
		}

		FConnectedPair Pair;
		TSharedPtr<IOpen3DSender> Sender;
		if (Profile.bBackpressureNeedsPeer)
		{
			if (!Connect(Test, Profile, Fixture, Fixture.MakeBackpressureSenderConfig(), Pair))
			{
				return false;
			}
			Sender = Pair.Sender;
		}
		else
		{
			Sender = Fixture.CreateSender();
			if (!Test.TestTrue(TEXT("Sender created"), Sender.IsValid())
				|| !Test.TestTrue(TEXT("Initialize"), Sender->Initialize(Fixture.MakeBackpressureSenderConfig()).IsOk())
				|| !Test.TestTrue(TEXT("Start"), Sender->Start().IsOk()))
			{
				return false;
			}
			Fixture.Pump();
		}

		const TArray<uint8> Payload = MakePayloadOfSize(Profile.BackpressurePayloadBytes);
		Fixture.HoldSenderWorker(*Sender, true);
		const FO3DTransportStats Before = Sender->GetStats();
		int32 Rejected = 0;
		int32 RejectedOther = 0;
		EO3DSendResult FirstOther = EO3DSendResult::Queued;
		double SlowestSend = 0.0;
		for (int32 Index = 0; Index < FMath::Max(1, Profile.BackpressureSendCount); ++Index)
		{
			const double Start = FPlatformTime::Seconds();
			const EO3DSendResult Result = Sender->SendSerialized(FO3DSendPayload::MakeCopy(Payload.GetData(), Payload.Num(), TEXT("backpressure"), Start));
			if (Result == EO3DSendResult::DroppedBackpressure)
			{
				++Rejected;
			}
			else if (Result != EO3DSendResult::Queued && RejectedOther++ == 0)
			{
				FirstOther = Result;
			}
			SlowestSend = FMath::Max(SlowestSend, FPlatformTime::Seconds() - Start);
		}
		const FO3DTransportStats After = Sender->GetStats();
		Fixture.HoldSenderWorker(*Sender, false);

		Test.TestTrue(TEXT("At least one send was dropped with DroppedBackpressure"), Rejected > 0);
		Test.TestEqual(*FString::Printf(TEXT("Every refused send returned DroppedBackpressure (first other result: %s)"), LexToString(FirstOther)), RejectedOther, 0);
		Test.TestTrue(*FString::Printf(TEXT("DroppedFrames grew by the drops (%lld -> %lld, %d rejected)"), Before.DroppedFrames, After.DroppedFrames, Rejected),
			After.DroppedFrames - Before.DroppedFrames >= Rejected && Rejected > 0);
		Test.TestTrue(*FString::Printf(TEXT("No send blocked (slowest %.3f s)"), SlowestSend), SlowestSend < MaxNonBlockingSendSeconds);

		if (!Profile.bBackpressureNeedsPeer)
		{
			Sender->Stop();
			Sender.Reset();
			Fixture.Pump();
		}
		return true;
	}

	/** Four threads send while the game thread samples GetStats; returns false if a sample went backwards. */
	bool RunConcurrentSends(FAutomationTestBase& Test, FO3DConformanceFixture& Fixture, bool bCheckMonotonic)
	{
		TSharedPtr<IOpen3DSender> Sender = Fixture.CreateSender();
		if (!Test.TestTrue(TEXT("Sender created"), Sender.IsValid())
			|| !Test.TestTrue(TEXT("Initialize"), Sender->Initialize(Fixture.MakeSenderConfig()).IsOk())
			|| !Test.TestTrue(TEXT("Start"), Sender->Start().IsOk()))
		{
			return false;
		}
		Fixture.Pump();

		const TArray<uint8> Payload = MakePayload();
		TArray<TUniquePtr<FSendWorker>> Workers;
		TArray<FRunnableThread*> Threads;
		for (int32 Index = 0; Index < NumSendThreads; ++Index)
		{
			Workers.Add(MakeUnique<FSendWorker>(*Sender, Payload, SendsPerThread));
			FRunnableThread* Thread = FRunnableThread::Create(Workers.Last().Get(), *FString::Printf(TEXT("O3DConformanceSend_%d"), Index));
			if (!Thread)
			{
				Test.AddError(TEXT("Could not create a send thread"));
				Workers.Last()->bDone.store(true);
			}
			Threads.Add(Thread);
		}

		int32 Samples = 0;
		int32 Regressions = 0;
		FString FirstRegression;
		FO3DTransportStats Previous = Sender->GetStats();
		auto AllDone = [&Workers]()
		{
			for (const TUniquePtr<FSendWorker>& Worker : Workers)
			{
				if (!Worker->bDone.load())
				{
					return false;
				}
			}
			return true;
		};
		while (!AllDone())
		{
			Fixture.Pump();
			Sender->Tick(0.0f);
			const FO3DTransportStats Current = Sender->GetStats();
			++Samples;
			if (!IsMonotonic(Previous, Current))
			{
				if (Regressions++ == 0)
				{
					FirstRegression = FString::Printf(TEXT("%s -> %s"), *DescribeStats(Previous), *DescribeStats(Current));
				}
			}
			Previous = Current;
			FPlatformProcess::YieldThread();
		}

		int32 Accepted = 0;
		int32 Rejected = 0;
		for (int32 Index = 0; Index < Threads.Num(); ++Index)
		{
			if (Threads[Index])
			{
				Threads[Index]->WaitForCompletion();
				delete Threads[Index];
			}
			Accepted += Workers[Index]->Accepted.load();
			Rejected += Workers[Index]->Rejected.load();
		}

		const FO3DTransportStats Final = Sender->GetStats();
		Test.TestEqual(TEXT("Every send returned"), Accepted + Rejected, NumSendThreads * SendsPerThread);
		Test.TestTrue(TEXT("Final stats are not below the last sample"), IsMonotonic(Previous, Final));
		if (bCheckMonotonic)
		{
			Test.TestEqual(*FString::Printf(TEXT("Stats never went backwards over %d samples (first: %s)"), Samples, *FirstRegression), Regressions, 0);
		}
		Test.AddInfo(FString::Printf(TEXT("%d accepted, %d rejected; final %s"), Accepted, Rejected, *DescribeStats(Final)));

		Sender->Stop();
		Sender.Reset();
		Fixture.Pump();
		return true;
	}

	/** Samples a receiver's GetStats from its own thread until stopped and counts samples that went backwards. */
	class FReceiverStatsSampler final : public FRunnable
	{
	public:
		explicit FReceiverStatsSampler(const IOpen3DReceiver& InReceiver)
			: Receiver(InReceiver)
		{
		}

		virtual uint32 Run() override
		{
			FO3DTransportStats Previous = Receiver.GetStats();
			while (!bStop.load())
			{
				const FO3DTransportStats Current = Receiver.GetStats();
				++Samples;
				if (!IsMonotonic(Previous, Current) && Regressions++ == 0)
				{
					FirstRegression = FString::Printf(TEXT("%s -> %s"), *DescribeStats(Previous), *DescribeStats(Current));
				}
				Previous = Current;
				FPlatformProcess::YieldThread();
			}
			return 0;
		}

		const IOpen3DReceiver& Receiver;
		std::atomic<bool> bStop{false};
		// Read by the test only after the thread completed.
		int32 Samples = 0;
		int32 Regressions = 0;
		FString FirstRegression;
	};

	/**
	 * WP-R3 (TR-9): IOpen3DReceiver allows GetStats from any thread while Poll runs on the game
	 * thread. A torn or unsynchronised read rarely shows on x64 without a thread sanitizer, so
	 * this mainly guards the contract: counters read elsewhere never go backwards.
	 */
	bool RunReceiverStatsFromAnyThread(FAutomationTestBase& Test, const FO3DConformanceProfile& Profile, FO3DConformanceFixture& Fixture)
	{
		FConnectedPair Pair;
		if (!Connect(Test, Profile, Fixture, Fixture.MakeSenderConfig(), Pair))
		{
			return false;
		}
		const TArray<TArray<uint8>> Recorded = O3DTests::MakeRecordedFrames(TEXT("ConformanceActor"), RoundTripFrames);
		if (!Test.TestEqual(TEXT("Recorded frames built"), Recorded.Num(), RoundTripFrames))
		{
			return false;
		}

		const int64 ReceivedBefore = Pair.Receiver->GetStats().FramesReceived;
		FReceiverStatsSampler Sampler(*Pair.Receiver);
		FRunnableThread* Thread = FRunnableThread::Create(&Sampler, TEXT("O3DConformanceReceiverStats"));
		if (!Test.TestNotNull(TEXT("Sampler thread created"), Thread))
		{
			return false;
		}
		for (const TArray<uint8>& Frame : Recorded)
		{
			Pair.Sender->SendSerialized(FO3DSendPayload::MakeCopy(Frame.GetData(), Frame.Num(), TEXT("ConformanceActor"), FPlatformTime::Seconds()));
			Pair.Pump();
		}
		// Unreliable transports may lose some frames; the check needs frames arriving, not all of them.
		O3DTests::PollUntil(Profile.ConnectTimeoutSeconds,
			[&Pair, ReceivedBefore]() { return Pair.Receiver->GetStats().FramesReceived - ReceivedBefore >= RoundTripFrames; },
			[&Pair]() { Pair.Pump(); });
		Sampler.bStop.store(true);
		Thread->WaitForCompletion();
		delete Thread;

		const int64 Received = Pair.Receiver->GetStats().FramesReceived - ReceivedBefore;
		Test.TestTrue(*FString::Printf(TEXT("Frames arrived while the sampler ran (%lld)"), Received), Received > 0);
		Test.TestTrue(TEXT("The sampler read the stats"), Sampler.Samples > 0);
		Test.TestEqual(*FString::Printf(TEXT("Receiver stats never went backwards over %d samples (first: %s)"), Sampler.Samples, *Sampler.FirstRegression), Sampler.Regressions, 0);
		return true;
	}

	bool RunRoundTrip(FAutomationTestBase& Test, const FO3DConformanceProfile& Profile, FO3DConformanceFixture& Fixture)
	{
		FConnectedPair Pair;
		if (!Connect(Test, Profile, Fixture, Fixture.MakeSenderConfig(), Pair))
		{
			return false;
		}

		const TArray<TArray<uint8>> Recorded = O3DTests::MakeRecordedFrames(TEXT("ConformanceActor"), RoundTripFrames);
		if (!Test.TestEqual(TEXT("Recorded frames built"), Recorded.Num(), RoundTripFrames))
		{
			return false;
		}
		for (int32 Index = 0; Index < Recorded.Num(); ++Index)
		{
			// A transient full queue is backpressure, not loss: retry until accepted or the deadline.
			const TArray<uint8>& Frame = Recorded[Index];
			const bool bQueued = O3DTests::PollUntil(Profile.ConnectTimeoutSeconds,
				[&Pair, &Frame, Index]() { return Pair.Sender->SendSerialized(FO3DSendPayload::MakeCopy(Frame.GetData(), Frame.Num(), TEXT("ConformanceActor"), static_cast<double>(Index))) == EO3DSendResult::Queued; },
				[&Pair]() { Pair.Pump(); });
			if (!Test.TestTrue(*FString::Printf(TEXT("Frame %d accepted"), Index), bQueued))
			{
				return false;
			}
		}

		auto CollectNonProbe = [&Pair]()
		{
			TArray<TArray<uint8>> Out;
			for (const TArray<uint8>& Frame : Pair.Consumer->GetFrames())
			{
				if (Frame != Pair.Probe)
				{
					Out.Add(Frame);
				}
			}
			return Out;
		};

		O3DTests::PollUntil(Profile.ConnectTimeoutSeconds,
			[&CollectNonProbe]() { return CollectNonProbe().Num() >= RoundTripFrames; },
			[&Pair]() { Pair.Pump(); });

		const TArray<TArray<uint8>> Received = CollectNonProbe();
		Test.TestEqual(TEXT("Every recorded frame arrived exactly once"), Received.Num(), RoundTripFrames);
		int32 FirstMismatch = INDEX_NONE;
		for (int32 Index = 0; Index < FMath::Min(Received.Num(), Recorded.Num()); ++Index)
		{
			if (Received[Index] != Recorded[Index])
			{
				FirstMismatch = Index;
				break;
			}
		}
		Test.TestEqual(TEXT("Frames byte-exact and in order (first mismatch)"), FirstMismatch, static_cast<int32>(INDEX_NONE));
		return true;
	}

	bool RunMetricsCountWhatWasSent(FAutomationTestBase& Test, const FO3DConformanceProfile& Profile, FO3DConformanceFixture& Fixture)
	{
		const TSharedPtr<FO3DSenderMetricsHandle, ESPMode::ThreadSafe> Metrics = FO3DPerformanceMetrics::Get().AcquireSenderMetrics(TEXT("Conformance sender"));
		FO3DTransportConfig SenderConfig = Fixture.MakeSenderConfig();
		SenderConfig.SenderMetrics = Metrics;
		FConnectedPair Pair;
		if (!Connect(Test, Profile, Fixture, SenderConfig, Pair))
		{
			return false;
		}

		const TArray<TArray<uint8>> Recorded = O3DTests::MakeRecordedFrames(TEXT("ConformanceActor"), RoundTripFrames);
		const int64 FramesSentBefore = Pair.Sender->GetStats().FramesSent;
		const uint64 BytesSentBefore = Metrics->GetCounters().BytesSent.load();
		uint64 RecordedBytes = 0;
		for (int32 Index = 0; Index < Recorded.Num(); ++Index)
		{
			const TArray<uint8>& Frame = Recorded[Index];
			RecordedBytes += static_cast<uint64>(Frame.Num());
			const bool bQueued = O3DTests::PollUntil(Profile.ConnectTimeoutSeconds,
				[&Pair, &Frame, Index]() { return Pair.Sender->SendSerialized(FO3DSendPayload::MakeCopy(Frame.GetData(), Frame.Num(), TEXT("ConformanceActor"), static_cast<double>(Index))) == EO3DSendResult::Queued; },
				[&Pair]() { Pair.Pump(); });
			if (!Test.TestTrue(*FString::Printf(TEXT("Frame %d accepted"), Index), bQueued))
			{
				return false;
			}
		}
		auto Delivered = [&Pair]()
		{
			int32 Count = 0;
			for (const TArray<uint8>& Frame : Pair.Consumer->GetFrames())
			{
				Count += Frame != Pair.Probe ? 1 : 0;
			}
			return Count;
		};
		O3DTests::PollUntil(Profile.ConnectTimeoutSeconds, [&Delivered]() { return Delivered() >= RoundTripFrames; }, [&Pair]() { Pair.Pump(); });
		Test.TestEqual(TEXT("Every frame arrived"), Delivered(), RoundTripFrames);

		// Probes still in flight from Connect may be counted too, so these are lower bounds.
		Test.TestTrue(*FString::Printf(TEXT("Stats.FramesSent counts the delivered frames (%lld)"), Pair.Sender->GetStats().FramesSent - FramesSentBefore),
			Pair.Sender->GetStats().FramesSent - FramesSentBefore >= RoundTripFrames);
		const uint64 BytesSent = Metrics->GetCounters().BytesSent.load() - BytesSentBefore;
		Test.TestTrue(*FString::Printf(TEXT("The sender metrics handle counts their bytes (%llu of %llu)"), BytesSent, RecordedBytes), BytesSent >= RecordedBytes);
		return true;
	}

	bool RunControlRoundTrip(FAutomationTestBase& Test, const FO3DConformanceProfile& Profile, FO3DConformanceFixture& Fixture)
	{
		const TSharedRef<FRecordingControlSink, ESPMode::ThreadSafe> Sink = MakeShared<FRecordingControlSink, ESPMode::ThreadSafe>();
		FConnectedPair Pair;
		if (!Connect(Test, Profile, Fixture, Fixture.MakeSenderConfig(), Pair, Sink))
		{
			return false;
		}
		if (!Test.TestTrue(TEXT("Sender supports control"), Pair.Sender->GetCapabilities().bControl)
			|| !Test.TestTrue(TEXT("Receiver supports control"), Pair.Receiver->GetCapabilities().bControl))
		{
			return false;
		}

		const TArray<TArray<uint8>> Recorded = O3DTests::MakeRecordedFrames(TEXT("ConformanceActor"), RoundTripFrames);
		if (!Test.TestEqual(TEXT("Recorded frames built"), Recorded.Num(), RoundTripFrames))
		{
			return false;
		}
		const int64 FramesSentBefore = Pair.Sender->GetStats().FramesSent;

		// A frame, then a control envelope after every second frame: control interleaved in-band.
		TArray<TArray<uint8>> SentControl;
		for (int32 Index = 0; Index < Recorded.Num(); ++Index)
		{
			const TArray<uint8>& Frame = Recorded[Index];
			const bool bFrameQueued = O3DTests::PollUntil(Profile.ConnectTimeoutSeconds,
				[&Pair, &Frame, Index]() { return Pair.Sender->SendSerialized(FO3DSendPayload::MakeCopy(Frame.GetData(), Frame.Num(), TEXT("ConformanceActor"), static_cast<double>(Index))) == EO3DSendResult::Queued; },
				[&Pair]() { Pair.Pump(); });
			if (!Test.TestTrue(*FString::Printf(TEXT("Frame %d accepted"), Index), bFrameQueued))
			{
				return false;
			}
			if (Index % 2 == 0)
			{
				const int32 ControlIndex = SentControl.Num();
				const TArray<uint8> Envelope = MakeControlEnvelope(ControlIndex);
				const bool bControlQueued = O3DTests::PollUntil(Profile.ConnectTimeoutSeconds,
					[&Pair, &Envelope]() { return Pair.Sender->SendControl(Envelope.GetData(), Envelope.Num()) == EO3DSendResult::Queued; },
					[&Pair]() { Pair.Pump(); });
				if (!Test.TestTrue(*FString::Printf(TEXT("Control %d accepted"), ControlIndex), bControlQueued))
				{
					return false;
				}
				SentControl.Add(MakeControlPayload(ControlIndex));
			}
		}

		auto CollectNonProbe = [&Pair]()
		{
			TArray<TArray<uint8>> Out;
			for (const TArray<uint8>& Frame : Pair.Consumer->GetFrames())
			{
				if (Frame != Pair.Probe)
				{
					Out.Add(Frame);
				}
			}
			return Out;
		};
		O3DTests::PollUntil(Profile.ConnectTimeoutSeconds,
			[&CollectNonProbe, &Sink, &SentControl]() { return CollectNonProbe().Num() >= RoundTripFrames && Sink->Num() >= SentControl.Num(); },
			[&Pair]() { Pair.Pump(); });

		const TArray<TArray<uint8>> Frames = CollectNonProbe();
		Test.TestEqual(TEXT("Every frame arrived exactly once; no control reached the frame consumer"), Frames.Num(), RoundTripFrames);
		bool bFramesExact = Frames.Num() == Recorded.Num();
		for (int32 Index = 0; bFramesExact && Index < Frames.Num(); ++Index)
		{
			bFramesExact = Frames[Index] == Recorded[Index];
		}
		Test.TestTrue(TEXT("Frames byte-exact and in order"), bFramesExact);

		const TArray<TArray<uint8>> Control = Sink->Get();
		Test.TestEqual(TEXT("Every control payload arrived exactly once"), Control.Num(), SentControl.Num());
		bool bControlExact = Control.Num() == SentControl.Num();
		for (int32 Index = 0; bControlExact && Index < Control.Num(); ++Index)
		{
			bControlExact = Control[Index] == SentControl[Index];
		}
		Test.TestTrue(TEXT("Control payloads byte-exact and in order"), bControlExact);
		// A sender may count a frame on its worker thread after the bytes have already reached
		// the receiver (NNG increments FramesSent once nng_send returns), so wait for the count
		// to settle before checking that control was not counted.
		O3DTests::PollUntil(Profile.ConnectTimeoutSeconds,
			[&Pair, FramesSentBefore]() { return Pair.Sender->GetStats().FramesSent - FramesSentBefore >= static_cast<int64>(RoundTripFrames); },
			[&Pair]() { Pair.Pump(); });
		Test.TestEqual(TEXT("Control is not counted as a sent frame"), Pair.Sender->GetStats().FramesSent - FramesSentBefore, static_cast<int64>(RoundTripFrames));
		return true;
	}

	bool RunControlRejectedWhenNotRunning(FAutomationTestBase& Test, const FO3DConformanceProfile&, FO3DConformanceFixture& Fixture)
	{
		TSharedPtr<IOpen3DSender> Sender = Fixture.CreateSender();
		if (!Test.TestTrue(TEXT("Sender created"), Sender.IsValid()) || !Test.TestTrue(TEXT("Sender supports control"), Sender->GetCapabilities().bControl))
		{
			return false;
		}
		const TArray<uint8> Envelope = MakeControlEnvelope(0);
		ExpectSendResult(Test, TEXT("SendControl before Initialize"), Sender->SendControl(Envelope.GetData(), Envelope.Num()), EO3DSendResult::NotRunning);
		Test.TestTrue(TEXT("Initialize"), Sender->Initialize(Fixture.MakeSenderConfig()).IsOk());
		ExpectSendResult(Test, TEXT("SendControl before Start"), Sender->SendControl(Envelope.GetData(), Envelope.Num()), EO3DSendResult::NotRunning);
		Test.TestTrue(TEXT("Start"), Sender->Start().IsOk());
		Fixture.Pump();
		const TArray<uint8> Frame = MakePayload();
		ExpectSendResult(Test, TEXT("SendControl with bytes that are not a control envelope"), Sender->SendControl(Frame.GetData(), Frame.Num()), EO3DSendResult::Invalid);
		Sender->Stop();
		ExpectSendResult(Test, TEXT("SendControl after Stop"), Sender->SendControl(Envelope.GetData(), Envelope.Num()), EO3DSendResult::NotRunning);
		Test.TestEqual(TEXT("No frame counted as sent"), Sender->GetStats().FramesSent, static_cast<int64>(0));
		Sender.Reset();
		Fixture.Pump();
		return true;
	}

	bool RunControlStopWhileSending(FAutomationTestBase& Test, const FO3DConformanceProfile& Profile, FO3DConformanceFixture& Fixture)
	{
		const TArray<uint8> Envelope = MakeControlEnvelope(1);
		for (int32 Cycle = 0; Cycle < FMath::Max(1, Profile.ControlStopCycles); ++Cycle)
		{
			TSharedPtr<IOpen3DSender> Sender = Fixture.CreateSender();
			if (!Test.TestTrue(TEXT("Sender created"), Sender.IsValid())
				|| !Test.TestTrue(TEXT("Initialize"), Sender->Initialize(Fixture.MakeSenderConfig()).IsOk())
				|| !Test.TestTrue(TEXT("Start"), Sender->Start().IsOk()))
			{
				return false;
			}
			Fixture.Pump();

			TArray<TUniquePtr<FControlSendWorker>> Workers;
			TArray<FRunnableThread*> Threads;
			for (int32 Index = 0; Index < NumSendThreads; ++Index)
			{
				Workers.Add(MakeUnique<FControlSendWorker>(*Sender, Envelope));
				Threads.Add(FRunnableThread::Create(Workers.Last().Get(), *FString::Printf(TEXT("O3DConformanceControl_%d"), Index)));
			}

			// Stop the transport once every thread is sending, so Stop overlaps the calls.
			O3DTests::PollUntil(5.0,
				[&Workers]()
				{
					for (const TUniquePtr<FControlSendWorker>& Worker : Workers)
					{
						if (Worker->Calls() < 10)
						{
							return false;
						}
					}
					return true;
				},
				[&Fixture, &Sender]() { Fixture.Pump(); Sender->Tick(0.0f); });
			const double StopStart = FPlatformTime::Seconds();
			Sender->Stop();
			Test.TestTrue(TEXT("Stop returns promptly while control sends are in flight"), FPlatformTime::Seconds() - StopStart < 5.0);

			int32 Calls = 0;
			int32 Blocked = 0;
			for (int32 Index = 0; Index < Threads.Num(); ++Index)
			{
				Workers[Index]->bStop.store(true);
				if (Threads[Index])
				{
					Threads[Index]->WaitForCompletion();
					delete Threads[Index];
				}
				Calls += Workers[Index]->Accepted.load() + Workers[Index]->Rejected.load();
				Blocked += Workers[Index]->Blocked.load();
			}
			Test.TestTrue(TEXT("The send threads made calls"), Calls > 0);
			Test.TestEqual(TEXT("No SendControl call blocked"), Blocked, 0);
			ExpectSendResult(Test, TEXT("SendControl after Stop"), Sender->SendControl(Envelope.GetData(), Envelope.Num()), EO3DSendResult::NotRunning);
			Sender.Reset();
			Fixture.Pump();
		}
		return true;
	}

	bool RunReceiverStartWithoutConsumer(FAutomationTestBase& Test, const FO3DConformanceProfile&, FO3DConformanceFixture& Fixture)
	{
		TSharedPtr<IOpen3DReceiver> Receiver = Fixture.CreateReceiver();
		if (!Test.TestTrue(TEXT("Receiver created"), Receiver.IsValid()))
		{
			return false;
		}
		const FO3DTransportResult NotInitialized = Receiver->Start();
		Test.TestTrue(*FString::Printf(TEXT("Start before Initialize returns NotRunning (got %s)"), *LexToString(NotInitialized)), NotInitialized.Code == EO3DTransportError::NotRunning);
		Test.TestTrue(TEXT("Initialize"), Receiver->Initialize(Fixture.MakeReceiverConfig()).IsOk());
		const FO3DTransportResult Result = Receiver->Start();
		Test.TestTrue(*FString::Printf(TEXT("Start without a consumer returns NoConsumer (got %s)"), *LexToString(Result)), Result.Code == EO3DTransportError::NoConsumer);
		Test.TestFalse(TEXT("The NoConsumer result is not Ok"), Result.IsOk());
		Test.TestFalse(TEXT("NoConsumer carries a message"), Result.Message.IsEmpty());
		Test.TestTrue(TEXT("The state stays Idle"), Receiver->GetConnectionState() == EO3DConnectionState::Idle);
		Fixture.Pump();
		Test.TestEqual(TEXT("Poll delivers nothing"), Receiver->Poll(), 0);

		// A consumer set afterwards lets the same instance start.
		const TSharedPtr<FO3DRecordingFrameConsumer> Consumer = MakeShared<FO3DRecordingFrameConsumer>();
		Receiver->SetConsumer(Consumer);
		Test.TestTrue(TEXT("Start with a consumer succeeds"), Receiver->Start().IsOk());
		Fixture.Pump();
		Receiver->Stop();
		Receiver.Reset();
		Fixture.Pump();
		return true;
	}

	bool RunSendEmptyPayloadInvalid(FAutomationTestBase& Test, const FO3DConformanceProfile&, FO3DConformanceFixture& Fixture)
	{
		TSharedPtr<IOpen3DSender> Sender = Fixture.CreateSender();
		if (!Test.TestTrue(TEXT("Sender created"), Sender.IsValid())
			|| !Test.TestTrue(TEXT("Initialize"), Sender->Initialize(Fixture.MakeSenderConfig()).IsOk())
			|| !Test.TestTrue(TEXT("Start"), Sender->Start().IsOk()))
		{
			return false;
		}
		Fixture.Pump();
		const FO3DTransportStats Before = Sender->GetStats();
		ExpectSendResult(Test, TEXT("SendSerialized with an empty payload"), Sender->SendSerialized(FO3DSendPayload()), EO3DSendResult::Invalid);
		const FO3DTransportStats After = Sender->GetStats();
		Test.TestEqual(TEXT("No frame counted as sent"), After.FramesSent, Before.FramesSent);
		Test.TestEqual(TEXT("No frame counted as dropped"), After.DroppedFrames, Before.DroppedFrames);
		Sender->Stop();
		Sender.Reset();
		Fixture.Pump();
		return true;
	}

	FString DescribeCapabilities(const FO3DTransportCapabilities& Caps)
	{
		return FString::Printf(TEXT("[send=%d receive=%d audioSend=%d audioReceive=%d control=%d bidirectional=%d peerJoin=%d videoSend=%d videoReceive=%d delivery=%s maxPayload=%d]"),
			Caps.bSend ? 1 : 0, Caps.bReceive ? 1 : 0, Caps.bAudioSend ? 1 : 0, Caps.bAudioReceive ? 1 : 0, Caps.bControl ? 1 : 0,
			Caps.bBidirectional ? 1 : 0, Caps.bPeerJoinSignal ? 1 : 0, Caps.bVideoSend ? 1 : 0, Caps.bVideoReceive ? 1 : 0,
			LexToString(Caps.Delivery), Caps.MaxPayloadBytes);
	}

	void ExpectCapabilities(FAutomationTestBase& Test, const TCHAR* Who, const FO3DTransportCapabilities& Actual, const FO3DTransportCapabilities& Expected)
	{
		Test.TestTrue(*FString::Printf(TEXT("%s reports %s (expected %s)"), Who, *DescribeCapabilities(Actual), *DescribeCapabilities(Expected)), Actual == Expected);
	}

	bool RunCapabilitiesMatch(FAutomationTestBase& Test, const FO3DConformanceProfile& Profile, FO3DConformanceFixture& Fixture)
	{
		const FO3DTransportConfig SenderConfig = Fixture.MakeSenderConfig();
		const FO3DTransportConfig ReceiverConfig = Fixture.MakeReceiverConfig();
		const FO3DTransportCapabilities& Expected = Profile.ExpectedCapabilities;

		TSharedPtr<IOpen3DSender> Sender = Fixture.CreateSender();
		TSharedPtr<IOpen3DReceiver> Receiver = Fixture.CreateReceiver();
		if (!Test.TestTrue(TEXT("Sender created"), Sender.IsValid()) || !Test.TestTrue(TEXT("Receiver created"), Receiver.IsValid()))
		{
			return false;
		}
		Test.TestTrue(TEXT("Sender initializes"), Sender->Initialize(SenderConfig).IsOk());
		Test.TestTrue(TEXT("Receiver initializes"), Receiver->Initialize(ReceiverConfig).IsOk());

		ExpectCapabilities(Test, TEXT("Sender"), Sender->GetCapabilities(), Expected);
		ExpectCapabilities(Test, TEXT("Receiver"), Receiver->GetCapabilities(), Expected);

		// The descriptor answers for a config without an instance (the details panel's question).
		FO3DTransportCapabilities FromDescriptor;
		if (FO3DTransportRegistry::Get().GetCapabilities(Fixture.GetTransportName(), SenderConfig, FromDescriptor))
		{
			ExpectCapabilities(Test, TEXT("The registered descriptor (sender config)"), FromDescriptor, Expected);
			FO3DTransportRegistry::Get().GetCapabilities(Fixture.GetTransportName(), ReceiverConfig, FromDescriptor);
			ExpectCapabilities(Test, TEXT("The registered descriptor (receiver config)"), FromDescriptor, Expected);
		}
		else
		{
			Test.AddInfo(FString::Printf(TEXT("'%s' is not registered in this run; only the instances were checked."), *Fixture.GetTransportName().ToString()));
		}

		Sender->Stop();
		Receiver->Stop();
		Sender.Reset();
		Receiver.Reset();
		Fixture.Pump();
		return true;
	}

	/** Start and Stop one instance with a recorder, checking the ADR 0007 item 3 rules. */
	template <typename TInstance, typename TStart>
	void CheckStartStopStates(FAutomationTestBase& Test, const TCHAR* Who, TInstance& Instance, FO3DConformanceFixture& Fixture, TStart&& StartInstance)
	{
		const TSharedRef<FStateRecorder, ESPMode::ThreadSafe> Recorder = MakeShared<FStateRecorder, ESPMode::ThreadSafe>();
		Instance.SetStateChangedCallback(Recorder->MakeCallback());
		Test.TestTrue(*FString::Printf(TEXT("%s: Idle before Start"), Who), Instance.GetConnectionState() == EO3DConnectionState::Idle);
		Test.TestTrue(*FString::Printf(TEXT("%s: Stats.State is Idle before Start"), Who), Instance.GetStats().State == EO3DConnectionState::Idle);

		Test.TestTrue(*FString::Printf(TEXT("%s: Start"), Who), StartInstance().IsOk());
		const EO3DConnectionState AfterStart = Instance.GetConnectionState();
		const TArray<FStateRecorder::FEntry> StartEntries = Recorder->Get();
		Test.TestTrue(*FString::Printf(TEXT("%s: Connecting or Connected after Start (got %s)"), Who, LexToString(AfterStart)),
			AfterStart == EO3DConnectionState::Connecting || AfterStart == EO3DConnectionState::Connected);
		if (Test.TestTrue(*FString::Printf(TEXT("%s: Start reported its change before returning"), Who), StartEntries.Num() > 0))
		{
			Test.TestTrue(*FString::Printf(TEXT("%s: the Start change ran on the calling (game) thread"), Who), StartEntries[0].bOnGameThread);
			Test.TestTrue(*FString::Printf(TEXT("%s: the first change left Idle"), Who), StartEntries[0].State != EO3DConnectionState::Idle);
		}
		Fixture.Pump();
		ExpectStateConsistent(Test, Who, Instance, *Recorder);

		Instance.Stop();
		const TArray<FStateRecorder::FEntry> StopEntries = Recorder->Get();
		Test.TestTrue(*FString::Printf(TEXT("%s: Idle after Stop"), Who), Instance.GetConnectionState() == EO3DConnectionState::Idle);
		if (Test.TestTrue(*FString::Printf(TEXT("%s: Stop reported its change before returning"), Who), StopEntries.Num() > StartEntries.Num()))
		{
			Test.TestTrue(*FString::Printf(TEXT("%s: Stop reported Idle"), Who), StopEntries.Last().State == EO3DConnectionState::Idle);
			Test.TestTrue(*FString::Printf(TEXT("%s: the Stop change ran on the calling (game) thread"), Who), StopEntries.Last().bOnGameThread);
		}

		// Nothing is reported after Stop, whatever the transport's threads still do.
		const double Until = FPlatformTime::Seconds() + 0.2;
		while (FPlatformTime::Seconds() < Until)
		{
			Fixture.Pump();
			FPlatformProcess::YieldThread();
		}
		Test.TestEqual(*FString::Printf(TEXT("%s: no callback after Stop returned"), Who), Recorder->Num(), StopEntries.Num());
		Instance.Stop();
		Test.TestEqual(*FString::Printf(TEXT("%s: a second Stop reports nothing"), Who), Recorder->Num(), StopEntries.Num());
		ExpectStateConsistent(Test, Who, Instance, *Recorder);
		Instance.SetStateChangedCallback(nullptr);
	}

	bool RunConnectionStateLifecycle(FAutomationTestBase& Test, const FO3DConformanceProfile&, FO3DConformanceFixture& Fixture)
	{
		{
			TSharedPtr<IOpen3DSender> Sender = Fixture.CreateSender();
			if (!Test.TestTrue(TEXT("Sender created"), Sender.IsValid())
				|| !Test.TestTrue(TEXT("Sender initializes"), Sender->Initialize(Fixture.MakeSenderConfig()).IsOk()))
			{
				return false;
			}
			CheckStartStopStates(Test, TEXT("Sender"), *Sender, Fixture, [&Sender]() { return Sender->Start(); });
			Sender.Reset();
			Fixture.Pump();
		}
		{
			TSharedPtr<IOpen3DReceiver> Receiver = Fixture.CreateReceiver();
			if (!Test.TestTrue(TEXT("Receiver created"), Receiver.IsValid())
				|| !Test.TestTrue(TEXT("Receiver initializes"), Receiver->Initialize(Fixture.MakeReceiverConfig()).IsOk()))
			{
				return false;
			}
			const TSharedPtr<FO3DRecordingFrameConsumer> Consumer = MakeShared<FO3DRecordingFrameConsumer>();
			Receiver->SetConsumer(Consumer);
			CheckStartStopStates(Test, TEXT("Receiver"), *Receiver, Fixture, [&Receiver]() { return Receiver->Start(); });
			Receiver.Reset();
			Fixture.Pump();
		}
		return true;
	}

	bool RunConnectionStateConnected(FAutomationTestBase& Test, const FO3DConformanceProfile& Profile, FO3DConformanceFixture& Fixture)
	{
		FConnectedPair Pair;
		if (!Connect(Test, Profile, Fixture, Fixture.MakeSenderConfig(), Pair))
		{
			return false;
		}
		// Peers are reported by the transport's own threads (an accept, a pipe event, an FFI
		// callback) or by Poll and Tick, so allow for a few pumps.
		const bool bBothConnected = O3DTests::PollUntil(Profile.ConnectTimeoutSeconds,
			[&Pair]()
			{
				return Pair.Sender->GetConnectionState() == EO3DConnectionState::Connected
					&& Pair.Receiver->GetConnectionState() == EO3DConnectionState::Connected;
			},
			[&Pair]() { Pair.Pump(); });
		Test.TestTrue(*FString::Printf(TEXT("Sender (%s) and receiver (%s) are Connected after a frame went through"),
			LexToString(Pair.Sender->GetConnectionState()), LexToString(Pair.Receiver->GetConnectionState())), bBothConnected);
		Test.TestTrue(TEXT("Sender Stats.State is Connected"), Pair.Sender->GetStats().State == EO3DConnectionState::Connected);
		Test.TestTrue(TEXT("Receiver Stats.State is Connected"), Pair.Receiver->GetStats().State == EO3DConnectionState::Connected);
		return true;
	}

	bool RunCase(FAutomationTestBase& Test, EO3DConformanceCase Case, const FO3DConformanceProfile& Profile, FO3DConformanceFixture& Fixture)
	{
		switch (Case)
		{
		case EO3DConformanceCase::LifecycleStopIsIdempotent: return RunStopIsIdempotent(Test, Profile, Fixture);
		case EO3DConformanceCase::LifecycleRestartAfterStop: return RunRestartAfterStop(Test, Profile, Fixture);
		case EO3DConformanceCase::ReceiverLifecycle: return RunReceiverLifecycle(Test, Profile, Fixture);
		case EO3DConformanceCase::SendRejectedWhenNotRunning: return RunSendRejectedWhenNotRunning(Test, Profile, Fixture);
		case EO3DConformanceCase::SendBackpressure: return RunBackpressure(Test, Profile, Fixture);
		case EO3DConformanceCase::SendConcurrent: return RunConcurrentSends(Test, Fixture, /*bCheckMonotonic=*/false);
		case EO3DConformanceCase::StatsMonotonic: return RunConcurrentSends(Test, Fixture, /*bCheckMonotonic=*/true);
		case EO3DConformanceCase::RoundTripByteExact: return RunRoundTrip(Test, Profile, Fixture);
		case EO3DConformanceCase::LifetimeDestroyWithCallbacksInFlight: return Fixture.RunDestroyWithCallbacksInFlight(Test);
		case EO3DConformanceCase::ControlRoundTrip: return RunControlRoundTrip(Test, Profile, Fixture);
		case EO3DConformanceCase::ControlRejectedWhenNotRunning: return RunControlRejectedWhenNotRunning(Test, Profile, Fixture);
		case EO3DConformanceCase::ControlStopWhileSending: return RunControlStopWhileSending(Test, Profile, Fixture);
		case EO3DConformanceCase::ReceiverStartWithoutConsumer: return RunReceiverStartWithoutConsumer(Test, Profile, Fixture);
		case EO3DConformanceCase::SendEmptyPayloadInvalid: return RunSendEmptyPayloadInvalid(Test, Profile, Fixture);
		case EO3DConformanceCase::CapabilitiesMatch: return RunCapabilitiesMatch(Test, Profile, Fixture);
		case EO3DConformanceCase::ConnectionStateLifecycle: return RunConnectionStateLifecycle(Test, Profile, Fixture);
		case EO3DConformanceCase::ConnectionStateConnected: return RunConnectionStateConnected(Test, Profile, Fixture);
		case EO3DConformanceCase::MetricsCountWhatWasSent: return RunMetricsCountWhatWasSent(Test, Profile, Fixture);
		case EO3DConformanceCase::ReceiverStatsFromAnyThread: return RunReceiverStatsFromAnyThread(Test, Profile, Fixture);
		default:
			Test.AddError(TEXT("Unknown conformance case"));
			return false;
		}
	}

	/** Registered transport names plus self-registering profiles, without per-test fake names. */
	TArray<FName> GetTransportNames()
	{
		TSet<FName> Names;
		for (const FName& Name : FO3DTransportRegistry::Get().GetNames(EO3DTransportRole::Sender))
		{
			Names.Add(Name);
		}
		for (const FName& Name : FO3DTransportRegistry::Get().GetNames(EO3DTransportRole::Receiver))
		{
			Names.Add(Name);
		}
		for (const FName& Name : O3DTests::GetSelfRegisteringProfiles())
		{
			Names.Add(Name);
		}

		TArray<FName> Sorted;
		for (const FName& Name : Names)
		{
			if (!Name.ToString().StartsWith(FO3DFakeTransportScope::GetNamePrefix()))
			{
				Sorted.Add(Name);
			}
		}
		Sorted.Sort([](const FName& A, const FName& B) { return A.ToString() < B.ToString(); });
		return Sorted;
	}
}

IMPLEMENT_COMPLEX_AUTOMATION_TEST(FO3DConformanceSuite, "Open3DBroadcast.Conformance", O3DB_TEST_FLAGS)

void FO3DConformanceSuite::GetTests(TArray<FString>& OutBeautifiedNames, TArray<FString>& OutTestCommands) const
{
	using namespace O3DConformanceSuite;

	for (const FName& Transport : GetTransportNames())
	{
		const FString TransportString = Transport.ToString();
		FO3DConformanceProfile Profile;
		if (O3DTests::FindConformanceProfile(Transport, Profile))
		{
			for (EO3DConformanceCase Case : O3DTests::GetAllConformanceCases())
			{
				if (EnumHasAnyFlags(Profile.Cases, Case))
				{
					const FString CaseName = O3DTests::GetConformanceCaseName(Case);
					OutBeautifiedNames.Add(FString::Printf(TEXT("%s.%s"), *TransportString, *CaseName));
					OutTestCommands.Add(FString::Printf(TEXT("%s%s%s"), *TransportString, CommandSeparator, *CaseName));
				}
			}
		}
		else if (!O3DTests::IsConformanceProfileDeferred(Transport))
		{
			OutBeautifiedNames.Add(FString::Printf(TEXT("%s.HasProfile"), *TransportString));
			OutTestCommands.Add(FString::Printf(TEXT("%s%sHasProfile"), *TransportString, CommandSeparator));
		}
	}
}

bool FO3DConformanceSuite::RunTest(const FString& Parameters)
{
	using namespace O3DConformanceSuite;

	FString TransportString;
	FString CaseName;
	if (!Parameters.Split(CommandSeparator, &TransportString, &CaseName))
	{
		AddError(FString::Printf(TEXT("Malformed conformance command '%s'"), *Parameters));
		return false;
	}
	const FName Transport(*TransportString);

	FO3DConformanceProfile Profile;
	if (!O3DTests::FindConformanceProfile(Transport, Profile))
	{
		AddError(FString::Printf(TEXT("Transport '%s' is registered but has no conformance profile. Register one with "
			"O3DTests::RegisterConformanceProfile (ADR 0006 §4), or record a deferral with O3DTests::DeferConformanceProfile."), *TransportString));
		return false;
	}

	EO3DConformanceCase Case = EO3DConformanceCase::None;
	for (EO3DConformanceCase Candidate : O3DTests::GetAllConformanceCases())
	{
		if (O3DTests::GetConformanceCaseName(Candidate) == CaseName)
		{
			Case = Candidate;
		}
	}
	if (Case == EO3DConformanceCase::None || !Profile.MakeFixture)
	{
		AddError(FString::Printf(TEXT("Conformance case '%s' is unknown or the profile for '%s' has no fixture"), *CaseName, *TransportString));
		return false;
	}

	TUniquePtr<FO3DConformanceFixture> Fixture = Profile.MakeFixture();
	if (!TestTrue(TEXT("Fixture created"), Fixture.IsValid()))
	{
		return false;
	}
	Fixture->AddExpectedMessages(*this, Case);
	RunCase(*this, Case, Profile, *Fixture);
	Fixture.Reset();
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
