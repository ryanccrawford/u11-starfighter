#pragma once
// GPU side of the Level 6 chunked ground (planet_terrain.hpp): background worker threads build
// chunk data ahead of the scroll, the render thread uploads a few per frame and draws terrain,
// blob shadows and batched props (one draw per chunk each) lit by the single sun.
#include "raylib.h"
#include "planet_terrain.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

// t423 (PC): Ryan's shadow tuner values (his tuner JSON, t423). Names are the tuner's JSON keys.
namespace silk {
constexpr float softnessHigh = 0.07f, softnessLow = 0.07f, maxAlphaHigh = 1.0f, maxAlphaLow = 0.54f;
constexpr float softClampMin = 0.05f, softClampMax = 0.8f;
constexpr float silBlurScale = 0.08f, silSizeMul = 0.5f;          // silBlurTaps 1 = one ring of 8 taps (+ centre)
constexpr float offsetPxPer1080 = 254.f, offsetBase = 1.52f, offsetSlope = 0.99f, offsetMin = 0.6f, offsetMax = 1.f;
constexpr float overheadRatioRef = 0.35f, overheadMin = 0.3f, upLMin = 0.21f, anchorMinRayDown = -1.f;
// playerSizeWorld 8 (game 2.571): shadow-only size factor. In the tuner's silhouette mode it scales the shadow frame
// and the edge blur; the silhouette's size on the ground comes from the model and the factors below.
constexpr float shadowSizeK = 8.f / 2.571f;
constexpr float casterRadiusPxK = 0.34f, sizeBase = 1.5f, sizeSlope = 0.3f, sizeMinScale = 0.7f, sizeMaxScale = 0.67f, stretch = 1.f;
constexpr float gapRange = 1.5f, gap0Offset = 0.f;
constexpr float softSlope = 0.45f, softMin = 0.55f, softMax = 1.45f;
constexpr float darkBase = 0.85f, darkSlope = 0.15f, darkMin = 0.48f, darkMax = 0.4f;   // min > max: Clamp gives darkMax (as the tuner did)
constexpr float climbStart = 6.f, climbRange = 14.f, sunFadeLo = -0.02f, sunFadeRange = 0.22f;
constexpr float localGapBlend = 0.22f;   // blur / darkness partly from the ground height under each part of the shadow
constexpr float tileExtent = 2.5f;       // atlas tile half-width in craft half-sizes (room for a low sun)
}

class PlanetRenderer {
public:
    struct Stats { int chunks = 0, cached = 0, pending = 0, terrainTris = 0, propTris = 0, shadowQuads = 0, draws = 0; float dMin = 0, dMax = 0; };
    ~PlanetRenderer() { shutdown(); }
    bool init(const planet::Params& p, int workers);
    void shutdown();
    bool ready() const { return inited_; }
    const planet::Params& params() const { return p_; }
    // World rectangle wanted (x0..x1, z0..z1): missing chunks are queued nearest-first; chunks well
    // outside it are recycled (their textures are reused).
    void request(float x0, float x1, float z0, float z1);
    void pump(int maxUploads);
    void setLight(Vector3 toSun, float amb);
    // Inside BeginMode3D. Chunk (cx,cz) is drawn at ground (cx*C, base, cz*C + scroll), then `layer`.
    void draw(const Matrix& layer, float base, float scroll, float x0, float x1, float z0, float z1,
              Vector3 eye, float propFar);
    bool covered(float x0, float x1, float z0, float z1) const;  // every chunk of the rect resident
    // Dynamic player/enemy shadows: height-sampled so they sit on the terrain, kept near the craft on screen.
    // quality 0 = off, 1 = low (one quad), 2 = high (conforming grid). Caster positions are world-space.
    // t416: placed under the craft as seen through `cam`, nudged up to ~1 inch of screen away from the sun;
    // size / sharpness / darkness follow the gap to the terrain directly below (ridges: bigger, sharper, nearer).
    // t423 (PC): ship-silhouette shadows. `sil` casters have a tile in the silhouette atlas (Render3D renders
    // each caster's own model projected along the sun into it): tu, tv, ts = tile corner + size in atlas uv,
    // E = half-width of the tile in model units, sizeWorld = sizePx * wpl. Grounded casters (ground guns) are
    // drawn at their base (gx, gz + scroll) at true size, with no screen offset.
    struct CraftCaster {
        Vector3 world; float radius;
        bool sil = false, grounded = false;
        float tu = 0, tv = 0, ts = 0, E = 1, sizeWorld = 0, gx = 0, gz = 0;
    };
    void drawCraftShadows(const Matrix& layer, float base, float scroll, Vector3 toSun, const Camera3D& cam,
                          const CraftCaster* casters, int count, int quality);
    void setSilhouetteAtlas(Texture2D t) { silAtlas_ = t; }   // t423 (PC); id 0 = ellipse shadows
    Stats stats;
private:
    struct Gpu {
        int cx = 0, cz = 0;
        Mesh terrain{}, props{}, shadows{};
        Texture2D alb{}, nrm{};
        bool hasProps = false, hasShadows = false;
        int terrainTris = 0, propTris = 0, shadowQuads = 0;
        float minH = 0, maxH = 0;
    };
    static long key(int cx, int cz) { return ((long)cx << 20) ^ (long)(cz & 0xFFFFF); }
    void worker();
    void release(Gpu& g);
    planet::Params p_{};
    bool inited_ = false;
    Shader terrainSh_{}, propSh_{}, shadowSh_{}, craftShadowSh_{};
    Material terrainMat_{}, propMat_{}, shadowMat_{}, craftShadowMat_{};
    int csLocSoft_ = -1;
    Texture2D silAtlas_{};                 // t423 (PC): Render3D's silhouette atlas (not owned)
    Shader silShadowSh_{}; Material silShadowMat_{};
    void drawSilShadows(const Matrix& layer, float base, float scroll, Vector3 toSun, const Camera3D& cam,
                        const CraftCaster* casters, int count, int quality);
    Texture2D detail_{};
    int tLocOrigin_ = -1, tLocSun_ = -1, tLocAmb_ = -1, pLocSun_ = -1, pLocAmb_ = -1, sLocSun_ = -1;
    std::map<long, Gpu> chunks_;
    std::vector<std::pair<Texture2D, Texture2D>> texPool_;
    // worker side
    std::vector<std::thread> threads_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::pair<int, int>> queue_;
    std::set<long> queued_;                       // queued or being built
    std::vector<std::unique_ptr<planet::ChunkData>> done_;
    bool quit_ = false;
    float rx0_ = 0, rx1_ = 0, rz0_ = 0, rz1_ = 0; bool haveReq_ = false;
};
