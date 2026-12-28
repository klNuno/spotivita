#pragma once

#include <algorithm>
#include <cstdint>

// When to open the audio port again. It can stop taking sound (another
// application took it, the console slept) and it can be refused at first.
class PortRecovery {
 public:
    // The port took a block.
    void worked() { *this = PortRecovery(); }
    // It did not.
    void failed() { errors_ = std::min(errors_ + 1, ERRORS); }
    // It could not be opened: no error in a row to wait for.
    void refused(uint64_t nowMs) {
        errors_ = ERRORS;
        if (tries_ == 0) wait(nowMs);
    }

    // The error may pass: the same block is worth another try.
    bool mayPass() const { return errors_ < ERRORS; }

    // Whether to release the port and open it again now. Asked after each
    // failure: at the third in a row, then after 1, 2 and 5 s, then every 5 s.
    bool due(uint64_t nowMs) {
        if (mayPass() || nowMs < nextMs_) return false;
        wait(nowMs);
        return true;
    }

 private:
    static constexpr int ERRORS = 3;

    void wait(uint64_t nowMs) {
        static constexpr uint32_t WAITS_MS[] = {1000, 2000, 5000};
        nextMs_ = nowMs + WAITS_MS[std::min(tries_++, 2)];
    }

    int errors_ = 0;
    int tries_ = 0;
    uint64_t nextMs_ = 0;
};
