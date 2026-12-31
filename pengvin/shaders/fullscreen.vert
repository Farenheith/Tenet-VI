#version 450
// Fullscreen triangle generated from the vertex index — no vertex buffer needed.
// Mirrors the original D3D12 vs(): id 0 -> (-1, 1), 1 -> (3, 1), 2 -> (-1, -3).
layout(location = 0) out vec2 uv;
void main() {
    vec2 p = vec2(gl_VertexIndex == 1 ? 3.0 : -1.0,
                  gl_VertexIndex == 2 ? -3.0 : 1.0);
    uv = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
}