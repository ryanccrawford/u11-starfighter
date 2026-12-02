#pragma once
// Platform / quality tiers. Include this first in any file that branches on the target.
//
//   U11_TABLET  Doogee U11 (Linux ARM64, X11): the low-end tier. Smaller LOD models, no glass/chrome,
//               ellipse ground shadows. NOT defined on Android even though Android is also aarch64.
//   U11_HQ      Windows and Android: the full-quality tier (glass canopy / chrome, silhouette shadows,
//               MSAA + vsync + FPS options through pc_display, anisotropic filtering).
//   U11_EVDEV   Linux builds that read raw touch from /dev/input (the tablet). Not Android.
//
// Android also swaps desktop GLSL 330 for GLSL ES 3.00 (see platform_android.cpp).

#if defined(U11_TABLET) && !defined(__ANDROID__)
#define U11_TABLET 1
#endif

#if defined(__linux__) && !defined(__ANDROID__)
#define U11_EVDEV 1
#endif

#if defined(_WIN32) || defined(__ANDROID__)
#define U11_HQ 1
#endif

#if defined(__ANDROID__)
#include "raylib.h"

// Desktop shaders are authored as "#version 330". Every LoadShaderFromMemory call goes through this shim,
// which rewrites them to "#version 300 es" (precision statements, no uniform initialisers) and applies the
// stripped uniform defaults after linking.
Shader u11LoadShaderFromMemory(const char* vsCode, const char* fsCode);
#define LoadShaderFromMemory u11LoadShaderFromMemory

// Before InitWindow: working directory = the app's external files dir (assets are pushed there with adb)
// and raylib's file loaders are pointed at it (raylib otherwise reads relative paths from the APK).
void u11AndroidInit();
// After InitWindow: asks the compositor for the display's highest refresh rate.
void u11AndroidWindowReady();
// True once <external files dir>/assets is present. main() shows an instruction screen until then.
bool u11AndroidAssetsPresent();
const char* u11AndroidFilesDir();
#endif
