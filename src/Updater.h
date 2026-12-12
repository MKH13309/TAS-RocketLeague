#pragma once

#include <filesystem>
#include <future>
#include <string>
#include <string_view>

namespace Updates {
struct Release {
    std::string tag;
    std::string digest;
    std::size_t size{};
};

struct Result {
    std::string message{"No check yet"};
    bool available{};
    bool installed{};
};

Release parseRelease(std::string_view metadata, std::string_view current);
bool verify(const Release& release, std::string_view bytes);
void replacePlugin(const std::filesystem::path& target, std::string_view bytes);
Result check(bool install);

class Updater {
public:
    void start(bool install);
    void wait();
    bool busy() const { return task_.valid(); }
    const Result& status();

private:
    std::future<Result> task_;
    Result result_;
};
}
