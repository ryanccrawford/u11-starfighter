#include "cinematic.hpp"
#include "rlgl.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace {
float easeInOutCubic(float u) {
    u = u < 0.f ? 0.f : (u > 1.f ? 1.f : u);
    return u < 0.5f ? 4.f * u * u * u : 1.f - std::pow(-2.f * u + 2.f, 3.f) / 2.f;
}
Vector3 v3(const json& a, Vector3 fb = {}) {
    if (!a.is_array() || a.size() < 3) return fb;
    return {(float)a[0], (float)a[1], (float)a[2]};
}
std::string assetsPath(const std::string& rel) {
    if (rel.empty()) return {};
    if (rel[0] == '/' || (rel.size() > 1 && rel[1] == ':')) return rel;
    return "assets/" + rel;
}
}  // namespace

CinematicPlayer::~CinematicPlayer() {
    if (hullOk_) UnloadModel(hull_);
    if (hangarOk_) UnloadModel(hangar_);
    if (shipOk_) UnloadModel(ship_);
    if (fontOk_) UnloadFont(font_);
    if (stacy_) stacy_->unload();
}

bool CinematicPlayer::load(const std::string& timelineRel) {
    done_ = true;
    loaded_ = false;
    const std::string path = assetsPath(timelineRel);
    if (!parseTimeline(path)) {
        fprintf(stderr, "CINEMATIC DATA bad %s\n", path.c_str());
        return false;
    }

    const std::string fontPath = assetsPath("fonts/Oxanium-variable.ttf");
    if (FileExists(fontPath.c_str())) {
        font_ = LoadFontEx(fontPath.c_str(), 64, nullptr, 0);
        fontOk_ = font_.texture.id != 0;
    }
    if (!fontOk_) fprintf(stderr, "ASSET missing: %s (credits use default font)\n", fontPath.c_str());

    auto tryModel = [](const char* rel, Model& out, bool& ok, const char* tag) {
        const std::string p = assetsPath(rel);
        if (!FileExists(p.c_str())) {
            fprintf(stderr, "ASSET missing: %s (%s)\n", p.c_str(), tag);
            ok = false;
            return;
        }
        out = LoadModel(p.c_str());
        ok = out.meshCount > 0;
        if (!ok) fprintf(stderr, "ASSET bad model %s\n", p.c_str());
        else fprintf(stderr, "CINEMATIC loaded %s meshes=%d\n", tag, out.meshCount);
    };
    tryModel("star_cruiser/game_export/LVL_OUTER_HULL.glb", hull_, hullOk_, "hull");
    tryModel("star_cruiser/game_export/LVL_HANGAR.glb", hangar_, hangarOk_, "hangar");
    tryModel("models/player_starfighter.glb", ship_, shipOk_, "ship");

    door_ = makeBayDoor("");
    door_->setClosedFraction(0.f);

    // Stacy with strand hair (v4 baseline) — required for intro.
    stacy_ = std::make_unique<TalkingCharacter>();
    const std::string glb = assetsPath("characters/stacy/stacy_mixamo.glb");
    const std::string vis = assetsPath("voice/stacy_intro.visemes.json");
    const std::string voice = assetsPath("voice/stacy_intro.ogg");
    if (!stacy_->load(glb, FileExists(vis.c_str()) ? vis : std::string(),
                      FileExists(voice.c_str()) ? voice : std::string())) {
        fprintf(stderr, "ASSET missing: Stacy mixamo (+ strands) — cinematic continues without her mesh\n");
        stacy_.reset();
    } else {
        if (!stacy_->hasStrands())
            fprintf(stderr, "CINEMATIC WARN: Stacy loaded but stacy_hair_strands.bin missing beside GLB\n");
        else
            fprintf(stderr, "CINEMATIC Stacy strand hair OK\n");
        stacy_->start(9999.f);  // hold idle; no voice line during flyby
        // Measure scale to 1.75 m (prompt §4.2).
        stacyScale_ = 0.9167f;
    }

    t_ = 0;
    lastMusicT_ = 0;
    lastWall_ = (float)GetTime();
    musicStarted_ = false;
    powerOff_ = false;
    bayLightsOn_ = true;
    doorClosed_ = 0.f;
    done_ = false;
    loaded_ = true;
    fprintf(stderr, "CINEMATIC ready total=%.1fs shots=%zu credits=%zu music=%s\n", totalS_, shots_.size(),
            credits_.size(), musicPath_.c_str());
    return true;
}

