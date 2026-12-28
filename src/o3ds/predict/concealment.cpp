/*
Open 3D Stream

Copyright 2026 Alastair Macleod

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/

#include "concealment.h"
#include "hold_predictor.h"

#include <algorithm>

namespace O3DS
{
	namespace
	{
		double AggregateTranslationDistance(const std::vector<Vector3d>& a, const std::vector<Vector3d>& b)
		{
			const size_t n = std::min(a.size(), b.size());
			if (n == 0) return 0.0;

			double sum = 0.0;
			for (size_t i = 0; i < n; ++i) sum += dist(a[i], b[i]);
			return sum / (double)n;
		}

		double AggregateRotationAngleRadians(const std::vector<Quat>& a, const std::vector<Quat>& b)
		{
			const size_t n = std::min(a.size(), b.size());
			if (n == 0) return 0.0;

			double sum = 0.0;
			for (size_t i = 0; i < n; ++i)
			{
				const Quat dq = QuatMultiply(b[i], QuatConjugate(a[i]));
				Vector3d axis;
				double angle = 0.0;
				if (QuatToAxisAngle(dq, axis, angle)) sum += angle;
			}
			return sum / (double)n;
		}
	}

	PoseSample BlendPoseSample(const PoseSample& from, const PoseSample& to, double alpha, double outTime, uint64_t outSeq)
	{
		PoseSample result;
		result.t = outTime;
		result.seq = outSeq;

		const size_t nTrans = std::min(from.translations.size(), to.translations.size());
		result.translations.resize(nTrans);
		for (size_t i = 0; i < nTrans; ++i)
		{
			for (int c = 0; c < 3; ++c)
			{
				result.translations[i].v[c] = from.translations[i].v[c] + (to.translations[i].v[c] - from.translations[i].v[c]) * alpha;
			}
		}

		const size_t nScale = std::min(from.scales.size(), to.scales.size());
		result.scales.resize(nScale);
		for (size_t i = 0; i < nScale; ++i)
		{
			for (int c = 0; c < 3; ++c)
			{
				result.scales[i].v[c] = from.scales[i].v[c] + (to.scales[i].v[c] - from.scales[i].v[c]) * alpha;
			}
		}

		const size_t nCurves = std::min(from.curves.size(), to.curves.size());
		result.curves.resize(nCurves);
		for (size_t i = 0; i < nCurves; ++i)
		{
			result.curves[i] = static_cast<float>(from.curves[i] + (to.curves[i] - from.curves[i]) * alpha);
		}

		const size_t nRot = std::min(from.rotations.size(), to.rotations.size());
		result.rotations.resize(nRot);
		for (size_t i = 0; i < nRot; ++i)
		{
			result.rotations[i] = QuatSlerpShortestPath(from.rotations[i], to.rotations[i], alpha);
		}

		return result;
	}

	ConcealmentEngine::ConcealmentEngine(std::unique_ptr<IPosePredictor> predictor, const ConcealmentConfig& config)
		// CORE-25: no predictor means freeze on loss, the fallback every predictor degrades to.
		: mPredictor(predictor ? std::move(predictor) : std::make_unique<HoldPredictor>())
		, mConfig(config)
	{
	}

	void ConcealmentEngine::RecordRecovery(const PoseSample& real)
	{
		++mMetrics.recoveryCount;

		// Compare what the predictor (built from history strictly before this
		// arrival) would have said for this exact time against what actually
		// arrived - the direct "predicted vs actual" comparison C1.d asks
		// for. Uses the predictor directly rather than TryConceal() so this
		// doesn't perturb concealment/correction bookkeeping.
		PoseSample predicted;
		if (mPredictor->Predict(real.t, predicted))
		{
			const double transErr = AggregateTranslationDistance(predicted.translations, real.translations);
			const double rotErr = AggregateRotationAngleRadians(predicted.rotations, real.rotations);
			++mMetrics.predictionSampleCount;
			mMetrics.predictionTranslationErrorSum += transErr;
			mMetrics.predictionTranslationErrorMax = std::max(mMetrics.predictionTranslationErrorMax, transErr);
			mMetrics.predictionRotationErrorRadiansSum += rotErr;
			mMetrics.predictionRotationErrorRadiansMax = std::max(mMetrics.predictionRotationErrorRadiansMax, rotErr);
		}

		// Raw (pre-correction) discontinuity between what was last shown and
		// the newly-arrived real pose - what concealment is meant to reduce
		// vs Hold; comparable across predictors on the same dropped-frame set.
		if (mHasLastOutput)
		{
			const double popTrans = AggregateTranslationDistance(mLastOutput.translations, real.translations);
			const double popRot = AggregateRotationAngleRadians(mLastOutput.rotations, real.rotations);
			++mMetrics.popSampleCount;
			mMetrics.popTranslationSum += popTrans;
			mMetrics.popTranslationMax = std::max(mMetrics.popTranslationMax, popTrans);
			mMetrics.popRotationRadiansSum += popRot;
			mMetrics.popRotationRadiansMax = std::max(mMetrics.popRotationRadiansMax, popRot);
		}

		if (mConcealing)
		{
			// Clamp at 0: real.t is the arriving frame's own timestamp, not
			// tNow, so an out-of-order/late arrival whose t predates
			// mConcealStartTime (a lossy/unordered transport - the whole
			// motivation for C1 - doesn't guarantee non-decreasing arrival)
			// would otherwise corrupt the running total with a negative
			// duration; concealedTimeSecondsMax already used std::max, but
			// the total needs the same guard.
			const double duration = std::max(0.0, real.t - mConcealStartTime);
			mMetrics.concealedTimeSecondsTotal += duration;
			mMetrics.concealedTimeSecondsMax = std::max(mMetrics.concealedTimeSecondsMax, duration);
		}
	}

	void ConcealmentEngine::ObserveRealFrame(const PoseSample& sample)
	{
		// Gate on mConcealing specifically (not mCorrecting too): mCorrecting
		// stays true across every ordinary real frame that arrives during
		// the post-recovery blend window (it's only cleared by a TryConceal()
		// poll once the window elapses), so using it here would re-record a
		// "recovery" and restart the correction window on every subsequent
		// normal frame instead of just the one that actually ended the gap.
		const bool endingConcealment = mConcealing;
		if (endingConcealment)
		{
			RecordRecovery(sample);
		}

		mPredictor->Observe(sample);
		mLastReal = sample;
		mHasHistory = true;
		mConcealing = false;
		mRenderAheadDue = true;

		if (endingConcealment)
		{
			mCorrecting = true;
			mCorrectionStartTime = sample.t;
			mCorrectionBase = mHasLastOutput ? mLastOutput : sample;
		}
	}

	bool ConcealmentEngine::TryConceal(double tNow, PoseSample& outPose)
	{
		if (!mHasHistory) return false;

		const double gap = tNow - mLastReal.t;

		if (mCorrecting)
		{
			const double elapsed = tNow - mCorrectionStartTime;

			// correctionWindowSeconds <= 0 means "correction disabled" -
			// exit unconditionally, including for a backward/buffered tNow
			// (elapsed < 0), which would otherwise fall through to the
			// blend branch below and emit a synthetic frame despite
			// correction being configured off.
			if (mConfig.correctionWindowSeconds <= 0.0 || elapsed >= mConfig.correctionWindowSeconds || gap > mConfig.starvationThresholdSeconds)
			{
				mCorrecting = false;
			}
			else
			{
				// Clamp both ends: elapsed can go negative (tNow behind
				// mCorrectionStartTime is a normal, reachable state under a
				// buffered/offset presentation clock - e.g. the A2.c LiveLink
				// buffer offset - where t_pres intentionally lags the newest
				// received time), and an unclamped negative alpha would
				// extrapolate BlendPoseSample past mCorrectionBase, away
				// from the real pose it's supposed to be converging toward.
				// (correctionWindowSeconds is guaranteed > 0 here - the
				// disabled case exits above.)
				const double alpha = std::max(0.0, std::min(1.0, elapsed / mConfig.correctionWindowSeconds));
				outPose = BlendPoseSample(mCorrectionBase, mLastReal, alpha, tNow, mLastReal.seq);
				mLastOutput = outPose;
				mHasLastOutput = true;
				++mMetrics.correctionFrameCount;
				return true;
			}
		}

		if (gap <= mConfig.starvationThresholdSeconds)
		{
			// Real data covers this instant closely enough - let the
			// caller's normal presentation path (e.g. LiveLink's own
			// interpolation) handle it (gap-triggered trigger model, C1.b).
			return false;
		}

		if (!mConcealing)
		{
			mConcealing = true;
			mConcealStartTime = tNow;
		}

		// The horizon counts from the newest real frame, not from the first
		// starved poll: after a hitch that first poll can already be far past
		// it, and extrapolating to it would fling the skeleton (C1.a).
		const double horizonEnd = mLastReal.t + mConfig.starvationThresholdSeconds + mConfig.maxConcealHorizonSeconds;
		PoseSample predicted;
		bool held = tNow > horizonEnd;
		if (!mPredictor->Predict(std::min(tNow, horizonEnd), predicted))
		{
			predicted = mLastReal;
			held = true;
		}
		predicted.t = tNow;

		outPose = predicted;
		mLastOutput = outPose;
		mHasLastOutput = true;

		++mMetrics.concealedFrameCount;
		if (held) ++mMetrics.fallbackHoldCount;

		return true;
	}

	bool ConcealmentEngine::TryRenderAhead(PoseSample& outPose)
	{
		if (!mHasHistory || mConfig.renderAheadSeconds <= 0.0) return false;

		// RCV-10: the target depends only on the newest real frame, so a
		// second call before the next real frame would produce the same
		// future pose again. Produce it once per real frame.
		if (!mRenderAheadDue) return false;

		const double target = mLastReal.t + mConfig.renderAheadSeconds;
		PoseSample predicted;
		if (!mPredictor->Predict(target, predicted))
		{
			// Insufficient predictor history: hold the last real pose rather
			// than fabricate motion (mirrors TryConceal()'s own no-history
			// fallback further down its gap-triggered path).
			predicted = mLastReal;
			predicted.t = target;
		}

		outPose = predicted;
		mRenderAheadDue = false;
		++mMetrics.renderAheadFrameCount;
		return true;
	}

	void ConcealmentEngine::Reset()
	{
		mPredictor->Reset();
		mHasHistory = false;
		mLastReal = PoseSample();
		mConcealing = false;
		mConcealStartTime = 0.0;
		mCorrecting = false;
		mCorrectionStartTime = 0.0;
		mCorrectionBase = PoseSample();
		mLastOutput = PoseSample();
		mHasLastOutput = false;
		mRenderAheadDue = false;
		// Metrics deliberately persist across Reset() - they're a
		// session-level HUD signal (C1.d), not per-topology-epoch state.
	}
}
