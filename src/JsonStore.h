#pragma once

#include "Model.h"

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

class JsonStore {
public:
    JsonStore() = default;
    explicit JsonStore(std::filesystem::path root);

    void setRoot(std::filesystem::path root);
    bool initialize(std::string& error) const;
    using Path = std::filesystem::path;
    Path save(const TasData& tas, std::string& error, const Path& folder = {},
              const Path* loaded = nullptr) const;
    Path createFolder(const Path& parent, const std::string& name, std::string& error) const;
    bool deleteFolder(const Path& folder, std::string& error) const;
    Path moveShot(const Path& file, const Path& folder, std::string& error) const;
    std::string relativeName(const Path& file) const;
    bool matches(const Path& file, const Path& folder, const std::string& query) const;
    std::optional<TasData> load(const std::filesystem::path& path, std::string& error) const;
    bool erase(const std::filesystem::path& path, std::string& error) const;
    // Index zero holds files without a recognizable player count.
    using FileGroups = std::array<std::vector<std::filesystem::path>, maxTasPlayers + 1>;
    FileGroups list(std::string& error, std::vector<Path>* folders = nullptr) const;
    bool changeFavourite(PluginSettings& settings, const Path& from, const Path& to,
                         std::string& error) const;
    bool saveSettings(const PluginSettings& settings, std::string& error) const;
    std::optional<PluginSettings> loadSettings(std::string& error) const;
    const std::filesystem::path& root() const;

private:
    std::filesystem::path root_;

    void checkFolder(const Path& folder) const;
    void checkShot(const Path& path) const;
    static std::string safeName(const std::string& name);
    std::filesystem::path settingsPath() const;
};
