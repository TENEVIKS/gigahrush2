#ifndef VOLUMETRIC_FOG_GLSL
#define VOLUMETRIC_FOG_GLSL

#include "surface_lib.glsl"

struct PointLight {
    // xyz = world position (m), w = radius (m)
    vec4 posRadius;
    // rgb = linear color (0..1), w = effective intensity
    vec4 colorIntensity;
    // xyz = ось источника (единичная), w = cos(угол / 2): у шара −1
    vec4 dirCone;
};

// Байты клетки — из gpu_light_grid.h через -D: слоты = байты/4 минус слово счётчика
const uint kLightCellSlots = uint(GIGA_LIGHT_CELL_BYTES) / 4u - 1u;

struct LightGridCell {
    // intersecting lights (max kLightCellSlots)
    uint count;
    // indices into uPointLights array
    uint lightIndices[kLightCellSlots];
};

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

float spot_factor(vec4 dirCone, vec3 toPoint) {
    return clamp(dot(dirCone.xyz, toPoint), -1.0, 1.0) >= dirCone.w ? 1.0 : 0.0;
}

#ifdef GIGA_VOLUMETRIC_GRID_BINDINGS
uint light_cell_index(vec3 p) {
    ivec3 c = ivec3(floor(p / kLightGridCell)) & (kLightGridDim - 1);
    return uint(c.x) | (uint(c.y) << 6) | (uint(c.z) << 12);
}

float giga_shadow(vec3 p, vec3 dirToLight, float dist);

// 1 мм — защита от округления: ошибка float на длине тора 3e-5 м, точка на грани кубика не мигает
const float kLampEndM = 0.001;

float lamp_shadow(vec3 pAir, vec3 P, vec3 toL) {
    vec3 seg = toL - (pAir - P);
    float dSq = dot(seg, seg);
    if (dSq <= kLampEndM * kLampEndM) return 1.0;
    float invD = inversesqrt(dSq);
    return giga_shadow(pAir, seg * invD, dSq * invD - kLampEndM);
}

float spot_flux_fraction(vec4 dirCone) {
    return 0.5 * (1.0 - dirCone.w);
}

void surface_light(vec3 P, vec3 N, vec3 viewDir, float specPow,
                   float specIntensity, float wrapPeriod,
                   out vec3 outDiffuse, out vec3 outSpecular) {
    outDiffuse = vec3(0.0);
    outSpecular = vec3(0.0);

    uint cellIdx = light_cell_index(P);
    uint cellCount = min(uGridCells[cellIdx].count, kLightCellSlots);
#if defined(GIGA_LIGHT_HALF)
    uint kBegin = min(uint(GIGA_LIGHT_FULLRES_K), cellCount);
    uint kEnd = cellCount;
#elif defined(GIGA_LIGHT_SAMPLED)
    uint kBegin = 0u;
    uint kEnd = min(uint(GIGA_LIGHT_FULLRES_K), cellCount);
#else
    uint kBegin = 0u;
    uint kEnd = cellCount;
#endif
    for (uint k = kBegin; k < kEnd; ++k) {
        uint lightIdx = uGridCells[cellIdx].lightIndices[k];
        if (lightIdx >= uPointLightCount) continue;
        PointLight lt = uPointLights[lightIdx];
        if (lt.colorIntensity.w <= 0.0) continue;

        vec3 toL = wrap_nearest(lt.posRadius.xyz - P, wrapPeriod);
        float dSq = dot(toL, toL);
        float radius = lt.posRadius.w;
        if (radius <= 0.0 || dSq >= radius * radius) continue;

        float ndotlRaw = dot(N, toL);
        if (ndotlRaw <= 0.0) continue;

        float invD = inversesqrt(max(dSq, 1e-6));
        float d = dSq * invD;
        vec3 L = toL * invD;
        float ndotl = min(ndotlRaw * invD, 1.0);

        float a = max(1.0 - d / radius, 0.0);
        float power = lt.colorIntensity.w * a * a * spot_factor(lt.dirCone, -L);
        if (power <= 0.0) continue;

        float vis = lamp_shadow(P + N * 0.06, P, toL);
        if (vis <= 0.0) continue;

        vec3 lightNdotL = lt.colorIntensity.rgb * (power * vis * ndotl);
        outDiffuse += lightNdotL;

        vec3 hv = L + viewDir;
        float hvLenSq = dot(hv, hv);
        if (hvLenSq > 1e-8) {
            vec3 H = hv * inversesqrt(hvLenSq);
            float ndoth = max(dot(N, H), 0.0);
            if (ndoth > 0.0)
                outSpecular += lightNdotL * (pow(ndoth, specPow) * specIntensity);
        }
    }
}

