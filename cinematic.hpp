#pragma once
#include "audio.hpp"
#include "bay_door.hpp"
#include "raylib.h"
#include "talking_character.hpp"
#include <memory>
#include <string>
#include <vector>

// Real-time opening cinematic (builder prompt). Master clock = music playback position.
// Stacy on-screen uses TalkingCharacter + strand hair (STHS), never hair cards.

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

    bool parseTimeline(const std::string& path);
    float sampleMusicClock(Audio& audio, float dt);
    Camera3D cameraAt(float t) const;
    void drawStars(const Camera3D& cam) const;
    void drawCredits(float W, float H, float t) const;
    void drawLetterbox(float W, float H) const;
    Matrix stacyWorldXf(float t) const;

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
    std::unique_ptr<BayDoor> door_;
    std::unique_ptr<TalkingCharacter> stacy_;  // strand hair required
    float stacyScale_ = 0.9167f;              // 1.75 / 1.9091
    float shipScale_ = 1.5f;
    float doorClosed_ = 0.f;
    float powerOffAt_ = 173.5f;
};
