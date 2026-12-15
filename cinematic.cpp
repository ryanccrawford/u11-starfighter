#include "cinematic.hpp"
#include "pc_display.hpp"
#include "ui_theme.hpp"
#include "rlgl.h"
#include "external/glad.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

#ifndef GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX
#define GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX 0x9047
#define GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX 0x9048
#define GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX 0x9049
#endif
#ifndef GL_TEXTURE_FREE_MEMORY_ATI
#define GL_TEXTURE_FREE_MEMORY_ATI 0x87FC
#define GL_VBO_FREE_MEMORY_ATI 0x87FB
#endif

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {
// Dark-space hull: almost no fill — only a few dim emergency point lights + emissive.
const char* CINE_VS = R"(#version 330
in vec3 vertexPosition; in vec2 vertexTexCoord; in vec3 vertexNormal;
uniform mat4 mvp; uniform mat4 matModel; uniform mat4 matNormal;
out vec2 uv; out vec3 nrm; out vec3 worldPos;
void main(){
  uv = vertexTexCoord;
  worldPos = (matModel * vec4(vertexPosition, 1.0)).xyz;
  nrm = normalize((matNormal * vec4(vertexNormal, 0.0)).xyz);
  gl_Position = mvp * vec4(vertexPosition, 1.0);
})";
const char* CINE_FS = R"(#version 330
in vec2 uv; in vec3 nrm; in vec3 worldPos;
uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform float amb;
uniform vec3 light0, light1, light2;
uniform vec3 lightCol;
out vec4 o;
float pointLit(vec3 lp, vec3 n) {
  vec3 L = lp - worldPos;
  float dist = length(L);
  L /= max(dist, 1e-3);
  float ndl = max(dot(n, L), 0.0);
  float atten = 1.0 / (1.0 + 0.0015 * dist + 0.000015 * dist * dist);
  return ndl * atten;
}
void main(){
  vec4 texel = texture(texture0, uv) * colDiffuse;
  vec3 albedo = texel.rgb;
  vec3 n = normalize(nrm);
  // Void: almost no fill — silhouette only. Ship emergency points do the rest.
  vec3 col = albedo * amb;
  float w = pointLit(light0, n) + pointLit(light1, n) + pointLit(light2, n);
  col += albedo * lightCol * w;
  o = vec4(col, texel.a);
})";

float easeInOutCubic(float u) {
    u = u < 0.f ? 0.f : (u > 1.f ? 1.f : u);
    return u < 0.5f ? 4.f * u * u * u : 1.f - std::pow(-2.f * u + 2.f, 3.f) / 2.f;
}
Vector3 v3(const json& a, Vector3 fb = {}) {
    // Timeline uses both [x,y,z] arrays and glTF-style "x y z" strings.
    if (a.is_string()) {
        float x = 0, y = 0, z = 0;
        if (std::sscanf(a.get_ref<const std::string&>().c_str(), "%f %f %f", &x, &y, &z) == 3)
            return {x, y, z};
        return fb;
    }
    if (a.is_array() && a.size() >= 3) {
        auto num = [](const json& v, float d) -> float {
            if (v.is_number()) return (float)v.get<double>();
            if (v.is_string()) {
                try { return std::stof(v.get<std::string>()); } catch (...) { return d; }
            }
            return d;
        };
        return {num(a[0], fb.x), num(a[1], fb.y), num(a[2], fb.z)};
    }
    return fb;
}
std::string assetsPath(const std::string& rel) {
    if (rel.empty()) return {};
    if (rel[0] == '/' || (rel.size() > 1 && rel[1] == ':')) return rel;
    return "assets/" + rel;
}
bool copyFileReplace(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    return !ec && fs::exists(to);
}
}  // namespace

CinematicPlayer::~CinematicPlayer() {
    for (StreamSlot* s : {&hullStream_, &hangarStream_, &shipStream_, &stacyStream_}) {
        if (s->worker.joinable()) s->worker.join();
    }
    if (hullOk_) UnloadModel(hull_);
    if (hangarOk_) UnloadModel(hangar_);
    if (shipOk_) UnloadModel(ship_);
    if (fontOk_) UnloadFont(font_);
    if (stacy_) stacy_->unload();
    if (cineShOk_) UnloadShader(cineSh_);
#if defined(_WIN32)
    if (savedAa_ >= 0) {
        pcDisplaySetAA(savedAa_);
        savedAa_ = -1;
    }
#endif
}

