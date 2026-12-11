// Shadow mapping for the dynamic objects (characters and vehicles).
//
// The retail engine has no depth map: for each shadow it moves the .6ds proxy
// mesh's parts with the actor's frames, rasterizes their silhouette into a
// small texture in software and projects that texture onto the ground. The
// proxy is a separate, low-poly model, so a custom character or car gets a
// shadow of the stock model, and the software rasterizer's rounding shows as
// flicker on new hardware.
//
// This module keeps the engine's shadow object, its light, its box and its
// projected receiver pass, and replaces only what the mask holds: the real
// skinned / rigid geometry of the caster is rendered from the light's view
// into a depth-tested render target with D3D8, at a resolution the INI picks,
// and that texture takes the place of the engine's mask texture. Turning it
// off in the INI leaves every step to the engine.

#pragma once

#include <windows.h>
#include <d3d8.h>

namespace m4w {

// Reads [Shadows] from the .ini next to the .asi (module's path).
void ShadowInit(HMODULE module);

// True when the INI asks for the shadow maps. asi.cpp hooks nothing when it is
// false, so the vanilla path stays untouched.
bool ShadowEnabled();

// The engine's IDirect3DDevice8 global. Called once, before any hook is
// installed; the device itself appears when IGraph::Init runs.
void ShadowSetDevice(IDirect3DDevice8 **device);

// The engine's current camera (render.cpp's pCurrentCamera). Called once with
// the pointer's address; the camera itself appears once a scene is rendered.
void ShadowSetCamera(void **camera);

// Called after I3D_shadow::Prepare. Renders the caster's real geometry into the
// shadow's mask texture, in the light-space box the engine set up.
void ShadowAfterPrepare(void *shadow);

void ShadowShutdown();

} // namespace m4w
