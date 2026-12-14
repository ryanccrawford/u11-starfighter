#include "hair_strands.hpp"
#include "rlgl.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

namespace {
const char* STRAND_VS = R"(#version 330
in vec3 vertexPosition; in vec3 vertexNormal; in vec2 vertexTexCoord; in vec4 vertexColor;
uniform mat4 mvp; uniform mat4 matModel; uniform mat4 matNormal;
out vec3 fragPos; out vec3 fragNormal; out float fragV; out vec4 fragColor;
void main() {
    fragPos = vec3(matModel * vec4(vertexPosition, 1.0));
    fragNormal = normalize(vec3(matNormal * vec4(vertexNormal, 0.0)));
    fragV = vertexTexCoord.y;
    fragColor = vertexColor;
    gl_Position = mvp * vec4(vertexPosition, 1.0);
})";

const char* STRAND_FS = R"(#version 330
in vec3 fragPos; in vec3 fragNormal; in float fragV; in vec4 fragColor;
uniform vec3 viewPos;
uniform vec3 keyDir; uniform vec3 keyCol;
uniform vec3 fillDir; uniform vec3 fillCol;
uniform vec3 rimDir; uniform vec3 rimCol;
uniform vec3 ambient;
uniform vec3 strandColor;
out vec4 finalColor;
void main() {
    vec3 N = normalize(fragNormal);
    vec3 V = normalize(viewPos - fragPos);
    if (dot(N, V) < 0.0) N = -N;
    vec3 T = normalize(cross(cross(N, V), N)); // approx tangent along strand from facing
    // Kajiya-Kay-ish: soft longitudinal highlight
    vec3 alb = pow(mix(strandColor * 0.55, strandColor, fragV), vec3(2.2));
    float wrap = max((dot(N, keyDir) + 0.7) / 1.7, 0.0);
    vec3 c = ambient * alb;
    c += alb * keyCol * wrap;
    float td = dot(T, keyDir);
    float th = sqrt(max(0.0, 1.0 - td * td));
    c += keyCol * 0.22 * pow(th, 48.0);
    c += alb * fillCol * max((dot(N, fillDir) + 0.7) / 1.7, 0.0) * 0.65;
    float fres = pow(1.0 - max(dot(N, V), 0.0), 3.0);
    c += rimCol * fres * 0.25 * alb;
    c = (c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14);
    float a = smoothstep(0.0, 0.15, fragColor.a) * (1.0 - smoothstep(0.85, 1.0, abs(fragColor.a * 2.0 - 1.0) * 0.0));
    a = fragColor.a;
    finalColor = vec4(pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2)), a);
})";

Matrix transformToMatrix(const Transform& t) {
    Matrix m = MatrixMultiply(MatrixMultiply(MatrixScale(t.scale.x, t.scale.y, t.scale.z),
                                             QuaternionToMatrix(t.rotation)),
                              MatrixTranslate(t.translation.x, t.translation.y, t.translation.z));
    return m;
}
}  // namespace

HairStrands::~HairStrands() { unload(); }

void HairStrands::unload() {
    if (meshReady_) {
        UnloadMesh(mesh_);
        mesh_ = {};
        meshReady_ = false;
    }
    if (shader_.id > 0) {
        UnloadShader(shader_);
        shader_ = {};
    }
    if (mat_.maps) {
        UnloadMaterial(mat_);
        mat_ = {};
    }
    if (ssboBind_) { rlUnloadShaderBuffer(ssboBind_); ssboBind_ = 0; }
    if (ssboSim_) { rlUnloadShaderBuffer(ssboSim_); ssboSim_ = 0; }
    if (computeProg_) { rlUnloadShaderProgram(computeProg_); computeProg_ = 0; }
    bindPts_.clear();
    worldPts_.clear();
    loaded_ = false;
    strandCount_ = pts_ = 0;
}

