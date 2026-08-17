#ifndef SSE2C_H
#define SSE2C_H

// Minimal portable-C stand-in for the x86 SSE intrinsics used by
// mathlib/ssemath.h, for targets with no native 4-wide SIMD (PowerPC /
// Wii U Espresso). Mirrors the role sse2neon.h plays for the ARM branch
// in the same file: translate the exact set of _mm_* calls this codebase
// uses onto plain scalar C++ rather than vectorizing. Correctness over
// speed — this is a bring-up shim, not a fast path.
//
// Only implements the intrinsics actually referenced by ssemath.h; it is
// not a general-purpose SSE emulation layer.

#include <cmath>
#include <cstdint>
#include <cstring>

struct __m128
{
	float m[4];
};

struct __m64
{
	int32_t m[2];
};

#define _MM_SHUFFLE(z, y, x, w) (((z) << 6) | ((y) << 4) | ((x) << 2) | (w))

inline uint32_t sse2c_bits(float f)
{
	uint32_t u;
	memcpy(&u, &f, sizeof(u));
	return u;
}

inline float sse2c_float(uint32_t u)
{
	float f;
	memcpy(&f, &u, sizeof(f));
	return f;
}

inline __m128 _mm_set_ss(float a)
{
	__m128 r = { { a, 0.0f, 0.0f, 0.0f } };
	return r;
}

inline __m128 _mm_set1_ps(float a)
{
	__m128 r = { { a, a, a, a } };
	return r;
}

inline __m128 _mm_load_ps(const float *p)
{
	__m128 r = { { p[0], p[1], p[2], p[3] } };
	return r;
}

inline __m128 _mm_loadu_ps(const float *p)
{
	return _mm_load_ps(p);
}

inline void _mm_store_ps(float *p, __m128 a)
{
	p[0] = a.m[0]; p[1] = a.m[1]; p[2] = a.m[2]; p[3] = a.m[3];
}

inline void _mm_storeu_ps(float *p, __m128 a)
{
	_mm_store_ps(p, a);
}

inline void _mm_store_ss(float *p, __m128 a)
{
	*p = a.m[0];
}

// Non-temporal store. There is no cache-bypassing equivalent here, and a
// plain store is always a correct (if less cache-friendly) substitute.
inline void _mm_stream_ps(float *p, __m128 a)
{
	_mm_store_ps(p, a);
}

// Scalar (…_ss) forms: operate on lane 0 and pass lanes 1-3 through from a.
inline __m128 _mm_load_ss(const float *p)
{
	__m128 r = { { *p, 0.0f, 0.0f, 0.0f } };
	return r;
}

inline __m128 _mm_add_ss(__m128 a, __m128 b)
{
	__m128 r = a; r.m[0] = a.m[0] + b.m[0]; return r;
}

inline __m128 _mm_sub_ss(__m128 a, __m128 b)
{
	__m128 r = a; r.m[0] = a.m[0] - b.m[0]; return r;
}

inline __m128 _mm_mul_ss(__m128 a, __m128 b)
{
	__m128 r = a; r.m[0] = a.m[0] * b.m[0]; return r;
}

inline __m128 _mm_div_ss(__m128 a, __m128 b)
{
	__m128 r = a; r.m[0] = a.m[0] / b.m[0]; return r;
}

inline __m128 _mm_sqrt_ss(__m128 a)
{
	__m128 r = a; r.m[0] = sqrtf(a.m[0]); return r;
}

inline __m128 _mm_rsqrt_ss(__m128 a)
{
	__m128 r = a; r.m[0] = 1.0f / sqrtf(a.m[0]); return r;
}

inline __m128 _mm_rcp_ss(__m128 a)
{
	__m128 r = a; r.m[0] = 1.0f / a.m[0]; return r;
}

inline __m128 _mm_min_ss(__m128 a, __m128 b)
{
	__m128 r = a; r.m[0] = a.m[0] < b.m[0] ? a.m[0] : b.m[0]; return r;
}

inline __m128 _mm_max_ss(__m128 a, __m128 b)
{
	__m128 r = a; r.m[0] = a.m[0] > b.m[0] ? a.m[0] : b.m[0]; return r;
}

inline __m128 _mm_add_ps(__m128 a, __m128 b)
{
	__m128 r; for (int i = 0; i < 4; ++i) r.m[i] = a.m[i] + b.m[i]; return r;
}

inline __m128 _mm_sub_ps(__m128 a, __m128 b)
{
	__m128 r; for (int i = 0; i < 4; ++i) r.m[i] = a.m[i] - b.m[i]; return r;
}

inline __m128 _mm_mul_ps(__m128 a, __m128 b)
{
	__m128 r; for (int i = 0; i < 4; ++i) r.m[i] = a.m[i] * b.m[i]; return r;
}

inline __m128 _mm_div_ps(__m128 a, __m128 b)
{
	__m128 r; for (int i = 0; i < 4; ++i) r.m[i] = a.m[i] / b.m[i]; return r;
}

inline __m128 _mm_min_ps(__m128 a, __m128 b)
{
	__m128 r; for (int i = 0; i < 4; ++i) r.m[i] = a.m[i] < b.m[i] ? a.m[i] : b.m[i]; return r;
}

