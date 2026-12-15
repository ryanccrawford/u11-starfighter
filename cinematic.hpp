#pragma once
#include "audio.hpp"
#include "bay_door.hpp"
#include "raylib.h"
#include "talking_character.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Real-time opening cinematic (builder prompt). Master clock = music playback position.
// Stacy on-screen uses TalkingCharacter + strand hair (STHS), never hair cards.
// Heavy GLBs (hull / hangar / Stacy) stream in on a worker + main-thread upload so the
// void/credits can start while files copy off the share onto local disk.

struct IntroHandoff {
    Vector3 stacyPos{0, 0, 0};
    float stacyYaw = 0;
    Vector3 cameraPos{0, 0, 0};
    Vector3 cameraTarget{0, 0, 0};
    float cameraVfov = 40.f;
    bool lampOn = true;
    float doorClosedFraction = 0.2f;
    float secondsSincePowerOff = 0.f;
};

class CinematicPlayer {
public:
    CinematicPlayer() = default;
    CinematicPlayer(const CinematicPlayer&) = delete;
    CinematicPlayer& operator=(const CinematicPlayer&) = delete;
    ~CinematicPlayer();

    // timelineRel e.g. "cutscenes/intro_cinematic.json" under assets/
    bool load(const std::string& timelineRel);
    void update(float dt, Audio& audio);
    void draw(float W, float H) const;
    bool done() const { return done_; }
    IntroHandoff handoff() const { return handoff_; }
    float musicTime() const { return t_; }

private:
    struct Credit {
        float t0 = 0, t1 = 0;
        std::string line1, line2;
    };
    struct Shot {
        std::string id;
        float t0 = 0, t1 = 0;
        float vfov = 45.f;
        Vector3 fromPos{}, fromTarget{}, toPos{}, toTarget{};
        std::string move;  // "cut","lerp","locked",…
    };

    // Background: copy src → local cache path. Main thread: LoadModel(local) when ready.
    struct StreamSlot {
        std::string tag;
        std::string srcRel;       // assets-relative
        std::string localPath;    // absolute cache file when ready
        std::atomic<int> state{0};  // 0=idle 1=copying 2=ready 3=failed 4=uploaded
        std::thread worker;
    };

    bool parseTimeline(const std::string& path);
    float sampleMusicClock(Audio& audio, float dt);
    Camera3D cameraAt(float t) const;
    void drawCredits(float W, float H, float t) const;
    void drawLetterbox(float W, float H) const;
    void drawPerfHud(float W, float H) const;
    void applyCineMaterials(Model& model);
    void bindCineLights(const Camera3D& cam) const;
    Matrix stacyWorldXf(float t) const;
    int hullTris_ = 0;
    mutable int lastHullDraws_ = 0;
    mutable int lastHangarDraws_ = 0;
    Shader cineSh_{};
    bool cineShOk_ = false;
    int locAmb_ = -1, locEye_ = -1, locL0_ = -1, locL1_ = -1, locL2_ = -1, locLC_ = -1;

    void kickStream(StreamSlot& slot, const char* tag, const char* relPreferred, const char* relFallback);
    void pumpStreams();  // main thread: upload any ready slots
    static std::string cachePathFor(const std::string& rel);

    std::string musicPath_;
    float totalS_ = 179.f;
    float t_ = 0, lastMusicT_ = 0, lastWall_ = 0;
    bool loaded_ = false, done_ = true, musicStarted_ = false, powerOff_ = false;
    bool bayLightsOn_ = true;
    IntroHandoff handoff_{};
    std::vector<Credit> credits_;
    std::vector<Shot> shots_;
    Font font_{};
    bool fontOk_ = false;

    Model hull_{}, hangar_{}, ship_{};
    bool hullOk_ = false, hangarOk_ = false, shipOk_ = false;
    BoundingBox hullBounds_{};  // world AABB after upload — used to keep camera outside plating
    bool hullBoundsOk_ = false;
    BoundingBox hangarBounds_{};
    bool hangarBoundsOk_ = false;
    StreamSlot hullStream_{}, hangarStream_{}, shipStream_{}, stacyStream_{};
    bool stacyKickTried_ = false;
    static Vector3 pushOutsideHull(Vector3 p, const BoundingBox& b, float clearance);
    std::unique_ptr<BayDoor> door_;
    std::unique_ptr<TalkingCharacter> stacy_;  // strand hair required
    float stacyScale_ = 0.9167f;              // 1.75 / 1.9091
    float shipScale_ = 1.5f;
    float doorClosed_ = 0.f;
    float powerOffAt_ = 173.5f;
#if defined(_WIN32)
    int savedAa_ = -1;
#endif
};
