#version 450
#include "common.glsl"
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 0) out vec3 worldPosition;
layout(location = 1) out vec3 worldNormal;
layout(location = 2) out vec2 uv;
vec3 rotateY(vec3 v, float a) {
    float c = cos(a), s = sin(a);
    return vec3(c * v.x + s * v.z, v.y, -s * v.x + c * v.z);
}
vec3 rotateX(vec3 v, float a) {
    float c = cos(a), s = sin(a);
    return vec3(v.x, c * v.y - s * v.z, s * v.y + c * v.z);
}

void main() {
    // Spin the planet under a stationary camera: rotate the surface directions
    // but keep each vertex's UV attached to it, so continents move with the globe.
    vec3 dir = rotateX(rotateY(inNormal, camera.earthYaw), camera.earthPitch);
    vec3 p = camera.planetCenter + rotateX(rotateY(inPosition, camera.earthYaw), camera.earthPitch) * camera.planetRadius;
    worldPosition = p;
    worldNormal = normalize(dir);
    uv = inUv;
    gl_Position = camera.proj * camera.view * vec4(p, 1.0);
}
