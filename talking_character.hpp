#pragma once
#include "raylib.h"
#include "hair_strands.hpp"
#include <string>
#include <vector>

// t400: real-time talking close-up for cutscenes. A skinned character GLB (MPFB rig) plays its "Idle"
// action, lip-syncs a voice line from a baked mouth track (tools/bake_visemes.py: Rhubarb cues mapped
// onto the 15 MPFB/Meta viseme shape keys), keeps its eyes on the camera, and is lit by a 3-point studio
// light (key / fill / rim) that lives only in this character's shader, so space scenes keep the sun as
// their only light. raylib 5.5 skips glTF morph targets, so the viseme deltas are read from the GLB here
// and blended on the CPU into the rest positions of just the vertices they move, before CPU skinning.
class TalkingCharacter {
public:
    static constexpr int kVisemes = 15;
    TalkingCharacter() = default;
    TalkingCharacter(const TalkingCharacter&) = delete;
    TalkingCharacter& operator=(const TalkingCharacter&) = delete;
    ~TalkingCharacter();

    // glb / visemes / voice are full paths; the voice streams only when an audio device is open
    bool load(const std::string& glb, const std::string& visemes, const std::string& voice);
    void unload();
    bool loaded() const { return loaded_; }
    void start(float idleLead);   // reset: idle for idleLead seconds, then speak the line
    void update(float dt);
    void draw() const;   // 3D close-up over whatever 2D is already on screen
    // Cinematic / world: same mesh + strand hair, caller owns BeginMode3D / camera / transform.
    void drawWorld(const Camera3D& cam, const Matrix& modelXf) const;
    bool hasStrands() const { return strands_.loaded(); }
    void stop();                         // skip: silence the line
    bool finished() const;               // idle lead + line + a short settle are over
    bool speaking() const;
    float voiceTime() const { return voiceClock_; }   // seconds into the line (< 0 during the idle lead)

private:
    struct Key { float t = 0; float w[kVisemes] = {}; };
    struct BoneRot { int bone = -1; std::vector<int> moved; };   // a bone and every bone below it
    struct Target { int viseme = -1; std::vector<int> local; std::vector<Vector3> delta; };
    struct MorphMesh { int mesh = -1; std::vector<int> verts; std::vector<float> base; std::vector<Target> targets; };
    enum Kind { Skin = 0, Eye = 1, Card = 2, Cloth = 3, Mouth = 4, Cornea = 5, Teeth = 6, HairCard = 7 };

    bool loadMorphs(const std::string& glb);
    bool loadTrack(const std::string& path);
    void sampleWeights(float t, float* w) const;
    float sampleEnv(float t) const;
    void animateFace(float dt, float t);   // mouth weights, jaw, blinks, brows, head nods for this frame
    void rotateAbout(const BoneRot& b, const Quaternion& q);
    BoneRot boneRot(const char* name, bool withChildren) const;
    void applyMorphs(const float* w);
    void poseIdle();
    void aimEyes();
    void skin();
    Camera3D camera() const;
    int findBone(const char* name) const;

    Model model_{};
    HairStrands strands_;
    int headBone_ = -1;
    ModelAnimation* anims_ = nullptr;
    int animCount_ = 0, idle_ = -1;
    std::vector<Transform> pose_;
    Transform* posePtr_ = nullptr;
    ModelAnimation scratch_{};
    int eyeL_ = -1, eyeR_ = -1;
    std::vector<MorphMesh> morphs_;
    std::vector<int> kind_;      // per raylib mesh
    std::vector<float> occl_;    // per mesh: mouth interior darkening
    std::vector<char> visible_;  // per mesh: skinned + drawn in the close-up
    float applied_[kVisemes] = {};
    float smooth_[kVisemes] = {};     // attack / release filtered viseme weights
    std::vector<float> env_;          // loudness envelope 0..1 (baked), envRate_ samples per second
    float envRate_ = 100.f;
    float jaw_ = 0, nod_ = 0, brow_ = 0, envFast_ = 0, envSlow_ = 0, blinkT_ = -1, nextBlink_ = 2.2f;
    unsigned rng_ = 0x5EED1234u;
    BoneRot jawB_, headB_, lipUp_, lipLo_, lipLev_[2], lidUp_[2], lidLo_[2], brows_[4];
    std::vector<Key> keys_;
    float blend_ = 0.06f, trackLen_ = 0;
    Shader shader_{};
    int locView_ = -1, locKind_ = -1, locCut_ = -1, locOccl_ = -1;
    Music voice_{};
    bool voiceLoaded_ = false, voicePlaying_ = false;
    float idleLead_ = 3.f, clock_ = 0, idleT_ = 0, voiceClock_ = -3.f, lineLen_ = 0;
    bool loaded_ = false, stopped_ = false;
};
