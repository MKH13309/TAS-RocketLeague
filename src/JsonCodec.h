#pragma once

#include "Model.h"
#include <iosfwd>
#include "nlohmann/json.hpp"

namespace JsonCodec {
    nlohmann::json encodeTas(const TasData& tas);
    void writeTas(std::ostream& out, const TasData& tas);
    TasData decodeTas(const nlohmann::json& json);
    nlohmann::json encodeSettings(const PluginSettings& settings);
    PluginSettings decodeSettings(const nlohmann::json& json);
}
