#include "Updater.h"
#include "nlohmann/json.hpp"

#include <Windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <array>
#include <charconv>
#include <chrono>
#include <memory>
#include <stdexcept>

namespace Updates {
namespace {
constexpr std::size_t maxDllSize = 16 * 1024 * 1024;
using Version = std::array<unsigned, 3>;
using HttpHandle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

Version version(std::string_view text) {
    if (text.starts_with('v')) text.remove_prefix(1);
    Version numbers{};
    for (std::size_t i = 0; i < numbers.size(); ++i) {
        const auto end = text.data() + text.size();
        const auto [next, error] = std::from_chars(text.data(), end, numbers[i]);
        if (error != std::errc{}) break;
        if (next == end && i > 0) return numbers;
        if (next == end || *next != '.') break;
        text.remove_prefix(next - text.data() + 1);
    }
    throw std::runtime_error("Unsupported release tag");
}

std::string get(const wchar_t* host, const std::wstring& path, std::size_t limit) {
    HttpHandle session(WinHttpOpen(L"TAS-RocketLeague", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        nullptr, nullptr, 0), WinHttpCloseHandle);
    if (!session || !WinHttpSetTimeouts(session.get(), 3000, 4000, 4000, 6000)) {
        throw std::runtime_error("Could not start update check");
    }
    HttpHandle connection(WinHttpConnect(session.get(), host, INTERNET_DEFAULT_HTTPS_PORT, 0),
                          WinHttpCloseHandle);
    if (!connection) throw std::runtime_error("Could not connect to GitHub");
    HttpHandle request(WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr,
        nullptr, nullptr, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    if (!request || !WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY,
            &redirects, sizeof(redirects)) ||
        !WinHttpSendRequest(request.get(), nullptr, 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) {
        throw std::runtime_error("GitHub unavailable. You can keep using TAS offline.");
    }
    DWORD code{}, length = sizeof(code);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             nullptr, &code, &length, nullptr) || code != 200) {
        throw std::runtime_error("GitHub returned HTTP " + std::to_string(code));
    }
    std::string data;
    std::array<char, 32768> buffer;
    DWORD read{};
    while (WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
        if (!read) return data;
        if (data.size() + read > limit) throw std::runtime_error("Update exceeds size limit");
        data.append(buffer.data(), read);
    }
    throw std::runtime_error("Download interrupted");
}

std::filesystem::path pluginPath() {
    HMODULE module{};
    wchar_t path[MAX_PATH]{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&pluginPath), &module)) {
        throw std::runtime_error("Could not locate loaded plugin");
    }
    const auto size = GetModuleFileNameW(module, path, MAX_PATH);
    if (!size || size >= MAX_PATH || _wcsicmp(std::filesystem::path(path).filename().c_str(), L"TAS.dll")) {
        throw std::runtime_error("Install the plugin as TAS.dll to update it");
    }
    return path;
}
}

Release parseRelease(std::string_view metadata, std::string_view current) {
    const auto json = nlohmann::json::parse(metadata);
    const auto tag = json.at("tag_name").get<std::string>();
    if (json.at("draft").get<bool>() || json.at("prerelease").get<bool>() ||
        version(tag) <= version(current)) return {};
    for (const auto& asset : json.at("assets")) {
        if (asset.value("name", "") != "TAS.dll") continue;
        const auto digest = asset.at("digest").get<std::string>();
        const auto size = asset.at("size").get<std::size_t>();
        if (size > 0 && size <= maxDllSize && digest.starts_with("sha256:") &&
            digest.size() == 71 && digest.find_first_not_of("0123456789abcdef", 7) == std::string::npos) {
            return {tag, digest, size};
        }
    }
    throw std::runtime_error("New release is missing a verifiable TAS.dll");
}

bool verify(const Release& release, std::string_view bytes) {
    if (bytes.size() != release.size || bytes.size() > maxDllSize || !bytes.starts_with("MZ")) {
        return false;
    }
    std::array<unsigned char, 32> hash{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
            reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())), static_cast<ULONG>(bytes.size()),
            hash.data(), static_cast<ULONG>(hash.size())) < 0) return false;
    constexpr char digits[] = "0123456789abcdef";
    std::string digest = "sha256:";
    for (const auto byte : hash) {
        digest += digits[byte >> 4];
        digest += digits[byte & 15];
    }
    return digest == release.digest;
}

void replacePlugin(const std::filesystem::path& target, std::string_view bytes) {
    const auto staged = target.wstring() + L".new";
    const auto backup = target.wstring() + L".bak";
    HANDLE file = CreateFileW(staged.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("Could not stage TAS.dll.new");
    DWORD written{};
    const bool saved = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)
                       && written == bytes.size() && FlushFileBuffers(file);
    CloseHandle(file);
    // Keep the mapped image running until the next plugin load.
    if (!saved || !MoveFileExW(target.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(staged.c_str());
        throw std::runtime_error("Cannot update the installed DLL. Install manually after exiting.");
    }
    if (!MoveFileW(staged.c_str(), target.c_str())) {
        if (!MoveFileW(backup.c_str(), target.c_str())) {
            throw std::runtime_error("Restore TAS.dll from TAS.dll.bak before restarting");
        }
        DeleteFileW(staged.c_str());
        throw std::runtime_error("Update failed. Previous DLL restored.");
    }
}

Result check(bool install) {
    try {
        const auto release = parseRelease(get(L"api.github.com",
            L"/repos/MKH13309/TAS-RocketLeague/releases/latest", 1024 * 1024), TAS_VERSION);
        if (release.tag.empty()) return {"No newer release found"};
        if (!install) return {"TAS " + release.tag + " available", true};
        const auto target = pluginPath();
        const std::wstring tag(release.tag.begin(), release.tag.end());
        const auto bytes = get(L"github.com",
            L"/MKH13309/TAS-RocketLeague/releases/download/" + tag + L"/TAS.dll", release.size);
        if (!verify(release, bytes)) return {"Update verification failed. Current DLL kept."};
        replacePlugin(target, bytes);
        return {"TAS " + release.tag + " installed. Restart Rocket League to use it.", false, true};
    } catch (const std::exception& e) {
        return {e.what()};
    }
}

void Updater::start(bool install) {
    if (busy() || result_.installed) return;
    try {
        task_ = std::async(std::launch::async, check, install);
        result_ = {install ? "Checking and installing..." : "Checking GitHub..."};
    } catch (const std::exception&) {
        result_ = {"Could not start update task"};
    }
}

void Updater::wait() {
    if (busy()) result_ = task_.get();
}

const Result& Updater::status() {
    if (busy() && task_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) wait();
    return result_;
}
}
