#pragma once

// Portable implementation of the DirectXMath functions used here, with the same
// conventions: row vectors (v * M), row-major storage, left-handed, clip z 0..1.

#include <cmath>
#include <cstdint>

namespace DirectX
{

constexpr float XM_PI = 3.141592654f;
constexpr float XM_2PI = 6.283185307f;
constexpr float XM_PIDIV2 = 1.570796327f;
constexpr float XM_PIDIV4 = 0.785398163f;

constexpr float XMConvertToRadians(float degrees) { return degrees * (XM_PI / 180.0f); }

struct XMVECTOR
{
    float v[4];
};
using FXMVECTOR = const XMVECTOR&;

struct XMMATRIX
{
    XMVECTOR r[4];
};
using FXMMATRIX = const XMMATRIX&;
using CXMMATRIX = const XMMATRIX&;

struct XMFLOAT2 { float x, y; };
struct XMFLOAT3 { float x, y, z; };
struct XMFLOAT4 { float x, y, z, w; };
struct XMFLOAT4X4
{
    float _11, _12, _13, _14;
    float _21, _22, _23, _24;
    float _31, _32, _33, _34;
    float _41, _42, _43, _44;
};

inline XMVECTOR XMVectorSet(float x, float y, float z, float w) { return { { x, y, z, w } }; }
inline XMVECTOR XMVectorZero() { return { { 0, 0, 0, 0 } }; }
inline XMVECTOR XMVectorReplicate(float s) { return { { s, s, s, s } }; }
inline float XMVectorGetX(FXMVECTOR a) { return a.v[0]; }
inline float XMVectorGetY(FXMVECTOR a) { return a.v[1]; }
inline float XMVectorGetZ(FXMVECTOR a) { return a.v[2]; }
inline float XMVectorGetW(FXMVECTOR a) { return a.v[3]; }

inline XMVECTOR XMVectorAdd(FXMVECTOR a, FXMVECTOR b)
{
    return { { a.v[0] + b.v[0], a.v[1] + b.v[1], a.v[2] + b.v[2], a.v[3] + b.v[3] } };
}
inline XMVECTOR XMVectorSubtract(FXMVECTOR a, FXMVECTOR b)
{
    return { { a.v[0] - b.v[0], a.v[1] - b.v[1], a.v[2] - b.v[2], a.v[3] - b.v[3] } };
}
inline XMVECTOR XMVectorScale(FXMVECTOR a, float s) { return { { a.v[0] * s, a.v[1] * s, a.v[2] * s, a.v[3] * s } }; }
inline XMVECTOR XMVectorNegate(FXMVECTOR a) { return XMVectorScale(a, -1.0f); }
inline XMVECTOR XMVectorMin(FXMVECTOR a, FXMVECTOR b)
{
    return { { std::fmin(a.v[0], b.v[0]), std::fmin(a.v[1], b.v[1]), std::fmin(a.v[2], b.v[2]), std::fmin(a.v[3], b.v[3]) } };
}
inline XMVECTOR XMVectorMax(FXMVECTOR a, FXMVECTOR b)
{
    return { { std::fmax(a.v[0], b.v[0]), std::fmax(a.v[1], b.v[1]), std::fmax(a.v[2], b.v[2]), std::fmax(a.v[3], b.v[3]) } };
}

inline XMVECTOR XMVector3Dot(FXMVECTOR a, FXMVECTOR b)
{
    return XMVectorReplicate(a.v[0] * b.v[0] + a.v[1] * b.v[1] + a.v[2] * b.v[2]);
}
inline XMVECTOR XMVector3Cross(FXMVECTOR a, FXMVECTOR b)
{
    return { { a.v[1] * b.v[2] - a.v[2] * b.v[1],
               a.v[2] * b.v[0] - a.v[0] * b.v[2],
               a.v[0] * b.v[1] - a.v[1] * b.v[0],
               0.0f } };
}
inline XMVECTOR XMVector3Length(FXMVECTOR a) { return XMVectorReplicate(std::sqrt(XMVector3Dot(a, a).v[0])); }
inline XMVECTOR XMVector3Normalize(FXMVECTOR a)
{
    const float length = XMVector3Length(a).v[0];
    return length > 0.0f ? XMVectorScale(a, 1.0f / length) : XMVectorZero();
}

inline XMVECTOR XMVector4Transform(FXMVECTOR a, FXMMATRIX m)
{
    XMVECTOR out{};
    for (int c = 0; c < 4; ++c)
        out.v[c] = a.v[0] * m.r[0].v[c] + a.v[1] * m.r[1].v[c] + a.v[2] * m.r[2].v[c] + a.v[3] * m.r[3].v[c];
    return out;
}
inline XMVECTOR XMVector3TransformCoord(FXMVECTOR a, FXMMATRIX m)
{
    const XMVECTOR h = XMVector4Transform(XMVectorSet(a.v[0], a.v[1], a.v[2], 1.0f), m);
    return XMVectorScale(h, 1.0f / h.v[3]);
}

inline XMMATRIX XMMatrixMultiply(FXMMATRIX a, CXMMATRIX b)
{
    XMMATRIX out{};
    for (int row = 0; row < 4; ++row)
        out.r[row] = XMVector4Transform(a.r[row], b);
    return out;
}
inline XMMATRIX operator*(FXMMATRIX a, CXMMATRIX b) { return XMMatrixMultiply(a, b); }

inline XMMATRIX XMMatrixIdentity()
{
    return { { { { 1, 0, 0, 0 } }, { { 0, 1, 0, 0 } }, { { 0, 0, 1, 0 } }, { { 0, 0, 0, 1 } } } };
}
inline XMMATRIX XMMatrixTranspose(FXMMATRIX m)
{
    XMMATRIX out{};
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
            out.r[row].v[col] = m.r[col].v[row];
    return out;
}

// Cofactor expansion. A singular matrix yields a zero determinant and matrix.
inline XMMATRIX XMMatrixInverse(XMVECTOR* determinant, FXMMATRIX m)
{
    float a[16], inv[16];
    for (int i = 0; i < 16; ++i)
        a[i] = m.r[i / 4].v[i % 4];

    auto minor3 = [&](int skipRow, int skipCol) {
        float s[9];
        int n = 0;
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 4; ++col)
                if (row != skipRow && col != skipCol)
                    s[n++] = a[row * 4 + col];
        return s[0] * (s[4] * s[8] - s[5] * s[7]) - s[1] * (s[3] * s[8] - s[5] * s[6]) + s[2] * (s[3] * s[7] - s[4] * s[6]);
    };

    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
            inv[col * 4 + row] = (((row + col) & 1) ? -1.0f : 1.0f) * minor3(row, col);

