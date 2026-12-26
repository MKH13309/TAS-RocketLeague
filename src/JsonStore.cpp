#include "JsonStore.h"
#include "JsonCodec.h"

#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <fstream>

namespace {
// Stop at the header in new files. Older exports put frames before player_count,
// so count the first frame's player objects without decoding the entire replay.
struct PlayerCountReader : nlohmann::json_sax<nlohmann::json> {
    std::size_t count{};
    int depth{};
    std::string keyName;
    bool inFrames{};
    bool inPlayers{};
    std::size_t players{};

    bool key(string_t& name) override {
        keyName = name;
        if (inFrames && depth == 3 && name == "car") {
            count = 1; // Schema 2 stored a single car per frame.
            return false;
        }
        return true;
    }

    bool number_unsigned(number_unsigned_t value) override {
        if (depth == 1 && keyName == "player_count") {
            count = value <= maxTasPlayers ? static_cast<std::size_t>(value) : 0;
            return false;
        }
        if (depth == 1 && keyName == "schema_version" && value == 2) {
            count = 1;
            return false;
        }
        return true;
    }

    bool start_object(std::size_t) override {
        if (inPlayers && depth == 4) ++players;
        ++depth;
        return true;
    }
    bool end_object() override { --depth; return true; }
    bool start_array(std::size_t) override {
        if (depth == 1 && keyName == "frames") inFrames = true;
        if (inFrames && depth == 3 && keyName == "players") inPlayers = true;
        ++depth;
        return true;
    }
    bool end_array() override {
        --depth;
        if (inPlayers && depth == 3) {
            count = players <= maxTasPlayers ? players : 0;
            return false;
        }
        if (depth == 1) inFrames = false;
        return true;
    }
    bool null() override { return true; }
    bool boolean(bool) override { return true; }
    bool number_integer(number_integer_t) override { return true; }
    bool number_float(number_float_t, const string_t&) override { return true; }
    bool string(string_t&) override { return true; }
    bool binary(binary_t&) override { return true; }
    bool parse_error(std::size_t, const std::string&, const nlohmann::json::exception&) override {
        return false;
    }
};
}

JsonStore::JsonStore(std::filesystem::path root) : root_(std::move(root)) {}

void JsonStore::setRoot(std::filesystem::path root) {
    root_ = std::move(root);
}

