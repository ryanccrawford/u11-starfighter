#include "talking_character.hpp"
#include "raymath.h"
#include "rlgl.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

using nlohmann::json;

namespace {
// MPFB visemes02 / Meta (Oculus) viseme shape keys, the order of every weight array here
const char* const kVisemeNames[TalkingCharacter::kVisemes] = {
    "viseme_sil", "viseme_PP", "viseme_FF", "viseme_TH", "viseme_DD", "viseme_kk", "viseme_CH",
    "viseme_SS", "viseme_nn", "viseme_RR", "viseme_aa", "viseme_E", "viseme_I", "viseme_O", "viseme_U"};
constexpr float kAnimFrame = 0.017f;   // raylib's glTF animation sampling step (GLTF_ANIMDELAY, 17 ms)
constexpr float kSettle = 0.8f;        // after the last word the shot holds this long
constexpr float kEyeMaxTurn = 35.f * DEG2RAD;
constexpr float kLowTeethDrop = 0.0045f, kLowTeethBack = 0.0015f;   // metres the lower teeth sit lower / further back (t413)
constexpr float kLowTeethSide = 0.85f;                                // extra drop per metre from the midline (side teeth)
constexpr float kUpTeethDrop = 0.0015f;                              // metres the upper teeth sit lower (t413)
constexpr float kLowTeethSideBack = 0.25f;                            // and further back
constexpr float kLowTeethIn = 0.08f;                                  // lower arch narrowed by 8% so the side teeth sit inside the corners

int visemeIndex(const std::string& n) {
    for (int i = 0; i < TalkingCharacter::kVisemes; i++) if (n == kVisemeNames[i]) return i;
    return -1;
}

// 3-point studio light for this character only (key / fill / rim). Linear-space shading, wrapped
// diffuse on skin, tight speculars on the eyes, Fresnel-weighted back light, ACES-style tone curve.
const char* TALK_VS = R"(#version 330
in vec3 vertexPosition; in vec2 vertexTexCoord; in vec3 vertexNormal;
uniform mat4 mvp; uniform mat4 matModel; uniform mat4 matNormal;
out vec3 fragPos; out vec2 fragTexCoord; out vec3 fragNormal;
void main() {
    fragPos = vec3(matModel * vec4(vertexPosition, 1.0));
    fragTexCoord = vertexTexCoord;
    fragNormal = normalize(vec3(matNormal * vec4(vertexNormal, 0.0)));
    gl_Position = mvp * vec4(vertexPosition, 1.0);
})";

const char* TALK_FS = R"(#version 330
in vec3 fragPos; in vec2 fragTexCoord; in vec3 fragNormal;
uniform sampler2D texture0; uniform vec4 colDiffuse;
uniform vec3 viewPos;
uniform vec3 keyDir; uniform vec3 keyCol;
uniform vec3 fillDir; uniform vec3 fillCol;
uniform vec3 rimDir; uniform vec3 rimCol;
uniform vec3 ambient;
uniform int kind;        // 0 skin, 1 eye, 2 hair/brow/lash card, 3 cloth, 4 mouth interior, 5 cornea (additive glint), 6 teeth
uniform float alphaCut;
uniform float occl;      // mouth interior: how much of the studio light reaches it
out vec4 finalColor;
float wrapDiff(vec3 n, vec3 l, float w) { return max((dot(n, l) + w) / (1.0 + w), 0.0); }
void main() {
    vec4 tex = texture(texture0, fragTexCoord) * colDiffuse;
    if (tex.a < alphaCut) discard;
    vec3 alb = pow(tex.rgb, vec3(2.2));
    if (kind == 1) alb *= vec3(0.86, 0.84, 0.82);   // sclera: off-white, never paper-white
    if (kind == 6) alb = mix(alb, vec3(dot(alb, vec3(0.3333))) * vec3(1.0, 0.97, 0.92), 0.4) * 1.12;   // teeth: less grey, still ivory
    int kd = kind == 6 ? 4 : kind;   // teeth shade as mouth interior
    vec3 N = normalize(fragNormal);
    vec3 V = normalize(viewPos - fragPos);
    if (kd == 5) {   // clear cornea over the iris: only the studio lights' reflections, added on top
        vec3 g = keyCol * pow(max(dot(N, normalize(keyDir + V)), 0.0), 600.0) * 1.4
               + fillCol * pow(max(dot(N, normalize(fillDir + V)), 0.0), 300.0) * 0.8
               + rimCol * pow(1.0 - max(dot(N, V), 0.0), 4.0) * 0.08;
        finalColor = vec4(g, 1.0);
        return;
    }
    if (kd >= 2 && kd <= 3 && dot(N, V) < 0.0) N = -N;   // two-sided cards / fabric
    // Skin close-up: wide wrap + fake SSS into the shadow, dual-lobe specular (soft sheen + tight oily).
    float wrap = kd == 0 ? 0.85 : (kd == 2 ? 0.6 : 0.3);
    float shin = kd == 1 ? 120.0 : (kd == 0 ? 18.0 : (kd == 2 ? 32.0 : (kd == 4 ? 28.0 : 10.0)));
    float shinTight = kd == 0 ? 96.0 : shin;
    float spec = kd == 1 ? 1.0 : (kd == 0 ? 0.07 : (kd == 2 ? 0.10 : (kd == 4 ? 0.14 : 0.03)));
    float specTight = kd == 0 ? 0.12 : 0.0;
    vec3 albS = alb;
    if (kd == 0) albS = mix(alb, alb * vec3(1.08, 0.92, 0.88), 0.22);   // slight living warmth in skin albedo
    vec3 c = ambient * albS;
    float dk = wrapDiff(N, keyDir, wrap);
    c += albS * keyCol * dk;
    if (kd == 0) {
        float sss = pow(1.0 - abs(dot(N, keyDir)), 2.0) * 0.55;
        c += albS * vec3(0.55, 0.14, 0.08) * keyCol * sss;   // subsurface scatter into the terminator
        c += albS * vec3(0.25, 0.08, 0.05) * fillCol * wrapDiff(N, fillDir, 1.1) * 0.35;
    }
    vec3 Hkey = normalize(keyDir + V);
    c += keyCol * spec * pow(max(dot(N, Hkey), 0.0), shin) * step(0.0, dot(N, keyDir));
    if (kd == 0) c += keyCol * specTight * pow(max(dot(N, Hkey), 0.0), shinTight) * step(0.0, dot(N, keyDir));
    c += albS * fillCol * wrapDiff(N, fillDir, wrap);
    c += fillCol * spec * 0.35 * pow(max(dot(N, normalize(fillDir + V)), 0.0), shin);
    float fres = pow(1.0 - max(dot(N, V), 0.0), 3.0);
    vec3 rim = rimCol * fres * max(dot(N, rimDir) + 0.35, 0.0);
    if (kd == 2) rim *= 0.35 * mix(vec3(1.0), alb * 2.5, 0.7);   // hair: soft golden edge, not a white sheet
    if (kd == 0) rim *= 0.55 * mix(vec3(1.0), vec3(1.15, 0.85, 0.75), 0.4);
    c += rim * (kd == 1 ? 0.1 : (kd == 4 ? 0.0 : 0.6));
    if (kd == 0) c += albS * vec3(0.28, 0.06, 0.03) * keyCol * max(0.0, 0.55 - abs(dot(N, keyDir)));
    c *= occl;
    c = (c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14);
    finalColor = vec4(pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0);
})";

