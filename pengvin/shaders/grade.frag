#version 450
// Faithful green grading — phase 1 PoC of the pre-upscale path.
//
// The hook fires before the FSR pass and both record into the same command buffer, so the only
// way the effect survives is to grade the upscaler's INPUT (color) before it reads it. Sampling
// and writing the same image in one pass is a feedback loop, so the host-side code first copies
// color into a temp image and this pass samples that temp while writing the graded result back
// into color. FSR then upscales the graded frame.
//
// The grading mirrors the original D3D12 ps(): luma-preserving, some of the picture's own colour
// kept, lights driven towards white so they do not turn green.
layout(set = 0, binding = 0) uniform sampler2D uScene;  // the temp copy of the scene
layout(set = 0, binding = 1) uniform UBO {
    vec4 world;  // rgb: tint colour (0..1), a: strength
    vec2 size;   // frame width/height in pixels
} ubo;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

const vec3 kLuma = vec3(0.299, 0.587, 0.114);

void main() {
    vec3 seen = texture(uScene, uv).rgb;
    float lit = dot(seen, kLuma);
    vec3 tint = mix(vec3(1.0), ubo.world.rgb, 0.42);
    tint /= dot(tint, kLuma);
    vec3 graded = mix(vec3(lit), seen, 0.45) * mix(tint, vec3(1.0), smoothstep(0.25, 0.9, lit))
                + ubo.world.rgb * 0.012;
    outColor = vec4(graded, 1.0);
}