#include "ui_popup_thread.hpp"
#include "../session.hpp"

#include <mutex>

#include "mods/api.h"
#include "mods/svc/log.hpp"
#include "mods/svc/ui.h"
#include "m_Do/m_Do_audio.h"

namespace randomizer::ui {

static std::atomic popupStatus = PopopState::NotStarted;
static std::atomic popupProgressValueTarget = 0.0f;
static UiDialogHandle threadDialog;
static UiDialogHandle threadProgressBar;
static std::mutex progressBarMutex;
static std::mutex popupStatusMutex;
static std::string popupStatusMsg;
static float popupProgressValueCurrent = 0.0f;
static OnPopupCloseFunc closeFunc;
static bool autoCloseEnabled = false;

void OnDialogActionOK(ModContext* ctx, UiDialogHandle dialogHandle, void*) {
    mDoAud_seStartMenu(Z2SE_SY_MENU_BACK);
    if (threadDialog == dialogHandle) {
        std::lock_guard lock{progressBarMutex};
        threadDialog = 0;
        threadProgressBar = 0;
    }
    session::svc_mng.ui->dialog_close(ctx, dialogHandle);

    if (closeFunc)
        closeFunc(popupStatus.load());
}

static ModResult buildProgressUpdate(ModContext* ctx, UiElementHandle pane, void*, ModError*) {
    threadProgressBar = 0;
    auto result = session::svc_mng.ui->pane_add_progress(ctx, pane, 0.5f, &threadProgressBar);
    if (result != MOD_OK) {
        mods::log::error("Failed to create seed generation progress bar");
        return MOD_ERROR;
    }
    return MOD_OK;
}

static ModResult buildDialog(const PopupThreadDesc& dialogInfo) {
    UpdatePopupStatusMsg(dialogInfo.body);

    UiDialogDesc desc = UI_DIALOG_DESC_INIT;
    desc.title = dialogInfo.title.c_str();
    desc.body_rml = dialogInfo.body.c_str();
    desc.icon = dialogInfo.icon.c_str();
    desc.variant = UI_DIALOG_NORMAL;
    if (dialogInfo.useProgressBar)
        desc.build = buildProgressUpdate;

    UiDialogAction action = {
        .struct_size = sizeof(UiDialogAction),
        .label = "OK",
        .on_pressed = OnDialogActionOK,
        .user_data = nullptr,
        .keep_open = false,
        .is_disabled = [](ModContext*, void*) {
            // disable button while seed is generating
            return popupStatus.load() == PopopState::InProgress;
        }
    };
    desc.actions = &action;
    desc.action_count = 1;

    if (session::svc_mng.ui->dialog_push(session::svc_mng.mod_ctx, &desc, &threadDialog) != MOD_OK) {
        mods::log::error("Failed to push dialog");
        return MOD_ERROR;
    }

    return MOD_OK;
}

namespace impl {
bool SetupThreadedPopup(const PopupThreadDesc& dialogInfo) {
    if (popupStatus.load() != PopopState::NotStarted)
        return false;
    if (buildDialog(dialogInfo) != MOD_OK)
        return false;

    closeFunc = dialogInfo.onClose;
    autoCloseEnabled = dialogInfo.closeOnFinish;

    popupStatus.store(PopopState::InProgress);
    popupProgressValueTarget.store(0.0f);

    return true;
}

void UpdateProgressBar() {
    std::lock_guard lock{progressBarMutex};
    if (threadProgressBar == 0) {
        return;
    }

    static constexpr float kSpeed = 8.0f;

    // Smoothly update the progress bar depending on what the target value is
    static auto prevTime = std::chrono::steady_clock::now();
    auto curTime = std::chrono::steady_clock::now();
    float deltaTime = std::chrono::duration<float>(curTime - prevTime).count();
    prevTime = curTime;

    float targetValue = popupProgressValueTarget.load(std::memory_order_relaxed);
    auto& currentValue = popupProgressValueCurrent;
    if (targetValue <= currentValue) {
        currentValue = targetValue;
    } else if (targetValue - currentValue > 0.f) {
        currentValue += (targetValue - currentValue) * (1.0f - std::exp(-kSpeed * deltaTime));
    }

    auto* ctx = session::svc_mng.mod_ctx;
    auto* ui_svc = session::svc_mng.ui;
    ui_svc->elem_set_progress(ctx, threadProgressBar, currentValue);
}

void UpdatePopupThreadDialog() {
    static bool isOnFinalDialog = false;

    if (threadDialog == 0) {
        const auto status = popupStatus.load();
        if (status == PopopState::Finished || status == PopopState::Error) {
            popupStatus.store(PopopState::NotStarted);
        }
        isOnFinalDialog = false;
        return;
    }

    auto curpopupStatus = popupStatus.load();
    std::string generationStatus = ReadPopupStatusMsg();

    auto* ctx = session::svc_mng.mod_ctx;
    auto* ui_svc = session::svc_mng.ui;

    // Update the progress bar if we're still attempting to generate
    if (curpopupStatus == PopopState::InProgress) {
        ui_svc->dialog_set_body(ctx, threadDialog, generationStatus.c_str());
    }
    // Change the modal text if we've finished attempting to generate
    else if (!isOnFinalDialog && (curpopupStatus == PopopState::Finished ||
             curpopupStatus == PopopState::Error))
    {
        if (curpopupStatus == PopopState::Finished) {
            popupProgressValueTarget.store(1.f);
            mDoAud_seStartMenu(Z2SE_SY_FILE_SAVE_OK);
            ui_svc->dialog_set_icon(ctx, threadDialog, "celebration");

            if (autoCloseEnabled)
                ui_svc->dialog_close(ctx, threadDialog);
        } else {
            popupProgressValueTarget.store(0.f);
            mDoAud_seStartMenu(Z2SE_SYS_RESULT_WRONG);
            ui_svc->dialog_set_icon(ctx, threadDialog, "error");
        }

        ui_svc->dialog_set_body(ctx, threadDialog, generationStatus.c_str());
        isOnFinalDialog = true;
    }
}
}

void EnablePopupProgressBar() {
    buildProgressUpdate(session::svc_mng.mod_ctx, threadDialog, nullptr, nullptr);
}

void UpdatePopupProgressValue(float progress) {
    popupProgressValueTarget.store(progress, std::memory_order_relaxed);
}

void SetPopupStatus(PopopState state) {
    popupStatus.store(state);
}

void UpdatePopupStatusMsg(const std::string& str) {
    std::lock_guard guard{popupStatusMutex};
    popupStatusMsg = str;
}

std::string ReadPopupStatusMsg() {
    std::lock_guard guard{popupStatusMutex};
    return popupStatusMsg;
}

}