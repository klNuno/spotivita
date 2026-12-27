#include "CliFile.h"
#include <atomic>
#include <cstdio>
#include <fstream>
#include <string>

bool CliFile::readFile(std::string path, std::string &bytes) {
    bytes.clear();
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    auto length = input.tellg();
    if (length < 0 || length > 8 * 1024 * 1024) return false;
    bytes.resize(static_cast<size_t>(length));
    if (input.seekg(0).read(bytes.data(), length)) return true;
    bytes.clear();
    return false;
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
    if (std::rename(tmp.c_str(), path.c_str()) == 0) return true;
    if (std::rename(path.c_str(), old.c_str()) != 0) return false;
    if (std::rename(tmp.c_str(), path.c_str()) == 0) {
        std::remove(old.c_str());
        return true;
    }
    std::rename(old.c_str(), path.c_str());
    return false;
}
