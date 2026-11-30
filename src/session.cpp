#include "session.hpp"

#include <mods/svc/log.hpp>

#include "randomizer_context.hpp"
#include "hooks.hpp"
#include "ui/ui.hpp"
#include "ui/rando_config.hpp"
#include "flags.h"
#include "item_ids.h"
#include "tools.h"
#include "stages.h"
#include "item.hpp"
#include "messages.hpp"
#include "verify_item_functions.h"
#include "../generator/utility/text.hpp"

#include "d/d_com_inf_game.h"
#include "d/d_item.h"
#include "d/d_meter2_info.h"

#include <mods/items.h>

#include <cstdlib>
#include <cstring>
#include <optional>
#include <string_view>
#include <thread>

#include "archipelago.hpp"

namespace randomizer::session {
ServiceManager svc_mng;
std::string g_pending_seed_hash{};
bool g_seedActivated = false;

SaveObserverHandle s_save_observer{};
ItemCheckHandle s_check_resolver{};
ItemGiveHandle s_check_observer{};
ItemGiveHandle s_commit_observer{};
std::vector<StageActorHandle> s_stage_edits{};

constexpr const char* kSeedHashBlobName = "seed_hash";

constexpr const char* kArchiServerBlobName = "archi_ip";
constexpr const char* kArchiSlotBlobName = "archi_slot";
constexpr const char* kArchiPassBlobName = "archi_pass";
constexpr const char* kArchiReceivedSlotBlobName = "last_received_idx";

struct DerivedKey {
    int stage_id;
    u16 key;
};

static ModResult get_string_from_save(const char* blobName, std::string& out_str) {
    size_t size = 0;
    if (svc_mng.save->get_blob(mod_ctx, blobName, nullptr, &size) != MOD_OK || size == 0) {
        mods::log::error("{} not found!", blobName);
        return MOD_ERROR;
    }

    out_str = std::string(size, '\0');
    if (svc_mng.save->get_blob(mod_ctx, blobName, out_str.data(), &size) != MOD_OK) {
        mods::log::error("failed to get {}!", blobName);
        return MOD_ERROR;
    }

    return MOD_OK;
}

template <typename T>
static ModResult set_save_blob(const std::string_view& blob_name, T value) {
    return svc_mng.save->set_blob(svc_mng.mod_ctx, blob_name.data(), (void*)&value, sizeof(T));
}

template <typename T>
static ModResult get_save_blob(const std::string_view& blob_name, T& out_value) {
    size_t size = sizeof(T);
    return svc_mng.save->get_blob(mod_ctx, blob_name.data(), &out_value, &size);
}

std::optional<int> parse_stage_check(const char* name, std::string_view prefix) {
    if (std::strncmp(name, prefix.data(), prefix.size()) != 0) {
        return std::nullopt;
    }
    const char* stage = name + prefix.size();
    if (*stage == '\0' || std::strchr(stage, ':') != nullptr) {
        return std::nullopt;
    }
    const int stageId = getStageID(stage);
    return stageId >= 0 ? std::optional{stageId} : std::nullopt;
}

std::optional<DerivedKey> parse_derived(const char* name, std::string_view prefix) {
    if (std::strncmp(name, prefix.data(), prefix.size()) != 0) {
        return std::nullopt;
    }
    const char* stage_begin = name + prefix.size();
    const char* stage_end = std::strchr(stage_begin, ':');
    if (stage_end == nullptr) {
        return std::nullopt;
    }
    const std::string stage{stage_begin, stage_end};
    const int stage_id = getStageID(stage.c_str());
    if (stage_id < 0) {
        return std::nullopt;
    }
    const int n = std::atoi(stage_end + 1);
    return DerivedKey{stage_id, static_cast<u16>((stage_id << 8) | (n & 0xFF))};
}

std::optional<u32> parse_shop_check(const char* name, std::string_view prefix) {
    if (std::strncmp(name, prefix.data(), prefix.size()) != 0) {
        return std::nullopt;
    }
    const char* stage_begin = name + prefix.size();
    const char* stage_end = std::strchr(stage_begin, ':');
    if (stage_end == nullptr) {
        return std::nullopt;
    }
    const std::string stage{stage_begin, stage_end};
    const int stage_id = getStageID(stage.c_str());
    if (stage_id < 0) {
        return std::nullopt;
    }
    const char* room_begin = stage_end + 1;
    const char* room_end = std::strchr(room_begin, ':');
    if (room_end == nullptr) {
        return std::nullopt;
    }
    const std::string roomStr{room_begin, room_end};
    u8 roomNo = std::atoi(roomStr.c_str());
    const int itemNo = std::atoi(room_end + 1);
    return static_cast<u32>((stage_id << 16) | (roomNo << 8) | (itemNo & 0xFF));
}

std::optional<u16> parse_flag_check(const char* name, std::string_view prefix) {
    if (std::strncmp(name, prefix.data(), prefix.size()) != 0) {
        return std::nullopt;
    }
    const char* value = name + prefix.size();
    char* end = nullptr;
    const unsigned long flag = std::strtoul(value, &end, 10);
    if (value == end || *end != '\0' || flag > 0xFFFF) {
        return std::nullopt;
    }
    return static_cast<u16>(flag);
}

bool set_resolution(
    const ItemCheckInfo* info, ItemCheckResolution* outResult, uint8_t resolvedItem) {
    outResult->item = resolvedItem;
    if (resolvedItem == dItemNo_Randomizer_FOOLISH_ITEM_e) {
        outResult->display_item = randomizer_getRandomFoolishItemModelID(info->name);
    }
    return true;
}

template <typename Map, typename Key>
bool lookup_override(
    const Map& map, Key key, const ItemCheckInfo* info, ItemCheckResolution* outResult) {
    const auto it = map.find(key);
    if (it == map.end()) {
        return false;
    }
    return set_resolution(info, outResult, static_cast<uint8_t>(verifyProgressiveItem(it->second)));
}

int get_ap_location(const ItemGiveInfo* info) {
    auto& ctx = randomizer_GetContext();

    auto getApLocationByOverrideId = [&ctx](const std::string_view& overrideName, u16 key) -> int {
        std::string fullKey = fmt::format("{}_{}", overrideName, key);

        if (!ctx.mOverrideIdToAPLocation.contains(fullKey)) {
            mods::log::trace("Missing location in context! Key: {}", fullKey);
            return -1; // location most likely isn't one we need to care about
        }

        return ctx.mOverrideIdToAPLocation[fullKey];
    };

    if (auto it = ctx.mItemLocations.find(info->check_name); it != ctx.mItemLocations.end()) {
        return it->second.apId;
    }

    if (auto key = parse_derived(info->check_name, ITEM_CHECK_CHEST_PREFIX)) {
        return getApLocationByOverrideId("Chest", key->key);
    }
    if (auto key = parse_derived(info->check_name, ITEM_CHECK_FREESTANDING_PREFIX)) {
        if (key->stage_id == Ook) {
            if (auto it = ctx.mItemLocations.find("Forest Temple Gale Boomerang");
                it != ctx.mItemLocations.end()) {
                return it->second.apId;
            }
            return -1;
        }
        return getApLocationByOverrideId("Freestanding", key->key);
    }
    if (auto flag = parse_flag_check(info->check_name, ITEM_CHECK_GOLDEN_WOLF_PREFIX)) {
        return getApLocationByOverrideId("Wolf", *flag);
    }
    if (auto key = parse_derived(info->check_name, ITEM_CHECK_POE_PREFIX)) {
        return getApLocationByOverrideId("Poe", key->key);
    }
    if (auto stageId = parse_stage_check(info->check_name, ITEM_CHECK_BOSS_PREFIX)) {
        const u16 key = static_cast<u16>((*stageId << 8) | 0x9F);
        return getApLocationByOverrideId("Freestanding", key);
    }
    if (auto key = parse_shop_check(info->check_name, ITEM_CHECK_SHOP_PREFIX)) {
        return getApLocationByOverrideId("Shop", *key);
    }
    if (auto key = parse_derived(info->check_name, ITEM_CHECK_SKY_PREFIX)) {
        return getApLocationByOverrideId("Sky", key->key);
    }

    constexpr std::string_view bugPrefix{ITEM_CHECK_BUG_PREFIX};
    if (std::strncmp(info->check_name, bugPrefix.data(), bugPrefix.size()) == 0) {
        const u8 insect = static_cast<u8>(std::atoi(info->check_name + bugPrefix.size()));
        return getApLocationByOverrideId("Bug", insect);
    }

    return -1;
}

bool resolve_check(ModContext*, const ItemCheckInfo* info, ItemCheckResolution* outResult, void*) {
    auto& ctx = randomizer_GetContext();

    if (auto it = ctx.mItemLocations.find(info->name); it != ctx.mItemLocations.end()) {
        return set_resolution(
            info, outResult, static_cast<uint8_t>(verifyProgressiveItem(it->second.itemId)));
    }

    if (auto key = parse_derived(info->name, ITEM_CHECK_CHEST_PREFIX)) {
        return lookup_override(ctx.mTreasureChestOverrides, key->key, info, outResult);
    }
    if (auto key = parse_derived(info->name, ITEM_CHECK_FREESTANDING_PREFIX)) {
        if (key->stage_id == Ook && info->vanilla_item == dItemNo_BOOMERANG_e) {
            if (auto it = ctx.mItemLocations.find("Forest Temple Gale Boomerang");
                it != ctx.mItemLocations.end()) {
                return set_resolution(info, outResult,
                    static_cast<uint8_t>(verifyProgressiveItem(it->second.itemId)));
            }
            return false;
        }
        return lookup_override(ctx.mFreestandingItemOverrides, key->key, info, outResult);
    }
    if (auto flag = parse_flag_check(info->name, ITEM_CHECK_GOLDEN_WOLF_PREFIX)) {
        return lookup_override(ctx.mGoldenWolfOverrides, *flag, info, outResult);
    }
    if (auto key = parse_derived(info->name, ITEM_CHECK_POE_PREFIX)) {
        return lookup_override(ctx.mPoeOverrides, key->key, info, outResult);
    }
    if (auto stageId = parse_stage_check(info->name, ITEM_CHECK_BOSS_PREFIX)) {
        const u16 key = static_cast<u16>((*stageId << 8) | 0x9F);
        return lookup_override(ctx.mFreestandingItemOverrides, key, info, outResult);
    }
    if (auto key = parse_shop_check(info->name, ITEM_CHECK_SHOP_PREFIX)) {
        return lookup_override(ctx.mShopOverrides, *key, info, outResult);
    }
    if (auto key = parse_derived(info->name, ITEM_CHECK_SKY_PREFIX)) {
        return lookup_override(ctx.mSkyCharacterOverrides, key->key, info, outResult);
    }

    constexpr std::string_view bugPrefix{ITEM_CHECK_BUG_PREFIX};
    if (std::strncmp(info->name, bugPrefix.data(), bugPrefix.size()) == 0) {
        const u8 insect = static_cast<u8>(std::atoi(info->name + bugPrefix.size()));
        if (auto it = ctx.mBugRewardOverrides.find(insect); it != ctx.mBugRewardOverrides.end()) {
            return set_resolution(
                info, outResult, static_cast<uint8_t>(verifyProgressiveItem(it->second)));
        }
        return false;
    }

    return false;
}

void observe_give(ModContext*, const ItemGiveInfo* info, void*) {
    if (info->check_name == nullptr) {
        return;
    }

    auto& ctx = randomizer_GetContext();
    if (const auto it = ctx.mItemLocations.find(info->check_name);
        it != ctx.mItemLocations.end())
    {
        randomizer_setTempFlag(it->second);
    }

    if (auto key = parse_derived(info->check_name, ITEM_CHECK_FREESTANDING_PREFIX);
        key && key->stage_id == Ook)
    {
        if (const auto it = ctx.mItemLocations.find("Forest Temple Gale Boomerang");
            it != ctx.mItemLocations.end())
        {
            randomizer_setTempFlag(it->second);
        }
    }
}

void ap_observe_give(ModContext* ctx, const ItemGiveInfo* info, void* user_data) {
    if (info->check_name == nullptr || info->origin == ITEM_GIVE_ORIGIN_QUEUE || info->origin == ITEM_GIVE_ORIGIN_QUEUE_SILENT) {
        // item was given by archipelago
        return;
    }

    // send data to archi server
    int locationId = get_ap_location(info);
    if (locationId != -1) {
        archi::sendLocationChecked(locationId);
    }else {
        mods::log::trace("AP does not have a location for item: {}", info->check_name);
    }

    // run base observe_give after
    observe_give(ctx, info, user_data);
}

void ap_observe_commit(ModContext* ctx, const ItemGiveInfo* info, void* user_data) {
    if (info->check_name == nullptr)
        return;

    int locationId = get_ap_location(info);

    if (locationId != -1) {
        archi::setCurrentCommitedLocation(locationId);
    }else {
        mods::log::trace("AP does not have a location for item: {}", info->check_name);
    }

}

bool activateSeed(const char* hash, bool archipelago = false) {
    auto& ctx = randomizer_GetContext();
    ctx = RandomizerContext();
    ctx.mArchipelago = archipelago;
    if (auto err = ctx.LoadFromHash(hash); err.has_value() || ctx.mHash.empty()) {
        mods::log::error("failed to load seed {}", hash);
        return false;
    }

    if (messages::activate(ctx) != MOD_OK) {
        ctx = RandomizerContext{};
        return false;
    }

    item::apply_item_data_tables();

    svc_mng.item->set_check_resolver(mod_ctx, nullptr, resolve_check, nullptr, &s_check_resolver);

    if (archipelago) {
        svc_mng.item->observe_gives(mod_ctx, ap_observe_give, nullptr, &s_check_observer);
        svc_mng.item->observe_item_commit(mod_ctx, ap_observe_commit, nullptr, &s_commit_observer);
        archi::setSeedActive(true);
    }else {
        svc_mng.item->observe_gives(mod_ctx, observe_give, nullptr, &s_check_observer);
    }

    registerStageEdits();
    mods::log::info("activated seed {}", ctx.mHash);
    g_seedActivated = true;
    return true;
}

bool isArchipelagoMode() {
    bool result = false;
    svc_mng.game_mode->is_active(svc_mng.mod_ctx, "archipelago", &result);
    return result;
}

void deactivateSeed() {
    if (s_check_resolver != 0) {
        svc_mng.item->clear_check_resolver(mod_ctx, s_check_resolver);
        s_check_resolver = 0;
    }

    if (s_check_observer != 0) {
        svc_mng.item->unobserve_gives(mod_ctx, s_check_observer);
        s_check_observer = 0;
    }

    if (s_commit_observer != 0) {
        svc_mng.item->unobserve_item_commit(mod_ctx, s_commit_observer);
        s_commit_observer = 0;
    }

    for (auto handle : s_stage_edits) {
        svc_mng.stage->remove_actor_edit(mod_ctx, handle);
    }
    s_stage_edits.clear();

    if (randomizer_GetContext().mArchipelago) {
        archi::setSeedActive(false);
    }

    messages::deactivate();
    item::restore_item_data_tables();
    randomizer_GetContext() = RandomizerContext{};
    g_randomizerState = RandomizerState{};
    g_seedActivated = false;
}

void setupRandomizerFile() {
    // Setup file based on randomizer data
    auto& randoData = randomizer_GetContext();
    randoData.mCreatingSave = true;

    // Set starting flags
    // Event Flags
    for (const auto& flag : randoData.mStartEventFlags) {
        dComIfGs_onEventBit(flag);
    }
    // Region Flags
    for (const auto& [region, flags] : randoData.mStartRegionFlags) {
        for (const auto& flag : flags) {
            onRegionFlag(region, flag);
        }
    }

    // Map bits (fills in overworld on map)
    setRegionBit(randoData.mMapBits);

    // Other flags based on starting flags
    if (dComIfGs_isEventBit(CLEARED_FARON_TWILIGHT))
    {
        dComIfGs_onDarkClearLV(0);
        dComIfGs_setLightDropNum(0, 0x10);
        item::exec_item_get(dItemNo_Randomizer_DROP_CONTAINER_e);
        item::exec_item_get(dItemNo_Randomizer_WEAR_KOKIRI_e);
    }

    if (dComIfGs_isEventBit(CLEARED_ELDIN_TWILIGHT))
    {
        dComIfGs_onDarkClearLV(1);
        dComIfGs_setLightDropNum(1, 0x10);
        item::exec_item_get(dItemNo_Randomizer_DROP_CONTAINER02_e);
    }

    if (dComIfGs_isEventBit(CLEARED_LANAYRU_TWILIGHT))
    {
        dComIfGs_onDarkClearLV(2);
        dComIfGs_setLightDropNum(2, 0x10);
        item::exec_item_get(dItemNo_Randomizer_DROP_CONTAINER03_e);
    }

    if (randoData.mSettings[RandomizerContext::SKIP_MINOR_CUTSCENES] == RandomizerContext::ON)
    {
        // Add letter data in this order to more or less reflect an order they can be obtained in game
        static const int letterOrder[] = {3, 2, 4, 7, 5, 6, 13, 12, 10, 9, 8, 15, 0, 14, 11};
        int letterNum = 0;
        for (int i : letterOrder) {
            if (dMenu_Letter::getLetterName(i) != 0) {
                dComIfGs_onLetterGetFlag(i);
                dComIfGs_setGetNumber(letterNum++, i + 1);
            }
        }
        setAllLetterRead();
    }

    // If MDH and the twilights are pre-completed
    if (dComIfGs_isEventBit(MIDNAS_DESPERATE_HOUR_COMPLETED))
    {
        if ((dComIfGs_getSaveData()->getPlayer().getPlayerStatusB().mDarkClearLevelFlag & 0x7) == 0x7)
        {
            dComIfGs_onDarkClearLV(3);
            dComIfGs_onTransformLV(3); // Puts Midna on players back
        }
    }

    // Set starting inventory
    for (const auto& itemId: randoData.mStartingInventory) {
        item::exec_item_get(itemId);
    }

    g_randomizerState = RandomizerState();
    mods::log::debug("Created Rando Save");
    randoData.mCreatingSave = false;
}

void registerStageEdits() {
    auto& ctx = randomizer_GetContext();
    auto stage_of = [](u32 key) -> const char* {
        const u32 stage_id = key >> 16;
        if (stage_id >= sizeof(allStages) / sizeof(allStages[0])) {
            return nullptr;
        }
        return allStages[stage_id];
    };

    for (const auto& [key, patches] : ctx.mObjectPatches) {
        const char* stage = stage_of(key);
        if (stage == nullptr) {
            continue;
        }

        const u8 room = (key >> 8) & 0xFF;
        const s8 layer = static_cast<s8>(key & 0xFF);
        for (const auto& [crc, actor] : patches) {
            StageActorHandle handle{};

            ModResult res;
            if (actor.bytes.size() == RandomizerContext::OBJ_DELETE_SIZE) {
                res = svc_mng.stage->delete_actor(mod_ctx, stage, room, layer, crc, &handle);
            } else {
                res = svc_mng.stage->patch_actor(mod_ctx, stage, room, layer, crc,
                    actor.bytes.data(), actor.bytes.size(), &handle);
            }

            if (res == MOD_OK) {
                s_stage_edits.push_back(handle);
            }
        }
    }

    for (const auto& [key, additions] : ctx.mObjectAdditions) {
        const char* stage = stage_of(key);
        if (stage == nullptr) {
            continue;
        }

        const u8 room = (key >> 8) & 0xFF;
        const s8 layer = static_cast<s8>(key & 0xFF);
        for (const auto& actor : additions) {
            StageActorHandle handle{};
            ModResult rt;
            rt = svc_mng.stage->add_actor(mod_ctx, stage, room, layer, actor.bytes.data(),
                actor.bytes.size(), &handle);
            if (rt == MOD_OK) {
                s_stage_edits.push_back(handle);
            }
        }
    }
}

void reportError(const std::string_view& msg, bool unloadMod) {
    if (!msg.empty())
        pushToast("Archipelago", msg.data(), false);

    if (unloadMod)
        svc_mng.host->fail(svc_mng.mod_ctx, MOD_ERROR, msg.data());
    else
        JUTGamePad::C3ButtonReset::sResetSwitchPushing = true;
}

void setConfigVar(ConfigVarHandle handle, bool value) { svc_mng.config->set_bool(svc_mng.mod_ctx, handle, value); }
void setConfigVar(ConfigVarHandle handle, int value) { svc_mng.config->set_int(svc_mng.mod_ctx, handle, value); }
void setConfigVar(ConfigVarHandle handle, const char* value) { svc_mng.config->set_string(svc_mng.mod_ctx, handle, value); }

bool getBoolConfigVar(ConfigVarHandle handle) {
    bool value = false;
    svc_mng.config->get_bool(svc_mng.mod_ctx, handle, &value);
    return value;
}
int64_t getIntConfigVar(ConfigVarHandle handle) {
    int64_t value = 0;
    svc_mng.config->get_int(svc_mng.mod_ctx, handle, &value);
    return value;
}

void pushToast(const char* title, const std::string& message, bool useFastToast) {
    UiToastDesc desc = UI_TOAST_DESC_INIT;
    desc.title_rml = title;
    desc.body_rml = message.c_str();
    desc.duration_ms = useFastToast ? 500 : 3000;
    if (svc_mng.ui->push_toast(svc_mng.mod_ctx, &desc) != MOD_OK) {
        mods::log::warn("Failed to send message as toast.");
    }
}

ModResult onNewRandoSave(void*, ModError*) {
    const std::string hash = g_pending_seed_hash;
    if (hash.empty())
        return MOD_ERROR;

    deactivateSeed();
    if (!activateSeed(hash.c_str()))
        return MOD_ERROR;

    svc_mng.save->set_blob(svc_mng.mod_ctx, kSeedHashBlobName, hash.data(), hash.size());
    setAncientDocumentNum(0);
    setupRandomizerFile();
    saveAncientDocumentNum();
    return MOD_OK;
}

ModResult onNewArchiSave(void*, ModError*) {
    const std::string ip = archi::getServerIp();
    if (ip.empty())
        return MOD_ERROR;

    const std::string slotName = archi::getSlotName();
    if (slotName.empty())
        return MOD_ERROR;

    const std::string pass = archi::getSlotPass();

    auto hash = archi::getSeedId();
    deactivateSeed();
    if (!activateSeed(hash.c_str(), true))
        return MOD_ERROR;

    archi::setIsNewSave(true);

    svc_mng.save->set_blob(svc_mng.mod_ctx, kArchiServerBlobName, ip.data(), ip.size());
    svc_mng.save->set_blob(svc_mng.mod_ctx, kArchiPassBlobName, pass.data(), pass.size());
    svc_mng.save->set_blob(svc_mng.mod_ctx, kArchiSlotBlobName, slotName.data(), slotName.size());
    svc_mng.save->set_blob(svc_mng.mod_ctx, kSeedHashBlobName, hash.data(), hash.size());
    set_save_blob(kArchiReceivedSlotBlobName, -1);

    setAncientDocumentNum(0);
    setupRandomizerFile();
    saveAncientDocumentNum();
    return MOD_OK;
}

ModResult onRandoSaveLoaded(void*, ModError*) {
    std::string hash;
    if (auto result = get_string_from_save(kSeedHashBlobName, hash); result != MOD_OK) {
        deactivateSeed();
        return result;
    }

    if (randomizer_GetContext().mHash != hash) {
        deactivateSeed();
        activateSeed(hash.c_str());
    }

    loadAncientDocumentNum();
    return MOD_OK;
}

ModResult onArchiSaveLoaded(void*, ModError*) {
    std::string ip;
    if (auto result = get_string_from_save(kArchiServerBlobName, ip); result != MOD_OK) {
        deactivateSeed();
        return result;
    }
    archi::setServerIp(ip);

    std::string slot;
    if (auto result = get_string_from_save(kArchiSlotBlobName, slot); result != MOD_OK) {
        deactivateSeed();
        return result;
    }
    archi::setSlotName(slot);

    std::string pass; // if we dont have a saved password, no need to set it
    if (auto result = get_string_from_save(kArchiPassBlobName, pass); result == MOD_OK) {
        archi::setSlotPass(pass);
    }

    int receivedIdx = -1;
    if (auto result = get_save_blob<int>(kArchiReceivedSlotBlobName, receivedIdx); result == MOD_OK) {
        archi::setReceivedIndex(receivedIdx);
    }

    auto onClose = [](ui::PopopState state) {
        if (state == ui::PopopState::Error) {
            reportError("Session unable to be started.\nReturning to title screen.");
        }
    };

    if (auto result = archi::init(onClose, true); result != MOD_OK) {
        mods::log::error("Saved archipelago data is invalid, unable to load save.");
        return result;
    }

    std::string hash;
    if (auto result = get_string_from_save(kSeedHashBlobName, hash); result != MOD_OK) {
        deactivateSeed();
        return result;
    }

    if (randomizer_GetContext().mHash != hash) {
        deactivateSeed();
        activateSeed(hash.c_str(), true);
    }

    loadAncientDocumentNum();
    return MOD_OK;
}

void onSaveWritten(ModContext*, uint32_t, void*) {
    const std::string hash = randomizer_GetContext().mHash;
    svc_mng.save->set_blob(svc_mng.mod_ctx, kSeedHashBlobName, hash.data(), hash.size());
    saveAncientDocumentNum();

    if (isArchipelagoMode())
        set_save_blob(kArchiReceivedSlotBlobName, archi::getReceivedIndex());
}

void preLoadRandomizerData() {
    // Load text database now so that we don't hitch when opening up the item wheel the first time
    getTextDatabase();

    // Verify current seeds now so we don't hitch when getting seeds in the future
    ui::get_compatible_seed_hashes();

    // Load the excluded locations catalog for the excluded locations menu
    ui::load_excluded_locations();

    if (isArchipelagoMode())
        archi::loadItemIdsFromDb();
}

ConfigVarHandle registerConfigVar(const char* name, int defaultValue) {
    ConfigVarDesc desc = CONFIG_VAR_DESC_INIT;
    desc.name = name;
    desc.type = CONFIG_VAR_INT;
    desc.default_int = defaultValue;

    ConfigVarHandle outHandle;
    svc_mng.config->register_var(svc_mng.mod_ctx, &desc, &outHandle);
    return outHandle;
}

ConfigVarHandle registerConfigVar(const char* name, bool defaultValue) {
    ConfigVarDesc desc = CONFIG_VAR_DESC_INIT;
    desc.name = name;
    desc.type = CONFIG_VAR_BOOL;
    desc.default_bool = defaultValue;

    ConfigVarHandle outHandle;
    svc_mng.config->register_var(svc_mng.mod_ctx, &desc, &outHandle);
    return outHandle;
}

ConfigVarHandle registerConfigVar(const char* name, const char* defaultValue) {
    ConfigVarDesc desc = CONFIG_VAR_DESC_INIT;
    desc.name = name;
    desc.type = CONFIG_VAR_STRING;
    desc.default_string = defaultValue;

    ConfigVarHandle outHandle;
    svc_mng.config->register_var(svc_mng.mod_ctx, &desc, &outHandle);
    return outHandle;
}

TextureReplacementHandle logoTexHandle{};

ModResult onGameModeActivated(void*, ModError* error) {
    ModResult result = hooks::initialize();
    if (result != MOD_OK) {
        return mods::set_error(error, result, "failed to initialize hooks");
    }

    result = svc_mng.save->observe_saves(
        svc_mng.mod_ctx,
        nullptr,
        nullptr,
        onSaveWritten,
        nullptr,
        &s_save_observer);
    if (result != MOD_OK) {
        return mods::set_error(error, result, "failed to initialize save observation");
    }

    const char* logo_path;
    if (isArchipelagoMode())
        logo_path = "res/archi/tex1_608x100_0c1c70378fb8cb46_6.png";
    else
        logo_path = "res/tex1_608x100_0c1c70378fb8cb46_6.png";

    result = svc_mng.texture->register_file(mod_ctx, logo_path, &logoTexHandle);
    if (result != MOD_OK) {
        return mods::set_error(error, result, "failed to register texture replacement");
    }

    result = ui::initialize();
    if (result != MOD_OK) {
        return mods::set_error(error, result, "failed to initialize ui");
    }

    // Preload certain data to prevent hitching that would happen if loading the data as necessary
    std::thread preLoadDataThread{preLoadRandomizerData};
    preLoadDataThread.detach();

    mods::log::info("randomizer game mode activated");
    return MOD_OK;
}

ModResult onNewRandoSaveSelect(void* user_data, GameModeNewSaveState* state, ModError* out_error) {
    ui::g_dialogSelectModeState = state;

    ModResult rt = ui::buildFileSelectGateMenu();
    if (rt != MOD_OK) {
        return mods::set_error(out_error, rt, "Failed to build menu");
    }

    return MOD_OK;
}

ModResult onNewArchiSaveSelect(void* user_data, GameModeNewSaveState* state, ModError* out_error) {
    ui::g_dialogSelectModeState = state;

    ModResult rt = ui::buildArchipelagoGateMenu();
    if (rt != MOD_OK) {
        return mods::set_error(out_error, rt, "Failed to build menu");
    }

    return MOD_OK;
}

void shutdown() {
    deactivateSeed();
    archi::shutdown();
    hooks::uninstall();
    ui::shutdown();
    svc_mng.save->unobserve_saves(mod_ctx, s_save_observer);
    svc_mng.texture->unregister(mod_ctx, logoTexHandle);

    svc_mng.config->unregister_var(svc_mng.mod_ctx, archi::getDeathLinkHandle());
}

ModResult setupArchi(ui::OnPopupCloseFunc onClose) {
    ModResult result = archi::init(onClose);
    if (result != MOD_OK) {
        mods::log::error("failed to initialize archipelago");
        return MOD_ERROR;
    }

    mods::log::info("archipelago connected");
    return MOD_OK;
}

ModResult onGameModeDeactivated(void*, ModError*) {
    shutdown();

    mods::log::info("randomizer game mode deactivated");
    return MOD_OK;
}

ModResult onGameModeUpdate(void*, ModError*) {
    ui::update();
    session::update();
    archi::update();
    return MOD_OK;
}

OverlayHandle archiModelHandle = 0;
ModResult initialize(const ServiceManager& services) {
    svc_mng = services;

    auto result = messages::initialize();
    if (result != MOD_OK) {
        return result;
    }

    const GameModeDesc randoModeDesc = {
        .struct_size = sizeof(GameModeDesc),
        .game_mode_id = "randomizer",
        .full_name = "Randomizer",
        .save_name = "randomizer",
        .user_data = nullptr,
        .on_activated = onGameModeActivated,
        .on_deactivated = onGameModeDeactivated,
        .on_save_loaded = onRandoSaveLoaded,
        .on_new_save = onNewRandoSave,
        .on_new_save_select = onNewRandoSaveSelect,
        .on_tick = onGameModeUpdate,
    };
    result = svc_game_mode->register_game_mode(mod_ctx, &randoModeDesc);
    if (result != MOD_OK) {
        return result;
    }

    archi::setDeathLinkHandle(registerConfigVar("deathlink", false));
    svc_mng.config->subscribe(svc_mng.mod_ctx, archi::getDeathLinkHandle(),
                            archi::onDeathLinkChanged, nullptr, nullptr);

    const GameModeDesc archiModeDesc = {
        .struct_size = sizeof(GameModeDesc),
        .game_mode_id = "archipelago",
        .full_name = "Archipelago",
        .save_name = "archipelago",
        .user_data = nullptr,
        .on_activated = onGameModeActivated,
        .on_deactivated = onGameModeDeactivated,
        .on_save_loaded = onArchiSaveLoaded,
        .on_new_save = onNewArchiSave,
        .on_new_save_select = onNewArchiSaveSelect,
        .on_tick = onGameModeUpdate,
    };
    result = svc_mng.game_mode->register_game_mode(mod_ctx, &archiModeDesc);
    if (result != MOD_OK) {
        return result;
    }

    UiModsPanelDesc panelDesc = UI_MODS_PANEL_DESC_INIT;
    panelDesc.build = [](ModContext* ctx, UiElementHandle pane, void*, ModError*) -> ModResult {
        ModResult result = svc_ui->pane_add_text(ctx, pane,
            "To play, select \"Randomizer\" from the Dusklight menu, then create a new save.",
            nullptr);
        if (result != MOD_OK) {
            return result;
        }

        svc_ui->pane_add_section(ctx, pane, "Archipelago Config");

        UiControlDesc desc = UI_CONTROL_DESC_INIT;
        desc.kind = UI_CONTROL_TOGGLE;
        desc.binding = UI_BINDING_CONFIG_VAR;
        desc.label = "Enable DeathLink";
        desc.help_rml = "Toggles Death Link in all Archipelago sessions.";
        desc.config_var = archi::getDeathLinkHandle();
        result = svc_ui->pane_add_control(ctx, pane, &desc, nullptr);
        if (result != MOD_OK) {
            return result;
        }

        return MOD_OK;
    };
    result = svc_ui->register_mods_panel(mod_ctx, &panelDesc);
    if (result != MOD_OK) {
        return result;
    }

    result = svc_mng.overlay->add_file(svc_mng.mod_ctx, "/res/Object/ArchiItem.arc", "res/Object/ArchiItem.arc", &archiModelHandle);

    return result;
}

void update() {
    if (!g_randomizerState.mInitialized) {
        g_randomizerState._create();
    }
    g_randomizerState.execute();
}

}