    const float det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    if (determinant)
        *determinant = XMVectorReplicate(det);

    const float scale = det != 0.0f ? 1.0f / det : 0.0f;
    XMMATRIX out{};
    for (int i = 0; i < 16; ++i)
        out.r[i / 4].v[i % 4] = inv[i] * scale;
    return out;
}

inline XMMATRIX XMMatrixScaling(float x, float y, float z)
{
    return { { { { x, 0, 0, 0 } }, { { 0, y, 0, 0 } }, { { 0, 0, z, 0 } }, { { 0, 0, 0, 1 } } } };
}
inline XMMATRIX XMMatrixTranslation(float x, float y, float z)
{
    return { { { { 1, 0, 0, 0 } }, { { 0, 1, 0, 0 } }, { { 0, 0, 1, 0 } }, { { x, y, z, 1 } } } };
}
inline XMMATRIX XMMatrixRotationX(float angle)
{
    const float s = std::sin(angle), c = std::cos(angle);
    return { { { { 1, 0, 0, 0 } }, { { 0, c, s, 0 } }, { { 0, -s, c, 0 } }, { { 0, 0, 0, 1 } } } };
}
inline XMMATRIX XMMatrixRotationY(float angle)
{
    const float s = std::sin(angle), c = std::cos(angle);
    return { { { { c, 0, -s, 0 } }, { { 0, 1, 0, 0 } }, { { s, 0, c, 0 } }, { { 0, 0, 0, 1 } } } };
}
inline XMMATRIX XMMatrixRotationZ(float angle)
{
    const float s = std::sin(angle), c = std::cos(angle);
    return { { { { c, s, 0, 0 } }, { { -s, c, 0, 0 } }, { { 0, 0, 1, 0 } }, { { 0, 0, 0, 1 } } } };
}

inline XMMATRIX XMMatrixRotationQuaternion(FXMVECTOR q)
{
    const float x = q.v[0], y = q.v[1], z = q.v[2], w = q.v[3];
    return { { { { 1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0 } },
               { { 2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0 } },
               { { 2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0 } },
               { { 0, 0, 0, 1 } } } };
}

