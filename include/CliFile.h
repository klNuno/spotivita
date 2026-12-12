#pragma once

#include <string>
#include <FileHelper.h>

class CliFile final : public FileHelper {
 public:
    bool readFile(std::string path, std::string &bytes) override;
    bool writeFile(std::string path, std::string bytes) override;
};
