// Quick window: load Mixamo hipoly + strand bin, idle close-up. Esc / close to quit.
// Build: part of shooter cmake as talk_strands_preview (optional).
#include "../talking_character.hpp"
#include "raylib.h"
#include <cstdio>
#include <string>

int main() {
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE);
    InitWindow(1280, 720, "Stacy strands preview");
    SetTargetFPS(60);
    if (!IsAudioDeviceReady()) InitAudioDevice();

    const char* root = "assets/characters/stacy/";
    // Prefer next to exe after POST_BUILD copy
    // Prefer clean face graft (not broken subdiv hipoly).
    std::string glb = std::string(root) + "stacy_mixamo.glb";
    if (!FileExists(glb.c_str())) glb = std::string(root) + "stacy_mixamo_hipoly.glb";
    std::string vis = "assets/voice/stacy_intro.visemes.json";
    std::string voice = "assets/voice/stacy_intro.ogg";
    if (!FileExists(glb.c_str())) {
        fprintf(stderr, "missing %s — run from out/windows-ninja after build\n", glb.c_str());
        return 1;
    }

    TalkingCharacter talk;
    if (!talk.load(glb, vis, voice)) {
        fprintf(stderr, "TalkingCharacter load failed\n");
        return 1;
    }
    talk.start(8.f);   // long idle so you can inspect hair / face

    while (!WindowShouldClose()) {
        talk.update(GetFrameTime());
        BeginDrawing();
        ClearBackground({32, 34, 40, 255});
        talk.draw();
        DrawText("Stacy strands preview — Esc quit", 16, 16, 20, RAYWHITE);
        DrawFPS(16, 44);
        EndDrawing();
    }
    talk.unload();
    CloseWindow();
    return 0;
}