std::string CinematicPlayer::cachePathFor(const std::string& rel) {
    // Local SSD cache — avoids stalling on \\Home-server SMB while the intro runs.
    const char* base = getenv("LOCALAPPDATA");
    fs::path root = base ? fs::path(base) / "U11" / "cinematic-cache" : fs::temp_directory_path() / "u11-cinematic-cache";
    return (root / rel).string();
}

void CinematicPlayer::kickStream(StreamSlot& slot, const char* tag, const char* relPreferred, const char* relFallback) {
    if (slot.state.load() != 0) return;
    std::string rel = relPreferred ? relPreferred : "";
    if (rel.empty() || !FileExists(assetsPath(rel).c_str())) {
        if (relFallback && FileExists(assetsPath(relFallback).c_str())) rel = relFallback;
        else {
            fprintf(stderr, "CINEMATIC stream miss %s (%s)\n", tag, relPreferred ? relPreferred : "?");
            slot.state = 3;
            return;
        }
    }
    slot.tag = tag;
    slot.srcRel = rel;
    slot.state = 1;
    slot.worker = std::thread([this, &slot]() {
        const std::string src = assetsPath(slot.srcRel);
        const std::string dst = cachePathFor(slot.srcRel);
        const auto t0 = std::chrono::steady_clock::now();
        // Already local & same size → reuse
        bool ok = false;
        try {
            fs::path sp(src), dp(dst);
            if (fs::exists(dp) && fs::exists(sp) && fs::file_size(dp) == fs::file_size(sp)) {
                ok = true;
            } else {
                ok = copyFileReplace(sp, dp);
            }
            // Stacy needs the strand bin beside the GLB in the cache folder.
            if (ok && slot.tag == "stacy") {
                fs::path strandSrc = sp.parent_path() / "stacy_hair_strands.bin";
                fs::path strandDst = dp.parent_path() / "stacy_hair_strands.bin";
                if (fs::exists(strandSrc)) copyFileReplace(strandSrc, strandDst);
            }
        } catch (...) {
            ok = false;
        }
        const double sec =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (ok) {
            slot.localPath = dst;
            slot.state = 2;
            fprintf(stderr, "CINEMATIC stream ready %s (%.2fs) %s\n", slot.tag.c_str(), sec, dst.c_str());
        } else {
            slot.state = 3;
            fprintf(stderr, "CINEMATIC stream FAIL %s from %s\n", slot.tag.c_str(), src.c_str());
        }
    });
}

Vector3 CinematicPlayer::pushOutsideHull(Vector3 p, const BoundingBox& b, float clearance) {
    const Vector3 mn = {b.min.x - clearance, b.min.y - clearance, b.min.z - clearance};
    const Vector3 mx = {b.max.x + clearance, b.max.y + clearance, b.max.z + clearance};
    const bool inside = p.x > mn.x && p.x < mx.x && p.y > mn.y && p.y < mx.y && p.z > mn.z && p.z < mx.z;
    if (!inside) return p;
    // Push to nearest face of the expanded box (keeps skim framing, exits the plating).
    const float dxL = p.x - mn.x, dxR = mx.x - p.x;
    const float dyL = p.y - mn.y, dyR = mx.y - p.y;
    const float dzL = p.z - mn.z, dzR = mx.z - p.z;
    float best = dxL; int axis = 0; float sign = -1.f;
    auto consider = [&](float d, int a, float s) {
        if (d < best) { best = d; axis = a; sign = s; }
    };
    consider(dxR, 0, +1.f); consider(dyL, 1, -1.f); consider(dyR, 1, +1.f);
    consider(dzL, 2, -1.f); consider(dzR, 2, +1.f);
    if (axis == 0) p.x = (sign < 0) ? mn.x : mx.x;
    else if (axis == 1) p.y = (sign < 0) ? mn.y : mx.y;
    else p.z = (sign < 0) ? mn.z : mx.z;
    return p;
}

