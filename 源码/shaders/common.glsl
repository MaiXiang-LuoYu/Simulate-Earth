#ifdef COMPUTE_SHADER
layout(set = 0, binding = 6, std140) uniform Camera {
#else
layout(set = 0, binding = 0, std140) uniform Camera {
#endif
    mat4 view;
    mat4 proj;
    vec3 cameraPosition;
    float time;
    vec3 sunDirection;
    float exposure;
    vec3 planetCenter;
    float planetRadius;
    float atmosphereRadius;
    float cloudBottom;
    float cloudTop;
    float viewportWidth;
    float viewportHeight;
    // Extra Y-axis rotation applied only to the star cubemap sampling so the
    // background drifts slower than the orbiting camera.
    float starRotation;
    // Planet orientation: the sphere vertex shaders rotate surface UVs/normals
    // by these angles while the camera stays independent.
    float earthYaw;
    float earthPitch;
    float std140Padding0;
    float std140Padding1;
    float std140Padding2;
} camera;

// Shared physical constants and camera block. Distances are meters.
const float PI = 3.14159265359;
const float PLANET_RADIUS = 6.371e6;
const float ATMOSPHERE_RADIUS = 6.471e6;
const float RAYLEIGH_HEIGHT = 8.0e3;
const float MIE_HEIGHT = 1.2e3;
const vec3 BETA_R = vec3(5.8e-6, 13.5e-6, 33.1e-6);
const vec3 BETA_M = vec3(3.996e-6);
const vec3 OZONE_ABSORPTION = vec3(0.65e-6, 1.88e-6, 0.085e-6);

float rayleighPhase(float mu) {
    return 3.0 / (16.0 * PI) * (1.0 + mu * mu);
}
float miePhase(float mu, float g) {
    float k = 1.0 - g * g;
    return 3.0 / (8.0 * PI) * k * (1.0 + mu * mu) / ((2.0 + g * g) * pow(1.0 + g * g - 2.0 * g * mu, 1.5));
}
float sphereNearHit(vec3 ro, vec3 rd, float radius) {
    vec3 oc = ro - camera.planetCenter;
    float b = dot(oc, rd);
    float c = dot(oc, oc) - radius * radius;
    float h = b * b - c;
    if (h < 0.0) return -1.0;
    return -b - sqrt(h);
}
vec2 sphereInterval(vec3 ro, vec3 rd, float radius) {
    vec3 oc = ro - camera.planetCenter;
    float b = dot(oc, rd);
    float c = dot(oc, oc) - radius * radius;
    float h = b * b - c;
    if (h < 0.0) return vec2(1.0e30, -1.0e30);
    float s = sqrt(h);
    return vec2(-b - s, -b + s);
}
float safeExp(float x) { return exp(clamp(x, -80.0, 20.0)); }
float saturate(float x) { return clamp(x, 0.0, 1.0); }
vec3 saturate(vec3 x) { return clamp(x, 0.0, 1.0); }

vec3 atmosphereDensity(vec3 p) {
    float height = max(length(p - camera.planetCenter) - PLANET_RADIUS, 0.0);
    float rayleigh = safeExp(-height / RAYLEIGH_HEIGHT);
    float mie = safeExp(-height / MIE_HEIGHT);
    float ozone = max(0.0, 1.0 - abs(height - 25.0e3) / 15.0e3);
    return vec3(rayleigh, mie, ozone);
}