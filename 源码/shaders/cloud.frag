#version 450
#include "common.glsl"
layout(location = 0) in vec3 worldPosition;
layout(location = 1) in vec3 worldNormal;
layout(location = 2) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 1) uniform sampler2D transmittanceLut;
layout(set = 0, binding = 7) uniform sampler3D cloudBaseTex;
layout(set = 0, binding = 8) uniform sampler3D cloudDetailTex;
layout(set = 0, binding = 9) uniform sampler2D cloudCoverageTex;

vec3 rotateY(vec3 v, float a) {
    float c = cos(a), s = sin(a);
    return vec3(c * v.x + s * v.z, v.y, -s * v.x + c * v.z);
}
vec3 rotateX(vec3 v, float a) {
    float c = cos(a), s = sin(a);
    return vec3(v.x, c * v.y - s * v.z, s * v.y + c * v.z);
}

// Returns extinction per meter. Most of the globe is clear; clouds appear in
// sparse regions and are shaped into filaments/bands by a ridge of anisotropically
// stretched noise rather than broad blobs.
float cloudLayer(vec3 p, float height, float time) {
    vec3 n = normalize(p - camera.planetCenter);
    // Convert the world ray direction into the planet's rotated local frame so
    // cloud systems follow the globe, then add the deck's own slower drift so
    // they are never locked rigidly to the surface.
    n = rotateY(rotateX(n, -camera.earthPitch), -camera.earthYaw);
    n = rotateY(n, time * 0.02);
    vec3 volumeUv = n * 0.5 + 0.5;
    vec3 wind = vec3(time * 0.003, time * 0.0013, time * 0.0017);
    float base    = texture(cloudBaseTex,   fract(volumeUv * 1.7 + wind)).r;
    float detail  = texture(cloudDetailTex, fract(volumeUv * 5.0 - wind * 2.0)).r;
    vec2 mapUv = vec2(atan(n.z, n.x) / (2.0 * PI) + 0.5, 0.5 - asin(clamp(n.y, -1.0, 1.0)) / PI);
    float mapCoverage = dot(texture(cloudCoverageTex, mapUv).rgb, vec3(0.333333));

    // Where cloud systems can exist at all: sparse, gated by the coverage map.
    float systems = smoothstep(0.40, 0.66, base * 0.65 + detail * 0.35);
    float mask = smoothstep(0.18, 0.52, mapCoverage);
    float presence = systems * mask;

    // Filament shape: a domain-warped, only mildly anisotropic ridge. The old
    // 7x y-stretch aligned every ridge with latitude, which produced the hard
    // horizontal light/dark stripes seen near the limb. The warp bends the
    // streaks into irregular curves while keeping a mostly linear character.
    float warp = texture(cloudDetailTex, volumeUv * 3.1 + wind * 1.7).r - 0.5;
    vec3 filamentUv = vec3(volumeUv.x * 1.6 + warp * 0.24,
                           volumeUv.y * 2.3 + warp * 0.11,
                           volumeUv.z * 1.6 - warp * 0.24) - wind;
    float streak = texture(cloudBaseTex, filamentUv).r;
    float ridge = pow(clamp(1.0 - abs(streak * 2.0 - 1.0), 0.0, 1.0), 2.0);
    // Blend a little detail back in so the streak is not a pure hard line.
    ridge = mix(ridge, detail, 0.22);

    // Mostly ridge-driven: thin bright lines with only a faint diffuse floor.
    float coverage = presence * (0.12 + 0.88 * ridge);

    // Single smooth vertical envelope. Two overlapping decks used to create a
    // second density peak along the ray, which read as stacked bright bands.
    float vertical = smoothstep(0.0, 0.10, height) * (1.0 - smoothstep(0.72, 0.98, height));

    return coverage * vertical * (0.55 + 0.75 * base);
}

// Sample animated 3D noise inside the cloud shell and integrate density toward the eye.
void main() {
    vec3 ro = camera.cameraPosition;
    vec3 rd = normalize(worldPosition - ro);
    vec2 outer = sphereInterval(ro, rd, camera.cloudTop);
    vec2 inner = sphereInterval(ro, rd, camera.cloudBottom);
    float t0 = max(outer.x, 0.0);
    float t1 = outer.y;
    if (inner.x > t0 && inner.x < t1) t1 = inner.x;
    else if (inner.y > t0 && inner.y < t1) t1 = inner.y;
    if (t1 <= t0) discard;
    vec3 color = vec3(0.0);
    float transmittance = 1.0;
    const int STEPS = 64;
    float stepLength = (t1 - t0) / float(STEPS);
    for (int i = 0; i < STEPS; ++i) {
        float t = t0 + (float(i) + 0.5) * stepLength;
        vec3 p = ro + rd * t;
        float h = (length(p - camera.planetCenter) - camera.cloudBottom) / max(camera.cloudTop - camera.cloudBottom, 1.0);
        float density = cloudLayer(p, h, camera.time);
        vec3 L = normalize(camera.sunDirection);
        vec3 localUp = normalize(p - camera.planetCenter);
        float altitude = clamp((length(p - camera.planetCenter) - camera.planetRadius) /
                             max(camera.atmosphereRadius - camera.planetRadius, 1.0), 0.0, 1.0);
        vec3 sunT = texture(transmittanceLut, vec2(saturate(dot(localUp, L) * 0.5 + 0.5), altitude)).rgb;
        float light = (0.35 + 0.65 * smoothstep(-0.25, 0.55, dot(localUp, L))) *
                      (0.55 + 0.45 * dot(sunT, vec3(0.3333)));
        float viewLight = 0.75 + 0.25 * pow(max(dot(-rd, L), 0.0), 2.0);
        float extinction = density * stepLength * 9.0e-5;
        float alpha = 1.0 - exp(-extinction);
        // Vertical light gradient: sunlit tops are bright, embedded bases are
        // grey-blue. This makes thickness readable even at similar alpha.
        vec3 cloudTint = mix(vec3(0.62, 0.70, 0.82), vec3(1.0, 0.99, 0.97),
                             smoothstep(0.10, 0.85, h));
        color += transmittance * alpha * cloudTint * light * viewLight;
        transmittance *= exp(-extinction * 1.15);
        if (transmittance < 0.01) break;
    }
    float alpha = clamp(1.0 - transmittance, 0.0, 0.82);
    outColor = vec4(color / max(alpha, 1.0e-4), alpha);
}
