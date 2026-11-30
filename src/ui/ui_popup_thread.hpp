#pragma once

#include <string>
#include <thread>
#include <vector>

#include "mods/svc/ui.h"

namespace randomizer::ui {

enum class PopopState {
    NotStarted,
    InProgress,
    Finished,
    Error,
    FatalError,
};

typedef void (*OnPopupCloseFunc)(PopopState resultState);

struct PopupThreadDesc {
    std::string title;
    std::string body;
    std::string icon;
    bool useProgressBar = false;
    bool closeOnFinish = false;
    OnPopupCloseFunc onClose;
};

namespace impl {
bool SetupThreadedPopup(const PopupThreadDesc& dialogInfo);\
void UpdatePopupThreadDialog();
void UpdateProgressBar();
}

template<class F, class... Args>
bool CreateThreadedPopup(const PopupThreadDesc& dialogInfo, F genFunc, Args&&... args) {
    if (!impl::SetupThreadedPopup(dialogInfo))
        return false;

    std::thread thread(genFunc, std::forward<Args>(args)...);
    thread.detach();

    return true;
}

std::string ReadPopupStatusMsg();

void UpdatePopupStatusMsg(const std::string& str);
void UpdatePopupProgressValue(float progress);
void SetPopupStatus(PopopState state);

}