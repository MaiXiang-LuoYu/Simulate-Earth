#version 450
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 12) uniform sampler2D cloudLayerTex;

// 5-tap Catmull-Rom upsample of the half-resolution cloud buffer. Plain
// bilinear leaves the deck visibly soft at 1:1; the cubic kernel restores the
// edge contrast for the cost of four extra fetches on a single full-screen
// pass. The four corner taps of the 3x3 kernel are dropped because their
// weights are tiny.
vec4 catmullRom(vec2 uv) {
    vec2 size = vec2(textureSize(cloudLayerTex, 0));
    vec2 samplePos = uv * size;
    vec2 texPos1 = floor(samplePos - 0.5) + 0.5;
    vec2 f = samplePos - texPos1;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);
    vec2 w12 = w1 + w2;
    vec2 texPos0 = (texPos1 - 1.0) / size;
    vec2 texPos3 = (texPos1 + 2.0) / size;
    vec2 texPos12 = (texPos1 + w2 / w12) / size;
    return texture(cloudLayerTex, vec2(texPos12.x, texPos0.y)) * (w12.x * w0.y)
         + texture(cloudLayerTex, vec2(texPos0.x, texPos12.y)) * (w0.x * w12.y)
         + texture(cloudLayerTex, texPos12) * (w12.x * w12.y)
         + texture(cloudLayerTex, vec2(texPos3.x, texPos12.y)) * (w3.x * w12.y)
         + texture(cloudLayerTex, vec2(texPos12.x, texPos3.y)) * (w12.x * w3.y);
}

void main() {
    // Premultiplied colour produced by the half-resolution march, blended with
    // (ONE, ONE_MINUS_SRC_ALPHA).
    vec4 c = catmullRom(vUv);
    // A cubic kernel can ring, pushing premultiplied colour outside [0, alpha];
    // clamping keeps the blend free of bright or dark halos.
    float alpha = clamp(c.a, 0.0, 1.0);
    outColor = vec4(clamp(c.rgb, 0.0, alpha), alpha);
}
