#pragma once

#include "mods/svc/host.h"
#include "mods/svc/log.h"
#include "mods/svc/config.h"
#include "mods/svc/hook.h"
#include "mods/svc/ui.h"
#include "mods/svc/resource.h"
#include "mods/svc/save.h"
#include "mods/svc/stage.h"
#include "mods/svc/item.h"
#include "mods/svc/flow.h"
#include "mods/svc/message.h"
#include "mods/svc/game_mode.h"
#include "mods/svc/texture.h"

#include <string>

#include "mods/svc/overlay.h"
#include "mods/svc/websocket.h"
#include "ui/ui_popup_thread.hpp"

namespace randomizer::session {
struct ServiceManager {
    ModContext* mod_ctx;
    const HostService* host;
    const LogService* log;
    const HookService* hook;
    const UiService* ui;
    const ResourceService* resource;
    const ConfigService* config;
    const SaveService* save;
    const StageService* stage;
    const ItemService* item;
    const FlowService* flow;
    const MessageService* message;
    const GameModeService* game_mode;
    const TextureService* texture;
    const FileService* file;
    const WebSocketService* websocket;
    const OverlayService* overlay;
};

extern ServiceManager svc_mng;
extern std::string g_pending_seed_hash;
extern bool g_seedActivated;

bool isArchipelagoMode();

ModResult initialize(const ServiceManager& services);
ModResult setupArchi(ui::OnPopupCloseFunc onClose);

void update();
void shutdown();

void deactivateSeed();
void setupRandomizerFile();
void registerStageEdits();

void reportError(const std::string_view& msg, bool unloadMod = false);

void setConfigVar(ConfigVarHandle handle, bool value);
void setConfigVar(ConfigVarHandle handle, int value);
void setConfigVar(ConfigVarHandle handle, const char* value);

bool getBoolConfigVar(ConfigVarHandle handle);
int64_t getIntConfigVar(ConfigVarHandle handle);

void pushToast(const char* title, const std::string& message, bool useFastToast);
}
