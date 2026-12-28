// Minimal HLSL types so the shared part of assets/shaders/campus.hlsl compiles as C++.
#pragma once

#include <cmath>

namespace king::campus::shading
{

struct float3
{
    float x = 0, y = 0, z = 0;
    float3() = default;
    float3(float a, float b, float c) : x(a), y(b), z(c) {}
};

inline float3 operator+(float3 a, float3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline float3 operator-(float3 a, float3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline float3 operator*(float3 a, float3 b) { return { a.x * b.x, a.y * b.y, a.z * b.z }; }
inline float3 operator*(float3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
inline float3 operator*(float s, float3 a) { return a * s; }

inline float dot(float3 a, float3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float3 cross(float3 a, float3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
inline float length(float3 a) { return std::sqrt(dot(a, a)); }
inline float3 normalize(float3 a) { const float l = length(a); return l > 1e-20f ? a * (1.0f / l) : a; }

inline float abs(float a) { return std::fabs(a); }
inline float floor(float a) { return std::floor(a); }
inline float3 floor(float3 a) { return { std::floor(a.x), std::floor(a.y), std::floor(a.z) }; }
inline float frac(float a) { return a - std::floor(a); }
inline float sqrt(float a) { return std::sqrt(a); }
inline float exp(float a) { return std::exp(a); }
inline float pow(float a, float b) { return std::pow(a, b); }
inline float sin(float a) { return std::sin(a); }
inline float cos(float a) { return std::cos(a); }
inline float atan2(float a, float b) { return std::atan2(a, b); }
inline float max(float a, float b) { return a > b ? a : b; }
inline float min(float a, float b) { return a < b ? a : b; }
inline float clamp(float a, float lo, float hi) { return min(max(a, lo), hi); }
inline float saturate(float a) { return clamp(a, 0.0f, 1.0f); }
inline float step(float edge, float x) { return x >= edge ? 1.0f : 0.0f; }
inline float smoothstep(float a, float b, float x) { const float t = saturate((x - a) / (b - a)); return t * t * (3.0f - 2.0f * t); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float3 lerp(float3 a, float3 b, float t) { return a + (b - a) * t; }

#define CAMPUS_CPU 1
#include "../../assets/shaders/campus.hlsl"

} // namespace king::campus::shading
