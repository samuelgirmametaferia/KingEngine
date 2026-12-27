// Numeric checks of the portable DirectXMath subset against values that follow
// from Direct3D's conventions: row vectors, left-handed, depth 0..1.

#include <DirectXMath.h>

#include <cmath>
#include <cstdio>

using namespace DirectX;

static int gFailures = 0;
static int gChecks = 0;

static void Near(const char* what, float got, float want, float tolerance = 1e-4f)
{
    ++gChecks;
    if (std::fabs(got - want) <= tolerance)
        return;
    ++gFailures;
    std::printf("FAIL %s: got %f, want %f\n", what, got, want);
}

static void Vec3(const char* what, XMVECTOR v, float x, float y, float z)
{
    Near(what, XMVectorGetX(v), x);
    Near(what, XMVectorGetY(v), y);
    Near(what, XMVectorGetZ(v), z);
}

static void Matrix(const char* what, const XMMATRIX& m, const float (&want)[16])
{
    XMFLOAT4X4 f;
    XMStoreFloat4x4(&f, m);
    for (int i = 0; i < 16; ++i)
        Near(what, reinterpret_cast<const float*>(&f)[i], want[i]);
}

int main()
{
    const float kHalfPi = 1.5707963267948966f;
    const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

    Vec3("cross", XMVector3Cross(XMVectorSet(1, 0, 0, 0), XMVectorSet(0, 1, 0, 0)), 0, 0, 1);
    Near("dot", XMVectorGetX(XMVector3Dot(XMVectorSet(1, 2, 3, 0), XMVectorSet(4, -5, 6, 0))), 12);
    Vec3("normalize", XMVector3Normalize(XMVectorSet(3, 0, 4, 0)), 0.6f, 0, 0.8f);

    const float translation[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1 };
    Matrix("translation", XMMatrixTranslation(1, 2, 3), translation);
    // Row vectors: the left matrix applies first.
    Vec3("scale then move", XMVector3TransformCoord(XMVectorSet(1, 1, 1, 1),
         XMMatrixMultiply(XMMatrixScaling(2, 2, 2), XMMatrixTranslation(1, 0, 0))), 3, 2, 2);

    const XMMATRIX view = XMMatrixLookAtLH(XMVectorSet(0, 0, -5, 1), XMVectorZero(), XMVectorSet(0, 1, 0, 0));
    Vec3("lookat origin", XMVector3TransformCoord(XMVectorSet(0, 0, 0, 1), view), 0, 0, 5);
    Vec3("lookat right", XMVector3TransformCoord(XMVectorSet(1, 0, 0, 1), view), 1, 0, 5);
    // Looking along +x from the origin, world -z is on the right.
    const XMMATRIX side = XMMatrixLookToLH(XMVectorZero(), XMVectorSet(1, 0, 0, 0), XMVectorSet(0, 1, 0, 0));
    Vec3("lookto right", XMVector3TransformCoord(XMVectorSet(2, 0, -1, 1), side), 1, 0, 2);

    const XMMATRIX proj = XMMatrixPerspectiveFovLH(kHalfPi, 2.0f, 1.0f, 100.0f);
    const float perspective[16] = { 0.5f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 100.0f / 99.0f, 1, 0, 0, -100.0f / 99.0f, 0 };
    Matrix("perspective", proj, perspective);
    Near("near depth", XMVectorGetZ(XMVector3TransformCoord(XMVectorSet(0, 0, 1, 1), proj)), 0);
    Near("far depth", XMVectorGetZ(XMVector3TransformCoord(XMVectorSet(0, 0, 100, 1), proj)), 1);

    const XMMATRIX ortho = XMMatrixOrthographicLH(4, 2, 1, 11);
    Vec3("ortho near", XMVector3TransformCoord(XMVectorSet(2, 1, 1, 1), ortho), 1, 1, 0);
    Vec3("ortho far", XMVector3TransformCoord(XMVectorSet(-2, -1, 11, 1), ortho), -1, -1, 1);
    const XMMATRIX off = XMMatrixOrthographicOffCenterLH(1, 3, -2, 0, 0, 10);
    Vec3("off-centre", XMVector3TransformCoord(XMVectorSet(1, -2, 5, 1), off), -1, -1, 0.5f);

    // Positive yaw turns forward to the right; positive pitch looks down.
    const XMVECTOR forward = XMVectorSet(0, 0, 1, 0);
    const XMVECTOR yaw = XMQuaternionRotationAxis(XMVectorSet(0, 1, 0, 0), kHalfPi);
    const XMVECTOR pitch = XMQuaternionRotationAxis(XMVectorSet(1, 0, 0, 0), kHalfPi);
    Vec3("yaw", XMVector3Rotate(forward, yaw), 1, 0, 0);
    Vec3("pitch", XMVector3Rotate(forward, pitch), 0, -1, 0);
    // XMQuaternionMultiply(a, b) is a followed by b.
    Vec3("pitch then yaw", XMVector3Rotate(forward, XMQuaternionMultiply(pitch, yaw)), 0, -1, 0);
    Vec3("yaw then pitch", XMVector3Rotate(forward, XMQuaternionMultiply(yaw, pitch)), 1, 0, 0);

    // Matrix and quaternion forms of one rotation agree.
    const XMVECTOR q = XMQuaternionNormalize(XMVectorSet(0.2f, -0.4f, 0.1f, 0.8f));
    const XMVECTOR v = XMVectorSet(1.5f, -2.0f, 0.5f, 1);
    const XMVECTOR a = XMVector3Rotate(v, q);
    Vec3("quaternion matrix", XMVector3TransformCoord(v, XMMatrixRotationQuaternion(q)),
         XMVectorGetX(a), XMVectorGetY(a), XMVectorGetZ(a));
    Vec3("rotation y", XMVector3TransformCoord(forward, XMMatrixRotationY(kHalfPi)), 1, 0, 0);
    Vec3("rotation x", XMVector3TransformCoord(forward, XMMatrixRotationX(kHalfPi)), 0, -1, 0);
    Vec3("rotation z", XMVector3TransformCoord(XMVectorSet(1, 0, 0, 0), XMMatrixRotationZ(kHalfPi)), 0, 1, 0);

    XMVECTOR determinant;
    const XMMATRIX mixed = XMMatrixMultiply(XMMatrixMultiply(XMMatrixRotationQuaternion(q), XMMatrixTranslation(3, -1, 7)), proj);
    const XMMATRIX inverse = XMMatrixInverse(&determinant, mixed);
    Matrix("inverse", XMMatrixMultiply(mixed, inverse), identity);
    XMMatrixInverse(&determinant, XMMatrixScaling(2, 3, 4));
    Near("determinant", XMVectorGetX(determinant), 24);
    const XMMATRIX transposed = XMMatrixTranspose(XMMatrixTranslation(1, 2, 3));
    XMFLOAT4X4 t;
    XMStoreFloat4x4(&t, transposed);
    Near("transpose", reinterpret_cast<const float*>(&t)[7], 2);

    std::printf("%d checks, %d failures\n", gChecks, gFailures);
    return gFailures ? 1 : 0;
}
