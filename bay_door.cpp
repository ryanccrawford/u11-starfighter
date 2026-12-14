#include "bay_door.hpp"
#include <cstdio>

namespace {
// Hangar mouth: two leaves just inside Bay_Frame_InnerLip (z≈112). See builder prompt §4.1.
constexpr float kZ = 112.f;
constexpr float kHalfW = 123.5f;
constexpr float kH = 128.f;
constexpr float kThick = 6.f;
constexpr float kCenterX = -130.f;  // pad / mouth centre-ish
constexpr float kOpenGap = 235.f;   // fully open clearance (parked in walls)

class PlaceholderBayDoor final : public BayDoor {
public:
    bool load(const std::string& /*path*/) override {
        closed_ = 0.f;
        fprintf(stderr, "BAYDOOR placeholder (TODO: real GLB)\n");
        return true;
    }
    void setClosedFraction(float f) override { closed_ = f < 0.f ? 0.f : (f > 1.f ? 1.f : f); }
    float closedFraction() const override { return closed_; }
    bool isPlaceholder() const override { return true; }
    BoundingBox bounds() const override {
        return {{-247.f, -73.f, kZ - kThick}, {-7.f, 55.f, kZ + kThick}};
    }
    void draw(const Camera3D& /*cam*/) const override {
        // Each leaf slides toward centre. closed_=0 → fully open (off to sides).
        const float travel = (kOpenGap * 0.5f) * closed_;
        const Vector3 size = {kHalfW, kH, kThick};
        const Color hull = {28, 30, 34, 255};
        const Color hazard = {200, 160, 20, 255};
        // Left leaf (more -X)
        Vector3 left = {kCenterX - kHalfW * 0.5f - (kOpenGap * 0.5f - travel), -69.75f + kH * 0.5f, kZ};
        DrawCubeV(left, size, hull);
        DrawCubeV({left.x + kHalfW * 0.5f - 0.4f, left.y, left.z}, {0.8f, kH, kThick + 0.05f}, hazard);
        // Right leaf
        Vector3 right = {kCenterX + kHalfW * 0.5f + (kOpenGap * 0.5f - travel), left.y, kZ};
        DrawCubeV(right, size, hull);
        DrawCubeV({right.x - kHalfW * 0.5f + 0.4f, right.y, right.z}, {0.8f, kH, kThick + 0.05f}, hazard);
    }

private:
    float closed_ = 0.f;
};
}  // namespace

std::unique_ptr<BayDoor> makeBayDoor(const std::string& glbPath) {
    // Real GlbBayDoor later when asset exists.
    (void)glbPath;
    auto d = std::make_unique<PlaceholderBayDoor>();
    d->load("");
    return d;
}
