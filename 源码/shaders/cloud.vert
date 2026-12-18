#version 450
#include "common.glsl"
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 0) out vec3 worldPosition;
layout(location = 1) out vec3 worldNormal;
layout(location = 2) out vec2 uv;
void main() {
    float cloudRadius = camera.cloudTop;
    vec3 p = camera.planetCenter + inPosition * cloudRadius;
    worldPosition = p;
    worldNormal = normalize(inNormal);
    uv = inUv;
    gl_Position = camera.proj * camera.view * vec4(p, 1.0);
}
