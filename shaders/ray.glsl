#ifndef GIGA_RAY
#define GIGA_RAY

#include "eye_medium.glsl"

layout(set = GIGA_VOXEL_SET, binding = 0, std430) readonly buffer VoxelMaskBuf {
    // 16 слов на клетку — твёрдые кубики
    uint uMasks[];
};
layout(set = GIGA_VOXEL_SET, binding = 1, std430) readonly buffer VoxelClassBuf {
    // 4 клетки на слово: биты 0..1 — 0 пусто, 1 цельно, 2 частично, 3 со средой; бит 2 — есть прозрачное твёрдое
    uint uClass[];
};
layout(set = GIGA_VOXEL_SET, binding = 2, std430) readonly buffer VoxelOccBuf {
    // биты занятых клеток блоками 8³, следом бит на непустой блок
    uint uOcc[];
};
layout(set = GIGA_VOXEL_SET, binding = 3, std430) readonly buffer VoxelTypeBuf {
    uint uTypes[];
};
layout(set = GIGA_VOXEL_SET, binding = 4, std430) readonly buffer VoxelPageIdxBuf {
    uint uPageIdx[];
};
layout(set = GIGA_VOXEL_SET, binding = 5, std430) readonly buffer VoxelPoolBuf {
    uint uPagePool[];
};

const int   kMacroDim = GIGA_MACRO_DIM;
const uint  kBrickGridDim = uint(kMacroDim) >> 3u;
const uint  kOccSummaryOff = (uint(kMacroDim) * uint(kMacroDim) * uint(kMacroDim)) >> 5u;
const float kCell = GIGA_CELL_SIZE;
const float kInvCell = 1.0 / kCell;
const float kVoxel = kCell / float(GIGA_SUB_DIM);
const float kInvVoxel = 1.0 / kVoxel;
const uint  kNoPage = 0xFFFFFFFFu;

uint cell_index(ivec3 wc) { return uint(wc.x) | (uint(wc.y) << 7) | (uint(wc.z) << 14); }

uint brick_index(ivec3 wc) {
    return uint(wc.x >> 3) + uint(wc.y >> 3) * kBrickGridDim + uint(wc.z >> 3) * (kBrickGridDim * kBrickGridDim);
}

bool brick_non_empty(uint bi) { return ((uOcc[kOccSummaryOff + (bi >> 5u)] >> (bi & 31u)) & 1u) != 0u; }

bool cell_occupied(ivec3 wc, uint bi) {
    uint local = uint(wc.x & 7) | (uint(wc.y & 7) << 3u) | (uint(wc.z & 7) << 6u);
    return ((uOcc[bi * 16u + (local >> 5u)] >> (local & 31u)) & 1u) != 0u;
}

bool sub_solid(uint ci, ivec3 s) {
    uint bit = uint(s.x) | (uint(s.y) << 3) | (uint(s.z) << 6);
    return ((uMasks[ci * 16u + (bit >> 5)] >> (bit & 31u)) & 1u) != 0u;
}

uint sub_mat(uint ci, uint page, ivec3 s) {
    if (page == kNoPage) {
        uint t = uTypes[ci >> 1];
        return (ci & 1u) != 0u ? (t >> 16) & 0xFFFFu : t & 0xFFFFu;
    }
    uint bit = uint(s.x) | (uint(s.y) << 3) | (uint(s.z) << 6);
    uint w = uPagePool[page * 256u + (bit >> 1)];
    return (bit & 1u) != 0u ? (w >> 16) & 0xFFFFu : w & 0xFFFFu;
}

// ln 255: прошло меньше одной ступени яркости
const float kRayEnds = 5.54;

// Луч и всё, что он встретил. Поверхности, сквозь которые видно, — первая на пути; t < 0 — не было
struct Ray {
    bool hit;
    float t;
    // ось грани входа; -1 — луч рождён внутри
    int axis;
    uint mat;
    EyeMedium medium;
    float glassT;
    int glassAxis;
    uint glassMat;
    float glassDepth;
    float liquidT;
    int liquidAxis;
    uint liquidMat;
};

vec3 ray_normal(int axis, vec3 rd) {
    if (axis < 0) return -rd;
    vec3 n = vec3(0.0);
    n[axis] = rd[axis] < 0.0 ? 1.0 : -1.0;
    return n;
}

