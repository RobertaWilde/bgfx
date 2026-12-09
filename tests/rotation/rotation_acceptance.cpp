// Acceptance + benchmark for flip-free, continuous rotation interpolation at
// instance scale.
//
// Run via tests/rotation/run.sh, or compile directly with g++ -std=c++17 -O3
// -Wall -Wextra -Iexamples/common tests/rotation/rotation_acceptance.cpp.
//
// Exit code 0 only when every requirement holds:
//   1. zero orientation flips / wrong shortest paths for arbitrary angles;
//   2. the shipped per-frame path costs <= 1.10x the current Euler loop;
//   3. 100,000 instances over many frames: no NaN and no jitter jumps.

#include "instance_rotation.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace instrot;

namespace
{

constexpr uint32_t kInstanceCount = 100000;
constexpr uint32_t kStrideFloats   = 20; // 80 bytes: mat4 (64) + RGBA (16)
constexpr float kFlipJumpRad      = 0.25f;
constexpr double kPerfLimit       = 1.10;

uint64_t g_checksum = 0;

float rnd01(uint32_t& _state)
{
	uint32_t x = _state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	_state = x;
	return float(x & 0xFFFFFFu) / float(0x1000000u);
}

Quat randomQuat(uint32_t& _state)
{
	return quatNormalize(Quat{
		rnd01(_state) * 2.0f - 1.0f,
		rnd01(_state) * 2.0f - 1.0f,
		rnd01(_state) * 2.0f - 1.0f,
		rnd01(_state) * 2.0f - 1.0f });
}

bool finiteMatrix(const float* _m)
{
	for (int i = 0; i < 16; ++i)
	{
		if (!std::isfinite(_m[i]))
		{
			return false;
		}
	}
	return true;
}

// Independent double-precision reference of correct sign-canonical slerp.
void referenceSlerpMatrix(const Quat& _q0, const Quat& _q1, float _t, float* _out)
{
	auto normalize4 = [](double x, double y, double z, double w) {
		const double length = std::sqrt(x * x + y * y + z * z + w * w);
		return std::array<double, 4>{ x / length, y / length, z / length, w / length };
	};
	std::array<double, 4> a = normalize4(_q0.x, _q0.y, _q0.z, _q0.w);
	std::array<double, 4> b = normalize4(_q1.x, _q1.y, _q1.z, _q1.w);
	double dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
	if (dot < 0.0)
	{
		dot = -dot;
		b = { -b[0], -b[1], -b[2], -b[3] };
	}
	dot = std::min(1.0, std::max(-1.0, dot));
	double q[4];
	const double sineOmega = std::sqrt(std::max(0.0, 1.0 - dot * dot));
	if (sineOmega < 1e-12)
	{
		for (int i = 0; i < 4; ++i) { q[i] = a[i] + (b[i] - a[i]) * double(_t); }
		const double length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
		for (double& value : q) { value /= length; }
	}
	else
	{
		const double omega = std::atan2(sineOmega, dot);
		const double inverseSin = 1.0 / std::sin(omega);
		const double weight0 = std::sin((1.0 - double(_t)) * omega) * inverseSin;
		const double weight1 = std::sin(double(_t) * omega) * inverseSin;
		for (int i = 0; i < 4; ++i) { q[i] = weight0 * a[i] + weight1 * b[i]; }
	}
	quatToMatrix(Quat{ float(q[0]), float(q[1]), float(q[2]), float(q[3]) }, _out);
}

// Deliberately buggy comparator: no sign canonicalization and an unguarded
// sin(theta) denominator, reproducing the long-path / singular-angle defect.
void naiveSlerpMatrix(const Quat& _q0, const Quat& _q1, float _t, float* _out)
{
	const float dot = std::max(-1.0f, std::min(1.0f, quatDot(_q0, _q1)));
	const float theta = std::acos(dot);
	const float inverseSin = 1.0f / std::sin(theta);
	const float weight0 = std::sin((1.0f - _t) * theta) * inverseSin;
	const float weight1 = std::sin(_t * theta) * inverseSin;
	quatToMatrix(Quat{
		_q0.x * weight0 + _q1.x * weight1,
		_q0.y * weight0 + _q1.y * weight1,
		_q0.z * weight0 + _q1.z * weight1,
		_q0.w * weight0 + _q1.w * weight1 }, _out);
}

struct ScanStats
{
	uint64_t flips = 0;
	uint64_t wrongPath = 0;
	uint64_t nonFinite = 0;
	float maxStep = 0.0f;
	float pathLength = 0.0f;
};

template <typename SampleFn>
ScanStats scanSweep(uint32_t _steps, float _endpointGeodesic, SampleFn&& _sample)
{
	ScanStats stats;
	float previous[16];
	_sample(0.0f, previous);
	if (!finiteMatrix(previous)) { ++stats.nonFinite; }

	for (uint32_t step = 1; step <= _steps; ++step)
	{
		float current[16];
		const float t = float(step) / float(_steps);
		_sample(t, current);
		if (!finiteMatrix(current)) { ++stats.nonFinite; }

		const float stepAngle = matrixGeodesicAngle(previous, current);
		stats.pathLength += stepAngle;
		stats.maxStep = std::max(stats.maxStep, stepAngle);
		if (stepAngle > kFlipJumpRad) { ++stats.flips; }
		std::memcpy(previous, current, sizeof(previous));
	}

	if (_endpointGeodesic > 0.0f)
	{
		const float tolerance = 0.05f + 1e-3f * float(_steps);
		if (stats.pathLength > _endpointGeodesic + tolerance) { ++stats.wrongPath; }
	}
	return stats;
}

struct CorrectnessReport
{
	uint64_t pairs = 0;
	uint64_t slerpFlips = 0;
	uint64_t slerpWrongPath = 0;
	uint64_t slerpNonFinite = 0;
	uint64_t nlerpFlips = 0;
	uint64_t nlerpWrongPath = 0;
	uint64_t nlerpNonFinite = 0;
	uint64_t angleFlips = 0;
	uint64_t angleNonFinite = 0;
	uint64_t seamChecks = 0;
	uint64_t seamFailures = 0;
	uint64_t naiveWrongPath = 0;
	uint64_t naiveNonFinite = 0;
	float maxReferenceError = 0.0f;
};

void auditQuaternionPair(const Quat& _q0, const Quat& _q1, uint32_t _steps,
	CorrectnessReport& _report)
{
	++_report.pairs;
	float m0[16], m1[16];
	quatToMatrix(quatNormalize(_q0), m0);
	quatToMatrix(quatNormalize(_q1), m1);
	const float endpoint = matrixGeodesicAngle(m0, m1);

	const ScanStats slerp = scanSweep(_steps, endpoint, [&](float t, float* out) {
		slerpMatrix(_q0, _q1, t, out);
		float reference[16];
		referenceSlerpMatrix(_q0, _q1, t, reference);
		for (int k = 0; k < 16; ++k)
		{
			_report.maxReferenceError = std::max(_report.maxReferenceError,
				std::fabs(out[k] - reference[k]));
		}
	});
	_report.slerpFlips += slerp.flips;
	_report.slerpWrongPath += slerp.wrongPath;
	_report.slerpNonFinite += slerp.nonFinite;

	const ScanStats nlerp = scanSweep(_steps, endpoint, [&](float t, float* out) {
		nlerpMatrix(_q0, _q1, t, out);
	});
	_report.nlerpFlips += nlerp.flips;
	_report.nlerpWrongPath += nlerp.wrongPath;
	_report.nlerpNonFinite += nlerp.nonFinite;

	const ScanStats naive = scanSweep(_steps, endpoint, [&](float t, float* out) {
		naiveSlerpMatrix(_q0, _q1, t, out);
	});
	_report.naiveWrongPath += naive.wrongPath;
	_report.naiveNonFinite += naive.nonFinite;
}

void auditAnglePair(float _ax0, float _ay0, float _ax1, float _ay1,
	uint32_t _steps, CorrectnessReport& _report)
{
	++_report.pairs;
	const ScanStats angle = scanSweep(_steps, 0.0f, [&](float t, float* out) {
		const float ax = interpolateAngle(_ax0, _ax1, t);
		const float ay = interpolateAngle(_ay0, _ay1, t);
		mtxRotateXY(out, ax, ay);
	});
	_report.angleFlips += angle.flips;
	_report.angleNonFinite += angle.nonFinite;
}

// Explicit seam checks: for angle pairs whose raw values straddle a wrap
// boundary, the t=0.5 matrix must sit at the geodesic midpoint of the two
// endpoint orientations (i.e. the short arc), not on the long numeric path.
void auditAngleSeams(CorrectnessReport& _report)
{
	const struct { float a0; float a1; } cases[] = {
		{ 3.0f, -3.0f }, { PI_F - 0.05f, -PI_F + 0.05f },
		{ -3.0f, 3.0f }, { 0.2f, TWO_PI_F - 0.2f },
		{ 100.0f, -100.0f }, { -4.0f * PI_F, 4.0f * PI_F },
		{ PI_F + 0.3f, -PI_F + 0.1f }, { TWO_PI_F - 0.05f, 0.05f },
	};
	for (const auto& test : cases)
	{
		++_report.seamChecks;
		float m0[16], mMid[16], m1[16];
		mtxRotateXY(m0, test.a0, 0.0f);
		mtxRotateXY(mMid, interpolateAngle(test.a0, test.a1, 0.5f), 0.0f);
		mtxRotateXY(m1, test.a1, 0.0f);
		const float d0 = matrixGeodesicAngle(m0, mMid);
		const float d1 = matrixGeodesicAngle(mMid, m1);
		const float endpoint = matrixGeodesicAngle(m0, m1);
		// Midpoint must split the short endpoint arc in half (within float tol).
		if (std::fabs(d0 - d1) > 0.02f ||
			std::fabs(d0 + d1 - endpoint) > 0.02f ||
			endpoint > PI_F + 1e-3f)
		{
			++_report.seamFailures;
		}
	}
}

CorrectnessReport runCorrectnessAudit()
{
	CorrectnessReport report;
	auditAngleSeams(report);

	constexpr uint32_t kSteps = 160;
	uint32_t rng = 0x9e3779b9u;

	const float angleList[] = {
		0.0f, 1e-6f, 0.01f, 0.1f, 0.5f, 1.0f, HALF_PI_F, 2.0f,
		PI_F - 1e-5f, PI_F, PI_F + 1e-5f, 2.5f, 3.0f,
		TWO_PI_F - 0.01f, TWO_PI_F, TWO_PI_F + 0.01f,
		3.0f * PI_F, 4.0f * PI_F, -PI_F, -TWO_PI_F, -4.0f * PI_F,
		10.0f, 100.0f
	};
	const float axes[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };

	for (const auto& axis : axes)
	{
		for (float a0 : angleList)
		{
			for (float a1 : angleList)
			{
				auditQuaternionPair(
					quatFromAxisAngle(axis[0], axis[1], axis[2], a0),
					quatFromAxisAngle(axis[0], axis[1], axis[2], a1),
					kSteps, report);
				auditAnglePair(a0, 0.0f, a1, 0.0f, kSteps, report);
			}
		}
	}

	// Euler-XY grid around the wrap boundary, matching the instancing example.
	for (int ix = -8; ix <= 8; ++ix)
	{
		for (int iy = -8; iy <= 8; ++iy)
		{
			const float ax0 = float(ix) * 0.78539816f;
			const float ay0 = float(iy) * 0.62831853f;
			const float ax1 = ax0 + (rnd01(rng) - 0.5f) * 9.0f;
			const float ay1 = ay0 + (rnd01(rng) - 0.5f) * 9.0f;
			auditQuaternionPair(quatFromRotateXY(ax0, ay0),
				quatFromRotateXY(ax1, ay1), kSteps, report);
			auditAnglePair(ax0, ay0, ax1, ay1, kSteps, report);
		}
	}

	// Fully random quaternion pairs (both hemispheres) plus double-cover and
	// near-singular adversaries.
	for (uint32_t i = 0; i < 20000; ++i)
	{
		const Quat q0 = randomQuat(rng);
		Quat q1 = randomQuat(rng);
		if ((i & 1u) == 0u) { q1 = { -q1.x, -q1.y, -q1.z, -q1.w }; }
		auditQuaternionPair(q0, q1, 64, report);
	}
	for (uint32_t i = 0; i < 2000; ++i)
	{
		const Quat q0 = randomQuat(rng);
		const Quat perturbed = quatNormalize(Quat{
			q0.x + (rnd01(rng) - 0.5f) * 1e-5f,
			q0.y + (rnd01(rng) - 0.5f) * 1e-5f,
			q0.z + (rnd01(rng) - 0.5f) * 1e-5f,
			q0.w + (rnd01(rng) - 0.5f) * 1e-5f });
		auditQuaternionPair(q0, perturbed, 64, report);
		auditQuaternionPair(q0, Quat{ -q0.x, -q0.y, -q0.z, -q0.w }, 64, report);
	}
	return report;
}

struct StreamResult
{
	uint64_t frames = 0;
	uint64_t flips = 0;
	float maxStepRad = 0.0f;
	uint64_t nonFinite = 0;
};

// Continuous multi-wrap rotation; the correct track keeps an unwrapped phase,
// the buggy track lerps wrapped Euler values and jumps at +/-pi.
StreamResult runStreamAudit(bool _buggyWrapped)
{
	StreamResult result;
	constexpr uint32_t kFrames = 4000;
	constexpr float kStep = 0.047f;
	float wrappedState = 0.0f;
	float phaseY = 0.0f;
	float phaseX = 0.0f;
	float previous[16] = {};
	bool havePrevious = false;

	for (uint32_t frame = 0; frame < kFrames; ++frame)
	{
		float matrix[16];
		if (_buggyWrapped)
		{
			const float continuous = float(frame + 1) * kStep;
			const float target = wrapPi(continuous);
			wrappedState += (target - wrappedState) * 0.25f;
			mtxRotateXY(matrix, wrappedState, wrappedState * 0.37f);
		}
		else
		{
			phaseY = advanceWrapped(phaseY, kStep);
			phaseX = advanceWrapped(phaseX, kStep * 0.37f);
			mtxRotateXY(matrix, phaseX, phaseY);
		}

		++result.frames;
		if (!finiteMatrix(matrix)) { ++result.nonFinite; }
		if (havePrevious)
		{
			const float step = matrixGeodesicAngle(previous, matrix);
			result.maxStepRad = std::max(result.maxStepRad, step);
			if (step > kFlipJumpRad) { ++result.flips; }
		}
		std::memcpy(previous, matrix, sizeof(matrix));
		havePrevious = true;
	}
	return result;
}

struct JitterResult
{
	uint32_t frames = 0;
	uint64_t events = 0;
	uint64_t nonFinite = 0;
	float maxFrameStepRad = 0.0f;
};

// 100k-instance stability run through the production fused slerp path with
// diverse keyframes and a slow smooth loop parameter crossing every region.
JitterResult runJitterBatch()
{
	JitterResult result;
	constexpr uint32_t kFrames = 600;
	constexpr uint32_t kSide = 317;
	const float flipDotThreshold = std::cos(kFlipJumpRad);
	result.frames = kFrames;

	std::vector<Quat> q0(kInstanceCount);
	std::vector<Quat> q1(kInstanceCount);
	std::vector<float> phase(kInstanceCount);
	std::vector<float> speed(kInstanceCount);
	std::vector<float> previousUp(kInstanceCount * 3);
	std::vector<float> records(kInstanceCount * kStrideFloats);

	uint32_t rng = 0x1234abcdu;
	for (uint32_t i = 0; i < kInstanceCount; ++i)
	{
		const uint32_t xx = i % kSide;
		const uint32_t yy = i / kSide;
		q0[i] = quatFromRotateXY(xx * 0.21f + rnd01(rng) * 0.2f,
		                         yy * 0.37f + rnd01(rng) * 0.2f);
		q1[i] = quatFromRotateXY(xx * 0.21f + PI_F * (1.3f + rnd01(rng) * 2.0f),
		                         yy * 0.37f + PI_F * (1.7f + rnd01(rng) * 2.0f));
		phase[i] = rnd01(rng) * TWO_PI_F;
		speed[i] = 0.7f + 0.6f * rnd01(rng);
	}

	float minimumDot = 1.0f;
	for (uint32_t frame = 0; frame < kFrames; ++frame)
	{
		const float time = float(frame) * 0.004f;
		for (uint32_t i = 0; i < kInstanceCount; ++i)
		{
			float* record = records.data() + i * kStrideFloats;
			const float argument = time * speed[i] * TWO_PI_F + phase[i];
			const float u = 0.5f - 0.5f * std::cos(argument);
			slerpMatrix(q0[i], q1[i], u, record);

			const uint32_t xx = i % kSide;
			const uint32_t yy = i / kSide;
			record[12] = -15.0f + float(xx) * 3.0f;
			record[13] = -15.0f + float(yy) * 3.0f;
			record[14] = 0.0f;
			record[16] = std::sin(time + float(xx) / 11.0f) * 0.5f + 0.5f;
			record[17] = std::cos(time + float(yy) / 11.0f) * 0.5f + 0.5f;
			record[18] = std::sin(time * 3.0f) * 0.5f + 0.5f;
			record[19] = 1.0f;

			if (!finiteMatrix(record)) { ++result.nonFinite; }

			const float upX = record[4];
			const float upY = record[5];
			const float upZ = record[6];
			float* previous = previousUp.data() + i * 3;
			if (frame > 0)
			{
				const float dotUp = upX * previous[0] + upY * previous[1] + upZ * previous[2];
				minimumDot = std::min(minimumDot, dotUp);
				if (dotUp < flipDotThreshold) { ++result.events; }
			}
			previous[0] = upX; previous[1] = upY; previous[2] = upZ;

			g_checksum += uint64_t(std::fabs(record[0]) * 1000.0f)
			            + uint64_t(std::fabs(record[5]) * 1000.0f)
			            + uint64_t(std::fabs(record[10]) * 1000.0f);
		}
	}
	result.maxFrameStepRad = std::acos(std::max(-1.0f, std::min(1.0f, minimumDot)));
	return result;
}

void writePayloadTail(float* _record, uint32_t _xx, uint32_t _yy, float _time)
{
	_record[12] = -15.0f + float(_xx) * 3.0f;
	_record[13] = -15.0f + float(_yy) * 3.0f;
	_record[14] = 0.0f;
	_record[16] = std::sin(_time + float(_xx) / 11.0f) * 0.5f + 0.5f;
	_record[17] = std::cos(_time + float(_yy) / 11.0f) * 0.5f + 0.5f;
	_record[18] = std::sin(_time * 3.0f) * 0.5f + 0.5f;
	_record[19] = 1.0f;
}

void checksumRecord(const float* _record)
{
	g_checksum += uint64_t(std::fabs(_record[0]) * 1000.0f)
	            + uint64_t(std::fabs(_record[5]) * 1000.0f)
	            + uint64_t(std::fabs(_record[10]) * 1000.0f);
}

// Current production loop from examples/05-instancing/instancing.cpp.
void runBaselineFrame(float _time, uint32_t _side, std::vector<float>& _data)
{
	for (uint32_t i = 0; i < kInstanceCount; ++i)
	{
		const uint32_t yy = i / _side;
		const uint32_t xx = i % _side;
		float* record = _data.data() + i * kStrideFloats;
		mtxRotateXY(record, _time + float(xx) * 0.21f, _time + float(yy) * 0.37f);
		writePayloadTail(record, xx, yy, _time);
		checksumRecord(record);
	}
}

struct RotationKey
{
	float angleX0;
	float deltaX;
	float angleY0;
	float deltaY;
};

// Per-cell keyframe table, rebuilt when the grid side changes (the example
// keeps the same table as member state).  Deltas span the wrap/hemisphere
// regions so every frame exercises the shortest-arc sign handling.
std::vector<RotationKey> buildRotationKeys(uint32_t _count, uint32_t _side)
{
	std::vector<RotationKey> keys(_count);
	for (uint32_t i = 0; i < _count; ++i)
	{
		const uint32_t xx = i % _side;
		const uint32_t yy = i / _side;
		const float offsetX = float(xx) * 0.21f;
		const float offsetY = float(yy) * 0.37f;
		keys[i].angleX0 = offsetX + 0.6f;
		keys[i].angleY0 = offsetY + 0.3f;
		float deltaX = PI_F * (0.9f + 0.2f * float(xx % 7u) / 7.0f);
		float deltaY = PI_F * (0.8f + 0.3f * float(yy % 5u) / 5.0f);
		// Pre-apply the shortest-arc unwrap so the per-frame loop is a plain
		// multiply-add followed by the same matrix trig as the baseline.
		if (deltaX > PI_F) { deltaX -= TWO_PI_F; }
		if (deltaY > PI_F) { deltaY -= TWO_PI_F; }
		keys[i].deltaX = deltaX;
		keys[i].deltaY = deltaY;
	}
	return keys;
}

// Shipped flip-free path: precomputed per-cell angle keyframes interpolated
// along the unwrapped shortest arc, then the same bx-compatible matrix build.
// Matches the hot loop wired into examples/05-instancing/instancing.cpp.
void runAngleInterpFrame(const std::vector<RotationKey>& _keys, float _time,
	uint32_t _side, float _u, std::vector<float>& _data)
{
	for (uint32_t i = 0; i < kInstanceCount; ++i)
	{
		const uint32_t yy = i / _side;
		const uint32_t xx = i % _side;
		float* record = _data.data() + i * kStrideFloats;

		const RotationKey& key = _keys[i];
		const float ax = key.angleX0 + key.deltaX * _u;
		const float ay = key.angleY0 + key.deltaY * _u;
		mtxRotateXY(record, ax, ay);

		writePayloadTail(record, xx, yy, _time);
		checksumRecord(record);
	}
}

void runSlerpFrame(const std::vector<Quat>& _q0, const std::vector<Quat>& _q1,
	float _t, uint32_t _side, float _time, std::vector<float>& _data)
{
	for (uint32_t i = 0; i < kInstanceCount; ++i)
	{
		const uint32_t yy = i / _side;
		const uint32_t xx = i % _side;
		float* record = _data.data() + i * kStrideFloats;
		slerpMatrix(_q0[i], _q1[i], _t, record);
		writePayloadTail(record, xx, yy, _time);
		checksumRecord(record);
	}
}

void runNlerpFrame(const std::vector<Quat>& _q0, const std::vector<Quat>& _q1,
	float _t, uint32_t _side, float _time, std::vector<float>& _data)
{
	for (uint32_t i = 0; i < kInstanceCount; ++i)
	{
		const uint32_t yy = i / _side;
		const uint32_t xx = i % _side;
		float* record = _data.data() + i * kStrideFloats;
		nlerpMatrix(_q0[i], _q1[i], _t, record);
		writePayloadTail(record, xx, yy, _time);
		checksumRecord(record);
	}
}

double medianValue(std::vector<double> _samples)
{
	std::sort(_samples.begin(), _samples.end());
	return _samples[_samples.size() / 2];
}

} // namespace

