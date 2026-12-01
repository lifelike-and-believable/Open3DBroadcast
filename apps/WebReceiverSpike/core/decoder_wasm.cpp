// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// The browser-side receiver for the spike: the plugin's own core (the
// Open3DStreamCore mirror) compiled to WebAssembly. One decoder holds one
// sender stream's state, parses each mocap object the way the plugin's
// receiver does (PeekPacketMeta, MakeParseContext, SubjectList::Parse,
// NoteFrameApplied) and exposes world joint positions for drawing.

#include "o3ds/model.h"
#include "o3ds/receiver_streams.h"
#include "o3ds/wire_format.h"

#include <emscripten/emscripten.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
	struct Decoder
	{
		O3DS::ReceiverStream stream;
		std::string json;
		std::vector<float> positions;
		std::vector<int32_t> parents;
		std::vector<float> curves;
		uint64_t accepted = 0;
		uint64_t rejected = 0;
		uint64_t fullSubjects = 0;
		uint64_t gaps = 0;
		O3DS::PacketMeta lastMeta;
		std::string lastError;
		bool lastFull = false;
	};

	void AppendEscaped(std::string& out, const std::string& s)
	{
		out += '"';
		for (char c : s)
		{
			if (c == '"' || c == '\\')
			{
				out += '\\';
				out += c;
			}
			else if ((unsigned char)c < 0x20)
			{
				char tmp[8];
				std::snprintf(tmp, sizeof(tmp), "\\u%04x", c);
				out += tmp;
			}
			else
			{
				out += c;
			}
		}
		out += '"';
	}

	O3DS::Subject* SubjectAt(Decoder* d, int index)
	{
		if (!d || index < 0 || index >= (int)d->stream.subjects.size())
		{
			return nullptr;
		}
		return d->stream.subjects[index];
	}
}

