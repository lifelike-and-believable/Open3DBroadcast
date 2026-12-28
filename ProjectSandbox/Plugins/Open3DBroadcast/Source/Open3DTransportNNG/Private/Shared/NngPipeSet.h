// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "Containers/Map.h"
#include "HAL/CriticalSection.h"
#include "HAL/Platform.h"
#include "Misc/ScopeLock.h"

#include <atomic>

/**
 * The connected peers of one NNG socket, kept from its pipe events (any NNG thread).
 *
 * Counting additions and removals is not enough. NNG reports a peer it refuses (another mode, or a
 * second peer on a Pair socket) as removed without ever reporting it as added, and that peer keeps
 * redialing, so a plain count goes further below zero each time and a real peer never shows. A
 * removal can also be reported before its addition. So each pipe is followed by its id.
 */
class FNngPipeSet
{
public:
    int32 Num() const { return Count.load(); }

    /** NNG_PIPE_EV_ADD_PRE, always a pipe's first event. */
    void OnAdding(int32 PipeId)
    {
        FScopeLock Guard(&Lock);
        Pipes.Add(PipeId, false);
    }

    /** NNG_PIPE_EV_ADD_POST. False when the pipe is already gone. */
    bool OnAdded(int32 PipeId)
    {
        FScopeLock Guard(&Lock);
        bool* bCounted = Pipes.Find(PipeId);
        if (bCounted == nullptr)
        {
            return false;
        }
        *bCounted = true;
        Count.fetch_add(1);
        return true;
    }

    /** NNG_PIPE_EV_REM_POST. False when the pipe was never connected: NNG refused the peer. */
    bool OnRemoved(int32 PipeId)
    {
        FScopeLock Guard(&Lock);
        bool bCounted = false;
        Pipes.RemoveAndCopyValue(PipeId, bCounted);
        if (bCounted)
        {
            Count.fetch_sub(1);
        }
        return bCounted;
    }

    /** For a new socket, once the old one is closed. */
    void Reset()
    {
        FScopeLock Guard(&Lock);
        Pipes.Reset();
        Count.store(0);
    }

private:
    FCriticalSection Lock;
    /** By pipe id; true once the pipe is counted. */
    TMap<int32, bool> Pipes;
    std::atomic<int32> Count{ 0 };
};
