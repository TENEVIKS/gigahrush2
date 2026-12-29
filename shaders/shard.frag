#version 450
#extension GL_GOOGLE_include_directive : require

layout(push_constant) uniform Push {
    mat4 viewProj;
    vec4 camPos;
    vec4 fog;
    vec4 torus;
} pc;

#define GIGA_VOLUMETRIC_GRID_BINDINGS
#include "volumetric_fog.glsl"
#include "material_surface.glsl"
#define GIGA_SHADOW_SET 2
#include "shadow_march.glsl"

layout(location = 1) in vec3 vWorldPos;
layout(location = 2) flat in uint vMat;
layout(location = 3) flat in vec3 vNormal;
layout(location = 4) in vec2 vLocal;
layout(location = 5) flat in float vSeed;
layout(location = 0) out vec4 outColor;

void main() {
    float cutAng = vSeed * 6.2831853;
    float proj = vLocal.x * cos(cutAng) + vLocal.y * sin(cutAng);
    if (proj > 0.72 + 0.14 * fract(vSeed * 7.13)) discard;

    vec3 V = safe_normalize(wrap_nearest(pc.camPos.xyz - vWorldPos, pc.torus.x),
                            vec3(0.0, 0.0, 1.0));
    vec3 N = safe_normalize(vNormal, vec3(0.0, 0.0, 1.0));
    if (dot(N, V) < 0.0) N = -N;

    uint mat = min(vMat, kMatSurfaceCount - 1u);
    vec3 albedo = safe_pow3(kMatAlbedo[mat], kGamma) * (0.86 + 0.22 * fract(vSeed * 13.37));
    vec3 diffuse, spec;
    light_at(vWorldPos, N, V, kMatRoughness[mat], diffuse, spec);
    vec3 lit = albedo * (diffuse + reflect_light(vWorldPos, N) + kMatEmissive[mat]) + spec;
    outColor = vec4(eye_encode(lit, vWorldPos, pc.camPos.xyz, pc.fog.x, pc.fog.y),
                    1.0);
}