bool HairStrands::load(const std::string& path) {
    unload();
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        fprintf(stderr, "STRANDS missing %s\n", path.c_str());
        return false;
    }
    char magic[4];
    in.read(magic, 4);
    if (std::memcmp(magic, "STHS", 4) != 0) {
        fprintf(stderr, "STRANDS bad magic %s\n", path.c_str());
        return false;
    }
    unsigned ver = 0, n = 0, p = 0;
    in.read(reinterpret_cast<char*>(&ver), 4);
    in.read(reinterpret_cast<char*>(&n), 4);
    in.read(reinterpret_cast<char*>(&p), 4);
    if (ver != 1 || n == 0 || p < 2) {
        fprintf(stderr, "STRANDS bad header ver=%u n=%u p=%u\n", ver, n, p);
        return false;
    }
    in.read(reinterpret_cast<char*>(&rootR_), 4);
    in.read(reinterpret_cast<char*>(&tipR_), 4);
    in.read(reinterpret_cast<char*>(&color_.x), 4);
    in.read(reinterpret_cast<char*>(&color_.y), 4);
    in.read(reinterpret_cast<char*>(&color_.z), 4);
    bindPts_.resize((size_t)n * p);
    in.read(reinterpret_cast<char*>(bindPts_.data()), (std::streamsize)(bindPts_.size() * sizeof(Vector3)));
    if (!in) {
        fprintf(stderr, "STRANDS short read %s\n", path.c_str());
        bindPts_.clear();
        return false;
    }
    // Blender Curves export is Z-up; glTF / raylib model is Y-up (X, Y, Z)_b → (X, Z, -Y).
    // Detect: if points sit near Blender head height on Z and near 0 on Y, convert.
    {
        float yMin = 1e9f, yMax = -1e9f, zMin = 1e9f, zMax = -1e9f;
        for (const Vector3& q : bindPts_) {
            yMin = std::min(yMin, q.y); yMax = std::max(yMax, q.y);
            zMin = std::min(zMin, q.z); zMax = std::max(zMax, q.z);
        }
        const bool blenderZUp = (zMin > 1.0f && zMax < 3.5f && yMax < 0.6f && yMin > -0.8f);
        if (blenderZUp) {
            for (Vector3& q : bindPts_) {
                const float by = q.y, bz = q.z;
                q.y = bz;
                q.z = -by;
            }
            fprintf(stderr, "STRANDS converted Blender Z-up → Y-up\n");
        }
    }
    strandCount_ = (int)n;
    pts_ = (int)p;
    worldPts_.resize(bindPts_.size());
    headDelta_ = MatrixIdentity();

    // GL 4.3 SSBOs: bind-pose points + sim scratch (compute PBD/DER later)
    const unsigned bytes = (unsigned)(bindPts_.size() * sizeof(Vector3));
    ssboBind_ = rlLoadShaderBuffer(bytes, bindPts_.data(), RL_DYNAMIC_COPY);
    ssboSim_ = rlLoadShaderBuffer(bytes, bindPts_.data(), RL_DYNAMIC_COPY);

    shader_ = LoadShaderFromMemory(STRAND_VS, STRAND_FS);
    locView_ = GetShaderLocation(shader_, "viewPos");
    locKeyDir_ = GetShaderLocation(shader_, "keyDir");
    locKeyCol_ = GetShaderLocation(shader_, "keyCol");
    locFillDir_ = GetShaderLocation(shader_, "fillDir");
    locFillCol_ = GetShaderLocation(shader_, "fillCol");
    locRimDir_ = GetShaderLocation(shader_, "rimDir");
    locRimCol_ = GetShaderLocation(shader_, "rimCol");
    locAmbient_ = GetShaderLocation(shader_, "ambient");
    locColor_ = GetShaderLocation(shader_, "strandColor");
    mat_ = LoadMaterialDefault();
    mat_.shader = shader_;

    // Allocate expandable mesh (2 tris per segment, 6 verts)
    const int segs = strandCount_ * (pts_ - 1);
    const int vcount = segs * 6;
    mesh_ = {};
    mesh_.triangleCount = segs * 2;
    mesh_.vertexCount = vcount;
    mesh_.vertices = (float*)MemAlloc(vcount * 3 * (int)sizeof(float));
    mesh_.normals = (float*)MemAlloc(vcount * 3 * (int)sizeof(float));
    mesh_.texcoords = (float*)MemAlloc(vcount * 2 * (int)sizeof(float));
    mesh_.colors = (unsigned char*)MemAlloc(vcount * 4 * (int)sizeof(unsigned char));
    UploadMesh(&mesh_, true);
    meshReady_ = true;
    loaded_ = true;
    fprintf(stderr, "STRANDS loaded %s strands=%d pts=%d\n", path.c_str(), strandCount_, pts_);
    return true;
}

