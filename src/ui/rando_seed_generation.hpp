#pragma once

#include <mods/api.h>
#include "../archi/ap_data.hpp"
#include "../../generator/randomizer_type.hpp"

#include <string>

namespace randomizer::ui {

void StartSeedGeneration(Type type, archi::WorldData apData);

void GenerateRandomizerSeed(Type type = Type::DEFAULT, const archi::WorldData& apData = archi::WorldData{});

}