struct Glb { json j; std::vector<unsigned char> bin; };

bool readGlb(const std::string& path, Glb& g) {
    int size = 0;
    unsigned char* d = LoadFileData(path.c_str(), &size);
    if (!d) return false;
    bool ok = false;
    auto u32 = [&](int o) { std::uint32_t v; std::memcpy(&v, d + o, 4); return v; };
    if (size >= 20 && u32(0) == 0x46546C67u) {
        int o = 12;
        while (o + 8 <= size) {
            const std::uint32_t len = u32(o), type = u32(o + 4);
            if (o + 8 + (int)len > size) break;
            if (type == 0x4E4F534Au) { try { g.j = json::parse(d + o + 8, d + o + 8 + len); ok = true; } catch (...) { ok = false; break; } }
            else if (type == 0x004E4942u) g.bin.assign(d + o + 8, d + o + 8 + len);
            o += 8 + (int)((len + 3) & ~3u);
        }
    }
    UnloadFileData(d);
    return ok && !g.bin.empty();
}

// float VEC3 accessor (dense and/or sparse) out of the GLB binary chunk
bool readVec3(const Glb& g, int acc, std::vector<Vector3>& out) {
    const json& a = g.j["accessors"][acc];
    if (a.value("componentType", 0) != 5126 || a.value("type", "") != "VEC3") return false;
    const std::size_t n = a.value("count", 0);
    out.assign(n, Vector3{0, 0, 0});
    auto view = [&](int bv, std::size_t extra, std::size_t& off, std::size_t& stride, std::size_t elem) {
        const json& v = g.j["bufferViews"][bv];
        off = v.value("byteOffset", (std::size_t)0) + extra;
        stride = v.value("byteStride", elem);
        return v.value("buffer", 0) == 0;
    };
    if (a.contains("bufferView")) {
        std::size_t off, stride;
        if (!view(a["bufferView"], a.value("byteOffset", (std::size_t)0), off, stride, 12)) return false;
        if (n && off + (n - 1) * stride + 12 > g.bin.size()) return false;
        for (std::size_t i = 0; i < n; i++) std::memcpy(&out[i], &g.bin[off + i * stride], 12);
    }
    if (a.contains("sparse")) {
        const json& s = a["sparse"];
        const std::size_t cnt = s.value("count", 0);
        const int ct = s["indices"].value("componentType", 5125);
        const std::size_t isz = ct == 5121 ? 1 : ct == 5123 ? 2 : 4;
        std::size_t io, is, vo, vs;
        if (!view(s["indices"]["bufferView"], s["indices"].value("byteOffset", (std::size_t)0), io, is, isz)) return false;
        if (!view(s["values"]["bufferView"], s["values"].value("byteOffset", (std::size_t)0), vo, vs, 12)) return false;
        if (cnt && (io + cnt * isz > g.bin.size() || vo + cnt * 12 > g.bin.size())) return false;
        for (std::size_t k = 0; k < cnt; k++) {
            std::uint32_t idx = 0;
            std::memcpy(&idx, &g.bin[io + k * isz], isz);
            if (idx < n) std::memcpy(&out[idx], &g.bin[vo + k * 12], 12);
        }
    }
    return true;
}

Matrix nodeLocal(const json& n) {
    if (n.contains("matrix")) {
        const auto& m = n["matrix"];
        return Matrix{m[0], m[4], m[8], m[12], m[1], m[5], m[9], m[13], m[2], m[6], m[10], m[14], m[3], m[7], m[11], m[15]};
    }
    Vector3 t{0, 0, 0}, s{1, 1, 1};
    Quaternion r{0, 0, 0, 1};
    if (n.contains("translation")) t = {n["translation"][0], n["translation"][1], n["translation"][2]};
    if (n.contains("scale")) s = {n["scale"][0], n["scale"][1], n["scale"][2]};
    if (n.contains("rotation")) r = {n["rotation"][0], n["rotation"][1], n["rotation"][2], n["rotation"][3]};
    return MatrixMultiply(MatrixMultiply(MatrixScale(s.x, s.y, s.z), QuaternionToMatrix(r)), MatrixTranslate(t.x, t.y, t.z));
}
}  // namespace

TalkingCharacter::~TalkingCharacter() { unload(); }

