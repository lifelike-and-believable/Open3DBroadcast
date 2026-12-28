// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "o3ds/model.h"
#include "o3ds/stream_writer.h"

#include <cstdint>
#include <vector>

// A synthetic character for the browser spike: a 21-joint biped with four
// curves, animated by sines. It produces mocap frames the way the plugin's
// sender does with default settings (O3DSenderSerializer.cpp): a full
// Subject through StreamWriter::WriteFull on the first frame and every
// FullSyncIntervalSeconds (1 s), StreamWriter::WriteUpdate otherwise, no
// quantization and no residual coding.
class SpikeRig
{
public:
	explicit SpikeRig(double fps = 60.0, double fullSyncIntervalSeconds = 1.0);

	//! Pose for frame `index`, then serialize it. Returns true for a full Subject.
	bool WriteFrame(uint64_t index, std::vector<char>& out);

	O3DS::SubjectList& Subjects() { return mSubjects; }

private:
	void Pose(double t);

	O3DS::SubjectList mSubjects;
	O3DS::Subject* mSubject = nullptr;
	O3DS::StreamWriter mWriter;
	double mFps;
	uint64_t mFullEvery;
};
