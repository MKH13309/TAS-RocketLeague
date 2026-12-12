#include "JsonStore.h"
#include "JsonCodec.h"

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

std::filesystem::path JsonStore::save(const TasData& tas, std::string& error) const {
    try {
        if (tas.name.empty()) {
            throw std::runtime_error("TAS name cannot be empty");
        }
        std::filesystem::create_directories(root_);
        const auto target = root_ / (safeName(tas.name) + ".json");
        if (_wcsicmp(target.filename().c_str(), L"settings.json") == 0) {
            throw std::runtime_error("Choose a TAS name other than settings");
        }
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
        if (path.extension() != ".json" || path.filename() == "settings.json") {
            throw std::runtime_error("Invalid TAS file");
        }
        if (!std::filesystem::remove(path)) {
            throw std::runtime_error("TAS file does not exist");
        }
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

JsonStore::FileGroups JsonStore::list(std::string& error) const {
    FileGroups result;
    try {
        std::filesystem::create_directories(root_);
        for (const auto& entry : std::filesystem::directory_iterator(root_)) {
            const auto& path = entry.path();
            if (!entry.is_regular_file() || path.extension() != ".json" ||
                _wcsicmp(path.filename().c_str(), L"settings.json") == 0) continue;
            std::ifstream input(path, std::ios::binary);
            PlayerCountReader reader;
            if (input) nlohmann::json::sax_parse(input, &reader);
            result[reader.count].push_back(path);
        }
        for (auto& group : result) std::sort(group.begin(), group.end());
    } catch (const std::exception& exception) {
        error = exception.what();
    }
    return result;
}

bool JsonStore::saveSettings(const PluginSettings& settings, std::string& error) const {
    try {
        std::filesystem::create_directories(root_);
        std::ofstream output(settingsPath(), std::ios::binary | std::ios::trunc);
        output << JsonCodec::encodeSettings(settings).dump(2);
        output.close();
        if (!output) {
            throw std::runtime_error("Could not write settings");
        }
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
