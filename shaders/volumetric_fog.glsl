#ifndef VOLUMETRIC_FOG_GLSL
#define VOLUMETRIC_FOG_GLSL

#include "light_source.glsl"
#include "surface_lib.glsl"

// -D из CMakeLists <- gpu_light_grid.h
const int   kLightGridDim  = GIGA_LIGHT_GRID_DIM;
const float kLightGridCell = GIGA_LIGHT_GRID_CELL;

#ifdef GIGA_VOLUMETRIC_GRID_BINDINGS
layout(set = 1, binding = 0, std430) readonly buffer PointLightBuffer {
    uint uPointLightCount;
    // атомарный счёт переливших клеток пишет light_grid.comp
    uint uCellOverflow;
    PointLight uPointLights[];
};

layout(set = 1, binding = 1, std430) readonly buffer LightGridBuffer {
    LightGridCell uGridCells[];
};

layout(set = 1, binding = 4, std430) readonly buffer ReflectBuffer { uint uReflect[]; };
#endif

float distance_fog(float dist, float fogStart, float fogEnd) {
    if (fogEnd <= fogStart) return dist >= fogEnd ? 1.0 : 0.0;
    return smoothstep(fogStart, fogEnd, dist);
}

bool fog_safe_no_flicker(float fogFlags) {
    return (uint(max(fogFlags, 0.0) + 0.5) & 1u) != 0u;
}

vec3 wrap_nearest(vec3 d, float period) {
    if (period <= 0.0) return d;
    return d - period * floor(d * (1.0 / period) + 0.5);
}

const float kAoFloor = 0.24;

#ifdef GIGA_VOLUMETRIC_GRID_BINDINGS
uint light_cell_index(vec3 p) {
    ivec3 c = ivec3(floor(p / kLightGridCell)) & (kLightGridDim - 1);
    return uint(c.x) | (uint(c.y) << 6) | (uint(c.z) << 12);
}

float giga_shadow(vec3 p, vec3 dirToLight, float dist);

float lamp_shadow(vec3 pAir, vec3 P, vec3 toL) {
    vec3 seg = toL - (pAir - P);
    float dSq = dot(seg, seg);
    if (dSq <= kLampEndM * kLampEndM) return 1.0;
    float invD = inversesqrt(dSq);
    return giga_shadow(pAir, seg * invD, dSq * invD - kLampEndM);
}

// у объёма (газ, крошка, провод) нормали нет, N = 0: средний косинус по шару — четверть
const float kVolumeCos = 0.25;

// Свет источников в точке — один на стены, вещи, стекло, среды и крошку: дошедшее лучом и блик.
// first..last — места в списке клетки: стена делит список с проходом в половинном разрешении
void light_of(vec3 P, vec3 N, vec3 V, float roughness, uint first, uint last,
              out vec3 outDiffuse, out vec3 outSpecular) {
    outDiffuse = vec3(0.0);
    outSpecular = vec3(0.0);
    bool volume = dot(N, N) == 0.0;
    float specPow, specIntensity;
    spec_terms(roughness, specPow, specIntensity);

    uint cellIdx = light_cell_index(P);
    uint end = min(uGridCells[cellIdx].count, min(last, kLightCellSlots));
    for (uint k = first; k < end; ++k) {
        uint lightIdx = uGridCells[cellIdx].lightIndices[k];
        if (lightIdx >= uPointLightCount) continue;
        PointLight lt = uPointLights[lightIdx];

        vec3 toL = wrap_nearest(lt.posRadius.xyz - P, kTorusMeters);
        float dSq = dot(toL, toL);
        if (dSq >= lt.posRadius.w * lt.posRadius.w) continue;
        vec3 L = toL * inversesqrt(max(dSq, 1e-6));
        float cosN = volume ? kVolumeCos : min(dot(N, L), 1.0);
        if (cosN <= 0.0) continue;

        vec3 got = lamp_flux(lt, toL) * cosN;
        if (got == vec3(0.0)) continue;
        got *= lamp_shadow(P + N * 0.06, P, toL);
        outDiffuse += got;

        if (volume) continue;
        vec3 hv = L + V;
        float ndoth = dot(N, hv) * inversesqrt(max(dot(hv, hv), 1e-8));
        if (ndoth > 0.0) outSpecular += got * (pow(ndoth, specPow) * specIntensity);
    }
}

void light_at(vec3 P, vec3 N, vec3 V, float roughness, out vec3 outDiffuse, out vec3 outSpecular) {
    light_of(P, N, V, roughness, 0u, kLightCellSlots, outDiffuse, outSpecular);
}

// полметра в воздух от грани: по нормали в смесь идут клетки со стороны воздуха; клетка без воздуха лучей не копит
vec3 reflect_light(vec3 P, vec3 N) {
    vec3 g = P + N * 0.5 - 0.5;
    ivec3 c0 = ivec3(floor(g));
    vec3 f = g - vec3(c0);
    vec3 sum = vec3(0.0);
    float weight = 0.0;
    for (int i = 0; i < 8; ++i) {
        ivec3 o = ivec3(i & 1, (i >> 1) & 1, i >> 2);
        uint idx = reflect_index(c0 + o);
        vec2 b = unpackHalf2x16(uReflect[idx + 1u]);
        if (b.y <= 0.0) continue;
        vec3 w3 = mix(1.0 - f, f, vec3(o));
        float w = w3.x * w3.y * w3.z;
        sum += vec3(unpackHalf2x16(uReflect[idx]), b.x) * w;
        weight += w;
    }
    return weight > 0.0 ? sum / weight : vec3(0.0);
}

vec3 eye_encode(vec3 lit, vec3 P, vec3 camPos, float fogStart, float fogEnd) {
    float fog = distance_fog(length(P - camPos), fogStart, fogEnd);
    return display_encode(lit * (1.0 - fog));
}
#endif

#endif
