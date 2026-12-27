#include "CliFile.h"
#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>  // NOLINT
#include <string>

namespace {

// One file changes names at a time.
std::mutex renames;

struct Close {
    void operator()(std::FILE *file) const { std::fclose(file); }
};
using File = std::unique_ptr<std::FILE, Close>;

File openFile(const std::string &path, const char *mode) {
    File file(std::fopen(path.c_str(), mode));
    // Whole files in one call: a buffer would only cut them in pieces.
    if (file) std::setvbuf(file.get(), nullptr, _IONBF, 0);
    return file;
}

bool load(const std::string &path, std::string *bytes) {
    bytes->clear();
    const File input = openFile(path, "rb");
    if (!input || std::fseek(input.get(), 0, SEEK_END) != 0) return false;
    const auto length = std::ftell(input.get());
    if (length < 0 || length > 8 * 1024 * 1024 || std::fseek(input.get(), 0, SEEK_SET) != 0) return false;
    bytes->resize(static_cast<size_t>(length));
    if (std::fread(bytes->data(), 1, bytes->size(), input.get()) == bytes->size()) return true;
    bytes->clear();
    return false;
}

bool exists(const std::string &path) { return openFile(path, "rb") != nullptr; }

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
    File output = openFile(tmp, "wb");
    const bool written = output && std::fwrite(bytes.data(), 1, bytes.size(), output.get()) == bytes.size();
    if (!output || std::fclose(output.release()) != 0 || !written) {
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
