#include "CliFile.h"
#include <atomic>
#include <cstdio>
#include <fstream>
#include <mutex>  // NOLINT
#include <string>

namespace {

// One file changes names at a time.
std::mutex renames;

bool load(const std::string &path, std::string *bytes) {
    bytes->clear();
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    auto length = input.tellg();
    if (length < 0 || length > 8 * 1024 * 1024) return false;
    bytes->resize(static_cast<size_t>(length));
    if (input.seekg(0).read(bytes->data(), length)) return true;
    bytes->clear();
    return false;
}

bool exists(const std::string &path) { return std::ifstream(path, std::ios::binary).good(); }

}  // namespace

bool CliFile::readFile(std::string path, std::string &bytes) {
    if (load(path, &bytes)) return true;
    // The app died in the middle of a save, or one is going on right now.
    std::lock_guard<std::mutex> guard(renames);
    if (!exists(path)) std::rename((path + ".old").c_str(), path.c_str());
    return load(path, &bytes);
}

bool CliFile::writeFile(std::string path, std::string bytes) {
    // Vita's rename does not replace existing files. Keep the previous
    // version until the full replacement has landed. Two threads can save the
    // same cover: each has its own.
    static std::atomic<unsigned> count{0};
    const std::string tmp = path + "." + std::to_string(count++) + ".tmp";
    const std::string old = path + ".old";
    std::ofstream output(tmp, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), bytes.size());
    output.close();
    if (!output) {
        std::remove(tmp.c_str());
        return false;
    }
    std::lock_guard<std::mutex> guard(renames);
    if (std::rename(tmp.c_str(), path.c_str()) == 0) {
        std::remove(old.c_str());
        return true;
    }
    // Left by a save that was cut short, it would refuse the next line for good.
    if (exists(path)) std::remove(old.c_str());
    std::rename(path.c_str(), old.c_str());
    const bool saved = std::rename(tmp.c_str(), path.c_str()) == 0;
    if (saved) {
        std::remove(old.c_str());
    } else {
        std::rename(old.c_str(), path.c_str());
        std::remove(tmp.c_str());
    }
    return saved;
}
