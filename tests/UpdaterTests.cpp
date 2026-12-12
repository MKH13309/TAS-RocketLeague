#include "Updater.h"

#include <Windows.h>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

std::string read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

void testRelease() {
    using namespace Updates;
    const std::string metadata = R"({
        "draft":false,"prerelease":false,"tag_name":"v2.10.0",
        "assets":[{"name":"TAS.dll","size":10,
        "digest":"sha256:4b97e8c1f775e2e4e377fae3de2cee4b23896cb336c1d522373278bbf61cbc3e"}]
    })";
    const auto release = parseRelease(metadata, "2.9");
    require(release.tag == "v2.10.0", "Numeric version ordering");
    require(parseRelease(metadata, "2.10").tag.empty(), "Equivalent versions");
    require(parseRelease(metadata, "3.0.0").tag.empty(), "Downgrade");
    require(parseRelease(R"({"draft":false,"prerelease":true,"tag_name":"v3.0-rc"})",
                         "2.0").tag.empty(), "Preview");
    require(parseRelease(R"({"draft":false,"prerelease":false,"tag_name":"2.0"})",
                         "2.1.0").tag.empty(), "Existing release tag");
    require(verify(release, "MZTAS-test"), "SHA-256 mismatch");
    require(!verify(release, "MZTAS-fail"), "Accepted corrupt update");
    require(!verify(release, "MZTAS-tes"), "Accepted truncated update");
    for (const auto& token : {"v2.10.0", "TAS.dll", "sha256:"}) {
        auto bad = metadata;
        bad.replace(bad.find(token), 1, "/");
        bool rejected = false;
        try { parseRelease(bad, "2.1"); } catch (const std::exception&) { rejected = true; }
        require(rejected, "Unsafe release accepted");
    }
}

void testReplace(const fs::path& fixture) {
    const auto dir = fs::current_path() / ("update-test-" + std::to_string(GetCurrentProcessId()));
    require(fs::create_directory(dir), "Test directory unavailable");
    const auto target = dir / "TAS.dll";
    const auto backup = dir / "TAS.dll.bak";
    const auto staged = dir / "TAS.dll.new";
    fs::copy_file(fixture, target);
    const auto module = LoadLibraryW(target.c_str());
    require(module != nullptr, "Could not load DLL fixture");
    std::ofstream(staged) << "occupied";
    bool rejected = false;
    try { Updates::replacePlugin(target, "new"); } catch (const std::exception&) { rejected = true; }
    require(rejected && read(staged) == "occupied" && read(target) == read(fixture),
            "Staging failure changed the installation");
    fs::remove(staged);
    Updates::replacePlugin(target, "new");
    require(read(backup) == read(fixture) && read(target) == "new", "Missing backup or replacement");
    require(GetProcAddress(module, "fixtureVersion") != nullptr, "Running module invalidated");
    FreeLibrary(module);
    fs::remove(backup);
    fs::remove(target);
    fs::remove(dir);
}

int main(int argc, char** argv) {
    try {
        require(argc == 2, "Supply the fixture DLL path");
        testRelease();
        testReplace(argv[1]);
        std::cout << "Updater tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