void HairStrands::setHead(const Transform& bindHead, const Transform& poseHead) {
    if (!loaded_) return;
    // Strand points are authored in model/world bind space. Until we have full bone-chain
    // globals, keep identity so hair stays on the head in the talk T-pose / idle.
    (void)bindHead;
    (void)poseHead;
    headDelta_ = MatrixIdentity();
}

void HairStrands::alignRootsToSkinnedMesh(const Model& model) {
    if (!loaded_ || strandCount_ <= 0 || pts_ <= 0) return;
    // Collect skinned scalp samples (upper head: Y > 1.55).
    std::vector<Vector3> scalp;
    scalp.reserve(8192);
    for (int m = 0; m < model.meshCount; m++) {
        const Mesh& mesh = model.meshes[m];
        const float* v = mesh.animVertices ? mesh.animVertices : mesh.vertices;
        if (!v) continue;
        for (int i = 0; i < mesh.vertexCount; i++) {
            const Vector3 p = {v[i * 3], v[i * 3 + 1], v[i * 3 + 2]};
            if (p.y > 1.55f) scalp.push_back(p);
        }
    }
    if (scalp.size() < 32) {
        fprintf(stderr, "STRANDS align: too few scalp verts (%zu)\n", scalp.size());
        return;
    }
    Vector3 meanOff = {0, 0, 0};
    int n = 0;
    const int step = std::max(1, strandCount_ / 400);
    for (int s = 0; s < strandCount_; s += step) {
        const Vector3 root = bindPts_[(size_t)s * pts_];
        float best = 1e9f;
        Vector3 nearest = root;
        for (const Vector3& p : scalp) {
            const float d = Vector3LengthSqr(Vector3Subtract(p, root));
            if (d < best) { best = d; nearest = p; }
        }
        // Onto surface + 1.5mm toward head center (down/back).
        Vector3 toCenter = Vector3Normalize(Vector3Subtract({0.f, 1.70f, 0.05f}, nearest));
        const Vector3 target = Vector3Add(nearest, Vector3Scale(toCenter, 0.0015f));
        meanOff = Vector3Add(meanOff, Vector3Subtract(target, root));
        n++;
    }
    if (n <= 0) return;
    meanOff = Vector3Scale(meanOff, 1.f / (float)n);
    for (Vector3& p : bindPts_) p = Vector3Add(p, meanOff);
    if (ssboBind_) {
        rlUpdateShaderBuffer(ssboBind_, bindPts_.data(), (unsigned)(bindPts_.size() * sizeof(Vector3)), 0);
        rlUpdateShaderBuffer(ssboSim_, bindPts_.data(), (unsigned)(bindPts_.size() * sizeof(Vector3)), 0);
    }
    fprintf(stderr, "STRANDS alignRoots offset=(%.4f,%.4f,%.4f) from %d roots / %zu scalp\n",
            meanOff.x, meanOff.y, meanOff.z, n, scalp.size());
}

void HairStrands::simulate(float /*dt*/) {
    if (!loaded_) return;
    // Hook for compute: rlEnableShader(computeProg_); rlBindShaderBuffer(ssboBind_, 0);
    // rlBindShaderBuffer(ssboSim_, 1); rlComputeShaderDispatch(...);
    // then glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);
    // v1: no dynamics yet — strands stay in bind shape, skinned by head in rebuildDrawMesh.
    (void)ssboBind_;
    (void)ssboSim_;
    (void)computeProg_;
}

