#include "check.h"
#include "common/logger.h"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <set>
#include <vector>

namespace {

std::filesystem::path folder() {
    return std::filesystem::temp_directory_path() /
           ("aios_logger_test_" + std::to_string(GetCurrentProcessId()));
}

std::vector<std::string> readLines(const std::filesystem::path& path) {
    std::ifstream file(path);
    std::vector<std::string> lines;
    for (std::string line; std::getline(file, line);) lines.push_back(line);
    return lines;
}

// Eight producers write far more lines than the queue can hold.
void manyProducers() {
    const auto path = folder() / "sub" / "many.log";  // the folders do not exist yet
    Logger logger(path.wstring());
    logger.start();
    std::vector<std::thread> producers;
    for (int p = 0; p < 8; ++p) {
        producers.emplace_back([&, p] {
            for (int i = 0; i < 500; ++i) {
                logger.log("p" + std::to_string(p) + " line " + std::to_string(i));
            }
        });
    }
    for (auto& producer : producers) producer.join();
    logger.stop();  // must write what is still queued

    // Every line is either written, whole and once, or counted as dropped.
    auto lines = readLines(path);
    CHECK(lines.size() + logger.dropped() == 8 * 500);
    CHECK(logger.dropped() == 0);
    std::set<std::string> unique;
    for (const auto& line : lines) {
        CHECK(line.size() > 25 && line[4] == '-' && line[25] == 'p');
        unique.insert(line.substr(25));
    }
    CHECK(unique.size() == lines.size());
}

// Without a consumer the queue fills up. A producer must give up after about 100 ms.
void fullQueue() {
    const auto path = folder() / "full.log";
    Logger logger(path.wstring());
    for (size_t i = 0; i < Logger::kCapacity; ++i) logger.log("fits");
    CHECK(logger.dropped() == 0);
    ULONGLONG begin = GetTickCount64();
    logger.log("too many");
    ULONGLONG waited = GetTickCount64() - begin;
    CHECK(logger.dropped() == 1);
    CHECK(waited >= 80 && waited < 1000);

    logger.start();
    logger.stop();
    CHECK(readLines(path).size() == Logger::kCapacity);
    logger.log("after stop");  // must not block or crash
    CHECK(logger.dropped() == 2);
}

void unusableFile() {
    std::filesystem::create_directories(folder() / "folder.log");  // a folder, not a file
    Logger logger((folder() / "folder.log").wstring());
    logger.start();
    logger.log("lost");
    logger.stop();
    CHECK(logger.dropped() == 1);
}

}  // namespace

int main() {
    manyProducers();
    fullQueue();
    unusableFile();
    std::error_code ignored;
    std::filesystem::remove_all(folder(), ignored);
    return finish();
}
