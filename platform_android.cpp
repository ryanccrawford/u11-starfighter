// Android-only glue: GLSL ES shader rewriting, asset directory, refresh-rate hint.
#if defined(__ANDROID__)

#include "platform.hpp"
#undef LoadShaderFromMemory   // this file calls the real raylib function
#include "raylib.h"

#include <GLES3/gl3.h>
#include <android/log.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#include <android_native_app_glue.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" struct android_app* GetAndroidApp(void);   // defined by raylib's Android platform, not in raylib.h

// raylib 5.5's ES3 path (rlActiveDrawBuffers) calls the ES2 extension name; ES3 has it as glDrawBuffers.
extern "C" __attribute__((visibility("default"))) void glDrawBuffersEXT(GLsizei n, const GLenum* bufs) { glDrawBuffers(n, bufs); }

namespace {

// ---------------------------------------------------------------- GLSL 330 -> GLSL ES 3.00
struct UniformDefault { std::string name, type; std::vector<float> values; };

bool isIdent(char c) { return std::isalnum((unsigned char)c) || c == '_'; }

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) a++;
    while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

// Numbers in "vec3(-0.45, 0.8, 0.35)" or "1.0"; identifiers such as the 3 in vec3 are skipped.
std::vector<float> parseNumbers(const std::string& s) {
    std::vector<float> out;
    for (size_t i = 0; i < s.size();) {
        const char c = s[i];
        if (std::isalpha((unsigned char)c) || c == '_') { while (i < s.size() && isIdent(s[i])) i++; continue; }
        if (std::isdigit((unsigned char)c) || c == '.' || ((c == '-' || c == '+') && i + 1 < s.size() &&
                                                           (std::isdigit((unsigned char)s[i + 1]) || s[i + 1] == '.'))) {
            char* end = nullptr;
            const float v = std::strtof(s.c_str() + i, &end);
            if (end && end > s.c_str() + i) { out.push_back(v); i = (size_t)(end - s.c_str()); continue; }
        }
        i++;
    }
    return out;
}

// GLSL ES 3.00 (4.3.5) forbids initialisers on uniforms. "uniform float a = 1.0, b;" becomes
// "uniform float a, b;" and the values are re-applied with SetShaderValue after linking.
std::string stripUniformInitialisers(const std::string& src, std::vector<UniformDefault>& defaults) {
    std::string out;
    size_t i = 0;
    while (i < src.size()) {
        if (src.compare(i, 2, "//") == 0) {   // copy line comments verbatim ("uniform" may appear in prose)
            size_t e = src.find('\n', i);
            if (e == std::string::npos) e = src.size();
            out.append(src, i, e - i);
            i = e;
            continue;
        }
        if (src.compare(i, 2, "/*") == 0) {
            size_t e = src.find("*/", i + 2);
            e = (e == std::string::npos) ? src.size() : e + 2;
            out.append(src, i, e - i);
            i = e;
            continue;
        }
        const bool atWord = (i == 0 || !isIdent(src[i - 1])) && src.compare(i, 7, "uniform") == 0 &&
                            (i + 7 < src.size() && !isIdent(src[i + 7]));
        if (!atWord) { out += src[i++]; continue; }
        size_t end = i;
        int depth = 0;
        while (end < src.size() && !(src[end] == ';' && depth == 0)) {
            if (src[end] == '(') depth++;
            else if (src[end] == ')') depth--;
            end++;
        }
        const std::string stmt = src.substr(i + 7, end - (i + 7));   // after "uniform"
        // type = first identifier that is not a precision qualifier
        size_t p = 0;
        std::string type;
        while (p < stmt.size()) {
            while (p < stmt.size() && std::isspace((unsigned char)stmt[p])) p++;
            size_t q = p;
            while (q < stmt.size() && isIdent(stmt[q])) q++;
            const std::string w = stmt.substr(p, q - p);
            p = q;
            if (w == "highp" || w == "mediump" || w == "lowp") continue;
            type = w;
            break;
        }
        // declarators, split on commas outside parentheses
        std::vector<std::string> decls;
        std::string cur;
        depth = 0;
        for (size_t k = p; k < stmt.size(); k++) {
            const char c = stmt[k];
            if (c == '(') depth++;
            else if (c == ')') depth--;
            if (c == ',' && depth == 0) { decls.push_back(cur); cur.clear(); }
            else cur += c;
        }
        decls.push_back(cur);
        std::string rebuilt = "uniform " + type + " ";
        for (size_t d = 0; d < decls.size(); d++) {
            const size_t eq = decls[d].find('=');
            std::string name = trim(eq == std::string::npos ? decls[d] : decls[d].substr(0, eq));
            if (eq != std::string::npos) defaults.push_back({name, type, parseNumbers(decls[d].substr(eq + 1))});
            rebuilt += (d ? ", " : "") + name;
        }
        out += rebuilt;
        i = end;   // the ';' is copied by the main loop
    }
    return out;
}

std::string toGlslEs(const char* code, std::vector<UniformDefault>& defaults) {
    std::string s = code ? code : "";
    const size_t v = s.find("#version");
    if (v != std::string::npos) {
        size_t e = s.find('\n', v);
        if (e == std::string::npos) e = s.size();
        // everything the desktop shaders rely on by default: highp floats / ints / samplers in both stages
        s.replace(v, e - v,
                  "#version 300 es\n"
                  "precision highp float;\n"
                  "precision highp int;\n"
                  "precision highp sampler2D;\n"
                  "precision highp samplerCube;");
    }
    return stripUniformInitialisers(s, defaults);
}

