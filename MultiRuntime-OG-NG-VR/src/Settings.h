#pragma once

#include <toml++/toml.h>

#include <string>

struct Settings
{
    static void Load()
    {
        constexpr auto path = "Data/F4SE/Plugins/CompanionVoiceCommands.toml"sv;

        try {
            const auto tbl = toml::parse_file(path);

            const auto& vl = tbl["VoiceListener"];
            VoiceAutoStart  = vl["AutoStart"].value_or(true);   // release default: on if key absent
            VoiceCommand    = vl["Command"].value_or<std::string>("");
            VoiceWorkingDir = vl["WorkingDir"].value_or<std::string>("");
            VoiceLogFile    = vl["LogFile"].value_or<std::string>("");
            VoiceShowWindow = vl["ShowWindow"].value_or(false);

            logger::info("Settings loaded from {}", path);
            logger::info("  VoiceListener.AutoStart  = {}", VoiceAutoStart);
            logger::info("  VoiceListener.Command    = {}", VoiceCommand);
            logger::info("  VoiceListener.ShowWindow = {}", VoiceShowWindow);
        } catch (const toml::parse_error& e) {
            logger::warn("Failed to load settings from {}: {}", path, e.what());
        }
    }

    // VoiceListener settings (see MyFallout4Plugin.toml template)
    inline static bool        VoiceAutoStart{ true };   // release default: auto-start even with no toml
    inline static std::string VoiceCommand;
    inline static std::string VoiceWorkingDir;
    inline static std::string VoiceLogFile;
    inline static bool        VoiceShowWindow{ false };
};