bool CinematicPlayer::parseTimeline(const std::string& path) {
    std::ifstream in(path);
    if (!in) return false;
    json j;
    try {
        in >> j;
    } catch (...) {
        return false;
    }
    totalS_ = j.value("total_s", 179.f);
    if (j.contains("music")) {
        const auto& m = j["music"];
        musicPath_ = m.value("repo_rel", m.value("path", "audio/intro/Titan_s_Unspoken_Grave.ogg"));
    }
    credits_.clear();
    json cards = json::array();
    if (j.contains("credits")) {
        if (j["credits"].is_array()) cards = j["credits"];
        else if (j["credits"].is_object() && j["credits"].contains("cards")) cards = j["credits"]["cards"];
    }
    for (const auto& c : cards) {
        Credit card;
        card.t0 = c.value("t_in", c.value("t0", 0.f));
        card.t1 = c.value("t_out_end", c.value("t1", card.t0 + 5.6f));
        if (c.contains("lines") && c["lines"].is_array()) {
            if (!c["lines"].empty()) card.line1 = c["lines"][0].get<std::string>();
            if (c["lines"].size() > 1) card.line2 = c["lines"][1].get<std::string>();
        } else {
            card.line1 = c.value("line1", c.value("text", ""));
            card.line2 = c.value("line2", "");
        }
        credits_.push_back(std::move(card));
    }
    shots_.clear();
    if (j.contains("shots") && j["shots"].is_array()) {
        for (const auto& s : j["shots"]) {
            Shot sh;
            sh.id = s.value("id", "");
            sh.t0 = s.value("t0", 0.f);
            sh.t1 = s.value("t1", sh.t0 + 1.f);
            sh.vfov = s.value("vfov_deg", s.value("vfov", 45.f));
            sh.move = s.value("move", "lerp");
            if (s.contains("camera")) {
                const auto& cam = s["camera"];
                if (cam.contains("from") && cam["from"].is_object()) {
                    const auto& f = cam["from"];
                    sh.fromPos = v3(f.value("pos", f.value("position", json::array())));
                    sh.fromTarget = v3(f.value("look", f.value("look_at", f.value("target", json::array()))), sh.fromPos);
                }
                if (cam.contains("to") && cam["to"].is_object()) {
                    const auto& to = cam["to"];
                    sh.toPos = v3(to.value("pos", to.value("position", json::array())), sh.fromPos);
                    sh.toTarget = v3(to.value("look", to.value("look_at", to.value("target", json::array()))), sh.fromTarget);
                }
                // Alternate schema: camera.from / camera.to as [pos]/ or nested position/target arrays
                if (cam.contains("from_pos")) sh.fromPos = v3(cam["from_pos"]);
                if (cam.contains("from_target")) sh.fromTarget = v3(cam["from_target"]);
                if (cam.contains("to_pos")) sh.toPos = v3(cam["to_pos"]);
                if (cam.contains("to_target")) sh.toTarget = v3(cam["to_target"]);
            }
            // camera_presets style: single pose
            if (sh.fromPos.x == 0 && sh.fromPos.y == 0 && sh.fromPos.z == 0 && s.contains("pos")) {
                sh.fromPos = sh.toPos = v3(s["pos"]);
                sh.fromTarget = sh.toTarget = v3(s.value("target", json::array({0, 0, 0})));
            }
            shots_.push_back(std::move(sh));
        }
    }
    // If draft JSON uses camera_presets_gltf only, synthesize a few shots so we still move.
    if (shots_.empty() && j.contains("camera_presets_gltf") && j["camera_presets_gltf"].is_object()) {
        float t = 0.f;
        for (auto it = j["camera_presets_gltf"].begin(); it != j["camera_presets_gltf"].end(); ++it) {
            Shot sh;
            sh.id = it.key();
            sh.t0 = t;
            sh.t1 = t + 6.f;
            t = sh.t1;
            sh.vfov = it.value().value("vfov_deg", 45.f);
            sh.fromPos = sh.toPos = v3(it.value().value("position", it.value().value("pos", json::array())));
            sh.fromTarget = sh.toTarget = v3(it.value().value("target", it.value().value("look_at", json::array({0, 0, 0}))));
            shots_.push_back(std::move(sh));
            if (shots_.size() >= 26) break;
        }
    }
    return !musicPath_.empty();
}