bool ray_cell(inout Ray r, uint ci, vec3 ro, vec3 rd, vec3 rinv, ivec3 stp, vec3 cellLo, float t0, float t1,
              int axisIn, bool eye, bool matter, bool clearSolid) {
    uint page = matter || clearSolid ? uPageIdx[ci] : kNoPage;
    vec3 e = ro + rd * (t0 + max(1e-5, t0 * 2e-6));
    ivec3 s = clamp(ivec3(floor((e - cellLo) * kInvVoxel)), ivec3(0), ivec3(7));
    vec3 sMax = (cellLo + (vec3(s) + max(vec3(stp), vec3(0.0))) * kVoxel - ro) * rinv;
    vec3 sDelta = vec3(kVoxel) * abs(rinv);
    float t = t0;
    int axis = axisIn;
    // диагональ 8³ — не больше 3 * (8 - 1) + 1 = 22 кубиков
    for (int i = 0; i < 3 * GIGA_SUB_DIM; ++i) {
        bool xLtY = sMax.x < sMax.y;
        int next = (xLtY && sMax.x < sMax.z) ? 0 : ((!xLtY && sMax.y < sMax.z) ? 1 : 2);
        float tNext = sMax[next];
        bool stops = sub_solid(ci, s);
        if (matter || (stops && clearSolid)) {
            uint m = min(sub_mat(ci, page, s), kMatSurfaceCount - 1u);
            float len = max(min(tNext, t1) - t, 0.0);
            if (eye) {
                // осыпь в полёте маски не несёт, но глазу она твердь
                stops = stops || (m != 0u && kMatPhase[m] == 0u);
                if (stops && kMatAtt[m] < kAttOpaque) {
                    stops = false;
                    if (r.glassT < 0.0) { r.glassT = t; r.glassAxis = axis; r.glassMat = m; }
                    r.glassDepth += kMatAtt[m] * len;
                } else if (!stops && m != 0u) {
                    if (kMatPhase[m] == 1u && r.liquidT < 0.0) { r.liquidT = t; r.liquidAxis = axis; r.liquidMat = m; }
                    eye_medium_matter(r.medium, m, t, len);
                }
            } else if (stops || kMatPhase[m] != 0u) {
                stops = kMatLightPass[m] == 0u;
                // светящее свету не преграда: источник вещества стоит внутри своего куска
                if (kMatEmissive[m] == 0.0 && !stops) r.medium.depth += kMatAtt[m] * len;
            }
        }
        if (stops) {
            r.hit = true;
            r.t = t;
            r.axis = axis;
            r.mat = sub_mat(ci, uPageIdx[ci], s);
            return true;
        }
        t = tNext;
        axis = next;
        if (t > t1) return false;
        s[next] += stp[next];
        if ((uint(s[next]) & ~7u) != 0u) return false;
        sMax[next] += sDelta[next];
    }
    return false;
}

// Один луч по кубикам на всё: глаз, тень, отсвет. Гашение копят оба; eye — ещё цвет сред и первые поверхности
Ray ray_march(vec3 ro, vec3 rd, float dist, bool eye) {
    Ray r = Ray(false, dist, -1, 0u, eye_medium_none(), -1.0, -1, 0u, 0.0, -1.0, -1, 0u);
    if (dist <= 0.0) return r;

    // нулевая составляющая даёт NaN в 1/rd ровно на грани клетки
    vec3 sgn = mix(vec3(-1.0), vec3(1.0), greaterThanEqual(rd, vec3(0.0)));
    rd = mix(rd, sgn * 1e-6, lessThan(abs(rd), vec3(1e-6)));
    vec3 rinv = 1.0 / rd;
    ivec3 stp = ivec3(sgn);
    bvec3 up = greaterThan(stp, ivec3(0));

    ivec3 c = ivec3(floor(ro * kInvCell));
    vec3 tMax = ((vec3(c) + max(sgn, vec3(0.0))) * kCell - ro) * rinv;
    vec3 tDelta = vec3(kCell) * abs(rinv);
    float t = 0.0;
    int axis = -1;

    // три оси по полтора тора: 3 * 64 клеток до ближайшего образа и запас
    for (int i = 0; i < 224; ++i) {
        ivec3 wc = c & (kMacroDim - 1);
        uint bi = brick_index(wc);
        if (!brick_non_empty(bi)) {
            ivec3 bc = c >> 3;
            ivec3 c7 = c & 7;
            ivec3 rem = mix(c7 + 1, 8 - c7, up);
            vec3 bMax = tMax + vec3(rem - 1) * tDelta;
            bool bxLtY = bMax.x < bMax.y;
            axis = (bxLtY && bMax.x < bMax.z) ? 0 : ((!bxLtY && bMax.y < bMax.z) ? 1 : 2);
            t = bMax[axis];
            if (t > dist) return r;
            bvec3 hitA = equal(ivec3(axis), ivec3(0, 1, 2));
            ivec3 maxS = mix(c - (bc << 3), (bc << 3) + 7 - c, up);
            ivec3 advS = clamp(ivec3(floor((vec3(t) - tMax) * (abs(rd) * kInvCell))) + 1, ivec3(0), maxS);
            ivec3 nonAxisS = mix(ivec3(0), advS, greaterThanEqual(vec3(t), tMax));
            c += stp * mix(nonAxisS, rem, hitA);
            tMax = mix(tMax + vec3(nonAxisS) * tDelta, bMax + tDelta, hitA);
            continue;
        }
        if (cell_occupied(wc, bi)) {
            uint ci = cell_index(wc);
            uint cls = (uClass[ci >> 2] >> ((ci & 3u) * 8u)) & 0xFFu;
            float tExit = min(min(min(tMax.x, tMax.y), tMax.z), dist);
            if (cls == 1u) {
                r.hit = true;
                r.t = t;
                r.axis = axis;
                r.mat = sub_mat(ci, uPageIdx[ci], ivec3(floor((ro + rd * (t + 1e-4)) * kInvVoxel)) & 7);
                return r;
            }
            if (cls != 0u && ray_cell(r, ci, ro, rd, rinv, stp, vec3(c) * kCell, t, tExit, axis, eye,
                                      (cls & 3u) == 3u, (cls & 4u) != 0u))
                return r;
            if (r.medium.depth > kRayEnds) {
                r.t = tExit;
                return r;
            }
        }
        bool xLtY = tMax.x < tMax.y;
        axis = (xLtY && tMax.x < tMax.z) ? 0 : ((!xLtY && tMax.y < tMax.z) ? 1 : 2);
        t = tMax[axis];
        if (t > dist) return r;
        c[axis] += stp[axis];
        tMax[axis] += tDelta[axis];
    }
    return r;
}

// Доля света, дошедшая до точки
float light_reaches(vec3 ro, vec3 rd, float dist) {
    Ray r = ray_march(ro, rd, dist, false);
    return r.hit ? 0.0 : exp(-r.medium.depth);
}

#endif
