#pragma once
#include "raylib.h"
#include "raymath.h"
#include <string>
#include <vector>

// GL 4.3 strand layer for TalkingCharacter (not artist hair cards).
// Data: Blender Curves → STHS .bin (export_strands_bin.py).
// Loop: simulate() in update (compute); draw() after opaque + rlDrawRenderBatchActive().
class HairStrands {
public:
    HairStrands() = default;
    HairStrands(const HairStrands&) = delete;
    HairStrands& operator=(const HairStrands&) = delete;
    ~HairStrands();

    bool load(const std::string& path);
    void unload();
    bool loaded() const { return loaded_; }

    void setHead(const Transform& bindHead, const Transform& poseHead);

    // One-shot: translate bind points so mean root lands on mean nearest skinned scalp sample.
    void alignRootsToSkinnedMesh(const Model& model);

    // Call from TalkingCharacter::update — compute sim / barriers go here (outside BeginDrawing).
    void simulate(float dt);

    // Call inside BeginMode3D after opaque meshes and rlDrawRenderBatchActive().
    void draw(const Camera3D& cam, const Vector3& keyDir, const Vector3& keyCol,
              const Vector3& fillDir, const Vector3& fillCol, const Vector3& rimDir, const Vector3& rimCol,
              const Vector3& ambient) const;

private:
    void rebuildDrawMesh(const Camera3D& cam) const;

    bool loaded_ = false;
    int strandCount_ = 0, pts_ = 0;
    float rootR_ = 0.0005f, tipR_ = 0.0002f;
    Vector3 color_{0.78f, 0.62f, 0.38f};
    std::vector<Vector3> bindPts_;
    mutable std::vector<Vector3> worldPts_;
    Matrix headDelta_{};

    // GL 4.3 SSBOs (bind points / sim state) — allocated when GRAPHICS_API_OPENGL_43
    unsigned ssboBind_ = 0;
    unsigned ssboSim_ = 0;
    unsigned computeProg_ = 0;

    mutable Mesh mesh_{};
    mutable bool meshReady_ = false;
    Shader shader_{};
    int locView_ = -1, locKeyDir_ = -1, locKeyCol_ = -1, locFillDir_ = -1, locFillCol_ = -1;
    int locRimDir_ = -1, locRimCol_ = -1, locAmbient_ = -1, locColor_ = -1;
    Material mat_{};
};
