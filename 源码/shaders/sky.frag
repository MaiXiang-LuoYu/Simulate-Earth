#version 450
#include "common.glsl"
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 10) uniform samplerCube stars;

vec3 rotateY(vec3 v, float a) {
    float c = cos(a), s = sin(a);
    return vec3(c * v.x + s * v.z, v.y, -s * v.x + c * v.z);
}

float hash31(vec3 p) { return fract(sin(dot(p, vec3(127.1, 311.7, 74.7))) * 43758.5453); }

// A stable per-star twinkle: each direction cell gets its own phase and speed.
// Star pixels are written straight to an sRGB swapchain and clip to white, so
// the dim phase must drop close to zero (a gentle dip leaves saturated cores
// pure white). Deep dim phases + short bright flares on most stars make the
// flicker obvious; faint galaxy haze stays gated out so the sky never pulses.
// This only modulates existing HDR star pixels — it never creates new blobs.
float twinkleFactor(vec3 dir, float lum, float t) {
    vec3 cell = floor(dir * 350.0);
    float h = hash31(cell);
    float selected = step(0.28, h);                         // ~70% of stars
    float phase = hash31(cell + 17.0) * 6.2831853;
    float speed = 1.5 + hash31(cell + 41.0) * 4.2;          // 1.5 .. 5.7 rad/s
    float s1 = sin(t * speed + phase);
    float s2 = sin(t * speed * 2.13 + phase * 1.7);
    float s3 = sin(t * speed * 0.53 + phase * 2.9);
    float wave = 0.55 * s1 + 0.30 * s2 + 0.15 * s3;         // irregular, non-looping
    float pulse = pow(clamp(0.5 + 0.5 * wave, 0.0, 1.0), 2.2);
    float factor = 0.06 + 2.54 * pulse;                     // 0.06 .. 2.60
    // A few stars throw an occasional sharp flare on top.
    float flareSel = step(0.87, hash31(cell + 91.0));
    float flare = pow(max(sin(t * speed * 0.7 + phase * 3.1), 0.0), 12.0);
    factor += flareSel * flare * 1.5;
    float pointness = smoothstep(0.02, 0.10, lum);          // skip faint haze
    return mix(1.0, factor, selected * pointness);
}

void main() {
    vec2 ndc = vUv * 2.0 - 1.0;
    vec3 cameraDirection = normalize(vec3(ndc.x, -ndc.y, 1.0));
    vec3 direction = normalize(transpose(mat3(camera.view)) * cameraDirection);
    // The camera orbit already sweeps the sky; counter-rotate the sampling
    // direction so the star field drifts noticeably slower than the planet.
    vec3 skyDirection = rotateY(direction, camera.starRotation);
    vec3 hdrStars = textureLod(stars, skyDirection, 0.0).rgb * 1.2;
    float starLum = dot(hdrStars, vec3(0.2126, 0.7152, 0.0722));
    hdrStars *= twinkleFactor(skyDirection, starLum, camera.time);
    vec3 space = vec3(0.00005, 0.00008, 0.00025) * (0.75 + 0.25 * max(skyDirection.y, 0.0));
    // Star sizes already come from the HDR cubemap; no extra procedural blobs.
    outColor = vec4(space + hdrStars, 1.0);
}
