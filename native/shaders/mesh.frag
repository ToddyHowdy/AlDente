#version 450
layout(location=0) in vec3 worldPosition;
layout(location=1) in vec3 worldNormal;
layout(location=2) in vec3 materialColor;
layout(location=3) in vec2 texCoord;
layout(location=4) in vec2 rawUV;
layout(location=5) in vec2 lightmapUV;
layout(set=0,binding=0) uniform sampler2D albedo;
layout(set=1,binding=0) uniform sampler2D grass;
layout(set=2,binding=0) uniform sampler2D soil;
layout(set=3,binding=0) uniform sampler2D bakedLightmap;
layout(set=3,binding=1,std140) uniform Lighting {
    vec4 direction;
    vec4 sun;
    vec4 sky;
    vec4 equator;
    vec4 ground;
} lighting;
layout(push_constant) uniform DrawState {
    mat4 viewProjection;
    vec4 uvTransform;
    vec4 tintCutoff;
    vec4 greenUV;
    vec4 blueUV;
} state;
layout(location=0) out vec4 outputColor;
// Project in world space onto all three axes and blend by surface normal.
// Recover Unity's handedness for the texture coordinate convention.
vec3 triplanar(sampler2D layerTexture, vec3 position, vec3 weights, vec4 uv) {
    vec3 x = texture(layerTexture, position.zy * uv.xy + uv.zw).rgb;
    vec3 y = texture(layerTexture, position.xz * uv.xy + uv.zw).rgb;
    vec3 z = texture(layerTexture, position.xy * uv.xy + uv.zw).rgb;
    return x * weights.x + y * weights.y + z * weights.z;
}
// First-pass water: animated flow maps, surface ripples and foam.
// This is an independent approximation, not the original GKHD shader.
vec2 unpackRipple(vec4 packedNormal) {
    // Unity commonly packs normal X into R or A and Y into G.
    return vec2(packedNormal.r * packedNormal.a, packedNormal.g) * 2.0 - 1.0;
}
vec4 shadeWater() {
    float t = state.tintCutoff.x;
    vec2 p = worldPosition.xz * vec2(1.0, -1.0);
    vec2 flowUV = p * state.greenUV.xy + state.greenUV.zw;
    float flow = texture(grass, flowUV + vec2(0.021, 0.013)*t).r;
    vec2 normalUV = p * state.blueUV.xy + state.blueUV.zw;
    vec2 ripple = unpackRipple(texture(soil, normalUV + vec2(0.024,-0.017)*t));
    ripple += unpackRipple(texture(soil, normalUV*1.63 + vec2(-0.013,0.019)*t));
    ripple *= 0.16;
    vec2 foamUV = p * state.uvTransform.xy + state.uvTransform.zw;
    vec4 foamSample = texture(albedo, foamUV + ripple*.18 + vec2(.009,-.012)*t);
    float foam = smoothstep(.60,.90,flow) * clamp(max(foamSample.r,foamSample.g)*foamSample.a,0.0,1.0);
    vec3 n = normalize(vec3(ripple.x,1.0,ripple.y));
    float sun = pow(max(dot(n,normalize(vec3(-.25,1.0,.2))),0.0),48.0);
    vec3 color = mix(vec3(.025,.16,.19),vec3(.09,.34,.39),flow);
    color += sun*vec3(.12,.15,.15);
    color = mix(color,vec3(.75,.87,.90),foam*.75);
    return vec4(clamp(color,0.0,1.0), mix(.78,.96,foam));
}
vec4 shadeWaterfall() {
    float t = state.tintCutoff.x;
    // Unity UV origin is bottom-left; positive V sampling moves the pattern down.
    float a = texture(albedo,texCoord + vec2(0.0,.38)*t).r;
    float b = texture(albedo,texCoord*vec2(1.7,.8) + vec2(.02,.23)*t).r;
    float streak = clamp(a*.7+b*.3,0.0,1.0);
    return vec4(mix(vec3(.16,.42,.49),vec3(.87,.94,.96),streak), .25+.63*streak);
}
void main() {
    float cutoff=state.tintCutoff.w;
    if (cutoff == -6.0) { outputColor=shadeWater(); return; }
    if (cutoff == -7.0) { outputColor=shadeWaterfall(); return; }
    vec4 texel=vec4(1.0);
    if (cutoff != -3.0 && cutoff != -5.0) texel=texture(albedo,texCoord);
    vec3 base=texel.rgb*(cutoff < -1.5 ? materialColor : state.tintCutoff.rgb);
    // Reconstruct a normal if the original mesh does not supply one.
    vec3 faceNormal=cross(dFdx(worldPosition),dFdy(worldPosition));
    vec3 n=dot(worldNormal,worldNormal)>0.00001 ? worldNormal : faceNormal;
    n=dot(n,n)>0.00001 ? normalize(n) : vec3(0,1,0);
    if (cutoff == -4.0) {
        // Sky is self-lit. The source mesh supplies its UV mapping.
        outputColor=vec4(texel.rgb, 1.0);
        return;
    }
    if (cutoff == -3.0 || cutoff == -5.0) {
        vec3 blend = clamp(materialColor, 0.0, 1.0);
        float sum = dot(blend, vec3(1));
        blend = sum > 0.00001 ? blend / sum : vec3(0,1,0);
        if (cutoff == -5.0) {
            // UV terrain uses the original mesh coordinates and per-layer ST.
            base = texture(albedo, texCoord).rgb * blend.r
                 + texture(grass, rawUV * state.greenUV.xy + state.greenUV.zw).rgb * blend.g
                 + texture(soil, rawUV * state.blueUV.xy + state.blueUV.zw).rgb * blend.b;
        } else {
            vec3 axis = pow(abs(n), vec3(4.0));
            axis /= max(dot(axis, vec3(1)), 0.00001);
            vec3 p = worldPosition * vec3(1,1,-1);
            base = triplanar(albedo,p,axis,state.uvTransform) * blend.r
                 + triplanar(grass,p,axis,state.greenUV) * blend.g
                 + triplanar(soil,p,axis,state.blueUV) * blend.b;
        }
    }
    vec3 light=normalize(vec3(-0.45,0.9,0.3));
    float diffuse=abs(dot(n,light));
    if (cutoff>=0.0 && texel.a<cutoff) discard;
    vec3 illumination=vec3(0.28+0.72*diffuse);
    if (lighting.direction.w > .5) {
        // Ambient gradient plus the captured scene sun for non-lightmapped objects.
        // Thin foliage is two-sided, while solid geometry uses a Lambert term.
        vec3 sunDirection = normalize(lighting.direction.xyz + vec3(0,0.00001,0));
        float lambert = dot(n,sunDirection);
        if (cutoff >= 0.0) lambert=abs(lambert);
        vec3 ambient = mix(lighting.equator.rgb, n.y >= 0.0 ? lighting.sky.rgb : lighting.ground.rgb, abs(n.y));
        illumination=max(vec3(.045),ambient+lighting.sun.rgb*max(0.0,lambert));
    }
    // Lightmap UVs are in atlas space. Real maps carry alpha=128; white
    // fallback textures carry alpha=255, so missing files never darken a scene.
    if (all(greaterThanEqual(lightmapUV,vec2(0))) && all(lessThanEqual(lightmapUV,vec2(1)))) {
        vec4 baked=texture(bakedLightmap,clamp(lightmapUV,vec2(.0001),vec2(.9999)));
        if (baked.a < .75) illumination=8.0*baked.rgb*baked.rgb;
    }
    outputColor=vec4(clamp(base,0.0,1.0)*illumination,1.0);
}