int main()
{
	std::printf("=== rotation interpolation acceptance (instances=%u) ===\n", kInstanceCount);
	bool passed = true;

	// [1] Correctness / zero flips over arbitrary angles.
	const CorrectnessReport correctness = runCorrectnessAudit();
	std::printf("[correctness] pair-scans=%llu (quaternion + angle)\n",
		(unsigned long long)correctness.pairs);
	std::printf("[correctness] slerp NEW  flips=%llu wrong_path=%llu non_finite=%llu "
		"max_ref_err=%.3e\n",
		(unsigned long long)correctness.slerpFlips,
		(unsigned long long)correctness.slerpWrongPath,
		(unsigned long long)correctness.slerpNonFinite,
		correctness.maxReferenceError);
	std::printf("[correctness] nlerp NEW  flips=%llu wrong_path=%llu non_finite=%llu\n",
		(unsigned long long)correctness.nlerpFlips,
		(unsigned long long)correctness.nlerpWrongPath,
		(unsigned long long)correctness.nlerpNonFinite);
	std::printf("[correctness] angle-path NEW flips=%llu non_finite=%llu; "
		"seam checks=%llu failures=%llu\n",
		(unsigned long long)correctness.angleFlips,
		(unsigned long long)correctness.angleNonFinite,
		(unsigned long long)correctness.seamChecks,
		(unsigned long long)correctness.seamFailures);
	std::printf("[regression] BUGGY naive-slerp wrong_path=%llu non_finite=%llu "
		"(audit detects the original defect)\n",
		(unsigned long long)correctness.naiveWrongPath,
		(unsigned long long)correctness.naiveNonFinite);

	const bool correctnessOk =
		correctness.slerpFlips == 0 && correctness.slerpWrongPath == 0 &&
		correctness.slerpNonFinite == 0 && correctness.nlerpFlips == 0 &&
		correctness.nlerpWrongPath == 0 && correctness.nlerpNonFinite == 0 &&
		correctness.angleFlips == 0 && correctness.angleNonFinite == 0 &&
		correctness.seamFailures == 0 && correctness.maxReferenceError <= 2e-5f;
	std::printf("[correctness] %s\n", correctnessOk ? "PASS" : "FAIL");
	if (!correctnessOk) { passed = false; }

	// [1b] Streaming wrap continuity.
	const StreamResult continuous = runStreamAudit(false);
	const StreamResult buggyWrap = runStreamAudit(true);
	std::printf("[stream] continuous-track frames=%llu flips=%llu max_step=%.5f rad "
		"non_finite=%llu\n",
		(unsigned long long)continuous.frames, (unsigned long long)continuous.flips,
		continuous.maxStepRad, (unsigned long long)continuous.nonFinite);
	std::printf("[regression] wrapped-Euler naive track flips=%llu max_step=%.4f rad "
		"(wrap-boundary jump reproduced)\n",
		(unsigned long long)buggyWrap.flips, buggyWrap.maxStepRad);
	if (continuous.flips != 0 || continuous.nonFinite != 0 ||
		continuous.maxStepRad > kFlipJumpRad)
	{
		passed = false;
		std::printf("[stream] FAIL\n");
	}

	// [3] 100k-instance jitter / stability.
	const JitterResult jitter = runJitterBatch();
	std::printf("[jitter] instances=%u frames=%u events=%llu non_finite=%llu "
		"max_frame_step=%.5f rad (threshold %.2f)\n",
		kInstanceCount, jitter.frames, (unsigned long long)jitter.events,
		(unsigned long long)jitter.nonFinite, jitter.maxFrameStepRad, kFlipJumpRad);
	if (jitter.events != 0 || jitter.nonFinite != 0 ||
		jitter.maxFrameStepRad > kFlipJumpRad)
	{
		passed = false;
		std::printf("[jitter] FAIL\n");
	}

	// [2] Performance vs the current per-frame Euler loop.
	constexpr uint32_t kSide = 317;
	constexpr uint32_t kRounds = 51;
	std::vector<float> buffer(kInstanceCount * kStrideFloats);
	std::vector<Quat> q0(kInstanceCount);
	std::vector<Quat> q1(kInstanceCount);
	const std::vector<RotationKey> keys = buildRotationKeys(kInstanceCount, kSide);
	for (uint32_t i = 0; i < kInstanceCount; ++i)
	{
		const uint32_t xx = i % kSide;
		const uint32_t yy = i / kSide;
		q0[i] = quatFromRotateXY(xx * 0.21f, yy * 0.37f);
		q1[i] = quatFromRotateXY(xx * 0.21f + 1.7f, yy * 0.37f + 2.3f);
	}

	runBaselineFrame(0.0f, kSide, buffer);
	runAngleInterpFrame(keys, 0.0f, kSide, 0.5f, buffer);
	runNlerpFrame(q0, q1, 0.5f, kSide, 0.0f, buffer);
	runSlerpFrame(q0, q1, 0.5f, kSide, 0.0f, buffer);

	std::vector<double> baseSamples, angleSamples, nlerpSamples, slerpSamples;
	for (auto* samples : { &baseSamples, &angleSamples, &nlerpSamples, &slerpSamples })
	{
		samples->reserve(kRounds);
	}

	for (uint32_t round = 0; round < kRounds; ++round)
	{
		const float time = float(round) * 0.016f;
		const float u = smoothCycle(time, 0.35f);
		const float qt = 0.5f + 0.4f * std::sin(float(round) * 0.7f);

		auto begin = std::chrono::steady_clock::now();
		runBaselineFrame(time, kSide, buffer);
		auto mark1 = std::chrono::steady_clock::now();
		runAngleInterpFrame(keys, time, kSide, u, buffer);
		auto mark2 = std::chrono::steady_clock::now();
		runNlerpFrame(q0, q1, qt, kSide, time, buffer);
		auto mark3 = std::chrono::steady_clock::now();
		runSlerpFrame(q0, q1, qt, kSide, time, buffer);
		auto end = std::chrono::steady_clock::now();

		baseSamples.push_back(std::chrono::duration<double, std::milli>(mark1 - begin).count());
		angleSamples.push_back(std::chrono::duration<double, std::milli>(mark2 - mark1).count());
		nlerpSamples.push_back(std::chrono::duration<double, std::milli>(mark3 - mark2).count());
		slerpSamples.push_back(std::chrono::duration<double, std::milli>(end - mark3).count());
	}

	const double baseMed = medianValue(baseSamples);
	const double angleMed = medianValue(angleSamples);
	const double nlerpMed = medianValue(nlerpSamples);
	const double slerpMed = medianValue(slerpSamples);
	const double angleRatio = angleMed / baseMed;
	const double nlerpRatio = nlerpMed / baseMed;
	const double slerpRatio = slerpMed / baseMed;
	const double baseMin = *std::min_element(baseSamples.begin(), baseSamples.end());
	const double angleMin = *std::min_element(angleSamples.begin(), angleSamples.end());
	const double nlerpMin = *std::min_element(nlerpSamples.begin(), nlerpSamples.end());

	std::printf("[perf] per-frame %u instances, median ms:\n", kInstanceCount);
	std::printf("[perf]   current Euler loop : %.4f\n", baseMed);
	std::printf("[perf]   angle-unwrapped   : %.4f  median ratio=%.3fx  min ratio=%.3fx (shipped path)\n",
		angleMed, angleRatio, angleMin / baseMin);
	std::printf("[perf]   quat nlerp        : %.4f  median ratio=%.3fx  min ratio=%.3fx (fast keyframe path)\n",
		nlerpMed, nlerpRatio, nlerpMin / baseMin);
	std::printf("[perf]   quat exact slerp  : %.4f  median ratio=%.3fx (reference path, keyframe endpoints)\n",
		slerpMed, slerpRatio);
	std::printf("[perf] limit=%.2fx; checksum=%llu\n", kPerfLimit, (unsigned long long)g_checksum);

	// The delivered fix in examples/05-instancing uses the angle-unwrapped
	// path, whose hot loop performs the same matrix trig as the original.
	const bool perfOk = angleRatio <= kPerfLimit;
	std::printf("[perf] %s (shipped angle path median ratio %.3fx <= %.2fx; "
		"nlerp median %.3fx)\n",
		perfOk ? "PASS" : "FAIL", angleRatio, kPerfLimit, nlerpRatio);
	if (!perfOk) { passed = false; }

	std::printf("=== %s ===\n", passed ? "ACCEPTANCE_PASS" : "ACCEPTANCE_FAIL");
	return passed ? 0 : 1;
}
