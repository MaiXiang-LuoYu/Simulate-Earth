#version 450
#include "common.glsl"
layout(location = 0) in vec3 worldPosition;
layout(location = 1) in vec3 worldNormal;
layout(location = 2) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 1) uniform sampler2D transmittanceLut;
layout(set = 0, binding = 7) uniform sampler3D cloudBaseTex;
layout(set = 0, binding = 8) uniform sampler3D cloudDetailTex;
layout(set = 0, binding = 11) uniform sampler3D cloudBakedTex;

const int STEPS = 64;

// Everything that only changes once per frame. Building this per pixel instead
// of per ray step removes four trig calls and a normalization from all 64
// iterations.
struct CloudFrame {
    mat3 rotation;      // world direction -> cloud deck frame
    vec3 wind;
    vec3 sunDirection;
};

mat3 rotationX(float a) {
    float c = cos(a), s = sin(a);
    return mat3(vec3(1.0, 0.0, 0.0), vec3(0.0, c, s), vec3(0.0, -s, c));
}
mat3 rotationY(float a) {
    float c = cos(a), s = sin(a);
    return mat3(vec3(c, 0.0, -s), vec3(0.0, 1.0, 0.0), vec3(s, 0.0, c));
}

float altitudeOf(vec3 p) {
    return clamp((length(p - camera.planetCenter) - camera.planetRadius) /
                 max(camera.atmosphereRadius - camera.planetRadius, 1.0), 0.0, 1.0);
}

// Returns extinction per meter. Most of the globe is clear; clouds appear in
// sparse regions and are shaped into filaments by a domain-warped ridge.
float cloudDensity(vec3 p, float height, CloudFrame f) {
    vec3 n = f.rotation * normalize(p - camera.planetCenter);
    vec3 volumeUv = n * 0.5 + 0.5;
    // Coverage gate, base noise and filament warp are low frequency and were
    // baked into one volume at startup, so all three arrive in a single fetch.
    vec3 baked = texture(cloudBakedTex, volumeUv).rgb;
    float mask = baked.r;
    float base = baked.g;
    float warp = baked.b - 0.5;
    float detail = texture(cloudDetailTex, volumeUv * 5.0 - f.wind * 2.0).r;
    float systems = smoothstep(0.40, 0.66, base * 0.65 + detail * 0.35);
    float presence = systems * mask;

    // Filament shape: a domain-warped, only mildly anisotropic ridge. A heavy
    // y-stretch would align every ridge with latitude and produce hard
    // horizontal stripes near the limb.
    vec3 filamentUv = vec3(volumeUv.x * 1.6 + warp * 0.24,
                           volumeUv.y * 2.3 + warp * 0.11,
                           volumeUv.z * 1.6 - warp * 0.24) - f.wind;
    float streak = texture(cloudBaseTex, filamentUv).r;
    float ridge = pow(clamp(1.0 - abs(streak * 2.0 - 1.0), 0.0, 1.0), 2.0);
    ridge = mix(ridge, detail, 0.22);

    float coverage = presence * (0.12 + 0.88 * ridge);
    float vertical = smoothstep(0.0, 0.10, height) * (1.0 - smoothstep(0.72, 0.98, height));
    return coverage * vertical * (0.55 + 0.75 * base);
}

// Sample animated 3D noise inside the cloud shell and integrate density toward the eye.
void main() {
    vec3 ro = camera.cameraPosition;
    vec3 rd = normalize(worldPosition - ro);
    // Soft outer edge for the cloud shell. The buffer is half resolution, so an
    // unfiltered cut would show up as a two-pixel staircase along the limb.
    vec3 oc = ro - camera.planetCenter;
    float b = dot(oc, rd);
    float perp = sqrt(max(dot(oc, oc) - b * b, 0.0));
    float shellEdge = clamp((camera.cloudTop - perp) / max(fwidth(perp), 1.0) + 0.5, 0.0, 1.0);
    // A grazing ray crosses the 50 km shell twice and piles up into a hard
    // bright band one or two pixels wide, which reads as a ragged rim. Fade
    // the deck out over the last few pixels before the limb so the planet's
    // own antialiased edge and the atmosphere glow carry the rim instead.
    float limbFade = 1.0 - smoothstep(camera.planetRadius * 0.985, camera.planetRadius, perp);
    vec2 outer = sphereInterval(ro, rd, camera.cloudTop);
    vec2 inner = sphereInterval(ro, rd, camera.cloudBottom);
    float t0 = max(outer.x, 0.0);
    float t1 = outer.y;
    if (inner.x > t0 && inner.x < t1) t1 = inner.x;
    else if (inner.y > t0 && inner.y < t1) t1 = inner.y;
    if (t1 <= t0) discard;

    CloudFrame f;
    f.rotation = rotationY(camera.time * 0.02) * rotationY(-camera.earthYaw) * rotationX(-camera.earthPitch);
    f.wind = vec3(camera.time * 0.003, camera.time * 0.0013, camera.time * 0.0017);
    f.sunDirection = normalize(camera.sunDirection);

    vec3 pIn = ro + rd * t0;
    vec3 pOut = ro + rd * t1;

    // Empty-space skip: most of the globe carries no cloud, so probe the baked
    // gate along the chord and bail out before paying for 64 steps.
    float gate = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec3 p = ro + rd * mix(t0, t1, (float(i) + 0.5) / 4.0);
        vec3 n = f.rotation * normalize(p - camera.planetCenter);
        gate = max(gate, texture(cloudBakedTex, n * 0.5 + 0.5).r);
    }
    if (gate < 0.004) discard;

    // Sun transmittance varies slowly across a 50 km shell, so take it at both
    // ends and interpolate instead of paying for a LUT fetch on every step.
    vec3 upIn = normalize(pIn - camera.planetCenter);
    vec3 upOut = normalize(pOut - camera.planetCenter);
    vec3 sunTIn = texture(transmittanceLut, vec2(saturate(dot(upIn, f.sunDirection) * 0.5 + 0.5), altitudeOf(pIn))).rgb;
    vec3 sunTOut = texture(transmittanceLut, vec2(saturate(dot(upOut, f.sunDirection) * 0.5 + 0.5), altitudeOf(pOut))).rgb;
    float viewLight = 0.75 + 0.25 * pow(max(dot(-rd, f.sunDirection), 0.0), 2.0);

    vec3 color = vec3(0.0);
    float transmittance = 1.0;
    float stepLength = (t1 - t0) / float(STEPS);
    float invSpan = 1.0 / max(t1 - t0, 1.0);
    for (int i = 0; i < STEPS; ++i) {
        float t = t0 + (float(i) + 0.5) * stepLength;
        vec3 p = ro + rd * t;
        vec3 radial = p - camera.planetCenter;
        float radius = length(radial);
        float h = (radius - camera.cloudBottom) / max(camera.cloudTop - camera.cloudBottom, 1.0);
        float density = cloudDensity(p, h, f);
        vec3 sunT = mix(sunTIn, sunTOut, (t - t0) * invSpan);
        float light = (0.35 + 0.65 * smoothstep(-0.25, 0.55, dot(radial / radius, f.sunDirection))) *
                      (0.55 + 0.45 * dot(sunT, vec3(0.3333)));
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
    // Premultiplied: this pass writes straight into the half-resolution target
    // and the composite pass blends it with (ONE, ONE_MINUS_SRC_ALPHA).
    float fade = shellEdge * limbFade;
    outColor = vec4(color * fade, alpha * fade);
}