void HairStrands::rebuildDrawMesh(const Camera3D& cam) const {
    if (!loaded_ || !meshReady_) return;
    const Vector3 eye = cam.position;
    float* V = mesh_.vertices;
    float* N = mesh_.normals;
    float* UV = mesh_.texcoords;
    unsigned char* C = mesh_.colors;
    int vi = 0;
    for (int s = 0; s < strandCount_; s++) {
        for (int i = 0; i < pts_; i++) {
            const Vector3 bp = bindPts_[(size_t)s * pts_ + i];
            worldPts_[(size_t)s * pts_ + i] = Vector3Transform(bp, headDelta_);
        }
        for (int i = 0; i < pts_ - 1; i++) {
            const Vector3 a = worldPts_[(size_t)s * pts_ + i];
            const Vector3 b = worldPts_[(size_t)s * pts_ + i + 1];
            Vector3 tang = Vector3Subtract(b, a);
            if (Vector3LengthSqr(tang) < 1e-12f) tang = {0, 0, 1};
            else tang = Vector3Normalize(tang);
            const Vector3 mid = Vector3Scale(Vector3Add(a, b), 0.5f);
            Vector3 toEye = Vector3Subtract(eye, mid);
            Vector3 side = Vector3CrossProduct(tang, toEye);
            if (Vector3LengthSqr(side) < 1e-12f) side = Vector3CrossProduct(tang, {0, 1, 0});
            side = Vector3Normalize(side);
            const float t0 = (float)i / (float)(pts_ - 1);
            const float t1 = (float)(i + 1) / (float)(pts_ - 1);
            // Authored Curves radius only — no game thicken (was chunky tubes).
            const float r0 = rootR_ * (1.f - t0) + tipR_ * t0;
            const float r1 = rootR_ * (1.f - t1) + tipR_ * t1;
            const Vector3 p00 = Vector3Add(a, Vector3Scale(side, -r0));
            const Vector3 p01 = Vector3Add(a, Vector3Scale(side, r0));
            const Vector3 p10 = Vector3Add(b, Vector3Scale(side, -r1));
            const Vector3 p11 = Vector3Add(b, Vector3Scale(side, r1));
            const Vector3 nrm = Vector3Normalize(toEye);
            const Vector3 verts[6] = {p00, p01, p11, p00, p11, p10};
            const float uvs[6][2] = {{0, t0}, {1, t0}, {1, t1}, {0, t0}, {1, t1}, {0, t1}};
            for (int k = 0; k < 6; k++) {
                V[vi * 3] = verts[k].x;
                V[vi * 3 + 1] = verts[k].y;
                V[vi * 3 + 2] = verts[k].z;
                N[vi * 3] = nrm.x;
                N[vi * 3 + 1] = nrm.y;
                N[vi * 3 + 2] = nrm.z;
                UV[vi * 2] = uvs[k][0];
                UV[vi * 2 + 1] = uvs[k][1];
                C[vi * 4] = C[vi * 4 + 1] = C[vi * 4 + 2] = 255;
                C[vi * 4 + 3] = (unsigned char)(220 - (int)(40 * t0));
                vi++;
            }
        }
    }
    UpdateMeshBuffer(mesh_, 0, mesh_.vertices, mesh_.vertexCount * 3 * (int)sizeof(float), 0);
    UpdateMeshBuffer(mesh_, 2, mesh_.normals, mesh_.vertexCount * 3 * (int)sizeof(float), 0);
    UpdateMeshBuffer(mesh_, 1, mesh_.texcoords, mesh_.vertexCount * 2 * (int)sizeof(float), 0);
    UpdateMeshBuffer(mesh_, 3, mesh_.colors, mesh_.vertexCount * 4 * (int)sizeof(unsigned char), 0);
}

void HairStrands::draw(const Camera3D& cam, const Vector3& keyDir, const Vector3& keyCol, const Vector3& fillDir,
                       const Vector3& fillCol, const Vector3& rimDir, const Vector3& rimCol, const Vector3& ambient) const {
    if (!loaded_ || !meshReady_) return;
    // Caller must rlDrawRenderBatchActive() first so raylib's opaque batch is flushed.
    rebuildDrawMesh(cam);
    SetShaderValue(shader_, locView_, &cam.position, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader_, locKeyDir_, &keyDir, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader_, locKeyCol_, &keyCol, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader_, locFillDir_, &fillDir, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader_, locFillCol_, &fillCol, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader_, locRimDir_, &rimDir, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader_, locRimCol_, &rimCol, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader_, locAmbient_, &ambient, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader_, locColor_, &color_, SHADER_UNIFORM_VEC3);
    rlDisableBackfaceCulling();
    BeginBlendMode(BLEND_ALPHA);
    DrawMesh(mesh_, mat_, MatrixIdentity());
    EndBlendMode();
    rlEnableBackfaceCulling();
    rlDrawRenderBatchActive();   // flush hair tris; rlgl unbinds VAO
}
