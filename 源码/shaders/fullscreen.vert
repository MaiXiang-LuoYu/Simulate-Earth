#version 450
layout(location = 0) out vec2 vUv;
void main() {
    const vec2 positions[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
    vec2 p = positions[gl_VertexIndex];
    vUv = p * 0.5 + 0.5;
    // Far plane: the sky pipeline depth-tests, so the opaque Earth drawn before
    // it rejects every sky fragment over the planet disc before it is shaded.
    gl_Position = vec4(p, 1.0, 1.0);
}