bool TalkingCharacter::load(const std::string& glb, const std::string& visemes, const std::string& voice) {
    unload();
    if (!FileExists(glb.c_str())) { fprintf(stderr, "TALK missing model %s\n", glb.c_str()); return false; }
    model_ = LoadModel(glb.c_str());
    if (model_.meshCount <= 0 || model_.boneCount <= 0) { fprintf(stderr, "TALK bad model %s\n", glb.c_str()); UnloadModel(model_); model_ = {}; return false; }
    anims_ = LoadModelAnimations(glb.c_str(), &animCount_);
    for (int i = 0; i < animCount_; i++)
        if (anims_[i].boneCount == model_.boneCount && (idle_ < 0 || std::strcmp(anims_[i].name, "Idle") == 0)) idle_ = i;
    pose_.assign(model_.bindPose, model_.bindPose + model_.boneCount);
    posePtr_ = pose_.data();
    scratch_ = {};
    scratch_.boneCount = model_.boneCount; scratch_.frameCount = 1; scratch_.bones = model_.bones; scratch_.framePoses = &posePtr_;
    for (int b = 0; b < model_.boneCount; b++) {
        if (std::strcmp(model_.bones[b].name, "eye.L") == 0) eyeL_ = b;
        if (std::strcmp(model_.bones[b].name, "eye.R") == 0) eyeR_ = b;
    }
    jawB_ = boneRot("jaw", true); headB_ = boneRot("head", true);
    lipUp_ = boneRot("special01", true); lipLo_ = boneRot("special04", true);   // upper / lower lip groups
    lipLev_[0] = boneRot("levator05.L", true); lipLev_[1] = boneRot("levator05.R", true);
    lidUp_[0] = boneRot("orbicularis03.L", false); lidUp_[1] = boneRot("orbicularis03.R", false);
    lidLo_[0] = boneRot("orbicularis04.L", false); lidLo_[1] = boneRot("orbicularis04.R", false);
    brows_[0] = boneRot("oculi01.L", false); brows_[1] = boneRot("oculi01.R", false);
    brows_[2] = boneRot("oculi02.L", false); brows_[3] = boneRot("oculi02.R", false);
    kind_.assign(model_.meshCount, Skin); occl_.assign(model_.meshCount, 1.f); visible_.assign(model_.meshCount, 1);
    if (!loadMorphs(glb)) fprintf(stderr, "TALK no viseme morphs in %s (mouth stays still)\n", glb.c_str());
    if (!loadTrack(visemes)) fprintf(stderr, "TALK missing mouth track %s\n", visemes.c_str());
    shader_ = LoadShaderFromMemory(TALK_VS, TALK_FS);
    locView_ = GetShaderLocation(shader_, "viewPos");
    locKind_ = GetShaderLocation(shader_, "kind");
    locCut_ = GetShaderLocation(shader_, "alphaCut");
    locOccl_ = GetShaderLocation(shader_, "occl");
    // Studio rig in the character's space (Y up, she faces +Z, camera at her front-right, slightly above):
    // warm key high on her left, soft cool fill from the camera side, bright cool rim from behind.
    // t415: mirrored in X with the camera so she turns toward screen-right.
    auto set3 = [&](const char* n, Vector3 v) { SetShaderValue(shader_, GetShaderLocation(shader_, n), &v, SHADER_UNIFORM_VEC3); };
    // t411: softer rig: about a quarter less light overall, key:fill near 2:1, gentler rim
    // t414: every light (and so its specular / terminator / glint terms) a further 25% dimmer, same ratios
    constexpr float kLightScale = 0.5625f;   // t415: another 25% dimmer (0.75 * 0.75)
    auto sc = [&](Vector3 v) { return Vector3Scale(v, kLightScale); };
    set3("keyDir", Vector3Normalize({0.62f, 0.55f, 0.66f}));  set3("keyCol", sc({1.02f, 0.92f, 0.81f}));
    set3("fillDir", Vector3Normalize({-0.85f, 0.12f, 0.60f}));  set3("fillCol", sc({0.44f, 0.46f, 0.52f}));
    set3("rimDir", Vector3Normalize({-0.45f, 0.45f, -0.80f}));  set3("rimCol", sc({0.85f, 0.93f, 1.12f}));
    set3("ambient", sc({0.034f, 0.036f, 0.046f}));
    for (int i = 0; i < model_.materialCount; i++) model_.materials[i].shader = shader_;
    if (IsAudioDeviceReady() && FileExists(voice.c_str())) {
        voice_ = LoadMusicStream(voice.c_str());
        voiceLoaded_ = voice_.frameCount > 0;
        if (voiceLoaded_) voice_.looping = false;
    }
    lineLen_ = std::max(trackLen_, voiceLoaded_ ? GetMusicTimeLength(voice_) : 0.f);
    headBone_ = findBone("mixamorig:Head");
    if (headBone_ < 0) headBone_ = findBone("head");
    // Sibling strand file: path/to/stacy.glb → path/to/stacy_hair_strands.bin (or same stem _strands.bin)
    {
        std::string strandPath = glb;
        const auto slash = strandPath.find_last_of("/\\");
        const auto dot = strandPath.find_last_of('.');
        std::string dir = slash == std::string::npos ? std::string() : strandPath.substr(0, slash + 1);
        std::string stem = strandPath.substr(slash == std::string::npos ? 0 : slash + 1,
                                             (dot == std::string::npos || dot < slash) ? std::string::npos : dot - (slash + 1));
        const std::string cand1 = dir + "stacy_hair_strands.bin";
        const std::string cand2 = dir + stem + "_strands.bin";
        if (FileExists(cand1.c_str())) strands_.load(cand1);
        else if (FileExists(cand2.c_str())) strands_.load(cand2);
        else fprintf(stderr, "TALK no strand file beside %s (looked for stacy_hair_strands.bin)\n", glb.c_str());
    }
    // Strand hair replaces hair cards only (keep eyebrows / eyelashes as Card).
    if (strands_.loaded()) {
        for (int m = 0; m < model_.meshCount && m < (int)kind_.size(); m++)
            if (kind_[m] == HairCard) visible_[m] = 0;
    }
    loaded_ = true;
    start(idleLead_);
    fprintf(stderr, "TALK loaded %s meshes=%d bones=%d idle=%d morphMeshes=%d keys=%d line=%.2fs voice=%d strands=%d\n", glb.c_str(), model_.meshCount,
            model_.boneCount, idle_, (int)morphs_.size(), (int)keys_.size(), lineLen_, voiceLoaded_ ? 1 : 0, strands_.loaded() ? 1 : 0);
    return true;
}

int TalkingCharacter::findBone(const char* name) const {
    for (int b = 0; b < model_.boneCount; b++)
        if (std::strcmp(model_.bones[b].name, name) == 0) return b;
    return -1;
}

