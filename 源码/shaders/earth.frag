#version 450
#include "common.glsl"
layout(location = 0) in vec3 worldPosition;
layout(location = 1) in vec3 worldNormal;
layout(location = 2) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 1) uniform sampler2D transmittanceLut;
layout(set = 0, binding = 4) uniform sampler2D albedoTex;
layout(set = 0, binding = 5) uniform sampler2D roughnessTex;
layout(set = 0, binding = 6) uniform sampler2D normalTex;

float distributionGGX(float NoH, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float d = NoH * NoH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1.0e-5);
}
float geometrySchlick(float NoV, float roughness) {
    float k = (roughness + 1.0) * (roughness + 1.0) / 8.0;
    return NoV / (NoV * (1.0 - k) + k);
}
vec3 fresnelSchlick(float VoH, vec3 F0) { return F0 + (1.0 - F0) * pow(1.0 - VoH, 5.0); }

// GGX PBR for land and ocean, with a smooth solar terminator and blue edge light.
void main() {
    // The mesh only decides which pixels are candidates; the exact sphere decides
    // coverage. perp is the distance from the planet centre to the view ray, so
    // the silhouette sits at perp == planetRadius and (planetRadius - perp) is a
    // signed distance in meters. fwidth turns it into pixels, which gives the
    // limb a one-pixel soft edge instead of a stair-stepped polygon outline.
    vec3 ro = camera.cameraPosition;
    vec3 rd = normalize(worldPosition - ro);
    vec3 oc = ro - camera.planetCenter;
    float b = dot(oc, rd);
    float perp = sqrt(max(dot(oc, oc) - b * b, 0.0));
    float coverage = clamp((camera.planetRadius - perp) / max(fwidth(perp), 1.0) + 0.5, 0.0, 1.0);
    if (coverage <= 0.0) discard;

    float t = -b - sqrt(max(camera.planetRadius * camera.planetRadius - perp * perp, 0.0));
    vec3 N = normalize(ro + rd * t - camera.planetCenter);
    vec3 V = -rd;
    vec3 L = normalize(camera.sunDirection);
    vec3 tangent = normalize(vec3(-N.z, 0.0, N.x));
    if (dot(tangent, tangent) < 1.0e-4) tangent = vec3(1.0, 0.0, 0.0);
    vec3 bitangent = normalize(cross(N, tangent));
    vec3 tangentNormal = texture(normalTex, uv).xyz * 2.0 - 1.0;
    N = normalize(tangent * tangentNormal.x + bitangent * tangentNormal.y + N * max(tangentNormal.z, 0.2));
    vec3 H = normalize(V + L);
    float NoV = saturate(dot(N, V));
    float NoL = dot(N, L);
    float sunSoft = smoothstep(-0.10, 0.24, NoL);
    vec3 baseColor = texture(albedoTex, uv).rgb;
    float roughnessTexture = texture(roughnessTex, uv).r;
    float ocean = 1.0 - smoothstep(0.10, 0.30, roughnessTexture);
    float roughness = mix(0.05, 0.82, roughnessTexture);
    roughness = mix(roughness, 0.055, ocean);
    vec3 F0 = mix(vec3(0.04), vec3(0.02, 0.055, 0.10), ocean);
    vec3 F = fresnelSchlick(saturate(dot(V, H)), F0);
    float D = distributionGGX(saturate(dot(N, H)), roughness);
    float G = geometrySchlick(NoV, roughness) * geometrySchlick(saturate(NoL), roughness);
    vec3 specular = D * G * F / max(4.0 * NoV * max(NoL, 0.001), 0.001);
    vec3 diffuse = (1.0 - F) * baseColor / PI;

    vec4 sunT = texture(transmittanceLut, vec2(saturate(dot(N, L) * 0.5 + 0.5), 0.0));
    vec3 direct = (diffuse + specular) * sunT.rgb * (2.6 * sunSoft * max(NoL, 0.0));
    vec3 night = baseColor * vec3(0.012, 0.018, 0.035) * (1.0 - sunSoft);
    vec3 bounced = baseColor * vec3(0.035, 0.075, 0.14) * (1.0 - saturate(NoL)) * 0.6;
    float edge = pow(1.0 - NoV, 4.0);
    vec3 atmosphereEdge = vec3(0.025, 0.15, 0.56) * edge * (0.6 + 0.4 * sunSoft);
    // Premultiplied: the pipeline blends with (ONE, ONE_MINUS_SRC_ALPHA) so the
    // antialiased rim fades into the sky that was drawn before the planet.
    outColor = vec4((direct + night + bounced + atmosphereEdge) * coverage, coverage);
}
