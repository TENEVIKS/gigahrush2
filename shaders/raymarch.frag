#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec4 vNear;
layout(location = 1) in vec4 vFar;
#ifdef GIGA_LIGHT_HALF
// rgb = диффуз до альбедо, a = t (м; <0 = промах)
layout(location = 0) out vec4 outLightDiffuse;
// rgb = спекуляр (окрашен светом)
layout(location = 1) out vec4 outLightSpec;
#else
layout(location = 0) out vec4 outColor;
#endif

#define GIGA_TEX_SET 2
#include "material_look.glsl"

#define GIGA_VOLUMETRIC_GRID_BINDINGS
#include "volumetric_fog.glsl"

layout(push_constant) uniform Push {
    mat4 viewProj;
    // xyz = camera world position, w = unused (0)
    vec4 camPos;
    // x = fog start, y = fog end, z = marchMode (0 play, 1 opaque), w = ambient
    vec4 fog;
    // x = wrap period, y = AO direct share, w = uTime
    vec4 torus;
} pc;

#ifdef GIGA_LIGHT_SAMPLED
#ifdef GIGA_ALBEDO_ARRAY
layout(set = 3, binding = 0) uniform sampler2D uHalfDiffuse;
layout(set = 3, binding = 1) uniform sampler2D uHalfSpec;
#else
layout(set = 2, binding = 0) uniform sampler2D uHalfDiffuse;
layout(set = 2, binding = 1) uniform sampler2D uHalfSpec;
#endif

void sample_half_light(float d, out vec3 outDiff, out vec3 outSpec) {
    vec2 hxy = gl_FragCoord.xy * 0.5 - 0.5;
    ivec2 base = ivec2(floor(hxy));
    vec2 f = hxy - vec2(base);
    ivec2 sz = textureSize(uHalfDiffuse, 0);
    vec3 accD = vec3(0.0), accS = vec3(0.0);
    float accW = 0.0;
    vec3 bestD = vec3(0.0), bestS = vec3(0.0);
    float bestErr = 1e30;
    float invDenom = 1.0 / max(d, 1.0);
    for (int i = 0; i < 4; ++i) {
        ivec2 o = ivec2(i & 1, i >> 1);
        ivec2 c = clamp(base + o, ivec2(0), sz - 1);
        vec4 sd = texelFetch(uHalfDiffuse, c, 0);
        if (sd.a < 0.0 || isnan(sd.a)) continue;
        vec4 sp = texelFetch(uHalfSpec, c, 0);
        vec3 dCol = max(mix(sd.rgb, vec3(0.0), isnan(sd.rgb)), vec3(0.0));
        vec3 sCol = max(mix(sp.rgb, vec3(0.0), isnan(sp.rgb)), vec3(0.0));
        float bw = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        float err = abs(sd.a - d) * invDenom;
        float w = bw / (1.0 + 32.0 * err);
        accD += dCol * w;
        accS += sCol * w;
        accW += w;
        if (err < bestErr) { bestErr = err; bestD = dCol; bestS = sCol; }
    }
    if (bestErr < 1e20) {
        float depthTrust = 1.0 / (1.0 + 3.5 * bestErr * bestErr);
        if (accW > 1e-4) {
            float invW = depthTrust / accW;
            outDiff = accD * invW;
            outSpec = accS * invW;
        } else {
            outDiff = bestD * depthTrust;
            outSpec = bestS * depthTrust;
        }
    } else {
        outDiff = vec3(0.0);
        outSpec = vec3(0.0);
    }
}
#endif

#define GIGA_VOXEL_SET 0
#include "ray.glsl"

const uint kSkipRmMat     = 1u << 3u;
const uint kSkipRmLit     = 1u << 4u;
const uint kSkipHalfLight = 1u << 13u;

float solid_at(ivec3 g) {
    ivec3 wc = (g >> 3) & (kMacroDim - 1);
    return cell_occupied(wc, brick_index(wc)) && sub_solid(cell_index(wc), g & 7) ? 1.0 : 0.0;
}

