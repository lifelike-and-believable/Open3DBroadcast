// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "spike_rig.h"

#include <cmath>
#include <string>

namespace
{
	struct JointDef
	{
		const char* name;
		int parent;
		double x, y, z; // rest offset from the parent, centimetres (UE units)
	};

	const JointDef kJoints[] = {
		{ "pelvis", -1, 0, 0, 95 },
		{ "spine_01", 0, 0, 0, 10 },
		{ "spine_02", 1, 0, 0, 12 },
		{ "spine_03", 2, 0, 0, 12 },
		{ "neck_01", 3, 0, 0, 18 },
		{ "head", 4, 0, 0, 10 },
		{ "clavicle_l", 3, 0, 4, 14 },
		{ "upperarm_l", 6, 0, 14, 0 },
		{ "lowerarm_l", 7, 0, 28, 0 },
		{ "hand_l", 8, 0, 25, 0 },
		{ "clavicle_r", 3, 0, -4, 14 },
		{ "upperarm_r", 10, 0, -14, 0 },
		{ "lowerarm_r", 11, 0, -28, 0 },
		{ "hand_r", 12, 0, -25, 0 },
		{ "thigh_l", 0, 0, 10, -5 },
		{ "calf_l", 14, 0, 0, -43 },
		{ "foot_l", 15, 0, 0, -42 },
		{ "thigh_r", 0, 0, -10, -5 },
		{ "calf_r", 17, 0, 0, -43 },
		{ "foot_r", 18, 0, 0, -42 },
		{ "ball_r", 19, 12, 0, -5 },
	};
	const int kJointCount = (int)(sizeof(kJoints) / sizeof(kJoints[0]));

	const char* kCurves[] = { "jawOpen", "eyeBlinkLeft", "eyeBlinkRight", "browInnerUp" };
	const int kCurveCount = 4;

	O3DS::Vector4d AxisAngle(double ax, double ay, double az, double radians)
	{
		const double s = std::sin(radians * 0.5);
		return O3DS::Vector4d(ax * s, ay * s, az * s, std::cos(radians * 0.5));
	}
}

SpikeRig::SpikeRig(double fps, double fullSyncIntervalSeconds)
	: mFps(fps)
	, mFullEvery((uint64_t)std::llround(fps * fullSyncIntervalSeconds))
{
	mSubject = mSubjects.addSubject("SpikeRig");
	for (int i = 0; i < kJointCount; ++i)
	{
		O3DS::Transform* t = mSubject->addTransform(kJoints[i].name, kJoints[i].parent);
		t->scale.value = O3DS::Vector3d(1.0, 1.0, 1.0);
		t->transformOrder = { O3DS::TTranslation, O3DS::TRotation, O3DS::TScale };
	}
	for (int i = 0; i < kCurveCount; ++i)
	{
		mSubject->mCurveNames.push_back(kCurves[i]);
		mSubject->mCurveValues.push_back(0.0f);
	}
	mWriter.StartSession();
}

void SpikeRig::Pose(double t)
{
	const double walk = 2.0 * 3.14159265358979 * 0.8 * t; // 0.8 Hz stride
	for (int i = 0; i < kJointCount; ++i)
	{
		O3DS::Transform* tr = mSubject->mTransforms.mItems[i];
		tr->translation.value = O3DS::Vector3d(kJoints[i].x, kJoints[i].y, kJoints[i].z);
		tr->rotation.value = O3DS::Vector4d(0.0, 0.0, 0.0, 1.0);
	}
	O3DS::Transform** j = mSubject->mTransforms.mItems.data();
	j[0]->translation.value = O3DS::Vector3d(30.0 * std::sin(walk * 0.25), 0.0, 95.0 + 2.0 * std::sin(2.0 * walk));
	j[0]->rotation.value = AxisAngle(0, 0, 1, 0.3 * std::sin(walk * 0.25));
	j[2]->rotation.value = AxisAngle(0, 0, 1, 0.15 * std::sin(walk));
	j[5]->rotation.value = AxisAngle(0, 1, 0, 0.2 * std::sin(walk * 0.5));
	j[7]->rotation.value = AxisAngle(0, 1, 0, -1.1 + 0.5 * std::sin(walk));
	j[8]->rotation.value = AxisAngle(0, 0, 1, 0.4 + 0.3 * std::sin(walk));
	j[11]->rotation.value = AxisAngle(0, 1, 0, 1.1 + 0.5 * std::sin(walk));
	j[12]->rotation.value = AxisAngle(0, 0, 1, -0.4 - 0.3 * std::sin(walk));
	j[14]->rotation.value = AxisAngle(0, 1, 0, 0.5 * std::sin(walk));
	j[15]->rotation.value = AxisAngle(0, 1, 0, -0.4 - 0.4 * std::sin(walk + 1.0));
	j[17]->rotation.value = AxisAngle(0, 1, 0, -0.5 * std::sin(walk));
	j[18]->rotation.value = AxisAngle(0, 1, 0, -0.4 - 0.4 * std::sin(walk + 1.0 + 3.14159265358979));

	mSubject->mCurveValues[0] = (float)(0.5 + 0.5 * std::sin(t * 3.0));
	mSubject->mCurveValues[1] = std::fmod(t, 3.0) < 0.15 ? 1.0f : 0.0f;
	mSubject->mCurveValues[2] = mSubject->mCurveValues[1];
	mSubject->mCurveValues[3] = (float)(0.5 + 0.5 * std::sin(t * 0.7));
	mSubject->CalcMatrices();
}

bool SpikeRig::WriteFrame(uint64_t index, std::vector<char>& out)
{
	const double t = (double)index / mFps;
	Pose(t);
	out.clear();
	const bool bFull = mFullEvery == 0 || (index % mFullEvery) == 0;
	if (bFull)
	{
		mWriter.WriteFull(*mSubject, out, t);
	}
	else
	{
		size_t count = 0;
		mWriter.WriteUpdate(*mSubject, out, count, 0.0001, t);
	}
	return bFull;
}
