// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DRemoteVideoMailbox.h"

#include "Misc/ScopeLock.h"
#include "O3DVideoPixels.h"

FO3DRemoteVideoMailbox::FO3DRemoteVideoMailbox(const FString& InStreamLabelFilter, const FString& InSubjectFilter)
	: StreamLabelFilter(InStreamLabelFilter)
	, SubjectFilter(InSubjectFilter)
{
}

void FO3DRemoteVideoMailbox::SubmitDecodedFrame(FO3DDecodedVideoFrame&& InFrame)
{
	if ((!StreamLabelFilter.IsEmpty() && !InFrame.StreamLabel.Equals(StreamLabelFilter, ESearchCase::IgnoreCase))
		|| (!SubjectFilter.IsEmpty() && !InFrame.SubjectName.Equals(SubjectFilter, ESearchCase::IgnoreCase)))
	{
		return;
	}
	if (InFrame.Format != EO3DDecodedVideoFormat::I420)
	{
		FScopeLock Lock(&Mutex);
		++Stats.FramesUnsupported;
		return;
	}
	TUniquePtr<FO3DDecodedVideoFrame> NewFrame = MakeUnique<FO3DDecodedVideoFrame>(MoveTemp(InFrame));
	TUniquePtr<FO3DDecodedVideoFrame> Replaced;
	{
		FScopeLock Lock(&Mutex);
		++Stats.FramesReceived;
		if (Frame.IsValid())
		{
			++Stats.FramesSuperseded;
		}
		Replaced = MoveTemp(Frame);
		Frame = MoveTemp(NewFrame);
	}
	// Replaced is freed here, outside the lock.
}

bool FO3DRemoteVideoMailbox::HasFrame() const
{
	FScopeLock Lock(&Mutex);
	return Frame.IsValid();
}

bool FO3DRemoteVideoMailbox::TryBeginConvert()
{
	bool bExpected = false;
	return bConverting.compare_exchange_strong(bExpected, true, std::memory_order_acq_rel);
}

void FO3DRemoteVideoMailbox::ConvertLatest()
{
	TUniquePtr<FO3DDecodedVideoFrame> Taken;
	{
		FScopeLock Lock(&Mutex);
		Taken = MoveTemp(Frame);
	}
	if (Taken.IsValid())
	{
		TUniquePtr<FO3DRemoteVideoPicture> NewPicture = MakeUnique<FO3DRemoteVideoPicture>();
		NewPicture->Width = Taken->Width;
		NewPicture->Height = Taken->Height;
		const bool bConverted = O3DVideo::I420ToBgra(*Taken, NewPicture->Bgra);
		TUniquePtr<FO3DRemoteVideoPicture> Replaced;
		{
			FScopeLock Lock(&Mutex);
			if (!bConverted)
			{
				++Stats.FramesUnsupported;
			}
			else
			{
				if (Picture.IsValid())
				{
					++Stats.FramesSuperseded;
				}
				Replaced = MoveTemp(Picture);
				Picture = MoveTemp(NewPicture);
			}
		}
	}
	bConverting.store(false, std::memory_order_release);
}

TUniquePtr<FO3DRemoteVideoPicture> FO3DRemoteVideoMailbox::TakePicture()
{
	FScopeLock Lock(&Mutex);
	return MoveTemp(Picture);
}

FO3DRemoteVideoMailboxStats FO3DRemoteVideoMailbox::GetStats() const
{
	FScopeLock Lock(&Mutex);
	return Stats;
}
