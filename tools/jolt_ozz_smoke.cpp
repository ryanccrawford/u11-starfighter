// Minimal link+run smoke test for Jolt Physics and ozz-animation.
// Not a game feature — proves both libraries build, link, and execute on PC.

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <ozz/animation/offline/raw_skeleton.h>
#include <ozz/animation/offline/skeleton_builder.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/base/maths/soa_transform.h>
#include <ozz/base/memory/unique_ptr.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <thread>

JPH_SUPPRESS_WARNINGS

using namespace JPH;
using namespace JPH::literals;

namespace Layers {
constexpr ObjectLayer NON_MOVING = 0;
constexpr ObjectLayer MOVING = 1;
constexpr ObjectLayer NUM_LAYERS = 2;
}

namespace BroadPhaseLayers {
constexpr BroadPhaseLayer NON_MOVING(0);
constexpr BroadPhaseLayer MOVING(1);
constexpr uint NUM_LAYERS(2);
}

class ObjectLayerPairFilterImpl final : public ObjectLayerPairFilter {
public:
    bool ShouldCollide(ObjectLayer a, ObjectLayer b) const override {
        switch (a) {
        case Layers::NON_MOVING: return b == Layers::MOVING;
        case Layers::MOVING: return true;
        default: return false;
        }
    }
};

class BPLayerInterfaceImpl final : public BroadPhaseLayerInterface {
public:
    BPLayerInterfaceImpl() {
        mMap[Layers::NON_MOVING] = BroadPhaseLayers::NON_MOVING;
        mMap[Layers::MOVING] = BroadPhaseLayers::MOVING;
    }
    uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::NUM_LAYERS; }
    BroadPhaseLayer GetBroadPhaseLayer(ObjectLayer layer) const override {
        return mMap[layer];
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(BroadPhaseLayer layer) const override {
        switch ((BroadPhaseLayer::Type)layer) {
        case (BroadPhaseLayer::Type)BroadPhaseLayers::NON_MOVING: return "NON_MOVING";
        case (BroadPhaseLayer::Type)BroadPhaseLayers::MOVING: return "MOVING";
        default: return "INVALID";
        }
    }
#endif
private:
    BroadPhaseLayer mMap[Layers::NUM_LAYERS];
};

class ObjectVsBroadPhaseLayerFilterImpl final : public ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(ObjectLayer obj, BroadPhaseLayer bp) const override {
        switch (obj) {
        case Layers::NON_MOVING: return bp == BroadPhaseLayers::MOVING;
        case Layers::MOVING: return true;
        default: return false;
        }
    }
};

static void TraceImpl(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    char buf[1024];
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    std::fputs(buf, stderr);
    std::fputc('\n', stderr);
}

static int SmokeJolt() {
    RegisterDefaultAllocator();
    Trace = TraceImpl;
    Factory::sInstance = new Factory();
    RegisterTypes();

    TempAllocatorImpl temp(1 * 1024 * 1024);
    JobSystemThreadPool jobs(cMaxPhysicsJobs, cMaxPhysicsBarriers,
                             (int)std::thread::hardware_concurrency() - 1);

    BPLayerInterfaceImpl broadphase;
    ObjectVsBroadPhaseLayerFilterImpl objVsBp;
    ObjectLayerPairFilterImpl objVsObj;

    PhysicsSystem physics;
    physics.Init(256, 0, 256, 256, broadphase, objVsBp, objVsObj);
    BodyInterface& bodies = physics.GetBodyInterface();

    BoxShapeSettings floorShape({50.f, 1.f, 50.f});
    floorShape.SetEmbedded();
    BodyCreationSettings floorSettings(floorShape.Create().Get(), RVec3(0.0_r, -1.0_r, 0.0_r),
                                       Quat::sIdentity(), EMotionType::Static, Layers::NON_MOVING);
    Body* floor = bodies.CreateBody(floorSettings);
    if (!floor) {
        std::fputs("jolt_ozz_smoke: failed to create floor body\n", stderr);
        return 1;
    }
    bodies.AddBody(floor->GetID(), EActivation::DontActivate);

    BodyCreationSettings ballSettings(new SphereShape(0.5f), RVec3(0.0_r, 4.0_r, 0.0_r),
                                      Quat::sIdentity(), EMotionType::Dynamic, Layers::MOVING);
    const BodyID ballId = bodies.CreateAndAddBody(ballSettings, EActivation::Activate);
    bodies.SetLinearVelocity(ballId, Vec3(0.f, -2.f, 0.f));
    physics.OptimizeBroadPhase();

    const float dt = 1.f / 60.f;
    float yStart = (float)bodies.GetCenterOfMassPosition(ballId).GetY();
    for (int i = 0; i < 90; ++i)
        physics.Update(dt, 1, &temp, &jobs);
    float yEnd = (float)bodies.GetCenterOfMassPosition(ballId).GetY();

    bodies.RemoveBody(ballId);
    bodies.DestroyBody(ballId);
    bodies.RemoveBody(floor->GetID());
    bodies.DestroyBody(floor->GetID());
    UnregisterTypes();
    delete Factory::sInstance;
    Factory::sInstance = nullptr;

    if (!(yEnd < yStart - 0.5f)) {
        std::fprintf(stderr, "jolt_ozz_smoke: Jolt sphere did not fall (y %.3f -> %.3f)\n", yStart, yEnd);
        return 2;
    }
    std::printf("jolt_ozz_smoke: Jolt OK (sphere y %.3f -> %.3f)\n", yStart, yEnd);
    return 0;
}

static int SmokeOzz() {
    ozz::animation::offline::RawSkeleton raw;
    raw.roots.resize(1);
    raw.roots[0].name = "root";
    raw.roots[0].transform = ozz::math::Transform::identity();
    raw.roots[0].children.resize(1);
    raw.roots[0].children[0].name = "hip";
    raw.roots[0].children[0].transform = ozz::math::Transform::identity();
    raw.roots[0].children[0].transform.translation = ozz::math::Float3(0.f, 1.f, 0.f);

    if (!raw.Validate()) {
        std::fputs("jolt_ozz_smoke: RawSkeleton Validate failed\n", stderr);
        return 3;
    }

    ozz::animation::offline::SkeletonBuilder builder;
    ozz::unique_ptr<ozz::animation::Skeleton> skeleton(builder(raw));
    if (!skeleton || skeleton->num_joints() != 2) {
        std::fprintf(stderr, "jolt_ozz_smoke: expected 2 joints, got %d\n",
                     skeleton ? skeleton->num_joints() : -1);
        return 4;
    }

    // Touch runtime math so ozz_animation symbols are required at link time.
    ozz::math::SoaTransform bind = ozz::math::SoaTransform::identity();
    (void)bind;

    std::printf("jolt_ozz_smoke: ozz OK (joints=%d)\n", skeleton->num_joints());
    return 0;
}

int main() {
    if (const int jc = SmokeJolt()) return jc;
    if (const int oc = SmokeOzz()) return oc;
    std::puts("jolt_ozz_smoke: PASS");
    return 0;
}
