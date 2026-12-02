#include "mikudancestudio/cpu_math.hpp"
#include "mikudancestudio/cpu_deform.hpp"
#include "mikudancestudio/vmd_bone_interpolation.hpp"
#include <cmath>
#include <cstdio>
#include <limits>
using namespace mikudancestudio;
using namespace cpu_math;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); return 1; } } while (0)
bool Near(float a,float b) { return std::abs(a-b)<=3e-6f; }
int main() {
    CHECK(sizeof(Matrix)==64 && sizeof(Vec3)==12 && sizeof(Quaternion)==16);
    const auto identity=Identity(), translation=Translation({3,-2,4});
    // D3DX9 x64 reference for MMD's perspective camera at 320x240.
    Matrix projection{
        0x1.cf876ap+0f,  0, 0, 0, 0, 0x1.3504f2p+1f, 0, 0, 0, 0, 0x1.0000a8p+0f, 1, 0, 0,
        -0x1.0000a8p+0f, 0};
    const Matrix expectedProjection{
        0x1.1ac514p-1f, 0, 0, 0, 0, 0x1.a8279ep-2f, 0, 0, 0, 0, 0, -0x1.fffeb4p-1f, 0, 0, 1,
        0x1.000002p+0f};
    CHECK(Fx9Inverse(projection, projection) && projection == expectedProjection);
    // Rotated editor camera. A general double inverse leaves a nonzero
    // off-diagonal term and shifts the Ray shadow filter's rotation seed.
    Matrix orbit{
        0x1.b47e16p-1f, 0x1.7f4a0cp-4f, -0x1.074accp-1f, 0,
        0, 0x1.f7ba5ap-1f, 0x1.6ea710p-3f, 0,
        0x1.0b9da8p-1f, -0x1.38948ep-3f, 0x1.ad70c0p-1f, 0,
        0, -0x1.3ad478p+3f, 0x1.1cd6bcp+6f, 1};
    const Matrix expectedOrbit{
        0x1.b47e1ap-1f, 0, 0x1.0b9dacp-1f, 0,
        0x1.7f4a10p-4f, 0x1.f7ba60p-1f, -0x1.389492p-3f, 0,
        -0x1.074acep-1f, 0x1.6ea712p-3f, 0x1.ad70c4p-1f, 0,
        0x1.2c5152p+5f, -0x1.88da38p+1f, -0x1.e9d4a0p+5f, 1};
    // Independent D3DX results for the same orbit at distances 141 and 352.
    // Moving the camera changes the inverse translation, not its basis.
    constexpr float dollies[][4] = {
        {0x1.166b5ep+7f, 0x1.220866p+6f, -0x1.e7c810p+3f, -0x1.d90e36p+6f},
        {0x1.5e35b0p+8f, 0x1.6a06dcp+7f, -0x1.a825b8p+5f, -0x1.273d88p+8f}};
    for (const auto& dolly : dollies) {
        auto view = orbit, expected = expectedOrbit;
        view[14] = dolly[0];
        for (int i = 0; i < 3; ++i)
            expected[12 + i] = dolly[1 + i];
        CHECK(Fx9Inverse(view, view) && view == expected);
    }
    CHECK(Fx9Inverse(orbit, orbit) && orbit == expectedOrbit);
    Matrix inverseWorld;
    CHECK(Fx9Inverse(identity, inverseWorld));
    auto direction = TransformDirection({-.5f, -1, .5f}, inverseWorld);
    Fx9NormalizeDirection(direction);
    CHECK((direction == Vec3{-0x1.a20bd4p-2f, -0x1.a20bd4p-1f, 0x1.a20bd4p-2f}));
    direction = {0x1p-24f, 0, 0};
    Fx9NormalizeDirection(direction);
    CHECK(direction == Vec3{});
    CHECK(!Fx9Inverse(Matrix{}, projection) && projection == expectedProjection);
    CHECK((TransformPoint({1,2,3},translation)==Vec3{4,0,7}));
    CHECK((TransformDirection({1,2,3},translation)==Vec3{1,2,3}));
    CHECK(Multiply(identity,translation)==translation && Transpose(Transpose(translation))==translation);
    const Quaternion q{0,0,std::sqrt(.5f),std::sqrt(.5f)};
    const auto rotation=RotationQuaternion(q);
    const auto point=TransformPoint({1,0,0},Multiply(rotation,translation));
    CHECK(Near(point[0],3) && Near(point[1],-1) && Near(point[2],4));
    const auto other=TransformPoint({1,0,0},Multiply(translation,rotation));
    CHECK(!Near(other[0],point[0])); // order cannot commute
    const auto local=BoneLocal({2,0,0},{0,3,0},q);
    const auto pivot=TransformPoint({2,0,0},local);
    CHECK(Near(pivot[0],2) && Near(pivot[1],3));
    Matrix inverse=Multiply(rotation,translation);
    CHECK(Inverse(inverse,inverse)); // alias-safe output
    const auto roundtrip=Multiply(Multiply(rotation,translation),inverse);
    for (unsigned n=0;n<16;++n) CHECK(Near(roundtrip[n],identity[n]));
    auto retained=translation;
    CHECK(!Inverse(Matrix{},retained) && retained==translation);
    // The third row is exactly the sum of the first two. Elimination with
    // double arithmetic used to accept a tiny nonzero residual as a pivot.
    const Matrix dependent{-6,2,9,0, -8,7,-3,0, -14,9,6,0, 0,0,0,1};
    for (float factor : {1.f,1e-20f,1e20f}) {
        auto singular=dependent;
        for (auto& value:singular) value*=factor;
        CHECK(!Inverse(singular,retained) && retained==translation);
        const auto before=singular;
        CHECK(!Inverse(singular,singular) && singular==before);
    }
    // Large differences in scale are not by themselves singularity. A global
    // absolute epsilon or condition-number cutoff would reject these inputs.
    for (const auto& diagonal : {Vec3{1e-20f,1e-20f,1e-20f},
                                Vec3{1e20f,1e20f,1e20f},Vec3{1e-20f,1,1e20f}}) {
        auto scaled=identity;
        for (int n=0;n<3;++n) scaled[5*n]=diagonal[n];
        Matrix checked;
        CHECK(Inverse(scaled,checked));
        for (unsigned n=0;n<16;++n) CHECK(Near(Multiply(scaled,checked)[n],identity[n]));
    }
    const float adjacent=std::nextafter(1.f,2.f);
    auto close=identity;
    close[0]=close[1]=close[4]=1;close[5]=adjacent;
    Matrix checked;
    CHECK(Inverse(close,checked)); // near singular but float inverse is exact
    const Matrix unreliable{1,1,1,0, 1,adjacent,1,0, 1,1,adjacent,0, 0,0,0,1};
    CHECK(!Inverse(unreliable,retained) && retained==translation);
    auto farUnreliable = unreliable;
    farUnreliable[14] = 352;
    CHECK(!Fx9Inverse(farUnreliable, retained) && retained == translation);
    auto overflowing=identity;overflowing[0]=std::numeric_limits<float>::denorm_min();
    CHECK(!Inverse(overflowing,retained) && retained==translation);
    auto invalid=identity; invalid[0]=std::numeric_limits<float>::infinity();
    CHECK(!Inverse(invalid,retained) && retained==translation);
    Vec3 normalized{3,0,4}; CHECK(Normalize(normalized,normalized));
    CHECK(Near(normalized[0],.6f) && Near(normalized[2],.8f));
    const auto saved=normalized;
    CHECK(!Normalize(Vec3{},normalized) && normalized==saved);
    Quaternion unit; CHECK(Normalize(Quaternion{0,0,0,2},unit));
    CHECK((unit==Quaternion{0,0,0,1}));
    const auto a=HamiltonProduct({1,0,0,0},{0,1,0,0});
    const auto b=HamiltonProduct({0,1,0,0},{1,0,0,0});
    CHECK((a==Quaternion{0,0,1,0} && b==Quaternion{0,0,-1,0}));
    const float v[3]{1,2,3};
    CHECK(cpu_deform::BlendTransformComponent(v,identity.data(),translation.data(),0,.25f,true)==3.25f);
    CHECK(cpu_deform::BlendTransformComponent(v,identity.data(),translation.data(),1,.25f,false)==2);
    Matrix m[4]{identity,identity,identity,identity};
    m[0][12]=-1e20f; m[1][12]=1e20f; m[2][12]=3; m[3][12]=4;
    const float* matrices[]{m[0].data(),m[1].data(),m[2].data(),m[3].data()};
    const float weights[]{.25f,.25f,.25f,.25f}, zero[3]{};
    float p[3],n[3]; cpu_deform::Bdef4(p,n,zero,v,matrices,weights);
    CHECK(p[0]==1.75f && n[0]==1 && n[1]==2 && n[2]==3);
    float morphed[3]{1,2,3}; const float offset[3]{2,-4,8};
    cpu_deform::AccumulateVertexMorph(morphed,offset,.5f,.25f);
    CHECK(morphed[0]==1.25f && morphed[1]==1.5f && morphed[2]==4);
    std::array<std::uint8_t,64> bytes{};
    for (unsigned i=0;i<64;++i) bytes[i]=static_cast<std::uint8_t>(i);
    const auto curve=format::DecodeVmdBoneInterpolation(bytes);
    CHECK(curve[0]==0 && curve[1]==16 && curve[4]==4 && curve[15]==60);
    std::puts("CPU math conventions, checked inverse/normalize, deform order and VMD layout passed");
    return 0;
}
