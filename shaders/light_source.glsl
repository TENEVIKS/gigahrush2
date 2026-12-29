#ifndef LIGHT_SOURCE_GLSL
#define LIGHT_SOURCE_GLSL

struct PointLight {
    // xyz = место, м; w = дальность, м
    vec4 posRadius;
    // rgb = линейный цвет, w = сила
    vec4 colorIntensity;
    // xyz = ось источника (единичная), w = cos(угол / 2): у шара −1
    vec4 dirCone;
};

// Свет источника в точке без заслонения; toL — от точки к источнику. Зажим: косинус единичных векторов бывает меньше −1
vec3 lamp_flux(PointLight lt, vec3 toL) {
    float d = max(length(toL), 1e-3);
    float a = max(1.0 - d / max(lt.posRadius.w, 1e-3), 0.0);
    float cone = clamp(dot(lt.dirCone.xyz, toL) / -d, -1.0, 1.0) >= lt.dirCone.w ? 1.0 : 0.0;
    return lt.colorIntensity.rgb * (lt.colorIntensity.w * a * a * cone);
}

// 1 мм — защита от округления: ошибка float на длине тора 3e-5 м, точка на грани кубика не мигает
const float kLampEndM = 0.001;

// Байты клетки — из gpu_light_grid.h через -D: слоты = байты/4 минус слово счётчика
const uint kLightCellSlots = uint(GIGA_LIGHT_CELL_BYTES) / 4u - 1u;

struct LightGridCell {
    uint count;
    uint lightIndices[kLightCellSlots];
};

// Клеток поля отсвета по оси; клетка 1 м, слов на клетку два: rgb и счёт накопленных лучей, по 16 бит
const int kReflectDim = GIGA_REFLECT_DIM;

uint reflect_index(ivec3 c) {
    c &= kReflectDim - 1;
    return (uint(c.x) + uint(c.y) * uint(kReflectDim) + uint(c.z) * uint(kReflectDim * kReflectDim)) * 2u;
}

#endif