float voxel_ao(vec3 hitP, vec3 n) {
    ivec3 ni = ivec3(round(n));
    vec3 pVox = hitP * kInvVoxel;
    ivec3 a = ivec3(floor(pVox - 0.5 * vec3(ni))) + ni;
    ivec3 u = abs(ni.x) == 1 ? ivec3(0, 1, 0) : ivec3(1, 0, 0);
    ivec3 v = abs(ni.z) == 1 ? ivec3(0, 1, 0) : ivec3(0, 0, 1);
    vec3 f = fract(pVox);
    float fu = dot(f, vec3(u));
    float fv = dot(f, vec3(v));
    ivec3 du = u * (fu > 0.5 ? 1 : -1);
    ivec3 dv = v * (fv > 0.5 ? 1 : -1);
    float wu = abs(fu - 0.5) * 2.0;
    float wv = abs(fv - 0.5) * 2.0;
    float s1 = solid_at(a + du), s2 = solid_at(a + dv), s3 = solid_at(a + du + dv);
    float occ = (s1 > 0.5 && s2 > 0.5) ? max(wu, wv) : (s1 * wu + s2 * wv + s3 * min(wu, wv)) / 3.0;
    return 1.0 - clamp(occ, 0.0, 1.0);
}

// Стекло — та же поверхность, что стена, только сквозь неё видно: доля прошедшего — по толщине и цвету
vec3 shade_glass(vec3 back, Ray r, vec3 ro, vec3 rd) {
    vec3 P = ro + rd * r.glassT;
    vec3 N = ray_normal(r.glassAxis, rd);
    MatLook look = material_look(r.glassMat, kMatAlbedo[r.glassMat], P, N);
    vec3 diffuse, spec;
    light_at(P, look.n, -rd, look.roughness, diffuse, spec);
    vec3 trans = exp(-r.glassDepth * mix(vec3(kSigmaOpaque), vec3(kSigmaClear), look.albedo));
    return back * trans + look.albedo * (diffuse + reflect_light(P, N)) * (vec3(1.0) - trans) + spec;
}

// Блик на поверхности жидкости; рябь наклоняет нормаль
vec3 liquid_shine(Ray r, vec3 ro, vec3 rd) {
    vec3 P = ro + rd * r.liquidT;
    vec3 N = ray_normal(r.liquidAxis, rd);
    vec2 rp = abs(N.z) > 0.5 ? P.xy : (abs(N.x) > 0.5 ? P.yz : P.xz);
    float animT = fog_safe_no_flicker(pc.fog.w) ? 0.0 : pc.torus.w;
    float d1 = rp.x * 0.72 + rp.y * 0.69;
    float d2 = rp.x * 0.65 - rp.y * 0.76;
    float w1 = sin(d1 * 11.5 + animT * 2.1 + cos(d2 * 8.5 - animT * 1.6));
    float w2 = cos(d2 * 13.5 - animT * 2.6 + sin(d1 * 9.0 + animT * 1.9));
    vec3 t1 = abs(N.x) > 0.5 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 n = safe_normalize(N + (t1 * w1 + cross(N, t1) * w2) * 0.068, N);
    vec3 diffuse, spec;
    light_at(P, n, -rd, kMatRoughness[r.liquidMat], diffuse, spec);
    return spec;
}

// Всё, что между глазом и стеной: среды, поверхность жидкости, стекло
vec3 through_media(vec3 lit, Ray r, vec3 ro, vec3 rd) {
    lit = eye_medium_apply(lit, r.medium, ro, rd);
    if (r.liquidT >= 0.0) lit += liquid_shine(r, ro, rd);
    return r.glassT >= 0.0 ? shade_glass(lit, r, ro, rd) : lit;
}

