// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoBus.h"

#include "Misc/ScopeLock.h"

namespace
{
	template <typename ListenerType>
	void AddListener(FCriticalSection& Mutex, TArray<TWeakPtr<ListenerType, ESPMode::ThreadSafe>>& Listeners, const TSharedRef<ListenerType, ESPMode::ThreadSafe>& Listener)
	{
		FScopeLock Lock(&Mutex);
		Listeners.RemoveAll([](const TWeakPtr<ListenerType, ESPMode::ThreadSafe>& Weak) { return !Weak.IsValid(); });
		const bool bListed = Listeners.ContainsByPredicate([&Listener](const TWeakPtr<ListenerType, ESPMode::ThreadSafe>& Weak)
		{
			return Weak.HasSameObject(&Listener.Get());
		});
		if (!bListed)
		{
			Listeners.Add(TWeakPtr<ListenerType, ESPMode::ThreadSafe>(Listener));
		}
	}

	template <typename ListenerType>
	void RemoveListener(FCriticalSection& Mutex, TArray<TWeakPtr<ListenerType, ESPMode::ThreadSafe>>& Listeners, const TSharedRef<ListenerType, ESPMode::ThreadSafe>& Listener)
	{
		FScopeLock Lock(&Mutex);
		Listeners.RemoveAll([&Listener](const TWeakPtr<ListenerType, ESPMode::ThreadSafe>& Weak)
		{
			return !Weak.IsValid() || Weak.HasSameObject(&Listener.Get());
		});
	}

	/** The live listeners, pinned, so they are called outside the lock. */
	template <typename ListenerType>
	TArray<TSharedPtr<ListenerType, ESPMode::ThreadSafe>, TInlineAllocator<4>> PinListeners(FCriticalSection& Mutex, const TArray<TWeakPtr<ListenerType, ESPMode::ThreadSafe>>& Listeners)
	{
		TArray<TSharedPtr<ListenerType, ESPMode::ThreadSafe>, TInlineAllocator<4>> Pinned;
		FScopeLock Lock(&Mutex);
		for (const TWeakPtr<ListenerType, ESPMode::ThreadSafe>& Weak : Listeners)
		{
			if (TSharedPtr<ListenerType, ESPMode::ThreadSafe> Strong = Weak.Pin())
			{
				Pinned.Add(MoveTemp(Strong));
			}
		}
		return Pinned;
	}
}

void FO3DVideoBus::AddEncodedListener(const TSharedRef<IO3DReceiverEncodedVideoSink, ESPMode::ThreadSafe>& Listener)
{
	AddListener(Mutex, EncodedListeners, Listener);
}

void FO3DVideoBus::RemoveEncodedListener(const TSharedRef<IO3DReceiverEncodedVideoSink, ESPMode::ThreadSafe>& Listener)
{
	RemoveListener(Mutex, EncodedListeners, Listener);
}

void FO3DVideoBus::AddDecodedListener(const TSharedRef<IO3DReceiverVideoSink, ESPMode::ThreadSafe>& Listener)
{
	AddListener(Mutex, DecodedListeners, Listener);
}

void FO3DVideoBus::RemoveDecodedListener(const TSharedRef<IO3DReceiverVideoSink, ESPMode::ThreadSafe>& Listener)
{
	RemoveListener(Mutex, DecodedListeners, Listener);
}

void FO3DVideoBus::PublishAccessUnit(FO3DVideoAccessUnit&& AccessUnit)
{
	const auto Listeners = PinListeners(Mutex, EncodedListeners);
	for (int32 Index = 0; Index < Listeners.Num(); ++Index)
	{
		if (Index + 1 < Listeners.Num())
		{
			FO3DVideoAccessUnit Copy = AccessUnit;
			Listeners[Index]->SubmitAccessUnit(MoveTemp(Copy));
		}
		else
		{
			Listeners[Index]->SubmitAccessUnit(MoveTemp(AccessUnit));
		}
	}
}

void FO3DVideoBus::PublishDecodedFrame(FO3DDecodedVideoFrame&& Frame)
{
	const auto Listeners = PinListeners(Mutex, DecodedListeners);
	for (int32 Index = 0; Index < Listeners.Num(); ++Index)
	{
		if (Index + 1 < Listeners.Num())
		{
			FO3DDecodedVideoFrame Copy = Frame;
			Listeners[Index]->SubmitDecodedFrame(MoveTemp(Copy));
		}
		else
		{
			Listeners[Index]->SubmitDecodedFrame(MoveTemp(Frame));
		}
	}
}
