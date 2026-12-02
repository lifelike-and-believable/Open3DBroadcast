// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// Writes a .o3dscap of SpikeRig frames (the input for the test sender and
// the decoder test) and a JSON file of the world positions the sender
// computed for some frames, which the wasm decoder must reproduce.

#include "spike_rig.h"

#include "o3ds/capture.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

int main(int argc, char** argv)
{
	if (argc < 3)
	{
		std::fprintf(stderr, "usage: o3ds_spike_fixture <out.o3dscap> <expected.json> [seconds=10] [fps=60]\n");
		return 2;
	}
	const double seconds = argc > 3 ? std::atof(argv[3]) : 10.0;
	const double fps = argc > 4 ? std::atof(argv[4]) : 60.0;
	const uint64_t frames = (uint64_t)(seconds * fps);

	std::ofstream cap(argv[1], std::ios::binary);
	O3DS::CaptureHeaderInfo info;
	info.source_desc = "WebReceiverSpike synthetic rig";
	if (!O3DS::WriteCaptureHeader(cap, info))
	{
		std::fprintf(stderr, "cannot write %s\n", argv[1]);
		return 1;
	}

	std::ofstream expected(argv[2]);
	expected << "{\"subject\":\"SpikeRig\",\"frames\":{";
	bool bFirstExpected = true;

	SpikeRig rig(fps);
	std::vector<char> buf;
	size_t fullCount = 0, totalBytes = 0, fullBytes = 0;
	for (uint64_t i = 0; i < frames; ++i)
	{
		const bool bFull = rig.WriteFrame(i, buf);
		fullCount += bFull ? 1 : 0;
		fullBytes += bFull ? buf.size() : 0;
		totalBytes += buf.size();

		O3DS::CaptureRecord rec;
		rec.recv_wallclock_us = (uint64_t)((double)i * 1e6 / fps);
		rec.wire_bytes = buf;
		O3DS::WriteCaptureRecord(cap, rec);

		if (i < 3 || i % 37 == 0 || i + 1 == frames)
		{
			O3DS::Subject* s = rig.Subjects()[0];
			expected << (bFirstExpected ? "" : ",") << "\"" << i << "\":[";
			bFirstExpected = false;
			for (size_t j = 0; j < s->size(); ++j)
			{
				const O3DS::Matrixd& m = s->mTransforms.mItems[j]->mWorldMatrix;
				char tmp[128];
				std::snprintf(tmp, sizeof(tmp), "%s%.6f,%.6f,%.6f", j ? "," : "", m.m[3][0], m.m[3][1], m.m[3][2]);
				expected << tmp;
			}
			expected << "]";
		}
	}
	expected << "}}\n";

	std::printf("%llu frames, %zu full (avg %zu B), %zu updates (avg %zu B), %.1f kbit/s at %.0f fps\n",
		(unsigned long long)frames, fullCount, fullCount ? fullBytes / fullCount : 0,
		(size_t)frames - fullCount, frames > fullCount ? (totalBytes - fullBytes) / (frames - fullCount) : 0,
		(double)totalBytes * 8.0 / seconds / 1000.0, fps);
	return 0;
}