vec3 bounce_light(vec3 P, vec3 N, float wrapPeriod) {
    bool faced = dot(N, N) > 0.25;
    vec3 pSample = faced ? (P + N * 0.35) : P;
    uint cellIdx = light_cell_index(pSample);
    uint n = min(uGridCells[cellIdx].count, min(kLightCellSlots, 16u));
    vec3 sum = vec3(0.0);
    uint occBudget = 3u;
    for (uint k = 0u; k < n; ++k) {
        uint lightIdx = uGridCells[cellIdx].lightIndices[k];
        if (lightIdx >= uPointLightCount) continue;
        PointLight lt = uPointLights[lightIdx];
        if (lt.colorIntensity.w <= 0.0) continue;
        vec3 toL = wrap_nearest(lt.posRadius.xyz - P, wrapPeriod);
        float dSq = dot(toL, toL);
        float radius = min(lt.posRadius.w, 22.0);
        if (radius <= 0.0 || dSq >= radius * radius) continue;
        float invD = inversesqrt(max(dSq, 1e-6));
        float d = dSq * invD;
        vec3 L = toL * invD;
        float ndotl = faced ? dot(N, L) : 0.72;
        if (faced && ndotl <= -0.35) continue;
        float a = max(1.0 - d / radius, 0.0);
        float ang = faced
                        ? (ndotl >= 0.0 ? (0.18 + 0.82 * ndotl)
                                        : (0.18 * clamp(1.0 + ndotl * 2.85, 0.0, 1.0)))
                        : 0.72;
        float coneB = mix(spot_flux_fraction(lt.dirCone), spot_factor(lt.dirCone, -L), 0.20);
        float att = a * a * coneB * ang;
        if (occBudget > 0u && att * lt.colorIntensity.w > 1e-3) {
            occBudget--;
            if (lamp_shadow(pSample, P, toL) <= 0.0) continue;
        }
        sum += lt.colorIntensity.rgb * (lt.colorIntensity.w * att);
    }
    return sum;
}

void dressing_light_with_bounce(vec3 P, vec3 N, float nWeight, vec3 albedo,
                                float wrapPeriod,
                                out vec3 outIrr, out vec3 outBounce) {
    uint cellIdx = light_cell_index(P);
    uint n = min(uGridCells[cellIdx].count, kLightCellSlots);
    vec3 irrSum = vec3(0.0);
    vec3 bounceSum = vec3(0.0);
    for (uint k = 0u; k < n; ++k) {
        uint lightIdx = uGridCells[cellIdx].lightIndices[k];
        if (lightIdx >= uPointLightCount) continue;
        PointLight lt = uPointLights[lightIdx];
        vec3 toL = wrap_nearest(lt.posRadius.xyz - P, wrapPeriod);
        float dSq = dot(toL, toL);
        float radius = lt.posRadius.w;
        if (radius <= 0.0 || dSq >= radius * radius) continue;
        float invD = inversesqrt(max(dSq, 1e-6));
        float d = dSq * invD;
        vec3 L = toL * invD;
        float a = max(1.0 - d / radius, 0.0);
        vec3 rad = lt.colorIntensity.rgb * (lt.colorIntensity.w * a * a);
        float shape = mix(1.0, abs(dot(N, L)), nWeight);
        irrSum += rad * (spot_factor(lt.dirCone, -L) * shape);
        bounceSum += rad * spot_flux_fraction(lt.dirCone);
    }
    outIrr = irrSum;
    outBounce = bounceSum;
}

vec3 eye_encode(vec3 lit, vec3 P, vec3 camPos, float fogStart, float fogEnd) {
    float fog = distance_fog(length(P - camPos), fogStart, fogEnd);
    return display_encode(lit * (1.0 - fog));
}
#endif

#endif