// ---------------------------------------------------------------- file loading
// raylib's Android fopen() reads relative paths from the APK (or internalDataPath). The game's assets are
// pushed to the external files dir, which is also the working directory, so plain fopen() is what we want.
unsigned char* loadFileData(const char* fileName, int* dataSize) {
    *dataSize = 0;
    FILE* f = std::fopen(fileName, "rb");
    if (!f) return nullptr;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n <= 0) { std::fclose(f); return nullptr; }
    auto* data = (unsigned char*)std::malloc((size_t)n);
    if (data && std::fread(data, 1, (size_t)n, f) == (size_t)n) *dataSize = (int)n;
    else { std::free(data); data = nullptr; }
    std::fclose(f);
    return data;
}

char* loadFileText(const char* fileName) {
    int n = 0;
    unsigned char* d = loadFileData(fileName, &n);
    if (!d) return nullptr;
    char* t = (char*)std::realloc(d, (size_t)n + 1);
    if (!t) { std::free(d); return nullptr; }
    t[n] = '\0';
    return t;
}

std::string gFilesDir;

// The game logs with fprintf(stderr, ...) (FPS line, load results, shader errors). Android drops stderr,
// so pipe it into logcat under the tag "u11".
int gLogPipe[2] = {-1, -1};
void* logPump(void*) {
    char buf[1024];
    std::string line;
    ssize_t n;
    while ((n = read(gLogPipe[0], buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < n; i++) {
            if (buf[i] == '\n') { __android_log_write(ANDROID_LOG_INFO, "u11", line.c_str()); line.clear(); }
            else line += buf[i];
        }
    }
    return nullptr;
}
void redirectStderrToLogcat() {
    if (gLogPipe[0] >= 0 || pipe(gLogPipe) != 0) return;
    setvbuf(stderr, nullptr, _IOLBF, 0);
    dup2(gLogPipe[1], STDERR_FILENO);
    pthread_t t;
    pthread_create(&t, nullptr, logPump, nullptr);
    pthread_detach(t);
}

}  // namespace

Shader u11LoadShaderFromMemory(const char* vsCode, const char* fsCode) {
    std::vector<UniformDefault> defaults;
    const std::string vs = toGlslEs(vsCode, defaults);
    const std::string fs = toGlslEs(fsCode, defaults);
    Shader sh = LoadShaderFromMemory(vsCode ? vs.c_str() : nullptr, fsCode ? fs.c_str() : nullptr);
    if (sh.id == 0) return sh;
    for (const UniformDefault& d : defaults) {
        const int loc = GetShaderLocation(sh, d.name.c_str());
        if (loc < 0 || d.values.empty()) continue;
        if (d.type == "float") SetShaderValue(sh, loc, d.values.data(), SHADER_UNIFORM_FLOAT);
        else if (d.type == "vec2" && d.values.size() >= 2) SetShaderValue(sh, loc, d.values.data(), SHADER_UNIFORM_VEC2);
        else if (d.type == "vec3" && d.values.size() >= 3) SetShaderValue(sh, loc, d.values.data(), SHADER_UNIFORM_VEC3);
        else if (d.type == "vec4" && d.values.size() >= 4) SetShaderValue(sh, loc, d.values.data(), SHADER_UNIFORM_VEC4);
        else if (d.type == "int") { const int iv = (int)d.values[0]; SetShaderValue(sh, loc, &iv, SHADER_UNIFORM_INT); }
    }
    return sh;
}

void u11AndroidInit() {
    redirectStderrToLogcat();
    android_app* app = GetAndroidApp();
    if (!app || !app->activity) return;
    const char* ext = app->activity->externalDataPath;
    const char* internal = app->activity->internalDataPath;
    if (internal && *internal) {
        // Shell-pushed files under Android/data can be unreadable by the app on some devices (EACCES);
        // the push script also stages a copy in private internal storage via run-as, which always works.
        const std::string probe = std::string(internal) + "/assets/campaign.json";
        struct stat st;
        if (stat(probe.c_str(), &st) == 0) ext = internal;
    }
    if (ext && *ext) {
        gFilesDir = ext;
        if (chdir(ext) != 0) __android_log_print(ANDROID_LOG_ERROR, "u11", "chdir(%s) failed", ext);
    }
    SetLoadFileDataCallback(loadFileData);
    SetLoadFileTextCallback(loadFileText);
    __android_log_print(ANDROID_LOG_INFO, "u11", "files dir: %s", gFilesDir.c_str());
}

void u11AndroidWindowReady() {
    android_app* app = GetAndroidApp();
    if (!app || !app->window) return;
    // Pixel panels run LTPO 1-120 Hz; without a hint the system may pick 60 for a game surface.
    if (__builtin_available(android 30, *))
        ANativeWindow_setFrameRate(app->window, 120.f, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT);
}

bool u11AndroidAssetsPresent() {
    struct stat st;
    // A real binary asset, not just the small tracked json (a half-pushed folder must not count as present).
    const bool glb = stat("assets/models/player_starfighter.glb", &st) == 0;
    const int e1 = errno;
    const bool json = stat("assets/campaign.json", &st) == 0;
    if (!(glb && json)) {
        char cwd[512] = {0};
        if (!getcwd(cwd, sizeof(cwd) - 1)) cwd[0] = 0;
        __android_log_print(ANDROID_LOG_ERROR, "u11", "assets missing: glb=%d json=%d errno=%d (%s) cwd=%s",
                            (int)glb, (int)json, e1, strerror(e1), cwd);
    }
    return glb && json;
}

const char* u11AndroidFilesDir() { return gFilesDir.c_str(); }

#endif  // __ANDROID__