extern "C"
{
	EMSCRIPTEN_KEEPALIVE Decoder* o3ds_dec_create()
	{
		return new Decoder();
	}

	EMSCRIPTEN_KEEPALIVE void o3ds_dec_destroy(Decoder* d)
	{
		delete d;
	}

	//! 1 when the frame was applied, 0 when it was rejected (see status JSON).
	EMSCRIPTEN_KEEPALIVE int o3ds_dec_parse(Decoder* d, const char* data, int len)
	{
		d->lastError.clear();
		d->lastFull = false;
		O3DS::PacketMeta meta;
		if (!O3DS::PeekPacketMeta(data, (size_t)len, meta))
		{
			d->rejected++;
			d->lastMeta = meta;
			d->lastError = std::string(O3DS::Wire::ToString(meta.check)) + " (min_reader_version " + std::to_string((int)meta.min_reader_version) + ")";
			return 0;
		}
		const O3DS::ParseContext ctx = O3DS::MakeParseContext(d->stream, meta.tx_seq, meta.frame_epoch);
		d->gaps += ctx.gap_before ? 1 : 0;
		std::vector<O3DS::ParsedSubjectInfo> touched;
		if (!d->stream.subjects.Parse(data, (size_t)len, nullptr, true, &touched, meta.tx_seq ? &ctx : nullptr))
		{
			d->rejected++;
			d->lastMeta = meta;
			d->lastError = d->stream.subjects.mError.empty() ? std::string("parse failed") : d->stream.subjects.mError;
			return 0;
		}
		if (meta.tx_seq)
		{
			O3DS::NoteFrameApplied(d->stream, meta.tx_seq, meta.frame_epoch);
		}
		for (const O3DS::ParsedSubjectInfo& info : touched)
		{
			d->lastFull |= info.fullDescriptor;
		}
		d->fullSubjects += d->lastFull ? 1 : 0;
		d->accepted++;
		d->lastMeta = meta;
		return 1;
	}

	EMSCRIPTEN_KEEPALIVE const char* o3ds_dec_status_json(Decoder* d)
	{
		std::string& j = d->json;
		const O3DS::PacketMeta& m = d->lastMeta;
		j = "{\"accepted\":" + std::to_string(d->accepted) + ",\"rejected\":" + std::to_string(d->rejected)
			+ ",\"fullSubjects\":" + std::to_string(d->fullSubjects) + ",\"gaps\":" + std::to_string(d->gaps)
			+ ",\"updatesDroppedUnsynced\":" + std::to_string(d->stream.subjects.mUpdatesDroppedUnsynced)
			+ ",\"lastFull\":" + (d->lastFull ? "true" : "false")
			+ ",\"check\":\"" + std::string(O3DS::Wire::ToString(m.check)) + "\",\"minReaderVersion\":" + std::to_string((int)m.min_reader_version)
			+ ",\"txSeq\":" + std::to_string(m.tx_seq) + ",\"frameEpoch\":" + std::to_string(m.frame_epoch)
			+ ",\"txWallclockUs\":" + std::to_string(m.tx_wallclock_us);
		char tmp[64];
		std::snprintf(tmp, sizeof(tmp), ",\"time\":%.6f", m.time);
		j += tmp;
		j += ",\"error\":";
		AppendEscaped(j, d->lastError);
		j += ",\"subjects\":[";
		for (size_t i = 0; i < d->stream.subjects.size(); ++i)
		{
			O3DS::Subject* s = d->stream.subjects[(int)i];
			j += i ? ",{" : "{";
			j += "\"name\":";
			AppendEscaped(j, s->mName);
			j += ",\"joints\":[";
			for (size_t t = 0; t < s->size(); ++t)
			{
				if (t)
				{
					j += ',';
				}
				AppendEscaped(j, s->mTransforms.mItems[t]->mName);
			}
			j += "],\"curves\":[";
			for (size_t c = 0; c < s->mCurveNames.size(); ++c)
			{
				if (c)
				{
					j += ',';
				}
				AppendEscaped(j, s->mCurveNames[c]);
			}
			j += "]}";
		}
		j += "]}";
		return j.c_str();
	}

	EMSCRIPTEN_KEEPALIVE int o3ds_dec_subject_count(Decoder* d)
	{
		return (int)d->stream.subjects.size();
	}

	//! World positions (x, y, z per joint) of subject `index`, valid until the next call.
	EMSCRIPTEN_KEEPALIVE const float* o3ds_dec_positions(Decoder* d, int index, int* outCount)
	{
		O3DS::Subject* s = SubjectAt(d, index);
		*outCount = s ? (int)s->size() : 0;
		d->positions.resize((size_t)*outCount * 3);
		for (int t = 0; t < *outCount; ++t)
		{
			const O3DS::Matrixd& m = s->mTransforms.mItems[t]->mWorldMatrix;
			d->positions[t * 3 + 0] = (float)m.m[3][0];
			d->positions[t * 3 + 1] = (float)m.m[3][1];
			d->positions[t * 3 + 2] = (float)m.m[3][2];
		}
		return d->positions.data();
	}

	EMSCRIPTEN_KEEPALIVE const int32_t* o3ds_dec_parents(Decoder* d, int index, int* outCount)
	{
		O3DS::Subject* s = SubjectAt(d, index);
		*outCount = s ? (int)s->size() : 0;
		d->parents.resize((size_t)*outCount);
		for (int t = 0; t < *outCount; ++t)
		{
			d->parents[t] = s->mTransforms.mItems[t]->mParentId;
		}
		return d->parents.data();
	}

	EMSCRIPTEN_KEEPALIVE const float* o3ds_dec_curves(Decoder* d, int index, int* outCount)
	{
		O3DS::Subject* s = SubjectAt(d, index);
		*outCount = s ? (int)s->mCurveValues.size() : 0;
		if (s)
		{
			d->curves = s->mCurveValues;
		}
		else
		{
			d->curves.clear();
		}
		return d->curves.data();
	}
}
