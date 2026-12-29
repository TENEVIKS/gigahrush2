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
layout(location = 2) flat in vec3 vColor;
layout(location = 0) out vec4 outColor;

void main() {
    vec3 albedo = safe_pow3(vColor, kGamma);
    vec3 diffuse, spec;
    light_at(vWorldPos, vec3(0.0), vec3(0.0), 1.0, diffuse, spec);
    vec3 lit = albedo * (diffuse + reflect_light(vWorldPos, vec3(0.0)));
    outColor = vec4(eye_encode(lit, vWorldPos, pc.camPos.xyz, pc.fog.x, pc.fog.y),
                    1.0);
}