bool JsonStore::initialize(std::string& error) const {
    try {
        std::filesystem::create_directories(root_);
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

namespace {
bool linked(const std::filesystem::path& path) {
    const auto flags = GetFileAttributesW(path.c_str());
    return flags == INVALID_FILE_ATTRIBUTES || (flags & FILE_ATTRIBUTE_REPARSE_POINT);
}
}

void JsonStore::checkFolder(const Path& folder) const {
    auto current = folder;
    while (current != root_) {
        const auto parent = current.parent_path();
        const auto leaf = current.filename();
        if (parent == current || leaf.empty() || leaf == "." || leaf == ".." ||
            linked(current) || !std::filesystem::is_directory(current))
            throw std::runtime_error("Choose a folder inside the TAS library");
        current = parent;
    }
}

void JsonStore::checkShot(const Path& path) const {
    checkFolder(path.parent_path());
    if (_wcsicmp(path.extension().c_str(), L".json") ||
        !_wcsicmp(path.filename().c_str(), L"settings.json") ||
        linked(path) || !std::filesystem::is_regular_file(path))
        throw std::runtime_error("Invalid TAS file");
}

JsonStore::Path JsonStore::createFolder(const Path& parent, const std::string& name,
                                         std::string& error) const {
    try {
        checkFolder(parent);
        if (name.empty() || name.size() > 100 || name.back() == '.' || name.back() == ' ' ||
            name.find_first_of("\\/:*?\"<>|") != std::string::npos ||
            std::any_of(name.begin(), name.end(), [](unsigned char ch) { return ch < 32; }))
            throw std::runtime_error("Enter a valid folder name");
        const auto path = parent / Path(std::u8string(name.begin(), name.end()));
        if (!std::filesystem::create_directory(path))
            throw std::runtime_error("Folder already exists");
        return path;
    } catch (const std::exception& e) {
        error = e.what();
        return {};
    }
}

bool JsonStore::deleteFolder(const Path& folder, std::string& error) const {
    try {
        if (folder.empty() || folder == root_)
            throw std::runtime_error("The TAS library cannot be deleted");
        checkFolder(folder);
        // Only remove an empty directory, even if its contents changed since confirmation.
        if (!RemoveDirectoryW(folder.c_str())) {
            const auto code = GetLastError();
            if (code == ERROR_DIR_NOT_EMPTY)
                throw std::runtime_error("Move all files and subfolders out before deleting this folder");
            throw std::system_error(code, std::system_category(), "Could not delete folder");
        }
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

JsonStore::Path JsonStore::moveShot(const Path& file, const Path& folder, std::string& error) const {
    try {
        checkShot(file);
        checkFolder(folder);
        const auto target = folder / file.filename();
        if (target == file) return file;
        // MoveFile never replaces an existing destination.
        if (!MoveFileW(file.c_str(), target.c_str()))
            throw std::system_error(GetLastError(), std::system_category(), "Move failed");
        return target;
    } catch (const std::exception& e) {
        error = e.what();
        return {};
    }
}

std::string JsonStore::relativeName(const Path& file) const {
    const auto text = file.lexically_relative(root_).generic_u8string();
    return {text.begin(), text.end()};
}

bool JsonStore::matches(const Path& file, const Path& folder, const std::string& query) const {
    if (!folder.empty() && file.parent_path() != folder) return false;
    if (query.empty()) return true;
    auto name = file.lexically_relative(root_);
    name.replace_extension();
    const auto needle = Path(std::u8string(query.begin(), query.end()));
    return FindStringOrdinal(FIND_FROMSTART, name.c_str(), -1, needle.c_str(), -1, TRUE) >= 0;
}

JsonStore::Path JsonStore::save(const TasData& tas, std::string& error, const Path& folder,
                                const Path* loaded) const {
    try {
        if (tas.name.empty()) {
            throw std::runtime_error("TAS name cannot be empty");
        }
        std::filesystem::create_directories(root_);
        const auto& destination = folder.empty() ? root_ : folder;
        checkFolder(destination);
        const auto target = destination / (safeName(tas.name) + ".json");
        if (_wcsicmp(target.filename().c_str(), L"settings.json") == 0) {
            throw std::runtime_error("Choose a TAS name other than settings");
        }
        if (loaded && *loaded != target && std::filesystem::exists(target))
            throw std::runtime_error("A different shot has that name here. Choose another name or folder.");
        auto temporary = target;
        temporary += ".tmp";

        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        JsonCodec::writeTas(output, tas);
        output.close();
        if (!output) {
            throw std::runtime_error("Could not write TAS file");
        }

        std::error_code code;
        std::filesystem::rename(temporary, target, code);
        if (code) {
            throw std::runtime_error(code.message());
        }
        return target;
    } catch (const std::exception& exception) {
        error = exception.what();
        return {};
    }
}

std::optional<TasData> JsonStore::load(
    const std::filesystem::path& path,
    std::string& error
) const {
    try {
        checkShot(path);
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            throw std::runtime_error("Could not open TAS file");
        }
        nlohmann::json value;
        input >> value;
        return JsonCodec::decodeTas(value);
    } catch (const std::exception& exception) {
        error = exception.what();
        return std::nullopt;
    }
}

bool JsonStore::erase(const std::filesystem::path& path, std::string& error) const {
    try {
        checkShot(path);
        if (!std::filesystem::remove(path)) {
            throw std::runtime_error("TAS file does not exist");
        }
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

JsonStore::FileGroups JsonStore::list(std::string& error, std::vector<Path>* folders) const {
    FileGroups result;
    try {
        std::filesystem::create_directories(root_);
        if (folders) *folders = {root_};
        std::filesystem::recursive_directory_iterator it(root_,
            std::filesystem::directory_options::skip_permission_denied);
        for (; it != std::filesystem::recursive_directory_iterator{}; ++it) {
            const auto& path = it->path();
            if (linked(path)) {
                it.disable_recursion_pending();
                continue;
            }
            if (it->is_directory()) {
                if (folders) folders->push_back(path);
                continue;
            }
            if (!it->is_regular_file() || _wcsicmp(path.extension().c_str(), L".json") ||
                _wcsicmp(path.filename().c_str(), L"settings.json") == 0) continue;
            std::ifstream input(path, std::ios::binary);
            PlayerCountReader reader;
            if (input) nlohmann::json::sax_parse(input, &reader);
            result[reader.count].push_back(path);
        }
        if (folders) std::sort(folders->begin(), folders->end());
        for (auto& group : result) std::sort(group.begin(), group.end());
    } catch (const std::exception& exception) {
        error = exception.what();
    }
    return result;
}

bool JsonStore::changeFavourite(PluginSettings& settings, const Path& from, const Path& to,
                                std::string& error) const {
    // A star click must not also apply pending edits on the Settings tab.
    auto next = settings.favourites;
    if (!from.empty() && !next.erase(relativeName(from))) return true;
    if (!to.empty()) next.insert(relativeName(to));
    error.clear();
    auto persisted = loadSettings(error).value_or(PluginSettings{});
    if (!error.empty()) return false;
    persisted.favourites = next;
    if (!saveSettings(persisted, error)) return false;
    settings.favourites = std::move(next);
    return true;
}

bool JsonStore::saveSettings(const PluginSettings& settings, std::string& error) const {
    try {
        std::filesystem::create_directories(root_);
        auto temporary = settingsPath();
        temporary += ".tmp";
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output << JsonCodec::encodeSettings(settings).dump(2);
        output.close();
        if (!output) {
            throw std::runtime_error("Could not write settings");
        }
        std::filesystem::rename(temporary, settingsPath());
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

std::optional<PluginSettings> JsonStore::loadSettings(std::string& error) const {
    try {
        if (!std::filesystem::exists(settingsPath())) {
            return std::nullopt;
        }
        std::ifstream input(settingsPath(), std::ios::binary);
        nlohmann::json value;
        input >> value;
        return JsonCodec::decodeSettings(value);
    } catch (const std::exception& exception) {
        error = exception.what();
        return std::nullopt;
    }
}

const std::filesystem::path& JsonStore::root() const {
    return root_;
}

std::string JsonStore::safeName(const std::string& name) {
    std::string result;
    result.reserve(name.size());
    for (const unsigned char character : name) {
        const bool accepted = std::isalnum(character) || character == ' ' ||
            character == '-' || character == '_' || character == '(' || character == ')';
        result.push_back(accepted ? static_cast<char>(character) : '_');
        if (result.size() == 80) {
            break;
        }
    }
    while (!result.empty() && (result.back() == ' ' || result.back() == '.')) {
        result.pop_back();
    }
    return result.empty() ? "tas" : result;
}

std::filesystem::path JsonStore::settingsPath() const {
    return root_ / "settings.json";
}
