#pragma once

#include "log.hpp"

#ifndef RANDOMIZER_ONLY
#include "../../src/ui/ui_popup_thread.hpp"
#define UPDATE_PROGRESS_PERCENT(value) randomizer::ui::UpdatePopupProgressValue(value / 100.0f);
#define UPDATE_STATUS_MESSAGE(message) randomizer::ui::UpdatePopupStatusMsg(message); \
                                       utility::platform::Log(message);
#else
#define UPDATE_PROGRESS_PERCENT(value)
#define UPDATE_STATUS_MESSAGE(message) utility::platform::Log(message);
#endif