float CinematicPlayer::sampleMusicClock(Audio& audio, float dt) {
    const float wall = (float)GetTime();
    float tMusic = audio.cinematicMusicTime();
    if (!musicStarted_) {
        audio.cinematicMusicStart(musicPath_);
        musicStarted_ = true;
        lastMusicT_ = 0;
        lastWall_ = wall;
        return 0.f;
    }
    // Predict between buffer updates; re-anchor if drift > 40 ms.
    float predicted = lastMusicT_ + (wall - lastWall_);
    if (std::fabs(predicted - tMusic) > 0.040f) predicted = tMusic;
    if (predicted < lastMusicT_) predicted = lastMusicT_;  // never go backwards
    lastMusicT_ = predicted;
    lastWall_ = wall;
    (void)dt;
    return predicted;
}

Camera3D CinematicPlayer::cameraAt(float t) const {
    Camera3D c{};
    c.up = {0, 1, 0};
    c.projection = CAMERA_PERSPECTIVE;
    c.fovy = 45.f;
    // Default: hangar pad low angle
    c.position = {-130.f, -68.5f, 80.f};
    c.target = {-130.f, -69.f, 18.f};
    if (shots_.empty()) return c;
    const Shot* sh = &shots_.back();
    for (const auto& s : shots_) {
        if (t >= s.t0 && t <= s.t1 + 1e-3f) {
            sh = &s;
            break;
        }
        if (t < s.t0) {
            sh = &s;
            break;
        }
    }
    float u = 0.f;
    if (sh->t1 > sh->t0) u = easeInOutCubic((t - sh->t0) / (sh->t1 - sh->t0));
    c.position = Vector3Lerp(sh->fromPos, sh->toPos, u);
    c.target = Vector3Lerp(sh->fromTarget, sh->toTarget, u);
    c.fovy = sh->vfov > 1.f ? sh->vfov : 45.f;
    // Guard: zero poses → keep hangar default
    if (Vector3LengthSqr(c.position) < 1e-6f && Vector3LengthSqr(c.target) < 1e-6f) {
        c.position = {-130.f, -68.5f, 80.f};
        c.target = {-130.f, -69.f, 18.f};
    }
    return c;
}

Matrix CinematicPlayer::stacyWorldXf(float t) const {
    // Pad centre; standing on deck after exit (~172 s). Ship scale ×1.5 while near ship.
    const float padY = -69.75f;
    const float s = stacyScale_ * ((t < 172.f) ? shipScale_ : 1.f);
    Vector3 pos = {-130.f, padY, 18.f};
    if (t < 167.5f) {
        // Still in cockpit (approx): raised above pad on ship
        pos = {-130.f, padY + 2.2f * shipScale_, 22.f};
    } else if (t < 172.6f) {
        // Climb-out blend toward pad
        const float u = easeInOutCubic((t - 167.5f) / 5.1f);
        pos = Vector3Lerp({-130.f, padY + 2.2f * shipScale_, 22.f}, {-130.f, padY, 18.f}, u);
    }
    return MatrixMultiply(MatrixScale(s, s, s), MatrixTranslate(pos.x, pos.y, pos.z));
}

