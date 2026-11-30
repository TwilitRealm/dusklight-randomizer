#pragma once
#include <map>
#include <string>
#include <vector>

#include "types.h"
#include "mods/api.h"
#include "mods/svc/config.h"
#include "nlohmann/json.hpp"
#include "ui/ui_popup_thread.hpp"

namespace randomizer::archi {

enum ItemHandlingFlags {
    None = 0, // No ReceivedItems is sent to you, ever.
    OtherWorlds = 1 << 0, // Indicates you get items sent from other worlds.
    Self = 1 << 1, // Indicates you get items sent from your own world. Requires 0b001 to be set.
    StartingInv = 1 << 2, // Indicates you get your starting inventory sent. Requires 0b001 to be set.
};

enum class HintStatus {
    HINT_UNSPECIFIED = 0,  // The receiving player has not specified any status
    HINT_NO_PRIORITY = 10, // The receiving player has specified that the item is unneeded
    HINT_AVOID = 20,       // The receiving player has specified that the item is detrimental
    HINT_PRIORITY = 30,    // The receiving player has specified that the item is needed
    HINT_FOUND = 40,       // The location has been collected. Status cannot be changed once found.
};

enum class ClientStatus {
    CLIENT_UNKNOWN = 0,
    CLIENT_CONNECTED = 5,
    CLIENT_READY = 10,
    CLIENT_PLAYING = 20,
    CLIENT_GOAL = 30
};

enum class ServerPacket {
    RoomInfo,
    ConnectionRefused,
    Connected,
    ReceivedItems,
    LocationInfo,
    RoomUpdate,
    PrintJSON,
    DataPackage,
    Bounced,
    InvalidPacket,
    Retrieved,
    SetReply
};

enum class ClientPacket {
    Connect,
    ConnectUpdate,
    Sync,
    LocationChecks,
    LocationScouts,
    UpdateHint,
    StatusUpdate,
    Say,
    GetDataPackage,
    Bounce,
    Get,
    Set,
    SetNotify
};

enum class ItemClassification {
    Junk = 0,
    Progressive = 1 << 0,
    Useful = 1 << 1,
    Trap = 1 << 2,
};

// AP protocol structs

struct NetworkVersion {
    int major;
    int minor;
    int build;
};

struct NetworkItem {
    int item;
    int location;
    int player;
    int flags;
};

struct NetworkPlayer {
    int team;
    int slot;
    std::string alias;
    std::string name;
};

struct NetworkSlot {
    std::string name;
    std::string game;
    int type;
    std::vector<int> group_members;
};

struct RoomInfo {
    NetworkVersion version;
    NetworkVersion generator_version;
    std::vector<std::string> tags;
    bool password;
    std::map<std::string, int> permissions;
    int hint_cost;
    int location_check_points;
    std::vector<std::string> games;
    std::map<std::string, std::string> datapackage_checksums;
    std::string seed_name;
    int time;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(RoomInfo, version, generator_version, tags, password, permissions, hint_cost, location_check_points, games, datapackage_checksums, seed_name, time)

struct Connect {
    std::string password;
    std::string game;
    std::string name;
    std::string uuid;
    NetworkVersion version;
    int items_handling;
    std::vector<std::string> tags;
    bool slot_data;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Connect, password, game, name, uuid, version, items_handling, tags, slot_data)

struct GameData {
    std::map<std::string, int> item_name_to_id;
    std::map<std::string, int> location_name_to_id;
    int data_checksum;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(GameData, item_name_to_id, location_name_to_id, data_checksum)

struct JSONMessagePart {
    std::string type;
    std::string text;
    std::string color;
    int flags;
    int player;
    HintStatus hint_status;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(JSONMessagePart, type, text, color, flags, player, hint_status)

struct Bounced {
    std::vector<std::string> teams;
    std::vector<std::string> games;
    std::vector<std::string> slots;
    std::vector<std::string> tags;
    // cant make a struct member have "operator" name as it's a keyword
    nlohmann::json data;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Bounced, teams, games, slots, tags, data)

struct ReceivedItems {
    int index;
    std::vector<NetworkItem> items;
};

ModResult init(ui::OnPopupCloseFunc onClose = nullptr, bool autoClose = false);
void update();
ModResult shutdown();

void loadItemIdsFromDb();

void updateCurrentStage(const char* stageName, int roomId, int layer);

void updateTempleCleared(u16 eventBit);

void sendLocationChecked(int locationId);

void setCurrentCommitedLocation(int locationId);

std::pair<std::string, std::string> getCurrentLocationItemGetMessage();

void setGameComplete();

void sendDeathLink();

void setServerIp(const std::string& ip);
std::string getServerIp();

void setSlotName(const std::string& name);
std::string& getSlotName();

void setSlotPass(const std::string& name);
std::string getSlotPass();

void setSeedId(const std::string& id);
std::string getSeedId();

void setReceivedIndex(int index);
int getReceivedIndex();

void setSeedActive(bool state);
void setIsNewSave(bool state);

void setDeathLinkHandle(ConfigVarHandle handle);
ConfigVarHandle getDeathLinkHandle();
void setDeathLinkActive(bool state);
bool getDeathLinkEnabled();
void onDeathLinkChanged(ModContext* ctx, ConfigVarHandle var, const ConfigVarValue* value,
    const ConfigVarValue* previous, void* user_data);

} // randomizer::archi