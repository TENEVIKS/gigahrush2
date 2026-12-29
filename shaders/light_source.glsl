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
