#include "mikudancestudio/cpu_math.hpp"
#include "mikudancestudio/cpu_deform.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace mikudancestudio::cpu_math {
Matrix Identity() { return {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}; }
Matrix Translation(const Vec3& p) {
    auto m = Identity();
    std::copy(p.begin(), p.end(), m.begin() + 12);
    return m;
}
Matrix Multiply(const Matrix& a, const Matrix& b) {
    Matrix m{};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            m[4*r+c] = ((a[4*r] * b[c] + a[4*r+1] * b[4+c]) +
                        a[4*r+2] * b[8+c]) + a[4*r+3] * b[12+c];
    return m;
}
Matrix Transpose(const Matrix& a) {
    Matrix m;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) m[4*r+c] = a[4*c+r];
    return m;
}
namespace {
// Expand the three-row minor in the binary32 order used for FX9 translation
// cofactors. Translation magnifies the effect of rounding each minor early.
float Fx9Minor3(const float* u, const float* v, const float* w) {
    const float x = w[0] * (u[2] * v[1]) - w[0] * (v[2] * u[1]);
    const float z = (w[2] * (u[0] * v[1]) - x) - w[2] * (v[0] * u[1]);
    return (z - w[1] * (v[2] * u[0])) + w[1] * (u[2] * v[0]);
}
bool AccurateInverse(const Matrix& a, const Matrix& result, bool affineTranslation = false) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            double left = 0, right = 0;
            double leftScale = 0, rightScale = 0;
            const bool translation = affineTranslation && r == 3 && c < 3;
            for (int k = 0; k < 4; ++k) {
                const double leftTerm = double(a[4 * r + k]) * result[4 * k + c];
                const double rightTerm = double(result[4 * r + k]) * a[4 * k + c];
                left += leftTerm;
                right += rightTerm;
                if (translation) {
                    leftScale += std::abs(leftTerm);
                    rightScale += std::abs(rightTerm);
                }
            }
            // Only the affine translation row cancels world-space distances.
            // A float rounding error there grows with the camera position.
            constexpr double dotTolerance = 4 * std::numeric_limits<float>::epsilon();
            const double expected = r == c ? 1 : 0;
            if (!std::isfinite(left) || !std::isfinite(right) ||
                !(std::abs(left - expected) <= std::max(2e-5, dotTolerance * leftScale) &&
                  std::abs(right - expected) <= std::max(2e-5, dotTolerance * rightScale)))
                return false;
        }
    return true;
}
}
bool Inverse(const Matrix& a, Matrix& output) {
    // Scaled partial-pivot Gauss-Jordan in double: a checked general inverse, not a
    // bit-exact replacement for the legacy D3DX inverse adapter.
    double work[4][8]{};
    double scale[4]{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            if (!std::isfinite(a[4*r+c])) return false;
            work[r][c] = a[4*r+c];
            scale[r] = std::max(scale[r], std::abs(work[r][c]));
        }
        if (scale[r] == 0) return false;
        work[r][4+r] = 1;
    }
    for (int c = 0; c < 4; ++c) {
        int pivot = c;
        for (int r = c+1; r < 4; ++r)
            if (std::abs(work[r][c])/scale[r] > std::abs(work[pivot][c])/scale[pivot]) pivot = r;
        // Elimination of exactly dependent nonzero rows need not leave an
        // exact zero. A relative threshold preserves uniformly tiny matrices.
        if (std::abs(work[pivot][c])/scale[pivot] <= 64*std::numeric_limits<double>::epsilon()) return false;
        for (int n = 0; n < 8; ++n) std::swap(work[c][n], work[pivot][n]);
        std::swap(scale[c], scale[pivot]);
        const double divisor = work[c][c];
        for (double& value : work[c]) value /= divisor;
        for (int r = 0; r < 4; ++r) if (r != c) {
            const double factor = work[r][c];
            for (int n = 0; n < 8; ++n) work[r][n] -= factor * work[c][n];
        }
    }
    Matrix result;
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) {
        const double value = work[r][4+c];
        if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max()) return false;
        result[4*r+c] = static_cast<float>(value);
    }
    // Check the published float inverse, in both directions. A finite double
    // inverse can become unusable when stored as float, especially near a
    // singular matrix. Do not publish it or modify aliased input on failure.
    if (!AccurateInverse(a, result))
        return false;
    output = result;
    return true;
}
bool Fx9Inverse(const Matrix& m, Matrix& output) {
    // Preserve the cofactor and determinant groupings of the DX9 camera path.
    const float a = m[0], b = m[5], c = m[10], z = m[14];
    Matrix adj{};
    float determinant;
    const bool affine = m[3] == 0 && m[7] == 0 && m[11] == 0 && m[15] == 1;
    if (affine) {
        const auto* x = m.data();
        const auto* y = x + 4;
        const auto* zAxis = y + 4;
        const auto* position = zAxis + 4;
        adj[0] = y[1] * zAxis[2] - zAxis[1] * y[2];
        adj[1] = x[2] * zAxis[1] - zAxis[2] * x[1];
        adj[2] = x[1] * y[2] - x[2] * y[1];
        adj[4] = zAxis[0] * y[2] - zAxis[2] * y[0];
        adj[5] = zAxis[2] * x[0] - x[2] * zAxis[0];
        adj[6] = x[2] * y[0] - x[0] * y[2];
        adj[8] = zAxis[1] * y[0] - zAxis[0] * y[1];
        adj[9] = zAxis[0] * x[1] - x[0] * zAxis[1];
        adj[10] = x[0] * y[1] - x[1] * y[0];
        adj[12] = Fx9Minor3(y, position, zAxis);
        adj[13] = Fx9Minor3(x, zAxis, position);
        adj[14] = Fx9Minor3(position, y, x);
        adj[15] = Fx9Minor3(zAxis, x, y);
        determinant = adj[1] * y[0] + (adj[0] * x[0] + adj[2] * zAxis[0]);
    } else if (!(m[1] || m[2] || m[3] || m[4] || m[6] || m[7] || m[8] || m[9]) &&
               m[11] == 1 && m[15] == 0 && m[12] == 0 && m[13] == 0) {
        determinant = a * (-b * z);
        adj[0] = -b * z;
        adj[5] = -a * z;
        adj[11] = -a * b;
        adj[14] = determinant;
        adj[15] = b * (a * c);
    } else {
        return Inverse(m, output);
    }
    if (!std::isnormal(determinant))
        return Inverse(m, output);
    int exponent;
    const double mantissa = std::frexp(std::abs(double(determinant)), &exponent);
    // The reference RCP estimate uses the midpoint of each of 2048 mantissa
    // bins and a 13-bit fractional result. Generate it identically on ARM.
    const unsigned bin = unsigned(mantissa * 4096);
    const unsigned divisor = 2 * bin + 1;
    const unsigned quantized = ((1u << 25) + divisor / 2) / divisor;
    const float seed = std::copysign(std::ldexp(float(quantized), -12 - exponent), determinant);
    const float inverse = (seed + seed) - determinant * (seed * seed);
    for (float& v : adj)
        v *= inverse;
    if (!AccurateInverse(m, adj, affine))
        return Inverse(m, output);
    output = adj;
    return true;
}
void Fx9NormalizeDirection(Vec3& v) {
    const float squared = (v[0] * v[0] + v[1] * v[1]) + v[2] * v[2];
    if (!std::isfinite(squared)) {
        if (!Normalize(v, v))
            v = {};
        return;
    }
    // D3DX returns zero for lengths below its binary32 epsilon.
    if (squared < 0x1p-46f) {
        v = {};
        return;
    }
    int exponent;
    const double mantissa = std::frexp(double(squared), &exponent) * 2;
    --exponent;
    const bool odd = exponent % 2 != 0;
    // RSQ selects a 1024-bin midpoint for each exponent parity before
    // refining the seed once in binary32.
    const double midpoint = (std::floor(mantissa * 1024) + 0.5) / 1024;
    const float quantized = float(std::round(8192 / std::sqrt(midpoint * (odd ? 2 : 1))));
    const float seed = std::ldexp(quantized, -13 - (exponent - int(odd)) / 2);
    const float inverse = (3.f - (squared * seed) * seed) * (.5f * seed);
    for (float& value : v)
        value *= inverse;
}
template <std::size_t N> bool Normalized(const std::array<float,N>& in, std::array<float,N>& out) {
    double squared = 0;
    for (float v : in) { if (!std::isfinite(v)) return false; squared += double(v)*v; }
    if (squared == 0) return false;
    const double length = std::sqrt(squared);
    std::array<float,N> result;
    for (std::size_t n = 0; n < N; ++n) result[n] = static_cast<float>(in[n]/length);
    out = result;
    return true;
}
bool Normalize(const Vec3& in, Vec3& out) { return Normalized(in,out); }
bool Normalize(const Quaternion& in, Quaternion& out) { return Normalized(in,out); }
Matrix RotationQuaternion(const Quaternion& q) {
    const float x=q[0], y=q[1], z=q[2], w=q[3];
    // Keep the legacy scalar evaluation order; (1-yy)-zz differs from
    // 1-(yy+zz) and that rounding can change a CCD convergence branch.
    const float x2=x+x,y2=y+y,z2=z+z;
    const float xx=x*x2,yy=y*y2,zz=z*z2,xy=x*y2,xz=x*z2,yz=y*z2;
    const float wx=w*x2,wy=w*y2,wz=w*z2;
    return {1-yy-zz,xy+wz,xz-wy,0, xy-wz,1-xx-zz,yz+wx,0,
            xz+wy,yz-wx,1-xx-yy,0, 0,0,0,1};
}
Quaternion HamiltonProduct(const Quaternion& a, const Quaternion& b) {
    return {a[3]*b[0]+a[0]*b[3]+a[1]*b[2]-a[2]*b[1],
            a[3]*b[1]-a[0]*b[2]+a[1]*b[3]+a[2]*b[0],
            a[3]*b[2]+a[0]*b[1]-a[1]*b[0]+a[2]*b[3],
            a[3]*b[3]-a[0]*b[0]-a[1]*b[1]-a[2]*b[2]};
}
Matrix RotationX(float angle) {
    const float s=std::sin(angle),c=std::cos(angle);
    return {1,0,0,0, 0,c,s,0, 0,-s,c,0, 0,0,0,1};
}
Matrix RotationY(float angle) {
    const float s=std::sin(angle),c=std::cos(angle);
    return {c,0,-s,0, 0,1,0,0, s,0,c,0, 0,0,0,1};
}
Matrix RotationZ(float angle) {
    const float s=std::sin(angle),c=std::cos(angle);
    return {c,s,0,0, -s,c,0,0, 0,0,1,0, 0,0,0,1};
}
Quaternion QuaternionFromMatrix(const Matrix& m) {
    Quaternion q{};
    const float trace=m[0]+m[5]+m[10];
    if(trace>0) {
        const float s=std::sqrt(trace+1.f);
        q[3]=s*.5f;
        const float reciprocal=.5f/s;
        q[0]=(m[6]-m[9])*reciprocal;
        q[1]=(m[8]-m[2])*reciprocal;
        q[2]=(m[1]-m[4])*reciprocal;
    } else {
        int i=0;
        if(m[5]>m[0])i=1;
        if(m[10]>m[5*i])i=2;
        const int j=(i+1)%3,k=(j+1)%3;
        const float s=std::sqrt((m[5*i]-(m[5*j]+m[5*k]))+1.f);
        q[i]=s*.5f;
        const float reciprocal=.5f/s;
        q[j]=(m[4*i+j]+m[4*j+i])*reciprocal;
        q[k]=(m[4*i+k]+m[4*k+i])*reciprocal;
        q[3]=(m[4*j+k]-m[4*k+j])*reciprocal;
    }
    return q;
}
Vec3 TransformPoint(const Vec3& v, const Matrix& m) {
    Vec3 out; cpu_deform::TransformPosition(out.data(),v.data(),m.data()); return out;
}
Vec3 TransformDirection(const Vec3& v, const Matrix& m) {
    Vec3 out; cpu_deform::TransformNormal(out.data(),v.data(),m.data()); return out;
}
Matrix BoneLocal(const Vec3& rest, const Vec3& offset, const Quaternion& q) {
    return Multiply(Multiply(Multiply(Translation({-rest[0],-rest[1],-rest[2]}),
                                      RotationQuaternion(q)), Translation(offset)), Translation(rest));
}
}