void CinematicPlayer::update(float dt, Audio& audio) {
    if (!loaded_ || done_) return;
    t_ = sampleMusicClock(audio, dt);

    // Seek debug
    if (const char* seek = getenv("INTRO_T")) {
        const float want = (float)atof(seek);
        if (want >= 0.f) {
            audio.cinematicMusicSeek(want);
            t_ = want;
            lastMusicT_ = want;
        }
    }

    if (stacy_) stacy_->update(dt);

    // Power off / door (prompt §6.4)
    if (t_ >= 173.0f && t_ < 173.5f) {
        const float phase = t_ - 173.0f;
        bayLightsOn_ = !(phase < 0.05f || (phase > 0.15f && phase < 0.20f) || (phase > 0.30f && phase < 0.35f));
    }
    if (t_ >= 173.5f) {
        bayLightsOn_ = false;
        powerOff_ = true;
    }
    if (t_ >= 173.8f) {
        // Ease-in then creep: ~20% closed by 179 s
        const float u = std::min(1.f, (t_ - 173.8f) / 25.f);
        doorClosed_ = easeInOutCubic(u) * 0.22f;
        if (door_) door_->setClosedFraction(doorClosed_);
    }

    if (t_ >= totalS_ || (musicStarted_ && audio.cinematicMusicFinished() && t_ >= 175.6f)) {
        // Handoff
        const Camera3D cam = cameraAt(std::min(t_, totalS_));
        handoff_.cameraPos = cam.position;
        handoff_.cameraTarget = cam.target;
        handoff_.cameraVfov = cam.fovy;
        handoff_.doorClosedFraction = doorClosed_;
        handoff_.lampOn = powerOff_;
        handoff_.secondsSincePowerOff = powerOff_ ? std::max(0.f, t_ - powerOffAt_) : 0.f;
        handoff_.stacyPos = {-130.f, -69.75f, 18.f};
        handoff_.stacyYaw = 0.f;
        audio.cinematicMusicStop(0.4f);
        done_ = true;
        fprintf(stderr, "CINEMATIC handoff t=%.2f door=%.2f\n", t_, doorClosed_);
    }
}

void CinematicPlayer::drawStars(const Camera3D& cam) const {
    // Sparse dark starfield (avg luminance kept low). Deterministic.
    BeginMode3D(cam);
    ClearBackground({2, 2, 4, 255});
    rlDisableDepthTest();
    for (int i = 0; i < 600; i++) {
        // Hash → direction
        const unsigned h = (unsigned)(i * 2654435761u);
        const float u = ((h & 0xffff) / 65535.f) * 6.28318f;
        const float v = (((h >> 16) & 0xffff) / 65535.f) * 3.14159f;
        const float r = 800.f;
        Vector3 p = {r * sinf(v) * cosf(u), r * cosf(v), r * sinf(v) * sinf(u)};
        p = Vector3Add(cam.position, p);
        const unsigned bri = 40 + (h % 80);
        DrawSphereWires(p, 0.35f, 2, 2, {(unsigned char)bri, (unsigned char)bri, (unsigned char)(bri + 10), 255});
        DrawPoint3D(p, {(unsigned char)bri, (unsigned char)bri, (unsigned char)(bri + 15), 255});
    }
    rlEnableDepthTest();
    EndMode3D();
}