inline __m128 _mm_max_ps(__m128 a, __m128 b)
{
	__m128 r; for (int i = 0; i < 4; ++i) r.m[i] = a.m[i] > b.m[i] ? a.m[i] : b.m[i]; return r;
}

inline __m128 _mm_sqrt_ps(__m128 a)
{
	__m128 r; for (int i = 0; i < 4; ++i) r.m[i] = sqrtf(a.m[i]); return r;
}

inline __m128 _mm_rsqrt_ps(__m128 a)
{
	__m128 r; for (int i = 0; i < 4; ++i) r.m[i] = 1.0f / sqrtf(a.m[i]); return r;
}

inline __m128 _mm_rcp_ps(__m128 a)
{
	__m128 r; for (int i = 0; i < 4; ++i) r.m[i] = 1.0f / a.m[i]; return r;
}

inline __m128 _mm_and_ps(__m128 a, __m128 b)
{
	__m128 r; for (int i = 0; i < 4; ++i) r.m[i] = sse2c_float(sse2c_bits(a.m[i]) & sse2c_bits(b.m[i])); return r;
}

inline __m128 _mm_andnot_ps(__m128 a, __m128 b)
{
	__m128 r; for (int i = 0; i < 4; ++i) r.m[i] = sse2c_float(~sse2c_bits(a.m[i]) & sse2c_bits(b.m[i])); return r;
}

inline __m128 _mm_or_ps(__m128 a, __m128 b)
{
	__m128 r; for (int i = 0; i < 4; ++i) r.m[i] = sse2c_float(sse2c_bits(a.m[i]) | sse2c_bits(b.m[i])); return r;
}

inline __m128 _mm_xor_ps(__m128 a, __m128 b)
{
	__m128 r; for (int i = 0; i < 4; ++i) r.m[i] = sse2c_float(sse2c_bits(a.m[i]) ^ sse2c_bits(b.m[i])); return r;
}

#define SSE2C_CMP(name, op) \
	inline __m128 name(__m128 a, __m128 b) \
	{ \
		__m128 r; \
		for (int i = 0; i < 4; ++i) r.m[i] = sse2c_float((a.m[i] op b.m[i]) ? 0xFFFFFFFFu : 0u); \
		return r; \
	}

SSE2C_CMP(_mm_cmpeq_ps, ==)
SSE2C_CMP(_mm_cmpge_ps, >=)
SSE2C_CMP(_mm_cmpgt_ps, >)
SSE2C_CMP(_mm_cmple_ps, <=)
SSE2C_CMP(_mm_cmplt_ps, <)
#undef SSE2C_CMP

// Real _mm_shuffle_ps requires imm to be a compile-time constant on x86;
// that's a hardware encoding restriction, not something this software
// path needs, so it's accepted as a plain runtime argument here.
inline __m128 _mm_shuffle_ps(__m128 a, __m128 b, int imm)
{
	__m128 r;
	r.m[0] = a.m[(imm >> 0) & 3];
	r.m[1] = a.m[(imm >> 2) & 3];
	r.m[2] = b.m[(imm >> 4) & 3];
	r.m[3] = b.m[(imm >> 6) & 3];
	return r;
}

inline __m128 _mm_movehl_ps(__m128 a, __m128 b)
{
	__m128 r = { { b.m[2], b.m[3], a.m[2], a.m[3] } };
	return r;
}

inline __m128 _mm_movelh_ps(__m128 a, __m128 b)
{
	__m128 r = { { a.m[0], a.m[1], b.m[0], b.m[1] } };
	return r;
}

inline __m128 _mm_unpacklo_ps(__m128 a, __m128 b)
{
	__m128 r = { { a.m[0], b.m[0], a.m[1], b.m[1] } };
	return r;
}

inline __m128 _mm_unpackhi_ps(__m128 a, __m128 b)
{
	__m128 r = { { a.m[2], b.m[2], a.m[3], b.m[3] } };
	return r;
}

// Standard xmmintrin.h macro: in-place 4x4 transpose of the given rows.
#define _MM_TRANSPOSE4_PS(row0, row1, row2, row3) \
	do { \
		__m128 sse2c_tmp0 = _mm_unpacklo_ps((row0), (row1)); \
		__m128 sse2c_tmp2 = _mm_unpacklo_ps((row2), (row3)); \
		__m128 sse2c_tmp1 = _mm_unpackhi_ps((row0), (row1)); \
		__m128 sse2c_tmp3 = _mm_unpackhi_ps((row2), (row3)); \
		(row0) = _mm_movelh_ps(sse2c_tmp0, sse2c_tmp2); \
		(row1) = _mm_movehl_ps(sse2c_tmp2, sse2c_tmp0); \
		(row2) = _mm_movelh_ps(sse2c_tmp1, sse2c_tmp3); \
		(row3) = _mm_movehl_ps(sse2c_tmp3, sse2c_tmp1); \
	} while (0)

inline int _mm_movemask_ps(__m128 a)
{
	int mask = 0;
	for (int i = 0; i < 4; ++i)
	{
		if (sse2c_bits(a.m[i]) & 0x80000000u)
			mask |= (1 << i);
	}
	return mask;
}

inline __m64 _mm_cvttps_pi32(__m128 a)
{
	__m64 r = { { (int32_t)a.m[0], (int32_t)a.m[1] } };
	return r;
}

inline void _mm_empty()
{
}

#endif // SSE2C_H
