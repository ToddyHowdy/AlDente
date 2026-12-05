#version 450
layout(set=0,binding=0) uniform sampler2D screenImage;
layout(push_constant) uniform UIState { int keyed; } state;
layout(location=0) in vec2 texCoord;
layout(location=0) out vec4 color;
void main() {
    vec3 rgb=texture(screenImage,texCoord).rgb;
    // Experimental chroma key: preserve black text and shadows. This cannot
    // reconstruct the true alpha of semitransparent UI pixels.
    if(state.keyed!=0 && rgb.r>.72 && rgb.b>.72 && rgb.g<.12) discard;
    color=vec4(rgb,1.0);
}
