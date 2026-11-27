#include "ap_settings_convert.hpp"

#include "mods/svc/log.hpp"

namespace randomizer::archi {

struct SettingsNameConvert {
    std::string apName;
    std::string dusklightName;
    std::vector<std::pair<std::string, std::string>> optionsConvert;

    std::string tryGetOptionConvert(const std::string& option) const {
        if (optionsConvert.empty()) {
            if (option == "Yes")
                return "On";
            if (option == "No")
                return "Off";
            return option;
        }

        for (const auto& value : optionsConvert) {
            if (value.first == option) {
                return value.second;
            }
        }
        return option;
    }
};

static auto sArchiSettingToDusklight = std::to_array<SettingsNameConvert>({
    {"", ""},
    {"Golden Bugs Shuffled", "Golden Bugs"},
    {"Sky Chracters Shuffled", "Sky Characters"},
    {"NPC Items Shuffled", "Gifts From NPCs"},
    {"Shop Items Shuffled", "Shop Items"},
    {"Hidden Skills Shuffled", "Hidden Skills"},
    {"Open Map", "Unlock Map Regions"},
    {"Increase Wallet", "Logic Increase Wallet Capacity"},
    {"Transform Anywhere", "Logic Transform Anywhere"},
    {"Bonks do Damage", "Bonks Do Damage"},
    {"Lakebed Entrance Requirements", "Lakebed Does Not Require Water Bombs"},
    {"Arbiters Grounds Entrance Requirements", "Arbiters Does Not Require Bulblin Camp"},
    {"Snowpeak Entrance Requirements", "Snowpeak Does Not Require Reekfish Scent"},
    {"City in the Sky Entrance Requirements", "City Does Not Require Filled Skybook"},
    {"Goron Mines Entrance Requirements", "Goron Mines Entrance"},
    {"Palace of Twilight Requirements", "Palace of Twilight Requirements"},
    {"Faron Woods Logic", "Faron Woods Logic"},
    {"Starting ToD", "Starting Time of Day"},
    {"Skip Major Cutscenes", "Skip Major Cutscenes"},
    {"Skip Minor Cutscenes", "Skip Minor Cutscenes"},
    {"Open Door of Time", "Open Door of Time"},
    {"Castle Shortcut", "Lower Hyrule Castle Chandelier"},
    {"Goron Mines Shortcut", "Active Goron Mines Magnets"},
    {"Temple of Time Sword Requirement", "Temple of Time Sword Requirement"},
    {"Sacred Grove Entrance Requirements", "Sacred Grove Does Not Require Skull Kid"},

    {"Ilia Quest", "Ilia Memory Quest"},
    {"Skip Bridge Donation", "Skip Bridge Donation"},
    {"Small Keys On Bosses", "Small Keys on Bosses"},

    {"Dungeon Rewards Progression", "Dungeon Rewards Can Be Anywhere", {
         // these two are functionally identical in terms of tracker logic, so treat it as such
         {"Anything", "On"},
         {"Any Progressive", "On"},
         {"Vanilla", "Off"},
     }},
    {"Small Key Settings", "Small Keys", {
         {"Startwith", "Keysy"},
     }},
    {"Big Key Settings", "Big Keys", {
         {"Startwith", "Keysy"},
     }},
    {"Map and Compass Settings", "Maps and Compasses", {
         {"Startwith", "Start With"},
     }},
    {"Trap Frequency", "Trap Item Frequency", {
         {"No Traps", "None"},
     }},
    {"Damage Magnification", "Logic Damage Multiplier", {
         {"Ohko", "OHKO"},
     }},
    {"Logic Settings", "Logic Rules", {
         {"Glitchless", "All Locations Reachable"},
         {"Glitched", "Beatable Only"},
    }},
    {"Poes Shuffled", "Poe Souls", {
        {"Yes", "All"},
        {"No", "Vanilla"}
    }},
});

static auto sArchiDefaultSettings = std::to_array<std::pair<std::string, std::string>>({
    {"Skip Prologue", "On"},
    {"Faron Twilight Cleared", "On"},
    {"Eldin Twilight Cleared", "On"},
    {"Lanayru Twilight Cleared", "On"},
    {"Skip Midna's Desperate Hour", "On"}
});

const SettingsNameConvert& GetAPSettingNameConvert(const std::string& apSettingName) {
    for (const auto& entry : sArchiSettingToDusklight) {
        if (entry.apName == apSettingName)
            return entry;
    }
    return sArchiSettingToDusklight[0];
}

void createConfigFromArchiSettings(seedgen::config::Config& config,
    const nlohmann::json& apSettingsJson) {
    auto& settings_map = config.GetSettings().GetMap();

    std::vector<std::string> remainingSettings;
    for (const auto& entry : sArchiSettingToDusklight) {
        if (!entry.apName.empty())
            remainingSettings.push_back(entry.apName);
    }

    // fill default settings assumed in ap rando but not dusklight
    for (const auto& [settingName, settingValue] : sArchiDefaultSettings) {
        auto& setting = settings_map.at(settingName);
        setting.SetCurrentOption(settingValue);
    }

    auto items = apSettingsJson.items();
    // update settings using ap config
    for (auto& [apSettingName, apSettingValueJson] : items) {
        auto apSettingValue = apSettingValueJson.get<std::string>();

        const auto& settingConvert = GetAPSettingNameConvert(apSettingName);

        if (!settingConvert.apName.empty()) {
            if (!settings_map.contains(settingConvert.dusklightName)) {
                mods::log::error("Invalid name for Dusklight Setting: {}", settingConvert.dusklightName);
                continue;
            }
            auto& setting = settings_map.at(settingConvert.dusklightName);
            setting.SetCurrentOption(settingConvert.tryGetOptionConvert(apSettingValue));
        } else if (apSettingName == "Castle Requirements") {
            auto& setting = settings_map.at("Hyrule Barrier Requirements");

            setting.SetCurrentOption(apSettingValue);
            if (apSettingValue != "Open") {
                auto reqSettingStr = std::format("Hyrule Barrier {}", apSettingValue);
                auto requirementValue = apSettingsJson["Castle Requirements Count"].get<std::string>();
                settings_map.at(reqSettingStr).SetCurrentOption(requirementValue);
            }
        } else if (apSettingName == "Castle Big Key Requirements") {
            auto& setting = settings_map.at("Hyrule Castle Big Key Requirements");
            setting.SetCurrentOption(apSettingValue);

            if (apSettingValue != "None") {
                auto reqSettingStr = std::format("Hyrule Castle Big Key {}", apSettingValue);
                auto requirementValue = apSettingsJson["Castle Big Key Requirements Count"].get<std::string>();
                settings_map.at(reqSettingStr).SetCurrentOption(requirementValue);
            }
        // settings that are either read elsewhere, or do not matter for local seed data
        }else if (apSettingName == "Castle Requirements Count" ||
                apSettingName == "Castle Big Key Requirements Count" ||apSettingName == "Dungeons Shuffled" ||
                apSettingName == "Early Shadow Crystal" || apSettingName == "Fast Iron Boots" ||
                apSettingName == "Heart Pieces Shuffled" || apSettingName == "Increase Spinner Speed" ||
                apSettingName == "Instant Message Text" || apSettingName == "Modify Shop Models" ||
                apSettingName == "Overworld Shuffled" || apSettingName == "Quick Transform" ||
                apSettingName == "Wallet Size" || apSettingName == "Small Keys On Bosses") {
            continue;
        }else {
            mods::log::debug("Missing Setting: {} Value: {}", apSettingName, apSettingValue);
            continue;
        }

        if (auto foundIt = std::ranges::find(remainingSettings, apSettingName); foundIt != remainingSettings.end()) {
            remainingSettings.erase(foundIt);
        }
    }

    for (const auto& apSettingName : remainingSettings) {
        mods::log::debug("Unused Setting Convert: {}", apSettingName);
    }
}

} // randomizer::archi