#ifndef GIGA_EYE_MEDIUM
#define GIGA_EYE_MEDIUM

struct EyeMedium {
    // накопленное гашение
    float depth;
    // цвет, свечение и путь, взвешенные этой долей
    vec3 tint;
    vec3 glow;
    float at;
};

EyeMedium eye_medium_none() { return EyeMedium(0.0, vec3(0.0), vec3(0.0), 0.0); }

// Кусок пути гасит заднее по закону exp(-гашение * длина) и ставит на место погашенного свой цвет:
// доля куска — разность прошедшего до него и после
void eye_medium_matter(inout EyeMedium m, uint mat, float t, float len) {
    float after = m.depth + kMatAtt[mat] * len;
    float w = exp(-m.depth) - exp(-after);
    vec3 albedo = pow(kMatAlbedo[mat], vec3(GIGA_GAMMA));
    m.depth = after;
    m.tint += albedo * w;
    m.glow += albedo * (kMatEmissive[mat] * w);
    m.at += (t + 0.5 * len) * w;
}

#ifdef GIGA_VOLUMETRIC_GRID_BINDINGS
// Среда освещена там, откуда она видна глазу
vec3 eye_medium_apply(vec3 lit, EyeMedium m, vec3 ro, vec3 rd) {
    float gone = 1.0 - exp(-m.depth);
    if (gone <= 0.0) return lit;
    vec3 P = ro + rd * (m.at / gone);
    vec3 diffuse, spec;
    light_at(P, vec3(0.0), vec3(0.0), 1.0, diffuse, spec);
    return lit * (1.0 - gone) + m.tint * (diffuse + reflect_light(P, vec3(0.0))) + m.glow;
}
#endif

#endif