// Outward unit normal of the AABB face we pushed onto (0 if already outside).
static Vector3 hullPushNormal(Vector3 p, const BoundingBox& b, float clearance) {
    const Vector3 mn = {b.min.x - clearance, b.min.y - clearance, b.min.z - clearance};
    const Vector3 mx = {b.max.x + clearance, b.max.y + clearance, b.max.z + clearance};
    const float eps = 0.5f;
    if (std::fabs(p.x - mn.x) < eps) return {-1, 0, 0};
    if (std::fabs(p.x - mx.x) < eps) return {1, 0, 0};
    if (std::fabs(p.y - mn.y) < eps) return {0, -1, 0};
    if (std::fabs(p.y - mx.y) < eps) return {0, 1, 0};
    if (std::fabs(p.z - mn.z) < eps) return {0, 0, -1};
    if (std::fabs(p.z - mx.z) < eps) return {0, 0, 1};
    return {0, 0, 0};
}

void CinematicPlayer::pumpStreams() {
    auto upload = [&](StreamSlot& slot, Model& model, bool& okFlag) {
        if (slot.state.load() != 2) return;
        if (slot.worker.joinable()) slot.worker.join();
        model = LoadModel(slot.localPath.c_str());
        okFlag = model.meshCount > 0;
        // raylib Mesh.indices are unsigned short. glTF u32→u16 cast sprays any piece with
        // vertexCount > 65535. Split export should keep pieces ≤60k; still audit after load.
        int skipped = 0, badIdx = 0, collapsed = 0;
        for (int i = 0; i < model.meshCount; i++) {
            Mesh& mesh = model.meshes[i];
            if (mesh.vertexCount > 65535) {
                fprintf(stderr,
                        "CINEMATIC SKIP %s mesh[%d] verts=%d tris=%d (raylib u16 index overflow)\n",
                        slot.tag.c_str(), i, mesh.vertexCount, mesh.triangleCount);
                mesh.triangleCount = 0;
                skipped++;
                continue;
            }
            // Post-load: indices must reference verts in this mesh (catches bad remap / loader bugs).
            if (mesh.indices && mesh.triangleCount > 0) {
                const int nIdx = mesh.triangleCount * 3;
                unsigned short hi = 0;
                for (int k = 0; k < nIdx; k++)
                    if (mesh.indices[k] > hi) hi = mesh.indices[k];
                if ((int)hi >= mesh.vertexCount) {
                    fprintf(stderr,
                            "CINEMATIC BADIDX %s mesh[%d] verts=%d maxIdx=%u tris=%d (skipping)\n",
                            slot.tag.c_str(), i, mesh.vertexCount, (unsigned)hi, mesh.triangleCount);
                    mesh.triangleCount = 0;
                    badIdx++;
                    skipped++;
                    continue;
                }
            }
            if (mesh.vertexCount >= 3) {
                BoundingBox bb = GetMeshBoundingBox(mesh);
                const float sx = bb.max.x - bb.min.x, sy = bb.max.y - bb.min.y, sz = bb.max.z - bb.min.z;
                const float extent = sx > sy ? (sx > sz ? sx : sz) : (sy > sz ? sy : sz);
                if (extent < 1e-3f && mesh.vertexCount > 64) {
                    fprintf(stderr, "CINEMATIC COLLAPSED %s mesh[%d] verts=%d extent=%.6f\n",
                            slot.tag.c_str(), i, mesh.vertexCount, extent);
                    collapsed++;
                }
            }
        }
        if (badIdx || collapsed)
            fprintf(stderr, "CINEMATIC %s audit badIdx=%d collapsed=%d\n", slot.tag.c_str(), badIdx, collapsed);
        if (okFlag && (slot.tag == "hull" || slot.tag == "hangar" || slot.tag == "ship"))
            applyCineMaterials(model);
        slot.state = okFlag ? 4 : 3;
        long long bytes = 0;
        try { bytes = (long long)fs::file_size(slot.localPath); } catch (...) {}
        fprintf(stderr, "CINEMATIC uploaded %s meshes=%d ok=%d skipped_u16=%d bytes=%lld path=%s\n",
                slot.tag.c_str(), model.meshCount, okFlag ? 1 : 0, skipped, bytes, slot.localPath.c_str());
        if (okFlag && slot.tag == "hull") {
            hullBounds_ = GetModelBoundingBox(model);
            hullBoundsOk_ = true;
            hullTris_ = 0;
            for (int i = 0; i < model.meshCount; i++) hullTris_ += model.meshes[i].triangleCount;
            fprintf(stderr, "CINEMATIC hull AABB (%.0f,%.0f,%.0f)-(%.0f,%.0f,%.0f) tris=%d meshes=%d\n",
                    hullBounds_.min.x, hullBounds_.min.y, hullBounds_.min.z,
                    hullBounds_.max.x, hullBounds_.max.y, hullBounds_.max.z,
                    hullTris_, model.meshCount);
        }
        if (okFlag && slot.tag == "hangar") {
            hangarBounds_ = GetModelBoundingBox(model);
            hangarBoundsOk_ = true;
            fprintf(stderr, "CINEMATIC hangar AABB (%.0f,%.0f,%.0f)-(%.0f,%.0f,%.0f) meshes=%d\n",
                    hangarBounds_.min.x, hangarBounds_.min.y, hangarBounds_.min.z,
                    hangarBounds_.max.x, hangarBounds_.max.y, hangarBounds_.max.z, model.meshCount);
        }
    };
    upload(hullStream_, hull_, hullOk_);
    upload(hangarStream_, hangar_, hangarOk_);
    upload(shipStream_, ship_, shipOk_);
    if (stacyStream_.state.load() == 2) {
        if (stacyStream_.worker.joinable()) stacyStream_.worker.join();
        stacy_ = std::make_unique<TalkingCharacter>();
        const std::string glb = stacyStream_.localPath;
        const std::string vis = assetsPath("voice/stacy_intro.visemes.json");
        if (!stacy_->load(glb, FileExists(vis.c_str()) ? vis : std::string(), std::string())) {
            fprintf(stderr, "CINEMATIC Stacy upload failed\n");
            stacy_.reset();
            stacyStream_.state = 3;
        } else {
            if (!stacy_->hasStrands())
                fprintf(stderr, "CINEMATIC WARN: Stacy cache missing strands\n");
            else
                fprintf(stderr, "CINEMATIC Stacy strand hair OK (streamed)\n");
            stacy_->start(9999.f);
            stacyScale_ = 0.9167f;
            stacyStream_.state = 4;
        }
    }
}