void main() {
    vec3 ro = pc.camPos.xyz;
    vec3 rd = normalize(vFar.xyz / vFar.w - vNear.xyz / vNear.w);
    Ray h = ray_march(ro, rd, pc.fog.y, true);
#ifdef GIGA_LIGHT_HALF
    if (!h.hit) {
        outLightDiffuse = vec4(0.0, 0.0, 0.0, -1.0);
        outLightSpec = vec4(0.0);
        return;
    }
    {
        vec3 P = ro + rd * h.t;
        vec3 n = ray_normal(h.axis, rd);
        vec3 dd, ss;
        light_of(P, n, -rd, 0.50, uint(GIGA_LIGHT_FULLRES_K), kLightCellSlots, dd, ss);
        dd = clamp(mix(dd, vec3(0.0), isnan(dd)), vec3(0.0), vec3(65000.0));
        ss = clamp(mix(ss, vec3(0.0), isnan(ss)), vec3(0.0), vec3(65000.0));
        outLightDiffuse = vec4(dd, h.t);
        outLightSpec = vec4(ss, 0.0);
    }
#else
    if (!h.hit) {
        vec3 miss = through_media(vec3(0.0), h, ro, rd);
        bool opaqueMedium = h.medium.depth > kMediumOpaque;
        vec3 pSeen = ro + rd * h.t;
        gl_FragDepth = 1.0;
        if (opaqueMedium) {
            vec4 clipOp = pc.viewProj * vec4(pSeen, 1.0);
            if (abs(clipOp.w) > 1e-6) gl_FragDepth = clamp(clipOp.z / clipOp.w, 0.0, 1.0);
        }
        if (h.glassT >= 0.0) pSeen = ro + rd * h.glassT;
        outColor = vec4(opaqueMedium || h.glassT >= 0.0
                            ? eye_encode(miss, pSeen, pc.camPos.xyz, pc.fog.x, pc.fog.y)
                            : display_encode(miss),
                        1.0);
        return;
    }

    const uint skip = uint(pc.camPos.w + 0.5);
    vec3 vWorldPos = ro + rd * h.t;
    vec3 nGeom = ray_normal(h.axis, rd);
    uint mid = min(h.mat, kMatSurfaceCount - 1u);
    vec3 baseColor = h.mat < kMatSurfaceCount ? kMatAlbedo[mid] : vec3(1.0, 0.0, 1.0);
    float vAo = voxel_ao(vWorldPos, nGeom);

    vec4 clip = pc.viewProj * vec4(vWorldPos, 1.0);
    gl_FragDepth = abs(clip.w) > 1e-6 ? clamp(clip.z / clip.w, 0.0, 1.0) : 1.0;

    MatLook look;
    if ((skip & kSkipRmMat) != 0u) {
        look.albedo = pow(max(baseColor, vec3(0.0)), vec3(kGamma));
        look.n = nGeom;
        look.roughness = kMatRoughness[mid];
    } else {
        look = material_look(mid, baseColor, vWorldPos, nGeom);
    }
    vec3 albedo = look.albedo;
    vec3 n = look.n;
    float surfRough = look.roughness;

    float d = max(h.t, 0.0);
    vec3 V = -rd;

    vec3 directDiffuse = vec3(0.0), directSpec = vec3(0.0), amb = vec3(0.0);
    if ((skip & kSkipRmLit) == 0u) {
#ifdef GIGA_LIGHT_SAMPLED
        const uint last = uint(GIGA_LIGHT_FULLRES_K);
#else
        const uint last = kLightCellSlots;
#endif
        light_of(vWorldPos, n, V, surfRough, 0u, last, directDiffuse, directSpec);
        amb = reflect_light(vWorldPos, nGeom);
#ifdef GIGA_LIGHT_SAMPLED
        if ((skip & kSkipHalfLight) == 0u) {
            vec3 tailD, tailS;
            sample_half_light(d, tailD, tailS);
            float tailSpecK = clamp(1.45 - surfRough * 1.15, 0.20, 1.25);
            directDiffuse += tailD;
            directSpec += tailS * tailSpecK;
        }
#endif
    }

    float ao = kAoFloor + (1.0 - kAoFloor) * vAo;
    float aoDirect = mix(1.0, ao, pc.torus.y);
    vec3 irr = amb * ao + directDiffuse * aoDirect;
    float irrLum = dot(irr, vec3(0.2126, 0.7152, 0.0722));
    float irrRef = max(irrLum, max(irr.r, max(irr.g, irr.b)) * 0.72);
    irr *= 1.0 / (1.0 + max(irrRef - 1.8, 0.0) * 0.30);
    vec3 lit = albedo * irr + directSpec * aoDirect;

    lit += albedo * kMatEmissive[mid];

    vec3 pSeen = vWorldPos;
    if (h.glassT >= 0.0) {
        pSeen = ro + rd * h.glassT;
        lit *= 1.0 - distance_fog(length(vWorldPos - pc.camPos.xyz), pc.fog.x, pc.fog.y);
    }
    lit = through_media(lit, h, ro, rd);
    outColor = vec4(eye_encode(lit, pSeen, pc.camPos.xyz, pc.fog.x, pc.fog.y), 1.0);
#endif
}
