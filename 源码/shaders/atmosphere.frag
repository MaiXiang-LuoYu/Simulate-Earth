#version 450
#include "common.glsl"
layout(location = 0) in vec3 worldPosition;
layout(location = 1) in vec3 worldNormal;
layout(location = 2) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 1) uniform sampler2D transmittanceLut;
layout(set = 0, binding = 2) uniform sampler3D scatteringLut;
layout(set = 0, binding = 3) uniform sampler3D multipleScatteringLut;

float interleavedGradientNoise(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

// Integrate view-ray inscattering and add the precomputed LUT contribution.
void main() {
    vec3 ro = camera.cameraPosition;
    vec3 rd = normalize(worldPosition - ro);
    vec2 interval = sphereInterval(ro, rd, camera.atmosphereRadius);
    float t0 = max(interval.x, 0.0);
    float t1 = max(interval.y, t0);

    // The opaque Earth pass covers every pixel whose view ray reaches the
    // planet, so integrating here would only be overwritten. The slightly
    // reduced radius keeps the tessellated Earth mesh's silhouette outside the
    // test, so no gap opens along the limb.
    vec2 planet = sphereInterval(ro, rd, camera.planetRadius * 0.9985);
    if (planet.x > 0.0 && planet.x < interval.y) discard;

    vec3 rayleighIntegral = vec3(0.0);
    float mieIntegral = 0.0;
    vec3 opticalDepth = vec3(0.0);
    const int STEPS = 16;
    // Jitter the sample positions so the reduced step count reads as fine
    // grain rather than visible bands along the limb.
    float jitter = interleavedGradientNoise(gl_FragCoord.xy);
    float previousT = t0;
    for (int i = 0; i < STEPS; ++i) {
        float a = (float(i) + jitter) / float(STEPS);
        float t = mix(t0, t1, a);
        float dt = max(t - previousT, 1.0);
        vec3 density = atmosphereDensity(ro + rd * t);
        opticalDepth += (BETA_R * density.x + BETA_M * density.y + OZONE_ABSORPTION * density.z) * dt;
        rayleighIntegral += density.x * exp(-opticalDepth) * dt;
        mieIntegral += density.y * exp(-dot(opticalDepth, vec3(0.3333))) * dt;
        previousT = t;
    }
    float mu = dot(rd, camera.sunDirection);
    float altitude = clamp((length(worldPosition - camera.planetCenter) - camera.planetRadius) / (camera.atmosphereRadius - camera.planetRadius), 0.0, 1.0);
    vec3 lookup = vec3(mu * 0.5 + 0.5, altitude, 0.5);
    vec4 precomputed = texture(scatteringLut, lookup);
    vec3 multiple = texture(multipleScatteringLut, vec3(mu * 0.5 + 0.5, altitude, 0.75)).rgb;
    vec3 inscatter = rayleighIntegral * BETA_R * rayleighPhase(mu) +
                     mieIntegral * BETA_M * miePhase(mu, 0.76);
    vec3 mieLut = vec3(precomputed.a) * miePhase(mu, 0.76);
    inscatter += precomputed.rgb * 0.55 + mieLut * 0.55 + multiple * 0.20;
    inscatter *= vec3(1.0, 0.92, 0.82);
    float viewTangent = sqrt(max(0.0, 1.0 - dot(normalize(worldPosition - camera.planetCenter), -rd) * dot(normalize(worldPosition - camera.planetCenter), -rd)));
    float limb = pow(viewTangent, 3.0) * 0.10;
    float alpha = clamp(1.0 - exp(-dot(opticalDepth, vec3(0.3333))), 0.0, 0.94);
    outColor = vec4(inscatter + vec3(0.05, 0.20, 0.65) * limb, alpha);
}
