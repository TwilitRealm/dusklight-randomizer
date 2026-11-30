#include "archipelago.hpp"

#include <queue>

#include "flags.h"
#include "item_ids.h"
#include "paths.hpp"
#include "session.hpp"
#include "tools.h"
#include "../generator/utility/random.hpp"
#include "../generator/utility/yaml.hpp"
#include "../generator/logic/location.hpp"
#include "archi/ap_settings_convert.hpp"
#include "d/d_com_inf_game.h"
#include "d/d_map_path_dmap.h"
#include "d/actor/d_a_alink.h"
#include "JSystem/JStudio/JStudio/ctb.h"
#include "mods/svc/log.hpp"
#include "mods/svc/websocket.hpp"

#include "nlohmann/json.hpp"
#include "ui/rando_seed_generation.hpp"
#include "ui/ui_popup_thread.hpp"

namespace randomizer::archi {
static constexpr int ARCHI_ITEM_OFFSET = 2320000;
static constexpr int ITEM_HANDLING = ItemHandlingFlags::Self | ItemHandlingFlags::OtherWorlds |
                                     ItemHandlingFlags::StartingInv;

struct GameDataPackage {
    std::string checksum;
    std::map<int, std::string> slotItemIdToName;
    std::map<int, std::string> slotLocationIdToName;
};

struct LocationDataOffWorld {
    int slotId;
    int itemId;
};

struct RoomSlotData {
    std::string slotName;
    std::string slotGame;
};

struct CurrentStageInfo {
    bool changed;
    std::string stageName;
    int layer;
    int room;
    u8 floor;
};

static const std::unordered_map<std::string, std::string> gameStageNameToTrackerName = {
    {"D_MN01",  "Lakebed Temple"},
    {"D_MN04",  "Goron Mines"},
    {"D_MN05",  "Forest Temple"},
    {"D_MN06",  "Temple of Time"},
    {"D_MN07",  "City in the Sky"},
    {"D_MN08",  "Palace of Twilight"},
    {"D_MN09",  "Hyrule Castle"},
    {"D_MN10",  "Arbiter's Grounds"},
    {"D_MN11",  "Snowpeak Ruins"},
    {"D_SB00",  "Ice Block Cave"},
    {"D_SB01",  "Cave or Ordeals"},
    {"D_SB02",  "Kakariko Gorge Lantern Cave"},
    {"D_SB03",  "Lake Hylia Lantern Cave"},
    {"D_SB04",  "Goron Stockcave"},
    {"D_SB05",  "Grotto 1"},
    {"D_SB06",  "Grotto 2"},
    {"D_SB07",  "Grotto 3"},
    {"D_SB08",  "Grotto 4"},
    {"D_SB09",  "Grotto 5"},
    {"D_SB10",  "Faron Woods Cave"},
    {"F_SP00",  "Ordon Ranch"},
    {"F_SP102", "Title Screen"},
    {"F_SP103", "Ordon Village"},
    {"F_SP104", "Ordon Spring"},
    {"F_SP108", "Faron Woods"},
    {"F_SP109", "Kakariko Village"},
    {"F_SP110", "Death Mountain"},
    {"F_SP111", "Kakariko Graveyard"},
    {"F_SP112", "Zora's River"},
    {"F_SP113", "Zora's Domain"},
    {"F_SP114", "Snowpeak"},
    {"F_SP115", "Lake Hylia"},
    {"F_SP116", "Hyrule Castle Town"},
    {"F_SP117", "Sacred Grove"},
    {"F_SP118", "Bulblin Camp"},
    {"F_SP121", "Hyrule Field"},
    {"F_SP122", "Castle Town Fields"},
    {"F_SP123", "King Bulbin Fights"},
    {"F_SP124", "Gerudo Desert"},
    {"F_SP125", "Mirror Chamber"},
    {"F_SP126", "Upper Zora's River"},
    {"F_SP127", "Fishing Pond"},
    {"F_SP128", "Hidden Village"},
    {"F_SP200", "Shade's Realm"},
    {"R_SP01",  "Ordon Interiors"},
    {"R_SP107", "Sewers"},
    {"R_SP108", "Coro's Lantern Shop"},
    {"R_SP109", "Kakriko Interiors"},
    {"R_SP110", "Death Mountain Sumo Hall"},
    {"R_SP116", "Hyrule Castle Town Interiors (Telma's bar)"},
    {"R_SP127", "Hena's Cabin"},
    {"R_SP128", "Impaz's House"},
    {"R_SP160", "Hyrule Castle Town Interiors (Jovani, Agitha, Shops, etc)"},
    {"R_SP161", "Star Tent"},
    {"R_SP209", "Sanctuary Basement"},
    {"R_SP300", "Light Arrow cutscenes"},
    {"R_SP301", "Hyrule Castle cutscenes"},
    {"S_MV000", "Deleted"}
};

enum class ConnectionStatus {
    Disconnected,
    Connecting,
    Connected,
    Reconnected,
    Refused,
    Failed
};

// TODO: move all of this into a context struct instead of statics galore

static mods::ws::Connection connection;
static ConfigVarHandle deathLinkHandle;
static std::string curConnectionSession;
static std::string refuseReason;
static RoomInfo roomInfo;
static int slotId = -1;
static int teamId = -1;
static int receivedIndex = -1;
static std::queue<nlohmann::json> jsonQueue;
static std::queue<ReceivedItems> serverItemQueue;
static std::unordered_map<std::string, GameDataPackage> allGameData;
static std::map<int, int> apItemIdToGameId;
static std::map<int, logic::location::Location> apLocationIdToGameLocation;
static std::map<int, LocationDataOffWorld> locationOffWorldData;
static std::map<int, RoomSlotData> allSlotData;
static std::set<int> sentItemLocations;
// temp assignments while debugging
static std::string serverIp = "localhost:38281";
static std::string slotName = "CraftyTP";
static std::string slotPass;
static std::string seedId;
static auto apWorldData = WorldData{};
static std::atomic<ConnectionStatus> connectionStatus;
static bool hasCreatedContext = false;
static bool isSaveActive = false;
static bool isNewSave = false;
static bool isReceivedDeathLink = false;
static CurrentStageInfo stageInfo;
static int currentCommitedLoc = -1;

static void clearSessionInfo() {
    apWorldData.itemPlacements.clear();

    // drain queues without parsing
    while (!jsonQueue.empty())
        jsonQueue.pop();

    while (!serverItemQueue.empty())
        serverItemQueue.pop();

    curConnectionSession.clear();
    refuseReason.clear();
    hasCreatedContext = false;
    connectionStatus = ConnectionStatus::Disconnected;

    currentCommitedLoc = -1;
    slotId = -1;
    teamId = -1;
}

// NetworkVersion, NetworkItem, and NetworkPlayer all use "class" in their json-ified fields,
// which means we cannot use nlohmann's macros for serialization.

inline void to_json(nlohmann::json& nlohmann_json_j, const NetworkVersion& version) {
    nlohmann_json_j = {
        {"major", version.major},
        {"minor", version.minor},
        {"build", version.build},
        {"class", "Version"}
    };
}
inline void from_json(const nlohmann::json& nlohmann_json_j, NetworkVersion& version) {
    nlohmann_json_j.at("major").get_to(version.major);
    nlohmann_json_j.at("minor").get_to(version.minor);
    nlohmann_json_j.at("build").get_to(version.build);
}
inline void to_json(nlohmann::json& nlohmann_json_j, const NetworkItem& item) {
    nlohmann_json_j = {
        {"item", item.item},
        {"location", item.location},
        {"player", item.player},
        {"flags", item.flags},
        {"class", "NetworkItem"}
    };
}
inline void from_json(const nlohmann::json& nlohmann_json_j, NetworkItem& item) {
    nlohmann_json_j.at("item").get_to(item.item);
    nlohmann_json_j.at("location").get_to(item.location);
    nlohmann_json_j.at("player").get_to(item.player);
    nlohmann_json_j.at("flags").get_to(item.flags);
}
inline void to_json(nlohmann::json& nlohmann_json_j, const NetworkPlayer& player) {
    nlohmann_json_j = {
        {"team", player.team},
        {"slot", player.slot},
        {"alias", player.alias},
        {"name", player.name},
        {"class", "NetworkPlayer"}
    };
}
inline void from_json(const nlohmann::json& nlohmann_json_j, NetworkPlayer& player) {
    nlohmann_json_j.at("team").get_to(player.team);
    nlohmann_json_j.at("slot").get_to(player.slot);
    nlohmann_json_j.at("alias").get_to(player.alias);
    nlohmann_json_j.at("name").get_to(player.name);
}
inline void to_json(nlohmann::json& nlohmann_json_j, const NetworkSlot& player) {
    nlohmann_json_j = {
        {"name", player.name},
        {"game", player.game},
        {"type", player.type},
        {"group_members", player.group_members},
        {"class", "NetworkSlot"}
    };
}
inline void from_json(const nlohmann::json& nlohmann_json_j, NetworkSlot& player) {
    nlohmann_json_j.at("name").get_to(player.name);
    nlohmann_json_j.at("game").get_to(player.game);
    nlohmann_json_j.at("type").get_to(player.type);
    nlohmann_json_j.at("group_members").get_to(player.group_members);
}

void queueJsonPacket(const nlohmann::json& data) {
    jsonQueue.push(data);
}

template <typename T>
void queuePacket(const T& packet, const std::string_view& cmdName) {
    nlohmann::json data;
    data["cmd"] = cmdName;
    to_json(data, packet);
    queueJsonPacket(data);
}

void queueLocationScouts(const GameDataPackage& gameDataPackage) {
    std::vector<int> locationIds;
    locationIds.reserve(gameDataPackage.slotLocationIdToName.size());

    for (const auto& key : gameDataPackage.slotLocationIdToName | std::views::keys)
        locationIds.push_back(key);

    queueJsonPacket({
        {"cmd", "LocationScouts"},
        {"locations", locationIds},
        {"create_as_hint", false}
    });
}

static void queueSetPacket(const std::string& key, nlohmann::json value, bool reply = false) {
    queueJsonPacket({
        {"cmd", "Set"},
        {"key", key},
        {"default", value},
        {"want_reply", reply},
        {"operations", {
            {
                {"operation", "replace"},
                {"value", value}
            }
        }}
    });
}

static void queueGetPacket(const std::vector<std::string>& keys) {
    queueJsonPacket({
            {"cmd", "Get"},
            {"keys", keys}
    });
}

static void queueTrackerUpdatePacket(const std::string& updateType, const std::string& value) {
    std::string fullKey = fmt::format("TP_{}_{}_{}", teamId, slotId, updateType);
    queueSetPacket(fullKey, value);
}

static void queueTrackerUpdatePacket(const std::string& updateType, int value) {
    std::string fullKey = fmt::format("TP_{}_{}_{}", teamId, slotId, updateType);
    queueSetPacket(fullKey, value);
}

static void queueTrackerUpdatePacket(const std::string& updateType, bool value) {
    std::string fullKey = fmt::format("TP_{}_{}_{}", teamId, slotId, updateType);
    queueSetPacket(fullKey, value);
}

static void queueStatusUpdatePacket(ClientStatus status) {
    queueJsonPacket({
            {"cmd", "StatusUpdate"},
            {"status", status}
    });
}

static void queueBouncePacket(nlohmann::json bounceData, const std::vector<std::string>* tags = nullptr,
                            const std::vector<std::string>* games = nullptr,
                            const std::vector<std::string>* slots = nullptr) {
    nlohmann::json data = {
        {"cmd", "Bounce"},
    };
    if (games && !games->empty())
        data["games"] = *games;
    if (slots && !slots->empty())
        data["slots"] = *slots;
    if (tags && !tags->empty())
        data["tags"] = *tags;

    data["data"] = bounceData;

    queueJsonPacket(data);
}

static void queueDeathLinkPacket(const std::string& reason, bool formatted = true) {
    std::string cause = formatted ? fmt::format(fmt::runtime(reason), getSlotName()) : reason;

    auto timestamp = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    nlohmann::json bouncePacket = {
        {"time", timestamp},
        {"cause", cause},
        {"source", getSlotName()},
    };

    std::vector<std::string> tags = {"DeathLink"};
    queueBouncePacket(bouncePacket, &tags);
}

static void queueConnectUpdatePacket(bool isDeathLinkEnabled) {
    std::vector<std::string> tags;
    if (isDeathLinkEnabled)
        tags.emplace_back("DeathLink");

    queueJsonPacket({
            {"cmd", "ConnectUpdate"},
            {"items_handling", ITEM_HANDLING},
            {"tags", tags}
    });
}

static void debugGetAllDataStorageValues() {
    static constexpr auto updateTypes = std::to_array({
        "Current Stage",
        "Current Room",
        "Current Floor",
        "Current Layer",
        "Diababa Defeated",
        "Fyrus Defeated",
        "Morpheel Defeated",
        "Stallord Defeated",
        "Blizzeta Defeated",
        "Armogohma Defeated",
        "Argorok Defeated",
        "Zant Defeated",
    });

    std::vector<std::string> allKeys;
    for (auto updateType : updateTypes) {
        std::string fullKey = fmt::format("TP_{}_{}_{}", teamId, slotId, updateType);
        allKeys.push_back(fullKey);
    }
    queueGetPacket(allKeys);
}

static ServerPacket getServerCommandEnumByName(const std::string& name) {
    static std::unordered_map<std::string, ServerPacket> entries = {
        {"RoomInfo", ServerPacket::RoomInfo},
        {"ConnectionRefused", ServerPacket::ConnectionRefused},
        {"Connected", ServerPacket::Connected},
        {"ReceivedItems", ServerPacket::ReceivedItems},
        {"LocationInfo", ServerPacket::LocationInfo},
        {"RoomUpdate", ServerPacket::RoomUpdate},
        {"PrintJSON", ServerPacket::PrintJSON},
        {"DataPackage", ServerPacket::DataPackage},
        {"Bounced", ServerPacket::Bounced},
        {"InvalidPacket", ServerPacket::InvalidPacket},
        {"Retrieved", ServerPacket::Retrieved},
        {"SetReply", ServerPacket::SetReply}
    };

    auto it = entries.find(name);
    if (it != entries.end()) {
        return it->second;
    }

    throw std::runtime_error("unknown command type");
}

static void setLocationCollected(logic::location::Location* location, bool collect) {
    auto& locationMeta = location->GetMetadata();

    if (auto& chestNode = locationMeta["Chest"]) {
        auto tboxId = chestNode[0]["Tbox Id"].as<u8>();
        auto stageId = getStageSaveId(chestNode[0]["Stage"].as<u8>());
        if (collect)
            save_onStageTbox(stageId, tboxId);
        else
            save_offStageTbox(stageId, tboxId);
    }
    if (auto& poeNode = locationMeta["Poe"]) {
        auto flag = poeNode[0]["Flag"].as<u8>();
        auto stageId = getStageSaveId(poeNode[0]["Stage"].as<u8>());
        if (collect)
            dComIfGs_onStageSwitch(stageId, flag);
        else
            dComIfGs_offStageSwitch(stageId, flag);
    }
    if (auto& freeStandingItemNode = locationMeta["Freestanding Item"]) {
        auto flag = freeStandingItemNode[0]["Flag"].as<u8>();
        auto stageId = getStageSaveId(freeStandingItemNode[0]["Stage"].as<u8>());
        // big baba uses tbox, hardcode this edge case
        if (location->GetName() == "Forest Temple Big Baba Key") {
            if (collect)
                save_onStageTbox(stageId, flag);
            else
                save_offStageTbox(stageId, flag);
        }else {
            if (collect)
                save_onStageItem(stageId, flag);
            else
                save_offStageItem(stageId, flag);
        }
    }
    if (auto& eventFlagNode = locationMeta["Event Flag"]) {
        auto flag = eventFlagNode.as<u16>();
        if (collect)
            dComIfGs_onEventBit(flag);
        else
            dComIfGs_offEventBit(flag);
    }
    if (auto& wolfNode = locationMeta["Golden Wolf"]) {
        auto flag = wolfNode[0]["Flag"].as<u16>();
        if (collect)
            dComIfGs_onEventBit(flag);
        else
            dComIfGs_offEventBit(flag);
    }
    if (auto& switchFlagNode = locationMeta["Switch Flag"]) {
        auto flag = switchFlagNode["Flag"].as<u8>();
        auto stageId = getStageSaveId(switchFlagNode["Stage"].as<u8>());
        if (collect)
            dComIfGs_onStageSwitch(stageId, flag);
        else
            dComIfGs_offStageSwitch(stageId, flag);
    }
    if (auto& itemFlagNode = locationMeta["Item Flag"]) {
        auto flag = itemFlagNode["Flag"].as<u8>();
        auto stageId = getStageSaveId(itemFlagNode["Stage"].as<u8>());
        if (collect)
            save_onStageItem(stageId, flag);
        else
            save_offStageItem(stageId, flag);
    }
    if (auto& twilitInsectNode = locationMeta["Twilit Insect"]) {
        auto flag = twilitInsectNode[0]["Flag"].as<u8>();
        auto stageId = getStageSaveId(twilitInsectNode[0]["Stage"].as<u8>());
        if (collect)
            save_onStageTbox(stageId, flag);
        else
            save_offStageTbox(stageId, flag);
    }
}

static std::string getSlotName(int slotId) {
    if (allSlotData.contains(slotId)) {
        auto& slotData = allSlotData.at(slotId);
        return slotData.slotName;
    }
    return "";
}

static std::string getSlotGame(int slotId) {
    if (allSlotData.contains(slotId)) {
        auto& slotData = allSlotData.at(slotId);
        return slotData.slotGame;
    }
    return "";
}

static std::pair<std::string, std::string> getItemAndSlotNameFromSlot(int slotId, int itemId) {
    if (allSlotData.contains(slotId)) {
        auto& slotData = allSlotData.at(slotId);

        if (allGameData.contains(slotData.slotGame)) {
            auto& gameData = allGameData[slotData.slotGame];
            if (gameData.slotItemIdToName.contains(itemId))
                return {slotData.slotName, gameData.slotItemIdToName[itemId]};
        }
        return {slotData.slotName, "Something"};
    }
    return {"Someone", "Something"};
}

static std::string getItemNameFromSlot(int slotId, int itemId) {
    if (allSlotData.contains(slotId)) {
        auto& slotData = allSlotData.at(slotId);

        if (allGameData.contains(slotData.slotGame)) {
            auto& gameData = allGameData[slotData.slotGame];
            if (gameData.slotItemIdToName.contains(itemId))
                return gameData.slotItemIdToName[itemId];
        }
    }
    return "Something";
}

static std::string getLocationNameFromSlot(int slotId, int itemId) {
    if (allSlotData.contains(slotId)) {
        auto& slotData = allSlotData.at(slotId);

        if (allGameData.contains(slotData.slotGame)) {
            auto& gameData = allGameData[slotData.slotGame];
            if (gameData.slotLocationIdToName.contains(itemId))
                return gameData.slotLocationIdToName[itemId];
        }
    }
    return "Somewhere";
}

static void fillApDataOffWorldItemNames() {
    auto& temp = locationOffWorldData;
    for (const auto& [location_id, entry] : locationOffWorldData) {
        apWorldData.offworldItemNames[location_id] = getItemAndSlotNameFromSlot(entry.slotId, entry.itemId).second;
    }
}

static int countJsonPackets(nlohmann::json* rootPacket, const std::string& cmdType) {
    int count = 0;
    for (auto& archiPacket : *rootPacket) {
        auto cmdStr = archiPacket["cmd"].get<std::string>();
        if (cmdType.empty() || cmdStr == cmdType)
            count++;
    }
    return count;
}

static void pushToast(const std::string& message, bool useFastToast = false) {
    session::pushToast("Archipelago", message, useFastToast);
}

void parseRoomInfo() {
    if (connectionStatus != ConnectionStatus::Reconnected) {
        queueJsonPacket({
            {"cmd", "GetDataPackage"},
            {"games", roomInfo.games}
        });
    }

    if (isNewSave) // only check for death link tag on new save
        setDeathLinkActive(std::ranges::any_of(roomInfo.tags, [](std::string& tag) {return tag == "DeathLink";}));

    std::vector<std::string> tags;
    if (getDeathLinkEnabled()) {
        tags.emplace_back("DeathLink");
    }

    Connect connectPacket {
        .password = slotPass,
        .game = "Twilight Princess",
        .name = slotName,
        .uuid = fmt::format("{}_{}", slotName, static_cast<int>(0xFFFF * utility::random::RandomDouble())),
        .version = {0,6,7},
        .items_handling = ITEM_HANDLING,
        .tags = tags,
        .slot_data = true
    };

    queuePacket(connectPacket, "Connect");
}

void parseConnected(nlohmann::json& data) {
    if (connectionStatus == ConnectionStatus::Reconnected) // skip connected parsing if reconnecting to a lobby
        return;
    connectionStatus = ConnectionStatus::Connected;

    auto slotData = data["slot_data"];
    auto version = slotData["World Version"].get<std::string>();

    if (version != "v0.4.0") {
        session::reportError(fmt::format("Invalid World Version in connected slot! Version: {}", version));
        return;
    }

    slotId = data["slot"];
    teamId = data["team"];

    for (const auto& [slot_id, network_slot] : data["slot_info"].items()) {
        allSlotData[std::stoi(slot_id)] = {
            .slotName = network_slot["name"],
            .slotGame = network_slot["game"],
        };
    }

    // create seed config data with connection info
    auto seedHash = slotData["SeedID"].get<std::string>();
    auto seedDataPath = paths::GetRandomizerSeedsPath("archi") / seedHash / "seed.dat";
    setSeedId(seedHash);
    if (!std::filesystem::exists(seedDataPath)) {
        seedgen::config::Config testConfig;
        testConfig.SetSeed(slotData["SeedID"].get<std::string>());
        createConfigFromArchiSettings(testConfig, slotData["Settings"]);

        testConfig.WriteToFile(paths::GetRandomizerPath("archi" ) /  "settings.yaml",
                                          paths::GetRandomizerPath("archi") / "preferences.yaml");
    }else {
        hasCreatedContext = true;
    }
}

void parseConnectionRefused(nlohmann::json& data) {
    std::string errorString;
    int idx = 0;
    for (const auto& errorStr : data["errors"].get<std::vector<std::string>>()) {
        if (idx++ > 0) {
            errorString += ", ";
        }
        errorString += errorStr;
    }

    refuseReason = fmt::format("Failed to connect to Archipelago. Reason(s): {}", errorString);
    connectionStatus = ConnectionStatus::Refused;
}

void parseDataPackage(nlohmann::json& data) {
    // TODO: cache data package checksum in seed data folder (RoomInfo sends data package checksums so we can check there)

    for (const auto& [game_name, gameData] : data["data"]["games"].items()) {
        GameDataPackage& dataPackage = allGameData[game_name];
        for (const auto& [item_name, id] : gameData["item_name_to_id"].items())
            dataPackage.slotItemIdToName[id.get<int>()] = item_name;
        for (const auto& [loc_name, id] : gameData["location_name_to_id"].items())
            dataPackage.slotLocationIdToName[id.get<int>()] = loc_name;
    }

    queueLocationScouts(allGameData["Twilight Princess"]);
}

void parseLocationInfo(nlohmann::json& data) {
    for (const auto& item : data["locations"].get<std::vector<NetworkItem>>()) {
        if (item.player != slotId) { // off world item
            apWorldData.itemPlacements[item.location - ARCHI_ITEM_OFFSET] = dItemNo_Randomizer_ARCHIPELAGO_ITEM_e;
            locationOffWorldData[item.location - ARCHI_ITEM_OFFSET] = {.slotId = item.player, .itemId = item.item};
            continue;
        }

        int convertedID = item.item - ARCHI_ITEM_OFFSET;

        // TEMP until we have our own apworld that doesn't have these items (or they are added to the generator)
        if (convertedID == 16) // convert Water Bombs (3) to Water Bombs 5
            convertedID = 0x16;
        else if (convertedID == 20)
            convertedID = 0x1A; // convert Bomblings (3) to Bomblings 5

        apWorldData.itemPlacements[item.location - ARCHI_ITEM_OFFSET] = convertedID;
    }
}

void parseReceivedItems(const ReceivedItems& data) {
    // if save isn't active, we need to store received items in our own queue until mod api can handle item gives
    if (!isSaveActive) {
        serverItemQueue.emplace(data.index, data.items);
        return;
    }

    if (receivedIndex >= data.index) {
        // no need to parse items already previously parsed
        return;
    }

    bool isSkipNotify = false;

    for (const auto& item : data.items) {
        // archipelago server is always player 0, negative locations denote what type of server item is being sent
        if (item.player == 0 && item.location == -2) {
            isSkipNotify = true;
        }

        int convertedID = apItemIdToGameId[item.item - ARCHI_ITEM_OFFSET];

        if (item.player == slotId) {
            int convertedLocation = item.location - ARCHI_ITEM_OFFSET;

            // ignore items that were just sent by the client
            if (sentItemLocations.contains(convertedLocation)) {
                sentItemLocations.erase(convertedLocation);
                continue;
            }
            if (apLocationIdToGameLocation.contains(convertedLocation)) {
                auto& location = apLocationIdToGameLocation.at(convertedLocation);

                if (isLocationObtained(&location))
                    continue;
                setLocationCollected(&location, true); // if location hasnt been set as collected, set its flags so we can avoid duplicating items on the client

                // sanity check (remove for release)
                if (!isLocationObtained(&location)) {
                    session::reportError(fmt::format("Attempt to set {} as collected failed.", location.GetName()));
                }
            }
        }

        if (item.flags == (int)ItemClassification::Junk) {
            isSkipNotify = true;
        }

        auto flags = isSkipNotify ? ITEM_GIVE_SILENT : 0;
        auto result = session::svc_mng.item->give_item(session::svc_mng.mod_ctx, nullptr, convertedID, flags);
        if (result != MOD_OK) {
            mods::log::warn("Failed to give item: {}", convertedID);
        }
    }

    setReceivedIndex(data.index);
}

void parsePrintJSON(nlohmann::json& data, bool& useFastToast) {
    std::string totalMsg;

    bool skipToast = false;
    if (data.contains("type")) {
        auto type = data["type"].get<std::string>();

        if (type == "Tutorial")
            return;

        if (type == "Goal" || type == "Release" || type == "Collect") {
            useFastToast = true;
        }
    }else {
        skipToast = true;
    }

    for (const auto& textEntry : data["data"].get<std::vector<JSONMessagePart>>()) {
        auto msgPart = textEntry.text;
        if (!textEntry.type.empty()) {
            if (textEntry.type == "player_id") {
                msgPart = getSlotName(std::stoi(msgPart));
            }else if (textEntry.type == "item_id") {
                msgPart = getItemNameFromSlot(textEntry.player, std::stoi(msgPart));
            }else if (textEntry.type == "location_id") {
                msgPart = getLocationNameFromSlot(textEntry.player, std::stoi(msgPart));
            }
        }
        totalMsg += msgPart;
    }

    mods::log::info("{}", totalMsg);

    if (skipToast)
        return;

    pushToast(totalMsg, useFastToast);
}

void parseBounced(nlohmann::json& data) {
    mods::log::debug("Bounced Data: {}", data.dump());
    auto packet = data.get<Bounced>();

    if (packet.tags.empty() || !std::ranges::any_of(packet.tags, [](std::string& tag) {return tag == "DeathLink";}))
        return;

    if (packet.data["source"].get<std::string>() == getSlotName()) {
        return;
    }

    pushToast(packet.data["cause"]);

    isReceivedDeathLink = true;
}

void parseServerJson(nlohmann::json* data) {
    if (data->is_array()) {
        bool useFastToast = false;

        for (auto archiPacket : *data) {
            auto cmdStr = archiPacket["cmd"].get<std::string>();
            mods::log::info("Got command: {}", cmdStr);

            switch (getServerCommandEnumByName(cmdStr)) {
            case ServerPacket::RoomInfo: {
                roomInfo = archiPacket.get<RoomInfo>();
                parseRoomInfo();
                break;
            }
            case ServerPacket::PrintJSON: {
                parsePrintJSON(archiPacket, useFastToast);
                break;
            }
            case ServerPacket::ReceivedItems: {
                int newIdx = archiPacket["index"].get<int>();
                const auto& itemList = archiPacket["items"].get<std::vector<NetworkItem>>();
                parseReceivedItems({.index = newIdx, .items = itemList});
                break;
            }
            case ServerPacket::DataPackage:
                parseDataPackage(archiPacket);
                break;
            case ServerPacket::Connected:
                parseConnected(archiPacket);
                break;
            case ServerPacket::ConnectionRefused:
                // TODO: handle connection rejection
                parseConnectionRefused(archiPacket);
                break;
            case ServerPacket::LocationInfo:
                parseLocationInfo(archiPacket);
                break;
            case ServerPacket::RoomUpdate:
                // break;
            case ServerPacket::Bounced:
                parseBounced(archiPacket);
                break;
            case ServerPacket::InvalidPacket:
                // break;
            case ServerPacket::Retrieved:
                // break;
            case ServerPacket::SetReply:
                // break;
            default:
                mods::log::debug("{} JSON: {}", cmdStr, archiPacket.dump());
                break;
            }
        }
    }
}

bool tryKillPlayer() {
    if (!getDeathLinkEnabled() || !isReceivedDeathLink)
        return false;

    auto linkActor = daAlink_getAlinkActorClass();

    if (!linkActor)
        return false;

    switch (linkActor->mProcID) {
    case daAlink_c::PROC_WAIT:
    case daAlink_c::PROC_TIRED_WAIT:
    case daAlink_c::PROC_MOVE:
    case daAlink_c::PROC_WOLF_WAIT:
    case daAlink_c::PROC_WOLF_TIRED_WAIT:
    case daAlink_c::PROC_WOLF_MOVE:
    case daAlink_c::PROC_ATN_MOVE:
    case daAlink_c::PROC_WOLF_ATN_AC_MOVE: {
        // Check if link is currently in a cutscene or currently in a message-based event.
        if (linkActor->checkEventRun() || linkActor->mMsgFlow.mEventId != 0)
            break;

        dComIfGs_setLife(0);
        return true;
    }
    default:
        break;
    }

    return false;
}

ModResult connect() {
    std::string url;

    // this isn't the best solution but it'll work for now
    if (serverIp.starts_with("localhost") || serverIp.starts_with("127.0.0.1")) {
        url = fmt::format("ws://{}", serverIp);
    }else {
        url = fmt::format("wss://{}", serverIp);
    }

    auto sessionStr = fmt::format("{}_{}", url, slotName); // include slot name with url, so rooms with multiple TP games will work fine.
    if (!curConnectionSession.empty()) {
        if (sessionStr == curConnectionSession) {
            mods::log::debug("Session already active, no need to reconnect.");
            return MOD_OK;
        }else {
            // end previous connection before re-connecting to new socket
            shutdown();
        }
    }
    curConnectionSession = sessionStr;

    connection = mods::ws::connect({.url = url});

    if (connection) {
        mods::log::info("Successfully connected to URL: {}", serverIp);
        return MOD_OK;
    }

    mods::log::error("failed to connect to URL: {}", serverIp);
    return connection.result();
}

void connectToArchipelagoThread() {
    connectionStatus = ConnectionStatus::Connecting;

    if (connect() != MOD_OK) {
        ui::SetPopupStatus(ui::PopopState::Error);
        ui::UpdatePopupStatusMsg("Failed to connect to Archipelago Server.");
        return;
    }

    ui::UpdatePopupStatusMsg("Waiting for Room connection.");

    while (connectionStatus != ConnectionStatus::Connected) {
        if (connectionStatus == ConnectionStatus::Refused) {
            ui::SetPopupStatus(ui::PopopState::Error);
            ui::UpdatePopupStatusMsg(refuseReason);
            clearSessionInfo();
            return;
        }
        if (connectionStatus == ConnectionStatus::Disconnected) {
            ui::SetPopupStatus(ui::PopopState::Error);
            ui::UpdatePopupStatusMsg("Websocket closed before connection was established. IP Address is most likely invalid.");
            return;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    ui::UpdatePopupStatusMsg("Connected. Gathering slot info.");

    auto* test1 = &allGameData;
    auto* test2 = &apWorldData;
    auto* test3 = &connectionStatus;

    while (allGameData.empty() || apWorldData.itemPlacements.empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (!hasCreatedContext) {
        // we should have all the info needed by this point to fill out apWorldData.offworldItemNames
        fillApDataOffWorldItemNames();

        ui::UpdatePopupStatusMsg("Generating Seed...");
        ui::StartSeedGeneration(Type::AP, apWorldData); // generate seed data on this thread instead of creating a new popup

        hasCreatedContext = true;
    }

    ui::UpdatePopupStatusMsg("Connected!");
    ui::SetPopupStatus(ui::PopopState::Finished);
}

ModResult init(ui::OnPopupCloseFunc onClose, bool autoClose) {
    if (connectionStatus == ConnectionStatus::Connected)
        return MOD_OK;

    ui::CreateThreadedPopup(ui::PopupThreadDesc{
        .title = "Connecting to Archipelago",
        .body = "Establishing Websocket...",
        .icon = "verifying",
        .closeOnFinish = autoClose,
        .onClose = onClose,
    }, connectToArchipelagoThread);

    return MOD_OK;
}

void attemptReconnect() {
    int attempts = 0;
    static constexpr int MAX_ATTEMPTS = 10;

    pushToast("Lost connection to Archipelago,\nattempting to reconnect.");

    while (attempts < MAX_ATTEMPTS) {
        mods::log::debug("Attempting reconnect #{}.", attempts);
        curConnectionSession = "";

        if (connect() == MOD_OK)
            break;

        attempts++;
    }

    if (attempts == MAX_ATTEMPTS) {
        session::reportError("Archipelago connection terminated. Returning to main menu.");
    }else {
        mods::log::debug("Reconnection Successful.");
        pushToast("Reconnected to Archipelago.");
        connectionStatus = ConnectionStatus::Reconnected;
    }
}

void update() {
    if (!jsonQueue.empty()) {
        nlohmann::json rootSendJson = nlohmann::json::array();
        while (!jsonQueue.empty()) {
            auto json = jsonQueue.front();
            rootSendJson.push_back(json);
            jsonQueue.pop();
        }

        std::string outText = rootSendJson.dump();
        // mods::log::debug("Sending JSON: {}", outText);
        auto result = connection.send_text(outText);
        if (result != MOD_OK) {
            mods::log::warn("Failed to send json data to server.");
        }
    }

    mods::ws::Event event;
    while (mods::ws::poll(event)) {
        if (event.type == WEBSOCKET_EVENT_MESSAGE) {
            std::string jsonStr(reinterpret_cast<const char*>(event.data.data()), event.data.size());
            nlohmann::json json = nlohmann::json::parse(jsonStr);
            parseServerJson(&json);
        } else if (event.type == WEBSOCKET_EVENT_CLOSED) {
            mods::log::info("Websocket closed!");

            if (connectionStatus == ConnectionStatus::Reconnected || connectionStatus == ConnectionStatus::Connected)
                attemptReconnect();
            else
                clearSessionInfo();
        }
    }

    if (!isSaveActive)
        return;

    if (!serverItemQueue.empty()) {
        while (!serverItemQueue.empty()) {
            auto& receivedItems = serverItemQueue.front();
            parseReceivedItems(receivedItems);
            serverItemQueue.pop();
        }
        return; // end update early to prevent same frame death links (could cause issues)
    }

    if (stageInfo.changed) {
        queueTrackerUpdatePacket("Current Stage", stageInfo.stageName);
        queueTrackerUpdatePacket("Current Room", stageInfo.room);
        queueTrackerUpdatePacket("Current Layer", stageInfo.layer);
        queueTrackerUpdatePacket("Current Floor", stageInfo.floor);
        stageInfo.changed = false;
    }else if (dMapInfo_c::mNowStayFloorNo != stageInfo.floor) {
        stageInfo.floor = (u8)dMapInfo_c::mNowStayFloorNo;
        queueTrackerUpdatePacket("Current Floor", stageInfo.floor);
    }

    tryKillPlayer();
}

ModResult shutdown() {
    mods::log::info("Ending archipelago connection.");
    clearSessionInfo();
    return connection.close();
}

void loadItemIdsFromDb() {
    auto itemDataTree = LOAD_EMBED_YAML(RANDO_DATA_PATH "items.yaml");
    for (const auto& itemNode : itemDataTree) {
        auto idNode = itemNode["APItemId"];
        if (!idNode)
            continue;

        auto itemId = itemNode["Id"].as<int>();
        auto apItemId = idNode.as<int>();
        apItemIdToGameId[apItemId] = itemId;
    }

    auto locationDataTree = LOAD_EMBED_YAML(RANDO_DATA_PATH "locations.yaml");

    for (const auto& locationNode : locationDataTree) {
        auto metadata = locationNode["Metadata"];
        auto name = locationNode["Name"].as<std::string>();

        bool excludedCategory = false;
        for (const auto& categoryNode : locationNode["Categories"]) {
            auto category = categoryNode.as<std::string>();

            if (category == "Hint Sign" || category == "Warp Portal") {
                excludedCategory = true;
                break;
            }
        }
        if (excludedCategory)
            continue;

        if (metadata["Twilit Insect"].IsDefined()) {
            continue;
        }

        int apLocationId = metadata["APLocationId"].as<int>(-1);

        if (apLocationId == -1) {
            mods::log::warn("Location {} Missing APLocationID.", name);
            continue;
        }

        apLocationIdToGameLocation.emplace(apLocationId, logic::location::Location(
            apLocationId,
            name,
            {},
            nullptr,
            logic::item::Nothing.get(),
            false,
            "",
            "",
            metadata
        ));
    }
}

void updateCurrentStage(const char* stageName, int roomId, int layer) {
    if (!isSaveActive)
        return;

    std::string curStage = stageName;
    if (auto nameIt = gameStageNameToTrackerName.find(curStage); nameIt != gameStageNameToTrackerName.end()) {
        curStage = nameIt->second;
    }

    stageInfo.stageName = curStage;
    stageInfo.room = roomId;
    stageInfo.layer = layer;

    int saveId = getStageSaveId(stageName); // set floor to 0 only when the stage isn't a dungeon
    if (!(saveId >= 0x10 && saveId <= 0x18)) {
        stageInfo.floor = 0;
    }

    stageInfo.changed = true;
}

void updateTempleCleared(u16 eventBit) {
    switch (eventBit) {
        case FOREST_TEMPLE_CLEARED:
            queueTrackerUpdatePacket("Diababa Defeated", true);
            break;
        case GORON_MINES_CLEARED:
            queueTrackerUpdatePacket("Fyrus Defeated", true);
            break;
        case LAKEBED_TEMPLE_CLEARED:
            queueTrackerUpdatePacket("Morpheel Defeated", true);
            break;
        case ARBITERS_GROUNDS_CLEARED:
            queueTrackerUpdatePacket("Stallord Defeated", true);
            break;
        case SNOWPEAK_RUINS_CLEARED:
            queueTrackerUpdatePacket("Blizzeta Defeated", true);
            break;
        case TEMPLE_OF_TIME_CLEARED:
            queueTrackerUpdatePacket("Armogohma Defeated", true);
            break;
        case CITY_IN_THE_SKY_CLEARED:
            queueTrackerUpdatePacket("Argorok Defeated", true);
            break;
        case PALACE_OF_TWILIGHT_CLEARED:
            queueTrackerUpdatePacket("Zant Defeated", true);
            break;
    }
}

void sendLocationChecked(int locationId) {
    sentItemLocations.emplace(locationId);

    queueJsonPacket({
        {"cmd", "LocationChecks"},
        {"locations", {
            ARCHI_ITEM_OFFSET + locationId
        }}
    });
}

void setCurrentCommitedLocation(int locationId) {
    if (currentCommitedLoc != -1 && currentCommitedLoc != locationId) {
        mods::log::warn("Commited Location {} being overwritten to {}", currentCommitedLoc, locationId);
    }

    currentCommitedLoc = locationId;
}

std::pair<std::string, std::string> getCurrentLocationItemGetMessage() {
    if (currentCommitedLoc != -1 && locationOffWorldData.contains(currentCommitedLoc)) {
        auto& locationData = locationOffWorldData[currentCommitedLoc];
        currentCommitedLoc = -1;

        return getItemAndSlotNameFromSlot(locationData.slotId, locationData.itemId);
    }
    return {"Someone", "Something"};
}

void setGameComplete() {
    queueStatusUpdatePacket(ClientStatus::CLIENT_GOAL);
}

void sendDeathLink() {
    static auto deathMessages = std::to_array<std::string>({
        "{} couldn't become a wolf in time.",
        "{} ran out of hearts.",
        "{} used the spinner too much.",
        "{} got smushed while using the Dominion Rod.",
        "{} used both Clawshots at the same time.",
        "{} blew themselves up.",
        "{} froze to death in Snowpeak.",
        "{} lost the game.",
        "{} became a twilight spirit.",
        "{} got defeated by Ganondorf's forces."
    });

    if (!getDeathLinkEnabled())
        return;

    if (isReceivedDeathLink) {
        isReceivedDeathLink = false;
    }else {
        queueDeathLinkPacket(deathMessages[utility::random::Random(0, deathMessages.size())]);
    }
}

void setServerIp(const std::string& ip) { serverIp = ip; }
std::string getServerIp() { return serverIp; }

void setSlotName(const std::string& name) { slotName = name; }
std::string& getSlotName() { return slotName; }

void setSlotPass(const std::string& name) { slotPass = name; }
std::string getSlotPass() { return slotPass; }

void setSeedId(const std::string& id) { seedId = id; }
std::string getSeedId() { return seedId; }

void setReceivedIndex(int index) {
    receivedIndex = index;
}
int getReceivedIndex() { return receivedIndex; }

void setSeedActive(bool state) { isSaveActive = state; }
void setIsNewSave(bool state) { isNewSave = state; }

void setDeathLinkHandle(ConfigVarHandle handle) {
    deathLinkHandle = handle;
}

ConfigVarHandle getDeathLinkHandle() {
    return deathLinkHandle;
}

void setDeathLinkActive(bool state) {
    session::setConfigVar(deathLinkHandle, state);
}

bool getDeathLinkEnabled() {
    return session::getBoolConfigVar(deathLinkHandle);
}

void onDeathLinkChanged(ModContext* ctx, ConfigVarHandle var, const ConfigVarValue* value,
    const ConfigVarValue* previous, void* user_data) {
    if (!session::isArchipelagoMode())
        return;

    if (previous->bool_value != value->bool_value)
        queueConnectUpdatePacket(value->bool_value);
}

} // randomizer::archi