bool CinematicPlayer::load(const std::string& timelineRel) {
    done_ = true;
    loaded_ = false;
    const std::string path = assetsPath(timelineRel);
    if (!parseTimeline(path)) {
        fprintf(stderr, "CINEMATIC DATA bad %s\n", path.c_str());
        return false;
    }

    // Match ui_theme: variable Oxanium needs an explicit ASCII codepoint set or the atlas is empty
    // (LoadFontEx(..., nullptr, 0) → invisible credits).
    const std::string fontPath = assetsPath("fonts/Oxanium-variable.ttf");
    if (FileExists(fontPath.c_str())) {
        int cps[95];
        for (int i = 0; i < 95; i++) cps[i] = 32 + i;
        font_ = LoadFontEx(fontPath.c_str(), 96, cps, 95);
        fontOk_ = font_.texture.id != 0 && font_.glyphCount > 0;
        if (fontOk_) {
            GenTextureMipmaps(&font_.texture);
            SetTextureFilter(font_.texture, TEXTURE_FILTER_TRILINEAR);
        }
    }
    if (!fontOk_) fprintf(stderr, "ASSET missing/bad: %s (credits use default font)\n", fontPath.c_str());
    else fprintf(stderr, "CINEMATIC credits font OK glyphs=%d\n", font_.glyphCount);

    door_ = makeBayDoor("");
    door_->setClosedFraction(0.f);

    // Stream heavy assets: void/credits start immediately; worker copies off share → local cache,
    // main thread uploads when ready (OpenGL must stay on this thread).
    // LOD1 only — never fall back to full LVL_OUTER_HULL.glb (~9.5M tris / 327MB).
    kickStream(hullStream_, "hull", "star_cruiser/game_export/LVL_OUTER_HULL_LOD1.glb", nullptr);
    kickStream(shipStream_, "ship", "models/player_starfighter.glb", nullptr);
    // Hangar + Stacy kicked later by clock (see update).

    t_ = 0;
    lastMusicT_ = 0;
    lastWall_ = (float)GetTime();
    musicStarted_ = false;
    powerOff_ = false;
    bayLightsOn_ = true;
    doorClosed_ = 0.f;
    stacyKickTried_ = false;
    done_ = false;
    loaded_ = true;
#if defined(_WIN32)
    // Ultrawide 16x MSAA + 1.5M-tri LOD1 = ~7 FPS. Drop AA for the intro only.
    savedAa_ = pcDisplayRequestedAA();
    pcDisplaySetAA(2);
    fprintf(stderr, "CINEMATIC display AA %d -> 2 (restore on exit)\n", savedAa_);
#endif
    fprintf(stderr, "CINEMATIC ready (streaming) total=%.1fs shots=%zu credits=%zu music=%s\n", totalS_,
            shots_.size(), credits_.size(), musicPath_.c_str());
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
            if (shots_.size() <= 4) {
                fprintf(stderr, "CINEMATIC shot %s t=%.1f-%.1f pos=(%.1f,%.1f,%.1f) look=(%.1f,%.1f,%.1f) fov=%.1f\n",
                        sh.id.c_str(), sh.t0, sh.t1,
                        sh.fromPos.x, sh.fromPos.y, sh.fromPos.z,
                        sh.fromTarget.x, sh.fromTarget.y, sh.fromTarget.z, sh.vfov);
            }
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
        audio.music("");  // kill title/menu loop so it can't fight the intro stream
        audio.cinematicMusicStart(musicPath_);
        musicStarted_ = true;
        lastMusicT_ = 0;
        lastWall_ = wall;
        return 0.f;
    }
    // Prefer the real stream clock; only predict briefly if the callback stalled.
    float predicted = tMusic;
    if (tMusic <= 0.f && lastMusicT_ > 0.f)
        predicted = lastMusicT_ + std::max(0.f, wall - lastWall_);
    else if (std::fabs((lastMusicT_ + (wall - lastWall_)) - tMusic) < 0.080f)
        predicted = lastMusicT_ + (wall - lastWall_);  // smooth sub-buffer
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
    // Guard: zero poses → hangar default.
    if (Vector3LengthSqr(c.position) < 1e-6f && Vector3LengthSqr(c.target) < 1e-6f) {
        c.position = {-130.f, -68.5f, 80.f};
        c.target = {-130.f, -69.f, 18.f};
    }
    // Keep authored flybys. Only nudge if the lens is clearly buried in the hull AABB
    // (skim poses graze plating — soft push, don't replace with a sphere orbit).
    if (hullBoundsOk_ && t >= 17.f && t < 132.f) {
        const Vector3& bmin = hullBounds_.min;
        const Vector3& bmax = hullBounds_.max;
        const bool buried =
            c.position.x > bmin.x + 25.f && c.position.x < bmax.x - 25.f &&
            c.position.y > bmin.y + 25.f && c.position.y < bmax.y - 25.f &&
            c.position.z > bmin.z + 25.f && c.position.z < bmax.z - 25.f;
        if (buried)
            c.position = pushOutsideHull(c.position, hullBounds_, 12.f);
    }
    // Hangar approach (S13): keep lens outside the hangar AABB before the pad lockoff.
    if (hangarBoundsOk_ && t >= 132.f && t < 137.86f) {
        const float standoff = 120.f;
        const Vector3& bmin = hangarBounds_.min;
        const Vector3& bmax = hangarBounds_.max;
        const bool inside =
            c.position.x > bmin.x && c.position.x < bmax.x &&
            c.position.y > bmin.y && c.position.y < bmax.y &&
            c.position.z > bmin.z && c.position.z < bmax.z;
        if (inside) {
            const float x = std::clamp(c.position.x, bmin.x + 10.f, bmax.x - 10.f);
            const float y = std::clamp(c.position.y, bmin.y + 10.f, bmax.y - 10.f);
            // Hangar mouth faces +Z in the timeline (look toward z=110 from z=420).
            c.position = {x, y, bmax.z + standoff};
            c.target = {-130.f, 0.f, bmax.z};
        }
    }
    // Pad / warp cams are inside the bay — keep a clearance bubble from hangar walls/floor
    // so "HANGAR BAY" decals don't near-plane stretch.
    if (hangarBoundsOk_ && t >= 137.86f && t < 164.f) {
        const float clear = 35.f;
        const Vector3& bmin = hangarBounds_.min;
        const Vector3& bmax = hangarBounds_.max;
        if (c.position.x < bmin.x + clear) c.position.x = bmin.x + clear;
        if (c.position.x > bmax.x - clear) c.position.x = bmax.x - clear;
        if (c.position.y < bmin.y + clear) c.position.y = bmin.y + clear;
        if (c.position.y > bmax.y - clear) c.position.y = bmax.y - clear;
        if (c.position.z < bmin.z + clear) c.position.z = bmin.z + clear;
        if (c.position.z > bmax.z - clear) c.position.z = bmax.z - clear;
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

    // Warm streams ahead of first use (hull ~18 s, ship ~144 s, hangar ~132 s, Stacy ~164 s).
    if (t_ >= 100.f && hangarStream_.state.load() == 0)
        kickStream(hangarStream_, "hangar", "star_cruiser/game_export/LVL_HANGAR_LOD1.glb", nullptr);
    if (t_ >= 150.f && !stacyKickTried_) {
        stacyKickTried_ = true;
        kickStream(stacyStream_, "stacy", "characters/stacy/stacy_mixamo.glb", nullptr);
    }
    pumpStreams();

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

void CinematicPlayer::applyCineMaterials(Model& model) {
    if (!cineShOk_) {
        cineSh_ = LoadShaderFromMemory(CINE_VS, CINE_FS);
        cineShOk_ = cineSh_.id > 0;
        if (cineShOk_) {
            cineSh_.locs[SHADER_LOC_VERTEX_POSITION] = GetShaderLocationAttrib(cineSh_, "vertexPosition");
            cineSh_.locs[SHADER_LOC_VERTEX_TEXCOORD01] = GetShaderLocationAttrib(cineSh_, "vertexTexCoord");
            cineSh_.locs[SHADER_LOC_VERTEX_NORMAL] = GetShaderLocationAttrib(cineSh_, "vertexNormal");
            cineSh_.locs[SHADER_LOC_MATRIX_MVP] = GetShaderLocation(cineSh_, "mvp");
            cineSh_.locs[SHADER_LOC_MATRIX_MODEL] = GetShaderLocation(cineSh_, "matModel");
            cineSh_.locs[SHADER_LOC_MATRIX_NORMAL] = GetShaderLocation(cineSh_, "matNormal");
            cineSh_.locs[SHADER_LOC_COLOR_DIFFUSE] = GetShaderLocation(cineSh_, "colDiffuse");
            cineSh_.locs[SHADER_LOC_MAP_DIFFUSE] = GetShaderLocation(cineSh_, "texture0");
            locAmb_ = GetShaderLocation(cineSh_, "amb");
            locL0_ = GetShaderLocation(cineSh_, "light0");
            locL1_ = GetShaderLocation(cineSh_, "light1");
            locL2_ = GetShaderLocation(cineSh_, "light2");
            locLC_ = GetShaderLocation(cineSh_, "lightCol");
            fprintf(stderr, "CINEMATIC dark-space shader ok\n");
        } else {
            fprintf(stderr, "CINEMATIC dark-space shader FAILED\n");
        }
    }
    if (!cineShOk_) return;
    for (int i = 0; i < model.materialCount; i++) {
        model.materials[i].shader = cineSh_;
        // Pull flat untextured plates down so they don't read as studio-lit plastic.
        Color& c = model.materials[i].maps[MATERIAL_MAP_DIFFUSE].color;
        c.r = (unsigned char)std::min(255, (int)c.r * 2 / 3);
        c.g = (unsigned char)std::min(255, (int)c.g * 2 / 3);
        c.b = (unsigned char)std::min(255, (int)c.b * 2 / 3);
    }
}

void CinematicPlayer::bindCineLights(const Camera3D& cam) const {
    if (!cineShOk_) return;
    // Tiny void fill + three amber emergency points along the cruiser (timeline cues).
    const float amb = 0.035f;
    const Vector3 l0 = {-900.f, 40.f, 180.f};
    const Vector3 l1 = {-400.f, 80.f, -160.f};
    const Vector3 l2 = {200.f, 30.f, 140.f};
    const Vector3 lcol = {1.15f, 0.55f, 0.22f};  // amber emergency
    SetShaderValue(cineSh_, locAmb_, &amb, SHADER_UNIFORM_FLOAT);
    SetShaderValue(cineSh_, locL0_, &l0, SHADER_UNIFORM_VEC3);
    SetShaderValue(cineSh_, locL1_, &l1, SHADER_UNIFORM_VEC3);
    SetShaderValue(cineSh_, locL2_, &l2, SHADER_UNIFORM_VEC3);
    SetShaderValue(cineSh_, locLC_, &lcol, SHADER_UNIFORM_VEC3);
    (void)cam;
}

void CinematicPlayer::drawCredits(float W, float H, float t) const {
    // Ultrawide: W/2.39 can exceed H → clamp picH so credits stay on-screen.
    const float letter = 2.39f;
    const float picH = std::min(H, W / letter);
    const float bar = std::max(0.f, (H - picH) * 0.5f);
    const float safeX = W * 0.05f;
    // Lower third of the picture (not under letterbox bars).
    const float safeY = bar + picH * 0.72f;
    const float s = H / 1080.f;
    for (const auto& c : credits_) {
        if (t < c.t0 || t > c.t1) continue;
        float a = 1.f;
        const float fi = 0.8f, fo = 0.8f;
        if (t < c.t0 + fi) a = (t - c.t0) / fi;
        if (t > c.t1 - fo) a = (c.t1 - t) / fo;
        a = a < 0.f ? 0.f : (a > 1.f ? 1.f : a);
        if (a < 0.02f) continue;
        const bool title = (c.line1 == "U11 STARFIGHTER");
        const float sz = (title ? 42.f : 28.f) * s;
        // Soft scrim so hull plating can't wash the type out.
        DrawRectangle((int)(safeX - 12.f * s), (int)(safeY - 10.f * s),
                      (int)(W * 0.55f), (int)(sz * (c.line2.empty() ? 1.6f : 2.9f) + 20.f * s),
                      Fade(BLACK, 0.55f * a));
        // ui::captionL = same Oxanium path as menus/SKIP (proven after 3D).
        ui::captionL(c.line1.c_str(), safeX, safeY, sz, s, RAYWHITE, 0.95f * a);
        if (!c.line2.empty())
            ui::captionL(c.line2.c_str(), safeX, safeY + sz * 1.35f, sz * 0.85f, s, RAYWHITE, 0.95f * a);
    }
}

void CinematicPlayer::drawLetterbox(float W, float H) const {
    const float letter = 2.39f;
    const float picH = std::min(H, W / letter);
    const float bar = std::max(0.f, (H - picH) * 0.5f);
    if (bar < 1.f) return;
    DrawRectangle(0, 0, (int)W, (int)bar, BLACK);
    DrawRectangle(0, (int)(H - bar), (int)W, (int)bar + 2, BLACK);
}

void CinematicPlayer::drawPerfHud(float W, float H) const {
    (void)W;
    (void)H;
    const int fps = GetFPS();
    int vramTotalMiB = -1, vramAvailMiB = -1, vramUsedMiB = -1;
    // NVIDIA: dedicated + current available (KB). Used ≈ total - available.
    {
        GLint ded = 0, avail = 0;
        glGetIntegerv(GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX, &ded);
        glGetIntegerv(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX, &avail);
        GLenum err = glGetError();
        if (err == GL_NO_ERROR && ded > 0) {
            vramTotalMiB = ded / 1024;
            vramAvailMiB = avail / 1024;
            vramUsedMiB = (ded - avail) / 1024;
        }
    }
    if (vramTotalMiB < 0) {
        // AMD ATI_meminfo: Texture free memory [0]=total free, KB
        GLint texFree[4] = {};
        glGetIntegerv(GL_TEXTURE_FREE_MEMORY_ATI, texFree);
        if (glGetError() == GL_NO_ERROR && texFree[0] > 0) {
            vramAvailMiB = texFree[0] / 1024;
        }
    }

    const Camera3D cam = cameraAt(t_);
    char line1[160];
    if (vramUsedMiB >= 0)
        std::snprintf(line1, sizeof(line1), "FPS %d  VRAM %d/%d MiB", fps, vramUsedMiB, vramTotalMiB);
    else if (vramAvailMiB >= 0)
        std::snprintf(line1, sizeof(line1), "FPS %d  VRAM free %d MiB", fps, vramAvailMiB);
    else
        std::snprintf(line1, sizeof(line1), "FPS %d  VRAM n/a", fps);

    const char* line2 = TextFormat("t=%.1f  hull=%d hangar=%d  cam=(%.0f,%.0f,%.0f)",
                                   t_, lastHullDraws_, lastHangarDraws_,
                                   cam.position.x, cam.position.y, cam.position.z);
    // Top-left, always on (ultrawide has no letterbox bars).
    const int hx = 16, hy = 16;
    DrawRectangle(hx - 8, hy - 8, 520, 56, Fade(BLACK, 0.75f));
    DrawText(line1, hx, hy, 24, fps < 30 ? ORANGE : LIME);
    DrawText(line2, hx, hy + 28, 18, RAYWHITE);
}

void CinematicPlayer::draw(float W, float H) const {
    if (!loaded_) return;
    const float t = t_;
    const Camera3D cam = cameraAt(t);

    ClearBackground({1, 1, 3, 255});
    // Screen-space starfield (DrawPoint3D / 1px dots died on MSAA ultrawide — use fat 2D rects).
    {
        const int n = 900;
        for (int i = 0; i < n; i++) {
            const unsigned h = (unsigned)(i * 2654435761u + 0x9e3779b9u);
            const float x = ((h & 0xffff) / 65535.f) * W;
            const float y = (((h >> 16) & 0xffff) / 65535.f) * H;
            const int bri = 120 + (int)(h % 135);
            const int sz = ((h & 15) == 0) ? 3 : (((h & 3) == 0) ? 2 : 1);
            DrawRectangle((int)x, (int)y, sz, sz,
                          {(unsigned char)bri, (unsigned char)bri, (unsigned char)std::min(255, bri + 35), 255});
        }
        rlDrawRenderBatchActive();  // flush stars before 3D so they stay as the backdrop
    }
    // Flybys need a sane near plane, not a 20 m wall.
    const double nearClip = (t >= 132.f) ? 8.0 : 5.0;
    rlSetClipPlanes(nearClip, 25000.0);
    BeginMode3D(cam);
    bindCineLights(cam);
    // Full DrawModel. Cut outer hull when hangar starts — pad cams live inside the bay.
    if (t >= 17.9f && hullOk_ && hullBoundsOk_ && t < 132.f) {
        DrawModel(hull_, {0, 0, 0}, 1.f, WHITE);
        lastHullDraws_ = hull_.meshCount;
    } else {
        lastHullDraws_ = 0;
    }
    if (t >= 132.f && hangarOk_) {
        Color tint = bayLightsOn_ ? WHITE : Color{20, 20, 24, 255};
        DrawModel(hangar_, {0, 0, 0}, 1.f, tint);
        lastHangarDraws_ = hangar_.meshCount;
    } else {
        lastHangarDraws_ = 0;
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
    rlSetClipPlanes(RL_CULL_DISTANCE_NEAR, RL_CULL_DISTANCE_FAR);
    // Cine mesh shader must not leak into 2D type.
    EndShaderMode();
    rlDrawRenderBatchActive();

    drawLetterbox(W, H);
    // Credits after letterbox so type sits in the picture safe area, not under bars.
    drawCredits(W, H, t);
    ui::captionL("SKIP >>", W - 140.f, 20.f, 24.f, H / 1080.f, RAYWHITE, 0.7f);

    if (getenv("INTRO_DEBUG_HANDOFF") && done_) {
        DrawText("GAMEPLAY STARTS HERE", 40, (int)H / 2, 28, RAYWHITE);
    }
    // Always show FPS/VRAM during the intro (play pack sets INTRO_SHOW_CLOCK; keep HUD either way).
    drawPerfHud(W, H);
}