bool TalkingCharacter::loadMorphs(const std::string& path) {
    Glb g;
    if (!readGlb(path, g) || !g.j.contains("nodes")) return false;
    const json& nodes = g.j["nodes"];
    std::vector<int> parent(nodes.size(), -1);
    for (std::size_t i = 0; i < nodes.size(); i++)
        for (int c : nodes[i].value("children", std::vector<int>{})) if (c >= 0 && c < (int)nodes.size()) parent[c] = (int)i;
    auto world = [&](int i) {
        Matrix m = MatrixIdentity();
        for (int k = i; k >= 0; k = parent[k]) m = MatrixMultiply(m, nodeLocal(nodes[k]));
        return m;
    };
    // raylib loads one Mesh per triangle primitive, walking the nodes in index order, and bakes each
    // node's world transform into the vertices; mirror that walk so the deltas land on the right mesh.
    int meshIdx = 0, lipsMesh = -1;
    for (std::size_t ni = 0; ni < nodes.size(); ni++) {
        if (!nodes[ni].contains("mesh")) continue;
        const json& gm = g.j["meshes"][nodes[ni]["mesh"].get<int>()];
        std::vector<std::string> names;
        if (gm.contains("extras") && gm["extras"].contains("targetNames")) names = gm["extras"]["targetNames"].get<std::vector<std::string>>();
        const Matrix W = world((int)ni);
        const Vector3 W0 = Vector3Transform({0, 0, 0}, W);
        for (const json& p : gm["primitives"]) {
            if (p.value("mode", 4) != 4) continue;
            const int m = meshIdx++;
            if (m >= model_.meshCount) return false;
            std::string mat;
            if (p.contains("material")) mat = g.j["materials"][p["material"].get<int>()].value("name", "");
            std::string lo = mat;
            std::transform(lo.begin(), lo.end(), lo.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            int kind = Skin;
            if (lo.find("cornea") != std::string::npos) {
                kind = Cornea;
                // glTF cornea is opaque / additive-wrong — hide. Iris is Character.high-poly (seated in Blender).
                visible_[m] = 0;
            } else if (lo.find("eyebrow") != std::string::npos || lo.find("eyelash") != std::string::npos) kind = Card;
            else if (lo.find("hair") != std::string::npos) kind = HairCard;  // replaced by strands when STHS bin loads
            else if (lo.find("high-poly") != std::string::npos || lo.find("eye") != std::string::npos) kind = Eye;
            else if (lo.find("teeth") != std::string::npos) { kind = Teeth; occl_[m] = 0.78f; }
            else if (lo.find("tongue") != std::string::npos) { kind = Mouth; occl_[m] = 0.26f; }
            else if (lo.find("lingerie") != std::string::npos || lo.find("bra") != std::string::npos || lo.find("thong") != std::string::npos) kind = Cloth;
            kind_[m] = kind;
            if (lo.find("lips") != std::string::npos) lipsMesh = m;
            // Off-frame in a head-and-shoulders shot: neither skinned nor drawn (no geometry is removed).
            if (lo.find("thong") != std::string::npos || lo.find("toenail") != std::string::npos || lo.find("fingernail") != std::string::npos) visible_[m] = 0;
            if (!p.contains("targets") || names.empty()) continue;
            const int posAcc = p["attributes"].value("POSITION", -1);
            if (posAcc < 0 || g.j["accessors"][posAcc].value("count", 0) != model_.meshes[m].vertexCount) {
                fprintf(stderr, "TALK mesh %d (%s): vertex count mismatch, visemes skipped\n", m, mat.c_str());
                continue;
            }
            MorphMesh mm; mm.mesh = m;
            std::vector<int> slot(model_.meshes[m].vertexCount, -1);
            const json& targets = p["targets"];
            for (std::size_t t = 0; t < targets.size() && t < names.size(); t++) {
                const int vis = visemeIndex(names[t]);
                if (vis < 0 || !targets[t].contains("POSITION")) continue;
                std::vector<Vector3> d;
                if (!readVec3(g, targets[t]["POSITION"], d)) continue;
                Target tg; tg.viseme = vis;
                for (int v = 0; v < (int)d.size(); v++) {
                    if (std::fabs(d[v].x) + std::fabs(d[v].y) + std::fabs(d[v].z) < 1e-7f) continue;
                    if (slot[v] < 0) { slot[v] = (int)mm.verts.size(); mm.verts.push_back(v); }
                    tg.local.push_back(slot[v]);
                    tg.delta.push_back(Vector3Subtract(Vector3Transform(d[v], W), W0));
                }
                if (!tg.local.empty()) mm.targets.push_back(std::move(tg));
            }
            if (mm.targets.empty()) continue;
            const float* vtx = model_.meshes[m].vertices;
            for (int v : mm.verts) mm.base.insert(mm.base.end(), {vtx[v * 3], vtx[v * 3 + 1], vtx[v * 3 + 2]});
            morphs_.push_back(std::move(mm));
        }
    }
    // t412: the shape keys drop the lower lip further than the lower teeth, which bares the bottom teeth
    // (and the jaw bone now does the opening). Below the mouth line, scale their downward motion back,
    // the lip a little more than the teeth so it keeps covering them. Closures (PP / FF) stay as built.
    if (lipsMesh >= 0) {
        const Mesh& lm = model_.meshes[lipsMesh];
        double sy = 0;
        for (int v = 0; v < lm.vertexCount; v++) sy += lm.vertices[v * 3 + 1];
        const float mouthY = lm.vertexCount > 0 ? (float)(sy / lm.vertexCount) : 0.f;
        // t413: no bottom teeth while she talks. Seat the lower teeth a little lower and further back so the
        // lower lip always covers them; they still ride the jaw and keep their shape keys.
        auto lowerTooth = [&](const Mesh& tm, int v) {   // lower teeth = the vertices skinned mostly to the jaw
            if (!tm.boneIds || !tm.boneWeights || jawB_.bone < 0) return tm.vertices[v * 3 + 1] < mouthY - 0.001f;
            float w = 0;
            for (int j = 0; j < 4; j++) if (tm.boneIds[v * 4 + j] == jawB_.bone) w += tm.boneWeights[v * 4 + j];
            return w > 0.5f;
        };
        for (int m = 0; m < model_.meshCount; m++) {
            if (kind_[m] != Teeth) continue;
            Mesh& tm = model_.meshes[m];
            MorphMesh* mmT = nullptr;
            for (MorphMesh& mm : morphs_) if (mm.mesh == m) mmT = &mm;
            std::vector<int> slotOf;
            if (mmT) { slotOf.assign(tm.vertexCount, -1); for (std::size_t i = 0; i < mmT->verts.size(); i++) slotOf[mmT->verts[i]] = (int)i; }
            double sx = 0; int nl = 0;
            for (int v = 0; v < tm.vertexCount; v++) if (lowerTooth(tm, v)) { sx += tm.vertices[v * 3]; nl++; }
            const float cx = nl ? (float)(sx / nl) : 0.f;
            for (int v = 0; v < tm.vertexCount; v++) {
                if (!lowerTooth(tm, v)) {   // upper teeth: a touch lower so their edges show when she talks
                    tm.vertices[v * 3 + 1] -= kUpTeethDrop;
                    if (mmT && slotOf[v] >= 0) mmT->base[slotOf[v] * 3 + 1] -= kUpTeethDrop;
                    continue;
                }
                // the side teeth sit deeper: they are what shows through the open mouth corners
                const float dy = kLowTeethDrop + kLowTeethSide * std::fabs(tm.vertices[v * 3] - cx);
                const float dx = -kLowTeethIn * (tm.vertices[v * 3] - cx);   // and tuck in a little toward the midline
                const float dz = kLowTeethBack + kLowTeethSideBack * std::fabs(tm.vertices[v * 3] - cx);
                tm.vertices[v * 3] += dx; tm.vertices[v * 3 + 1] -= dy; tm.vertices[v * 3 + 2] -= dz;
                if (mmT && slotOf[v] >= 0) { mmT->base[slotOf[v] * 3] += dx; mmT->base[slotOf[v] * 3 + 1] -= dy; mmT->base[slotOf[v] * 3 + 2] -= dz; }
            }
        }
        for (MorphMesh& mm : morphs_) {
            const float k = kind_[mm.mesh] == Teeth ? 0.55f : 0.45f;
            for (Target& tg : mm.targets) {
                if (tg.viseme == 1 || tg.viseme == 2) continue;   // viseme_PP, viseme_FF
                for (std::size_t i = 0; i < tg.local.size(); i++)
                    if (mm.base[tg.local[i] * 3 + 1] < mouthY - 0.001f && tg.delta[i].y < 0.f) tg.delta[i].y *= k;
            }
        }
    }
    return !morphs_.empty();
}

bool TalkingCharacter::loadTrack(const std::string& path) {
    keys_.clear(); env_.clear(); trackLen_ = 0;
    std::ifstream f(path);
    if (!f) return false;
    try {
        const json j = json::parse(f);
        std::vector<int> map;
        for (const auto& n : j.at("visemes")) map.push_back(visemeIndex(n.get<std::string>()));
        blend_ = std::max(0.01f, j.value("blend", 0.06f));
        for (const auto& k : j.at("keys")) {
            Key key; key.t = k.at("t").get<float>();
            const auto& w = k.at("w");
            for (std::size_t i = 0; i < w.size() && i < map.size(); i++) if (map[i] >= 0) key.w[map[i]] = w[i].get<float>();
            keys_.push_back(key);
        }
        trackLen_ = j.value("duration", keys_.empty() ? 0.f : keys_.back().t);
        if (j.contains("env")) { env_ = j["env"].get<std::vector<float>>(); envRate_ = std::max(1.f, j.value("envRate", 100.f)); }
    } catch (const std::exception& e) { fprintf(stderr, "TALK bad mouth track %s: %s\n", path.c_str(), e.what()); keys_.clear(); return false; }
    return !keys_.empty();
}

void TalkingCharacter::unload() {
    if (voiceLoaded_) { StopMusicStream(voice_); UnloadMusicStream(voice_); }
    voiceLoaded_ = voicePlaying_ = false; voice_ = {};
    if (anims_) UnloadModelAnimations(anims_, animCount_);
    anims_ = nullptr; animCount_ = 0; idle_ = -1;
    if (model_.meshCount > 0) {
        // UnloadModel frees only the material map arrays; the GLB's textures belong to this model alone
        std::vector<unsigned int> done;
        for (int i = 0; i < model_.materialCount; i++)
            for (int k = 0; k < 12; k++) {   // raylib MAX_MATERIAL_MAPS (config.h, not public)
                const Texture2D t = model_.materials[i].maps[k].texture;
                if (t.id > 0 && t.id != rlGetTextureIdDefault() && std::find(done.begin(), done.end(), t.id) == done.end()) { done.push_back(t.id); UnloadTexture(t); }
            }
        UnloadModel(model_);
    }
    model_ = {};
    if (shader_.id > 0) UnloadShader(shader_);
    shader_ = {};
    morphs_.clear(); keys_.clear(); pose_.clear(); kind_.clear(); occl_.clear(); visible_.clear();
    eyeL_ = eyeR_ = headBone_ = -1;
    strands_.unload();
    std::fill(std::begin(applied_), std::end(applied_), 0.f);
    loaded_ = false;
}

void TalkingCharacter::start(float idleLead) {
    idleLead_ = std::max(0.f, idleLead);
    clock_ = 0; idleT_ = 0; voiceClock_ = -idleLead_; stopped_ = false;
    if (voicePlaying_) StopMusicStream(voice_);
    voicePlaying_ = false;
    if (!loaded_) return;
    float w[kVisemes] = {};
    std::fill(std::begin(smooth_), std::end(smooth_), 0.f);
    jaw_ = nod_ = brow_ = envFast_ = envSlow_ = 0; blinkT_ = -1; nextBlink_ = 1.6f;
    applyMorphs(w);
    poseIdle(); aimEyes(); skin();
}

void TalkingCharacter::stop() {
    stopped_ = true;
    if (voicePlaying_) StopMusicStream(voice_);
    voicePlaying_ = false;
}

bool TalkingCharacter::speaking() const { return loaded_ && !stopped_ && voiceClock_ >= 0 && voiceClock_ < lineLen_; }

bool TalkingCharacter::finished() const { return !loaded_ || stopped_ || voiceClock_ >= lineLen_ + kSettle; }

void TalkingCharacter::update(float dt) {
    if (!loaded_) return;
    const bool before = voiceClock_ < 0;
    const float prevClock = voiceClock_;
    clock_ += dt; idleT_ += dt;
    if (before) {
        voiceClock_ = clock_ - idleLead_;
        if (voiceClock_ >= 0 && voiceLoaded_ && !stopped_) { PlayMusicStream(voice_); voicePlaying_ = true; }
    } else voiceClock_ += dt;
    if (voicePlaying_) {
        UpdateMusicStream(voice_);
        if (IsMusicStreamPlaying(voice_)) {   // follow the stream's clock without stepping (lip sync stays on the audio)
            const float err = GetMusicTimePlayed(voice_) - voiceClock_;
            if (std::fabs(err) > 0.15f) voiceClock_ += err;
            else voiceClock_ += err * std::fmin(1.f, dt * 4.f);
        } else voicePlaying_ = false;
    }
    if (prevClock < 0 && voiceClock_ >= 0) fprintf(stderr, "TALK line start (voice=%d)\n", voicePlaying_ ? 1 : 0);
    if (prevClock < lineLen_ && voiceClock_ >= lineLen_) fprintf(stderr, "TALK line end %.2fs\n", lineLen_);
    poseIdle();
    // Bind-lock while strands are bind-space: face/nod/morphs would slide the scalp under the hair.
    if (!strands_.loaded()) {
        animateFace(dt, voiceClock_);
        aimEyes();
    }
    skin();
    if (strands_.loaded() && headBone_ >= 0) {
        strands_.setHead(model_.bindPose[headBone_], pose_[headBone_]);
        strands_.simulate(dt);   // compute dispatch lives here (outside BeginDrawing)
    }
    static bool onceAlign = false;
    if (!onceAlign && strands_.loaded()) {
        onceAlign = true;
        strands_.alignRootsToSkinnedMesh(model_);
    }
}

namespace {
// t409-t410: mouth tuning. Viseme order: sil PP FF TH DD kk CH SS nn RR aa E I O U.
enum { kSil, kPP, kFF, kTH, kDD, kKK, kCH, kSS, kNN, kRR, kAA, kE, kI, kO, kU };
// Per-viseme gains. The shapes that pull the lips back off the teeth (DD kk CH SS E I) stay low;
// openness comes from the jaw with relaxed lips instead. Only the round vowels may overdrive a little.
constexpr float kGain[TalkingCharacter::kVisemes] = {0.f, 1.0f, 0.9f, 0.7f, 0.32f, 0.3f, 0.32f, 0.26f, 0.6f, 0.65f,
                                                     0.75f, 0.32f, 0.28f, 1.0f, 1.0f};
// How far each smoothed shape drops the jaw (0..1 of kJawMax).
constexpr float kJawOpen[TalkingCharacter::kVisemes] = {0.f, 0.f, 0.05f, 0.3f, 0.25f, 0.3f, 0.25f, 0.1f, 0.25f, 0.35f,
                                                        1.0f, 0.6f, 0.45f, 0.85f, 0.5f};
constexpr float kLead = 0.045f;              // mouth shapes start a little before their sound (coarticulation)
constexpr float kAttack = 0.06f, kRelease = 0.09f;
constexpr float kJawMax = 7.5f * DEG2RAD;
constexpr float kLowLipUp = 0.0065f, kLowLipFwd = 0.0010f;   // metres the lower lip rides up / forward at full jaw
constexpr float kLowLipUpTalk = 0.0018f;                       // and on the near-closed talking shapes (E I DD kk CH SS)
constexpr float kUpLipLift = 0.0032f, kUpLipLiftEI = 0.0030f;  // upper lip lift on open vowels / E-I-S: upper teeth show (t413)
constexpr float kLidClose = 30.f * DEG2RAD, kLidLowUp = 6.f * DEG2RAD;
constexpr float kBrowLift = 0.0035f;         // metres
constexpr float kNodMax = 3.0f * DEG2RAD;
float follow(float cur, float tgt, float dt, float up, float down) { return cur + (tgt - cur) * (1.f - std::exp(-dt / (tgt > cur ? up : down))); }
float smooth01(float a, float b, float x) { x = std::clamp((x - a) / (b - a), 0.f, 1.f); return x * x * (3 - 2 * x); }
}  // namespace

TalkingCharacter::BoneRot TalkingCharacter::boneRot(const char* name, bool withChildren) const {
    BoneRot r;
    for (int b = 0; b < model_.boneCount; b++) if (std::strcmp(model_.bones[b].name, name) == 0) { r.bone = b; break; }
    if (r.bone < 0) return r;
    r.moved.push_back(r.bone);
    if (withChildren)
        for (int b = 0; b < model_.boneCount; b++)
            for (int p = model_.bones[b].parent; p >= 0; p = model_.bones[p].parent)
                if (p == r.bone) { r.moved.push_back(b); break; }
    return r;
}

// raylib keeps animation poses in model space: turn a bone (and the bones under it) about its own head.
void TalkingCharacter::rotateAbout(const BoneRot& b, const Quaternion& q) {
    if (b.bone < 0) return;
    const Vector3 pivot = pose_[b.bone].translation;
    for (int i : b.moved) {
        Transform& t = pose_[i];
        t.translation = Vector3Add(pivot, Vector3RotateByQuaternion(Vector3Subtract(t.translation, pivot), q));
        t.rotation = QuaternionNormalize(QuaternionMultiply(q, t.rotation));
    }
}

float TalkingCharacter::sampleEnv(float t) const {
    if (env_.empty() || t < 0) return 0.f;
    const float f = t * envRate_;
    const int i = (int)f;
    if (i + 1 >= (int)env_.size()) return 0.f;
    return env_[i] + (env_[i + 1] - env_[i]) * (f - (float)i);
}

void TalkingCharacter::animateFace(float dt, float t) {
    const bool live = !stopped_;
    float tgt[kVisemes];
    sampleWeights(live ? t + kLead : -1.f, tgt);
    // Loudness: louder syllables open wider, silence closes. Without a baked envelope, assume a steady voice.
    float e = env_.empty() ? (live && t >= 0 && t <= lineLen_ ? 0.6f : 0.f) : (live ? sampleEnv(t + 0.02f) : 0.f);
    envFast_ = follow(envFast_, e, dt, 0.03f, 0.06f);
    envSlow_ = follow(envSlow_, e, dt, 0.35f, 0.35f);
    const float loud = 0.6f + 0.55f * envFast_;               // 0.6 .. 1.15
    const float quiet = smooth01(0.03f, 0.14f, envFast_);    // 0 in silence
    float g[kVisemes];
    for (int v = 0; v < kVisemes; v++) g[v] = tgt[v] * kGain[v];
    g[kAA] *= std::min(loud, 1.1f) * quiet; g[kO] *= loud * quiet; g[kU] *= loud * quiet;
    g[kE] *= std::min(loud, 1.f) * quiet; g[kI] *= std::min(loud, 1.f) * quiet;   // teeth-baring: never overdriven
    for (int v : {kTH, kDD, kKK, kCH, kSS, kNN, kRR}) g[v] *= 0.5f + 0.5f * quiet;
    g[kU] += 0.4f * g[kO]; g[kO] += 0.1f * g[kU];          // lip rounding carries between O and U
    const float shut = std::max(g[kPP], 0.75f * g[kFF]);     // lips meet / lower lip to teeth: hold the closure
    for (int v : {kAA, kE, kI, kO, kU, kDD, kKK, kCH, kSS, kRR}) g[v] *= 1.f - shut;
    for (int v = 0; v < kVisemes; v++) smooth_[v] = follow(smooth_[v], g[v], dt, kAttack, kRelease);
    applyMorphs(smooth_);

    // Head: a small nod on stressed syllables and a slight lean into loud passages.
    const Quaternion headDelta0 = headB_.bone >= 0 ? QuaternionMultiply(pose_[headB_.bone].rotation, QuaternionInvert(model_.bindPose[headB_.bone].rotation)) : QuaternionIdentity();
    const Vector3 side0 = Vector3RotateByQuaternion({1, 0, 0}, headDelta0);
    const float stress = std::max(0.f, envFast_ - envSlow_ * 1.1f - 0.04f);
    nod_ = follow(nod_, live ? std::min(1.f, stress * 2.2f + envSlow_ * 0.25f) : 0.f, dt, 0.12f, 0.3f);
    rotateAbout(headB_, QuaternionFromAxisAngle(side0, nod_ * kNodMax));
    const Quaternion headDelta = headB_.bone >= 0 ? QuaternionMultiply(pose_[headB_.bone].rotation, QuaternionInvert(model_.bindPose[headB_.bone].rotation)) : QuaternionIdentity();
    const Vector3 side = Vector3RotateByQuaternion({1, 0, 0}, headDelta), up = Vector3RotateByQuaternion({0, 1, 0}, headDelta);

    // Jaw: driven by how open the current shapes are, so vowels really open with relaxed lips.
    // (from the shapes before their lip gains, so a low-teeth E still gets its jaw drop)
    float open = 0;
    for (int v = 0; v < kVisemes; v++) open += tgt[v] * kJawOpen[v];
    open = std::min(open, 1.f) * (0.45f + 0.65f * envFast_) * quiet * (1.f - smooth_[kPP]) * (1.f - 0.6f * smooth_[kFF]);
    jaw_ = follow(jaw_, open, dt, 0.05f, 0.08f);
    rotateAbout(jawB_, QuaternionFromAxisAngle(side, jaw_ * kJawMax));
    // Natural speech shows a little upper tooth edge, rarely lower teeth: the lower lip rides up over the lower
    // incisors as the jaw opens, the upper lip lifts slightly on open vowels and E / I.
    const Vector3 fwd = Vector3RotateByQuaternion({0, 0, 1}, headDelta);
    float ei = 0;
    for (int v : {kE, kI, kDD, kKK, kCH, kSS}) ei += smooth_[v] / std::max(0.01f, kGain[v]);
    ei = std::min(1.f, ei);
    const Vector3 upLip = Vector3Scale(up, jaw_ * kUpLipLift + ei * kUpLipLiftEI);
    const Vector3 lowLip = Vector3Add(Vector3Scale(up, jaw_ * kLowLipUp + ei * kLowLipUpTalk), Vector3Scale(fwd, jaw_ * kLowLipFwd));
    for (int i : lipUp_.moved) pose_[i].translation = Vector3Add(pose_[i].translation, upLip);
    for (const BoneRot& b : lipLev_) for (int i : b.moved) pose_[i].translation = Vector3Add(pose_[i].translation, upLip);   // upper-lip sides
    for (int i : lipLo_.moved) pose_[i].translation = Vector3Add(pose_[i].translation, lowLip);

    // t414: blinks every 1.6-3.9 s (about 30% more often than 2.4-5.6 s; sometimes a double), quick close, slower open.
    if (blinkT_ < 0) {
        nextBlink_ -= dt;
        if (nextBlink_ <= 0) {
            blinkT_ = 0;
            rng_ = rng_ * 1664525u + 1013904223u;
            const float r = (float)(rng_ >> 8) / 16777216.f;
            nextBlink_ = r < 0.15f ? 0.35f : 1.6f + 2.3f * r;
        }
    }
    float c = 0;
    if (blinkT_ >= 0) {
        blinkT_ += dt;
        c = blinkT_ < 0.07f ? blinkT_ / 0.07f : std::max(0.f, 1.f - (blinkT_ - 0.07f) / 0.11f);
        if (blinkT_ > 0.18f) blinkT_ = -1;
    }
    for (const BoneRot& b : lidUp_) rotateAbout(b, QuaternionFromAxisAngle(side, c * kLidClose));
    for (const BoneRot& b : lidLo_) rotateAbout(b, QuaternionFromAxisAngle(side, -c * kLidLowUp));

    // Brows lift a touch on stressed syllables.
    brow_ = follow(brow_, live ? std::min(1.f, stress * 3.f) : 0.f, dt, 0.08f, 0.35f);
    for (const BoneRot& b : brows_)
        if (b.bone >= 0) pose_[b.bone].translation = Vector3Add(pose_[b.bone].translation, Vector3Scale(up, brow_ * kBrowLift));
}

void TalkingCharacter::sampleWeights(float t, float* w) const {
    std::fill(w, w + kVisemes, 0.f);
    if (keys_.empty() || t < 0 || t > lineLen_ + kSettle) return;
    auto it = std::upper_bound(keys_.begin(), keys_.end(), t, [](float v, const Key& k) { return v < k.t; });
    if (it == keys_.begin()) return;
    const std::size_t i = (std::size_t)(it - keys_.begin()) - 1;
    float a = std::clamp((t - keys_[i].t) / blend_, 0.f, 1.f);
    a = a * a * (3 - 2 * a);
    const float fade = t > lineLen_ ? std::max(0.f, 1.f - (t - lineLen_) / 0.25f) : 1.f;   // past the line: relax the mouth
    for (int v = 0; v < kVisemes; v++) {
        const float p = i > 0 ? keys_[i - 1].w[v] : 0.f;
        w[v] = (p + (keys_[i].w[v] - p) * a) * fade;
    }
}

void TalkingCharacter::applyMorphs(const float* w) {
    bool same = true;
    for (int v = 0; v < kVisemes; v++) if (std::fabs(w[v] - applied_[v]) > 1e-4f) same = false;
    if (same) return;
    std::copy(w, w + kVisemes, applied_);
    std::vector<float> acc;
    for (MorphMesh& mm : morphs_) {
        acc = mm.base;
        for (const Target& tg : mm.targets) {
            const float k = w[tg.viseme];
            if (k < 1e-4f) continue;
            for (std::size_t i = 0; i < tg.local.size(); i++) {
                float* p = &acc[tg.local[i] * 3];
                p[0] += tg.delta[i].x * k; p[1] += tg.delta[i].y * k; p[2] += tg.delta[i].z * k;
            }
        }
        float* vtx = model_.meshes[mm.mesh].vertices;
        for (std::size_t i = 0; i < mm.verts.size(); i++) std::memcpy(&vtx[mm.verts[i] * 3], &acc[i * 3], 12);
    }
}

void TalkingCharacter::poseIdle() {
    // Bind pose only until strands use real world head matrices. Idle frame 0 ≠ bind → floating hair.
    (void)idleT_;
    pose_.assign(model_.bindPose, model_.bindPose + model_.boneCount);
}

void TalkingCharacter::aimEyes() {
    // Mixamo graft has eye.L/R stubs but no lid bones — aiming them rotates nothing useful
    // and can skew bind. Skip unless real lid bones exist (MPFB).
    if (lidUp_[0].bone < 0 && lidUp_[1].bone < 0) return;
    const Vector3 cam = camera().position;   // model space (the model is drawn untransformed)
    for (int e : {eyeL_, eyeR_}) {
        if (e < 0) continue;
        Transform& t = pose_[e];
        // At rest the eyes look straight ahead (+Z); keep the idle's eye darts out and aim at the lens.
        const Quaternion rel = QuaternionMultiply(t.rotation, QuaternionInvert(model_.bindPose[e].rotation));
        const Vector3 fwd = Vector3RotateByQuaternion({0, 0, 1}, rel);
        const Vector3 to = Vector3Normalize(Vector3Subtract(cam, t.translation));
        Quaternion d = QuaternionFromVector3ToVector3(fwd, to);
        const float ang = 2.f * std::acos(std::clamp(d.w, -1.f, 1.f));
        if (ang > kEyeMaxTurn) d = QuaternionSlerp(QuaternionIdentity(), d, kEyeMaxTurn / ang);
        t.rotation = QuaternionNormalize(QuaternionMultiply(d, t.rotation));
    }
}

void TalkingCharacter::skin() {
    UpdateModelAnimationBones(model_, scratch_, 0);
    for (int m = 0; m < model_.meshCount; m++) {
        if (!visible_[m]) continue;
        Mesh& mesh = model_.meshes[m];
        if (!mesh.boneIds || !mesh.boneWeights || !mesh.animVertices || !mesh.boneMatrices) continue;
        const Matrix* bm = mesh.boneMatrices;
        const bool nrm = mesh.normals && mesh.animNormals;
        for (int v = 0; v < mesh.vertexCount; v++) {
            const float x = mesh.vertices[v * 3], y = mesh.vertices[v * 3 + 1], z = mesh.vertices[v * 3 + 2];
            float px = 0, py = 0, pz = 0, nx = 0, ny = 0, nz = 0;
            for (int j = 0; j < 4; j++) {
                const float w = mesh.boneWeights[v * 4 + j];
                if (w == 0.f) continue;
                const Matrix& M = bm[mesh.boneIds[v * 4 + j]];
                px += w * (M.m0 * x + M.m4 * y + M.m8 * z + M.m12);
                py += w * (M.m1 * x + M.m5 * y + M.m9 * z + M.m13);
                pz += w * (M.m2 * x + M.m6 * y + M.m10 * z + M.m14);
                if (nrm) {   // normals take the bone's rotation only
                    const float a = mesh.normals[v * 3], b = mesh.normals[v * 3 + 1], c = mesh.normals[v * 3 + 2];
                    nx += w * (M.m0 * a + M.m4 * b + M.m8 * c);
                    ny += w * (M.m1 * a + M.m5 * b + M.m9 * c);
                    nz += w * (M.m2 * a + M.m6 * b + M.m10 * c);
                }
            }
            mesh.animVertices[v * 3] = px; mesh.animVertices[v * 3 + 1] = py; mesh.animVertices[v * 3 + 2] = pz;
            if (nrm) { mesh.animNormals[v * 3] = nx; mesh.animNormals[v * 3 + 1] = ny; mesh.animNormals[v * 3 + 2] = nz; }
        }
        rlUpdateVertexBuffer(mesh.vboId[0], mesh.animVertices, mesh.vertexCount * 3 * (int)sizeof(float), 0);
        if (nrm) rlUpdateVertexBuffer(mesh.vboId[2], mesh.animNormals, mesh.vertexCount * 3 * (int)sizeof(float), 0);
    }
}

Camera3D TalkingCharacter::camera() const {
    // Face close-up. Mixamo pose translations are local — don't use them as world.
    // Strands / body sit near Y≈1.65–1.85 after glTF Y-up export.
    Camera3D c{};
    Vector3 face = {0.f, 1.72f, 0.10f};
    if (headBone_ >= 0 && model_.bones) {
        const char* hn = model_.bones[headBone_].name;
        const bool mixamo = std::strncmp(hn, "mixamorig", 9) == 0;
        if (!mixamo && (int)pose_.size() > headBone_) {
            // Flat / MPFB-style: bone translation ≈ world face.
            face = pose_[headBone_].translation;
        }
    }
    c.target = face;
    c.position = {face.x, face.y + 0.01f, face.z + 1.15f};
    c.up = {0, 1, 0};
    c.fovy = 24.f;
    c.projection = CAMERA_PERSPECTIVE;
    return c;
}

void TalkingCharacter::drawWorld(const Camera3D& cam, const Matrix& modelXf) const {
    if (!loaded_) return;
    SetShaderValue(shader_, locView_, &cam.position, SHADER_UNIFORM_VEC3);
    for (int pass = 0; pass < 3; pass++) {
        for (int m = 0; m < model_.meshCount; m++) {
            const int k = kind_[m];
            const int want = k == Cornea ? 1 : (k == Card || k == HairCard) ? 2 : 0;
            if (!visible_[m] || want != pass) continue;
            if (k == Cornea) continue;
            const int shaderKind = (k == HairCard) ? Card : k;  // FS only knows Card for alpha-cut sheets
            const float cut = (k == Card || k == HairCard || k == Cloth) ? 0.5f : -1.f;
            SetShaderValue(shader_, locKind_, &shaderKind, SHADER_UNIFORM_INT);
            SetShaderValue(shader_, locCut_, &cut, SHADER_UNIFORM_FLOAT);
            SetShaderValue(shader_, locOccl_, &occl_[m], SHADER_UNIFORM_FLOAT);
            if (k == Card || k == HairCard || k == Cloth) rlDisableBackfaceCulling();
            DrawMesh(model_.meshes[m], model_.materials[model_.meshMaterial[m]], modelXf);
            rlEnableBackfaceCulling();
        }
    }
    rlDrawRenderBatchActive();
    if (strands_.loaded()) {
        // Strands authored in model bind space; draw after pushing the same world transform via raylib MVP.
        // Temporary: draw with identity then rely on modelXf baked into a one-shot headDelta when identity.
        // For cinematic close-ups modelXf is usually near-identity at origin; hangar placement uses scale+translate.
        constexpr float kLightScale = 0.5625f;
        auto sc = [&](Vector3 v) { return Vector3Scale(v, kLightScale); };
        rlPushMatrix();
        rlMultMatrixf(MatrixToFloat(modelXf));
        strands_.draw(cam, Vector3Normalize({0.62f, 0.55f, 0.66f}), sc({1.02f, 0.92f, 0.81f}),
                      Vector3Normalize({-0.85f, 0.12f, 0.60f}), sc({0.44f, 0.46f, 0.52f}),
                      Vector3Normalize({-0.45f, 0.45f, -0.80f}), sc({0.85f, 0.93f, 1.12f}),
                      sc({0.034f, 0.036f, 0.046f}));
        rlPopMatrix();
    }
}

void TalkingCharacter::draw() const {
    if (!loaded_) return;
    const Camera3D cam = camera();
    BeginMode3D(cam);
    drawWorld(cam, model_.transform);
    EndMode3D();
}