// Returns the rotation q1 followed by q2.
inline XMVECTOR XMQuaternionMultiply(FXMVECTOR q1, FXMVECTOR q2)
{
    const float ax = q1.v[0], ay = q1.v[1], az = q1.v[2], aw = q1.v[3];
    const float bx = q2.v[0], by = q2.v[1], bz = q2.v[2], bw = q2.v[3];
    return { { bw * ax + bx * aw + by * az - bz * ay,
               bw * ay - bx * az + by * aw + bz * ax,
               bw * az + bx * ay - by * ax + bz * aw,
               bw * aw - bx * ax - by * ay - bz * az } };
}
inline XMVECTOR XMQuaternionNormalize(FXMVECTOR q)
{
    const float length = std::sqrt(q.v[0] * q.v[0] + q.v[1] * q.v[1] + q.v[2] * q.v[2] + q.v[3] * q.v[3]);
    return length > 0.0f ? XMVectorScale(q, 1.0f / length) : XMVectorZero();
}
inline XMVECTOR XMQuaternionConjugate(FXMVECTOR q) { return { { -q.v[0], -q.v[1], -q.v[2], q.v[3] } }; }
inline XMVECTOR XMQuaternionRotationAxis(FXMVECTOR axis, float angle)
{
    const XMVECTOR n = XMVector3Normalize(axis);
    const float s = std::sin(angle * 0.5f);
    return { { n.v[0] * s, n.v[1] * s, n.v[2] * s, std::cos(angle * 0.5f) } };
}
inline XMVECTOR XMVector3Rotate(FXMVECTOR a, FXMVECTOR q)
{
    const XMVECTOR p = XMVectorSet(a.v[0], a.v[1], a.v[2], 0.0f);
    return XMQuaternionMultiply(XMQuaternionMultiply(XMQuaternionConjugate(q), p), q);
}

inline XMMATRIX XMMatrixLookToLH(FXMVECTOR eye, FXMVECTOR direction, FXMVECTOR up)
{
    const XMVECTOR z = XMVector3Normalize(direction);
    const XMVECTOR x = XMVector3Normalize(XMVector3Cross(up, z));
    const XMVECTOR y = XMVector3Cross(z, x);
    return { { { { x.v[0], y.v[0], z.v[0], 0 } },
               { { x.v[1], y.v[1], z.v[1], 0 } },
               { { x.v[2], y.v[2], z.v[2], 0 } },
               { { -XMVector3Dot(x, eye).v[0], -XMVector3Dot(y, eye).v[0], -XMVector3Dot(z, eye).v[0], 1 } } } };
}
inline XMMATRIX XMMatrixLookAtLH(FXMVECTOR eye, FXMVECTOR focus, FXMVECTOR up)
{
    return XMMatrixLookToLH(eye, XMVectorSubtract(focus, eye), up);
}

inline XMMATRIX XMMatrixPerspectiveFovLH(float fovY, float aspect, float nearZ, float farZ)
{
    const float h = 1.0f / std::tan(fovY * 0.5f);
    const float range = farZ / (farZ - nearZ);
    return { { { { h / aspect, 0, 0, 0 } }, { { 0, h, 0, 0 } }, { { 0, 0, range, 1 } }, { { 0, 0, -range * nearZ, 0 } } } };
}
inline XMMATRIX XMMatrixOrthographicOffCenterLH(float left, float right, float bottom, float top, float nearZ, float farZ)
{
    const float w = 1.0f / (right - left);
    const float h = 1.0f / (top - bottom);
    const float range = 1.0f / (farZ - nearZ);
    return { { { { w + w, 0, 0, 0 } },
               { { 0, h + h, 0, 0 } },
               { { 0, 0, range, 0 } },
               { { -(left + right) * w, -(top + bottom) * h, -range * nearZ, 1 } } } };
}
inline XMMATRIX XMMatrixOrthographicLH(float width, float height, float nearZ, float farZ)
{
    return XMMatrixOrthographicOffCenterLH(-width * 0.5f, width * 0.5f, -height * 0.5f, height * 0.5f, nearZ, farZ);
}

inline void XMStoreFloat3(XMFLOAT3* out, FXMVECTOR a) { *out = { a.v[0], a.v[1], a.v[2] }; }
inline void XMStoreFloat4(XMFLOAT4* out, FXMVECTOR a) { *out = { a.v[0], a.v[1], a.v[2], a.v[3] }; }
inline XMVECTOR XMLoadFloat3(const XMFLOAT3* in) { return { { in->x, in->y, in->z, 0 } }; }
inline XMVECTOR XMLoadFloat4(const XMFLOAT4* in) { return { { in->x, in->y, in->z, in->w } }; }

inline void XMStoreFloat4x4(XMFLOAT4X4* out, FXMMATRIX m)
{
    float* dst = &out->_11;
    for (int i = 0; i < 16; ++i)
        dst[i] = m.r[i / 4].v[i % 4];
}
inline XMMATRIX XMLoadFloat4x4(const XMFLOAT4X4* in)
{
    const float* src = &in->_11;
    XMMATRIX m{};
    for (int i = 0; i < 16; ++i)
        m.r[i / 4].v[i % 4] = src[i];
    return m;
}

} // namespace DirectX
