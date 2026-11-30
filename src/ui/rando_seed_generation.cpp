#include "rando_seed_generation.hpp"

#include <mods/svc/log.hpp>

#include "../session.hpp"
#include "../randomizer_context.hpp"

#include "m_Do/m_Do_audio.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

#include "ui_popup_thread.hpp"

namespace randomizer::ui {

void StartSeedGeneration(Type type, archi::WorldData apData) {
    if (GenerateAndWriteSeed(type, apData)) {
        SetPopupStatus(PopopState::Finished);
    } else {
        SetPopupStatus(PopopState::Error);
    }

    std::string generationStatus = ReadPopupStatusMsg();
    mods::log::debug("{}", generationStatus);
}

void GenerateRandomizerSeed(Type type /*= "DEFAULT"*/, const archi::WorldData& apData /*= archi::WorldData{}*/) {
    CreateThreadedPopup(PopupThreadDesc{
        .title = "Generating Randomizer Seed",
        .body = "Generating Seed...",
        .icon = "verifying",
        .useProgressBar = true
    }, StartSeedGeneration, type, apData);
}

}