void CinematicPlayer::drawCredits(float W, float H, float t) const {
    const float letter = 2.39f;
    const float viewH = W / letter;
    const float bar = std::max(0.f, (H - viewH) * 0.5f);
    const float safeX = W * 0.06f;
    const float safeY = bar + viewH * 0.72f;
    for (const auto& c : credits_) {
        if (t < c.t0 || t > c.t1) continue;
        float a = 1.f;
        const float fi = 0.8f, fo = 0.8f;
        if (t < c.t0 + fi) a = (t - c.t0) / fi;
        if (t > c.t1 - fo) a = (c.t1 - t) / fo;
        a = a < 0.f ? 0.f : (a > 1.f ? 1.f : a);
        Color col = {230, 235, 240, (unsigned char)(a * 0.9f * 255)};
        const int sz = (int)(H * 0.028f);
        if (fontOk_) {
            DrawTextEx(font_, c.line1.c_str(), {safeX, safeY}, (float)sz, 1.f, col);
            if (!c.line2.empty()) DrawTextEx(font_, c.line2.c_str(), {safeX, safeY + sz * 1.25f}, (float)sz * 0.85f, 1.f, col);
        } else {
            DrawText(c.line1.c_str(), (int)safeX, (int)safeY, sz, col);
        }
    }
}

void CinematicPlayer::drawLetterbox(float W, float H) const {
    const float letter = 2.39f;
    const float viewH = W / letter;
    const float bar = std::max(0.f, (H - viewH) * 0.5f);
    DrawRectangle(0, 0, (int)W, (int)bar, BLACK);
    DrawRectangle(0, (int)(H - bar), (int)W, (int)bar + 2, BLACK);
}

void CinematicPlayer::draw(float W, float H) const {
    if (!loaded_) return;
    const float t = t_;
    const Camera3D cam = cameraAt(t);

    drawStars(cam);

    BeginMode3D(cam);
    // Local lights only — no sun. Dim emissive stand-in: unlit models as-is.
    if (t >= 8.45f && hullOk_ && t < 145.f) {
        DrawModel(hull_, {0, 0, 0}, 1.f, WHITE);
    }
    if (t >= 132.f && hangarOk_) {
        Color tint = bayLightsOn_ ? WHITE : Color{20, 20, 24, 255};
        DrawModel(hangar_, {0, 0, 0}, 1.f, tint);
    }
    // Ship on landing path (simplified): from 143.9 onward
    if (shipOk_ && t >= 143.9f) {
        const float tau = t - 145.f;  // landing τ0
        float z = 340.f;
        float y = -32.f;
        // Rough Bezier-ish approach to pad (prompt numbers, glTF)
        if (tau < 0.f) {
            // warp streak in
            z = 600.f + tau * 200.f;
            y = -40.f;
        } else if (tau < 14.33f) {
            const float u = tau / 14.33f;
            z = Lerp(340.f, 18.f, easeInOutCubic(u));
            y = Lerp(-32.f, -69.75f + 1.2f * shipScale_, easeInOutCubic(u));
        } else {
            z = 18.f;
            y = -69.75f + 1.2f * shipScale_;
        }
        const Vector3 sp = {-130.f, y, z};
        DrawModelEx(ship_, sp, {0, 1, 0}, (tau > 7.46f ? 180.f : 0.f), {shipScale_, shipScale_, shipScale_}, WHITE);
    }
    if (door_ && t >= 145.f) door_->draw(cam);

    // Stacy with strand hair — hero / exit / third-person
    if (stacy_ && t >= 164.f) {
        stacy_->drawWorld(cam, stacyWorldXf(t));
    }
    // Helmet lamp proxy after power-off
    if (powerOff_ && t >= 173.5f) {
        const Vector3 lampPos = {-130.f, -69.75f + 1.65f, 18.5f};
        DrawSphere(lampPos, 0.08f, {255, 230, 180, 255});
    }
    EndMode3D();

    drawCredits(W, H, t);
    drawLetterbox(W, H);
    DrawText("SKIP >>", (int)(W - 140), 20, 24, Fade(RAYWHITE, 0.7f));

    if (getenv("INTRO_DEBUG_HANDOFF") && done_) {
        DrawText("GAMEPLAY STARTS HERE", 40, (int)H / 2, 28, RAYWHITE);
    }
    if (getenv("INTRO_SHOW_CLOCK")) {
        DrawText(TextFormat("t=%.2f strands=%d", t, stacy_ && stacy_->hasStrands() ? 1 : 0), 16, 16, 20, GREEN);
    }
}
