#ifndef GIGA_EYE_MEDIUM
#define GIGA_EYE_MEDIUM

const float kAbsorbLiquid = 1.45;
const float kAbsorbGasDark = 0.76;
const float kAbsorbGasClear = 0.22;
// exp(−0.6·0.5) ≈ 74%: стекло в 0.5 м читается тоном, а квартиры за ним видны
const float kAbsorbGlass = 0.6;
const float kLiquidSurface = 0.06;
const float kMediumOpaque = 5.6;
const float kSigmaOpaque = 1.85;
const float kSigmaClear = 0.45;
const float kDensNorm = 0.001;
const float kDensBase = 0.55;
const float kDensSlope = 0.45;
const float kDensScaleMin = 0.75;
const float kDensScaleMax = 1.45;

struct EyeMedium {
    float depth;
    vec3 od;
    vec3 tint;
    vec3 glow;
    // путь до рассеяния, взвешенный светом, который среда вернула глазу
    float at;
    bool liquidEntered;
};

EyeMedium eye_medium_none() {
    EyeMedium m;
    m.depth = 0.0;
    m.od = vec3(0.0);
    m.tint = vec3(0.0);
    m.glow = vec3(0.0);
    m.at = 0.0;
    m.liquidEntered = false;
    return m;
}

bool eye_medium_glass_mat(uint smi) {
    return kMatLightPass[smi] == 1u && kMatEmissive[smi] == 0.0;
}

void eye_medium_depth(inout EyeMedium m, float wgt, float t, float len) {
    m.at += (t + 0.5 * len) * (exp(-m.depth) - exp(-m.depth - wgt));
    m.depth += wgt;
}

void eye_medium_glass(inout EyeMedium m, uint smi, float t, float len) {
    float wgt = kAbsorbGlass * max(len, 0.0);
    vec3 linAlb = kMatAlbedo[smi] * kMatAlbedo[smi];
    eye_medium_depth(m, wgt, t, len);
    m.od += wgt * mix(vec3(kSigmaOpaque), vec3(kSigmaClear), linAlb);
    m.tint += linAlb * wgt;
}

void eye_medium_matter(inout EyeMedium m, uint mm, float t, float len) {
    uint mmi = min(mm, kMatSurfaceCount - 1u);
    uint phase = kMatPhase[mmi];
    vec3 linAlb = kMatAlbedo[mmi] * kMatAlbedo[mmi];
    float k = kAbsorbLiquid;
    if (phase != 1u) {
        float linLum = dot(linAlb, vec3(0.2126, 0.7152, 0.0722));
        k = mix(kAbsorbGasDark, kAbsorbGasClear, smoothstep(0.05, 0.28, linLum));
    } else {
        k *= clamp(kDensBase + kDensSlope * kMatDensity[mmi] * kDensNorm,
                   kDensScaleMin, kDensScaleMax);
    }
    float segLen = max(len, 0.0);
    float wgt = k * segLen;
    if (phase == 1u && !m.liquidEntered) {
        m.liquidEntered = true;
        wgt += kLiquidSurface;
    }
    eye_medium_depth(m, wgt, t, segLen);
    m.od += wgt * mix(vec3(kSigmaOpaque), vec3(kSigmaClear), linAlb);
    m.tint += linAlb * wgt;
    float emitScale = (phase == 2u) ? (segLen * 0.55) : (wgt * 0.95);
    m.glow += linAlb * (kMatEmissive[mmi] * emitScale);
}

#ifdef GIGA_VOLUMETRIC_GRID_BINDINGS
// Среда между глазом и тем, что за ней: гасит заднее и рассеивает свет своего места
vec3 eye_medium_apply(vec3 lit, EyeMedium m, vec3 ro, vec3 rd) {
    if (m.depth <= 0.0) return lit;
    vec3 P = ro + rd * (m.at / max(1.0 - exp(-m.depth), 1e-6));
    vec3 diffuse, spec;
    light_at(P, vec3(0.0), vec3(0.0), 1.0, diffuse, spec);
    vec3 trans = exp(-m.od);
    vec3 emitOut = m.glow / (vec3(1.0) + m.glow * 0.55);
    return lit * trans + m.tint / m.depth * (diffuse + reflect_light(P, vec3(0.0))) * (vec3(1.0) - trans) + emitOut;
}
#endif

#endif
