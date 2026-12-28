#pragma once

#include <cstdint>

namespace giga::game {

enum class SteerFail : std::uint8_t {
    None = 0,
    // маршрута нет: другая компонента связности либо цель в толще
    NoRoute,
    // единственный шаг — вдоль гравитации: ступенька и есть выход
    StepUp,
    // шаг есть, но пеленга нет (см. kSteerMinBearing2)
    NoBearing,
    // шаг есть, но за ним обрыв, падение с которого ранит
    Edge,
};

}
