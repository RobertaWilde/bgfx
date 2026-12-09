/*
 * Flip-free, continuous rotation interpolation for large instance batches.
 *
 * The header is dependency free (C++17) and operates on the same column-major
 * float[16] matrix layout used by bx/bgfx instance data.
 *
 * The two failure modes addressed here are:
 *  - Quaternion double cover: q and -q encode the same orientation.  When the
 *    endpoint quaternions live on opposite hemispheres (dot < 0), a naive
 *    slerp traverses the long arc and an unstable sin(omega) denominator can
 *    blow up near the singular angles, producing a visible flip/jump.
 *  - Wrapped Euler angles: lerping angles that have been reduced to
 *    [-pi, pi] jumps by 2*pi at the wrap boundary.  Angle deltas must be
 *    unwrapped to their signed shortest equivalent.
 *
 * Every interpolation entry point canonicalizes the endpoint sign and uses a
 * stable formulation so the represented orientation is continuous for any
 * angle pair and any sample count.
 */

#ifndef INSTANCE_ROTATION_H_HEADER_GUARD
#define INSTANCE_ROTATION_H_HEADER_GUARD

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace instrot
{

constexpr float PI_F       = 3.14159265358979323846f;
constexpr float TWO_PI_F   = 6.28318530717958647692f;
constexpr float HALF_PI_F  = 1.57079632679489661923f;
constexpr float EPSILON_F  = 1.0e-7f;

struct Quat
{
	float x;
	float y;
	float z;
	float w;
};

inline float wrapPi(float _angle)
{
	float angle = std::fmod(_angle, TWO_PI_F);
	if (angle > PI_F)
	{
		angle -= TWO_PI_F;
	}
	else if (angle <= -PI_F)
	{
		angle += TWO_PI_F;
	}
	return angle;
}

inline float wrapTwoPi(float _angle)
{
	float angle = std::fmod(_angle, TWO_PI_F);
	if (angle < 0.0f)
	{
		angle += TWO_PI_F;
	}
	return angle;
}

// Signed shortest angular delta from _from to _to, in [-pi, pi].
inline float shortestDelta(float _from, float _to)
{
	return wrapPi(_to - _from);
}

// Advance a phase that is kept inside [-pi, pi] by a small per-frame delta,
// so long-running animations never accumulate large (precision losing) angles.
inline float advanceWrapped(float _phase, float _delta)
{
	float phase = _phase + _delta;
	if (phase > PI_F)
	{
		phase -= TWO_PI_F;
	}
	else if (phase < -PI_F)
	{
		phase += TWO_PI_F;
	}
	return phase;
}

// Continuous scalar-angle interpolation along the signed shortest arc.
// Unlike lerp of two wrapped angles, the endpoint difference is unwrapped
// first, so a pair straddling +/-pi crosses the seam instead of reversing or
// sweeping the long way.  The result is not reduced and stays continuous.
inline float interpolateAngle(float _angle0, float _angle1, float _t)
{
	return _angle0 + shortestDelta(_angle0, _angle1) * _t;
}

// Branch-only variant of interpolateAngle for bounded endpoint differences
// (|_angle1 - _angle0| < 2*pi) in per-instance hot loops; avoids fmod.
inline float lerpAngleShort(float _angle0, float _angle1, float _t)
{
	float delta = _angle1 - _angle0;
	if (delta > PI_F)
	{
		delta -= TWO_PI_F;
	}
	else if (delta < -PI_F)
	{
		delta += TWO_PI_F;
	}
	return _angle0 + delta * _t;
}

// Seam-free normalized cycle parameter in [0,1]: a triangle wave with
// smoothstep easing (zero velocity at the turnaround).  Use as the _t input
// of the angle/quaternion interpolation for looping per-instance tweens;
// unlike a raw fract cycle it never jumps at the loop boundary.
inline float smoothCycle(float _time, float _rate)
{
	const float cycle = std::fmod(_time * _rate, 1.0f);
	const float triangle = 1.0f - std::fabs(2.0f * cycle - 1.0f);
	return triangle * triangle * (3.0f - 2.0f * triangle);
}

inline Quat quatIdentity()
{
	return { 0.0f, 0.0f, 0.0f, 1.0f };
}

inline float quatDot(const Quat& _a, const Quat& _b)
{
	return _a.x * _b.x + _a.y * _b.y + _a.z * _b.z + _a.w * _b.w;
}

inline Quat quatNormalize(const Quat& _q)
{
	const float lengthSquared = _q.x * _q.x + _q.y * _q.y + _q.z * _q.z + _q.w * _q.w;
	if (!(lengthSquared > 0.0f) || !std::isfinite(lengthSquared))
	{
		return quatIdentity();
	}
	const float inverseLength = 1.0f / std::sqrt(lengthSquared);
	return { _q.x * inverseLength, _q.y * inverseLength, _q.z * inverseLength, _q.w * inverseLength };
}

inline Quat quatMul(const Quat& _a, const Quat& _b)
{
	return
	{
		_a.w * _b.x + _a.x * _b.w + _a.y * _b.z - _a.z * _b.y,
		_a.w * _b.y - _a.x * _b.z + _a.y * _b.w + _a.z * _b.x,
		_a.w * _b.z + _a.x * _b.y - _a.y * _b.x + _a.z * _b.w,
		_a.w * _b.w - _a.x * _b.x - _a.y * _b.y - _a.z * _b.z
	};
}

inline Quat quatFromAxisAngle(float _axisX, float _axisY, float _axisZ, float _angle)
{
	const float axisLength = std::sqrt(_axisX * _axisX + _axisY * _axisY + _axisZ * _axisZ);
	if (!(axisLength > EPSILON_F) || !std::isfinite(axisLength))
	{
		return quatIdentity();
	}
	const float halfAngle = _angle * 0.5f;
	const float sine = std::sin(halfAngle);
	const float scale = sine / axisLength;
	return { _axisX * scale, _axisY * scale, _axisZ * scale, std::cos(halfAngle) };
}

// Quaternion whose quatToMatrix result is identical to mtxRotateXY(_ax, _ay).
// This bridges the standalone math to the exact bx/bgfx Euler convention.
inline Quat quatFromRotateXY(float _ax, float _ay)
{
	const float halfX = _ax * 0.5f;
	const float halfY = _ay * 0.5f;
	const float sx = std::sin(halfX);
	const float cx = std::cos(halfX);
	const float sy = std::sin(halfY);
	const float cy = std::cos(halfY);
	return { sx * cy, cx * sy, sx * sy, cx * cy };
}

// Column-major 4x4 rotation matrix, byte-for-byte the same layout as
// bx::mtxFromQuaternion (and therefore the instance-matrix shader layout).
inline void quatToMatrix(const Quat& _q, float* _matrix)
{
	const float qx = _q.x;
	const float qy = _q.y;
	const float qz = _q.z;
	const float qw = _q.w;

	const float x2  = qx + qx;
	const float y2  = qy + qy;
	const float z2  = qz + qz;
	const float x2x = x2 * qx;
	const float x2y = x2 * qy;
	const float x2z = x2 * qz;
	const float x2w = x2 * qw;
	const float y2y = y2 * qy;
	const float y2z = y2 * qz;
	const float y2w = y2 * qw;
	const float z2z = z2 * qz;
	const float z2w = z2 * qw;

	_matrix[ 0] = 1.0f - (y2y + z2z);
	_matrix[ 1] =         x2y - z2w;
	_matrix[ 2] =         x2z + y2w;
	_matrix[ 3] = 0.0f;

	_matrix[ 4] =         x2y + z2w;
	_matrix[ 5] = 1.0f - (x2x + z2z);
	_matrix[ 6] =         y2z - x2w;
	_matrix[ 7] = 0.0f;

	_matrix[ 8] =         x2z - y2w;
	_matrix[ 9] =         y2z + x2w;
	_matrix[10] = 1.0f - (x2x + y2y);
	_matrix[11] = 0.0f;

	_matrix[12] = 0.0f;
	_matrix[13] = 0.0f;
	_matrix[14] = 0.0f;
	_matrix[15] = 1.0f;
}

// bx::mtxRotateXY compatible two-axis rotation (Ry(ay) * Rx(ax) in bx's
// rotation sign convention), column-major output.
inline void mtxRotateXY(float* _matrix, float _ax, float _ay)
{
	const float sx = std::sin(_ax);
	const float cx = std::cos(_ax);
	const float sy = std::sin(_ay);
	const float cy = std::cos(_ay);

	_matrix[ 0] = cy;
	_matrix[ 1] = 0.0f;
	_matrix[ 2] = sy;
	_matrix[ 3] = 0.0f;

	_matrix[ 4] = sx * sy;
	_matrix[ 5] = cx;
	_matrix[ 6] = -sx * cy;
	_matrix[ 7] = 0.0f;

	_matrix[ 8] = -cx * sy;
	_matrix[ 9] = sx;
	_matrix[10] = cx * cy;
	_matrix[11] = 0.0f;

	_matrix[12] = 0.0f;
	_matrix[13] = 0.0f;
	_matrix[14] = 0.0f;
	_matrix[15] = 1.0f;
}

// Returns the canonical (same-hemisphere) copy of _q1 relative to _q0 and the
// nonnegative dot product.  This is the sign fix that makes slerp take the
// shortest arc and stay stable across the q/-q boundary.
inline Quat canonicalEndpoint(const Quat& _q0, const Quat& _q1, float* _dotOut)
{
	float dot = quatDot(_q0, _q1);
	Quat canonical = _q1;
	if (dot < 0.0f)
	{
		dot = -dot;
		canonical = { -_q1.x, -_q1.y, -_q1.z, -_q1.w };
	}
	dot = std::min(1.0f, std::max(-1.0f, dot));
	if (_dotOut != nullptr)
	{
		*_dotOut = dot;
	}
	return canonical;
}

// Robust constant-speed spherical interpolation.  Inputs are normalized and
// the endpoint sign is canonicalized; the near-identity singular case uses
// normalized linear interpolation.  The returned quaternion is continuous
// for every angle pair and every t in [0, 1].
inline Quat slerp(Quat _q0, Quat _q1, float _t)
{
	_q0 = quatNormalize(_q0);
	_q1 = quatNormalize(_q1);

	if (_t <= 0.0f)
	{
		return _q0;
	}
	if (_t >= 1.0f)
	{
		float dot = 0.0f;
		return canonicalEndpoint(_q0, _q1, &dot);
	}

	float dot = 0.0f;
	const Quat q1 = canonicalEndpoint(_q0, _q1, &dot);

	const float sineOmega = std::sqrt(std::max(0.0f, 1.0f - dot * dot));
	if (sineOmega < 1.0e-5f)
	{
		Quat linear =
		{
			_q0.x + (q1.x - _q0.x) * _t,
			_q0.y + (q1.y - _q0.y) * _t,
			_q0.z + (q1.z - _q0.z) * _t,
			_q0.w + (q1.w - _q0.w) * _t
		};
		return quatNormalize(linear);
	}

	const float omega = std::atan2(sineOmega, dot);
	const float inverseSin = 1.0f / sineOmega;
	const float weight0 = std::sin((1.0f - _t) * omega) * inverseSin;
	const float weight1 = std::sin(_t * omega) * inverseSin;

	Quat result =
	{
		_q0.x * weight0 + q1.x * weight1,
		_q0.y * weight0 + q1.y * weight1,
		_q0.z * weight0 + q1.z * weight1,
		_q0.w * weight0 + q1.w * weight1
	};
	return quatNormalize(result);
}

// Fused per-instance hot path: sign-correct stable slerp written directly as
// a column-major rotation matrix.  Endpoints are expected to be unit
// quaternions (as produced by the constructors above / authored keyframes).
inline void slerpMatrix(const Quat& _q0, const Quat& _q1, float _t, float* _matrix)
{
	float dot = quatDot(_q0, _q1);
	Quat q1 = _q1;
	if (dot < 0.0f)
	{
		dot = -dot;
		q1 = { -_q1.x, -_q1.y, -_q1.z, -_q1.w };
	}
	dot = std::min(1.0f, std::max(-1.0f, dot));

	float qx;
	float qy;
	float qz;
	float qw;

	const float sineOmega = std::sqrt(std::max(0.0f, 1.0f - dot * dot));
	if (_t <= 0.0f)
	{
		qx = _q0.x; qy = _q0.y; qz = _q0.z; qw = _q0.w;
	}
	else if (_t >= 1.0f)
	{
		qx = q1.x; qy = q1.y; qz = q1.z; qw = q1.w;
	}
	else if (sineOmega < 1.0e-5f)
	{
		qx = _q0.x + (q1.x - _q0.x) * _t;
		qy = _q0.y + (q1.y - _q0.y) * _t;
		qz = _q0.z + (q1.z - _q0.z) * _t;
		qw = _q0.w + (q1.w - _q0.w) * _t;
		const float invLength = 1.0f / std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
		qx *= invLength; qy *= invLength; qz *= invLength; qw *= invLength;
	}
	else
	{
		const float omega = std::atan2(sineOmega, dot);
		const float inverseSin = 1.0f / sineOmega;
		const float weight0 = std::sin((1.0f - _t) * omega) * inverseSin;
		const float weight1 = std::sin(_t * omega) * inverseSin;
		qx = _q0.x * weight0 + q1.x * weight1;
		qy = _q0.y * weight0 + q1.y * weight1;
		qz = _q0.z * weight0 + q1.z * weight1;
		qw = _q0.w * weight0 + q1.w * weight1;
	}

	quatToMatrix({ qx, qy, qz, qw }, _matrix);
}

// Fast shortest-arc interpolation without transcendental calls: normalized
// linear interpolation after sign canonicalization.  It traces the same
// great-circle arc as slerp (only the t -> angle speed profile differs) and is
// the recommended path for very large per-frame instance batches when the
// slightly non-uniform angular speed is acceptable.
inline void nlerpMatrix(const Quat& _q0, const Quat& _q1, float _t, float* _matrix)
{
	float dot = quatDot(_q0, _q1);
	Quat q1 = _q1;
	if (dot < 0.0f)
	{
		q1 = { -_q1.x, -_q1.y, -_q1.z, -_q1.w };
	}

	float qx = _q0.x + (q1.x - _q0.x) * _t;
	float qy = _q0.y + (q1.y - _q0.y) * _t;
	float qz = _q0.z + (q1.z - _q0.z) * _t;
	float qw = _q0.w + (q1.w - _q0.w) * _t;

	const float lengthSquared = qx * qx + qy * qy + qz * qz + qw * qw;
	const float invLength = 1.0f / std::sqrt(lengthSquared > 0.0f ? lengthSquared : 1.0f);
	quatToMatrix({ qx * invLength, qy * invLength, qz * invLength, qw * invLength }, _matrix);
}

// Geodesic angle (radians) between two column-major rotation matrices.
inline float matrixGeodesicAngle(const float* _a, const float* _b)
{
	// Relative rotation R = A * B^T (both are orthonormal rotation matrices).
	float relative[16] = {};
	// Column-major storage: math element M[row][col] lives at m[col*4 + row].
	auto at = [](const float* _m, int _row, int _col) -> float {
		return _m[_col * 4 + _row];
	};
	for (int row = 0; row < 3; ++row)
	{
		for (int column = 0; column < 3; ++column)
		{
			float sum = 0.0f;
			for (int k = 0; k < 3; ++k)
			{
				// R[row][col] = sum_k A[row][k] * B[col][k].
				sum += at(_a, row, k) * at(_b, column, k);
			}
			relative[column * 4 + row] = sum;
		}
	}
	const float trace = relative[0] + relative[5] + relative[10];
	const float cosine = std::max(-1.0f, std::min(1.0f, (trace - 1.0f) * 0.5f));
	return std::acos(cosine);
}

} // namespace instrot

#endif // INSTANCE_ROTATION_H_HEADER_GUARD
