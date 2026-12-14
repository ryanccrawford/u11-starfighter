#pragma once
#include "raylib.h"
#include "raymath.h"
#include <memory>
#include <string>

// TODO(bay-door): replace placeholder with the real door GLB when Ryan provides it.
// Timeline / cinematic depends ONLY on this interface.
struct BayDoor {
    virtual ~BayDoor() = default;
    virtual bool load(const std::string& assetPathOrEmpty) = 0;  // "" => placeholder
    virtual void setClosedFraction(float f) = 0;                 // 0 open .. 1 shut
    virtual float closedFraction() const = 0;
    virtual void draw(const Camera3D& cam) const = 0;
    virtual BoundingBox bounds() const = 0;
    virtual bool isPlaceholder() const = 0;
};

std::unique_ptr<BayDoor> makeBayDoor(const std::string& glbPath);
