#version 450
// The minimal proof that the hook can draw: a flat tint blended over the game's picture.
//
// The render pass loads the scene (loadOp=LOAD) and this blends on top of it. Nothing here
// samples the scene, so there is no feedback loop and no temp image is needed — this is the
// simplest thing that can be seen on screen. Once it shows up, the faithful luma-preserving
// grading (grade.frag, two passes over a temp) can be built on this same pipeline.
layout(location = 0) out vec4 outColor;
void main() {
    outColor = vec4(0.0, 1.0, 0.376, 0.40);  // the mod's green (0x00FF60) at 40%
}