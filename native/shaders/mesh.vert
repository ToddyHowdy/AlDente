#version 450
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec3 color;
layout(location=3) in vec2 uv;
layout(location=4) in vec2 lightUV;
layout(push_constant) uniform DrawState {
    mat4 viewProjection;
    vec4 uvTransform;
    vec4 tintCutoff;
    vec4 greenUV;
    vec4 blueUV;
} state;
// Instance index selects the object's world-space delta; slot zero is static.
layout(set=3,binding=2,std430) readonly buffer ObjectTransforms {
    mat4 delta[];
} objects;
layout(location=0) out vec3 worldPosition;
layout(location=1) out vec3 worldNormal;
layout(location=2) out vec3 materialColor;
layout(location=3) out vec2 texCoord;
layout(location=4) out vec2 rawUV;
layout(location=5) out vec2 lightmapUV;
void main() {
    worldPosition=position;
    worldNormal=normal;
    if (gl_InstanceIndex != 0) {
        mat4 delta=objects.delta[gl_InstanceIndex];
        worldPosition=(delta*vec4(position,1.0)).xyz;
        worldNormal=transpose(inverse(mat3(delta)))*normal;
    }
    materialColor=color;
    rawUV=uv;
    lightmapUV=lightUV;
    texCoord=uv*state.uvTransform.xy+state.uvTransform.zw;
    gl_Position=state.viewProjection*vec4(worldPosition,1.0);
}
