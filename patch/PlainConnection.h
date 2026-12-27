#ifndef PLAINCONNECTION_H
#define PLAINCONNECTION_H

#include "sys/socket.h"
#include <atomic>
#include <functional>
#include <mutex>
#include <vector>
#include <string>
#include <cstdint>
#include <netdb.h>
#include <unistd.h>
#include "Packet.h"
#include "Utils.h"

typedef std::function<bool()> timeoutCallback;

// The TCP link to an access point. One thread reads; any thread writes, and
// none waits for the network to do so.
class PlainConnection
{
public:
    PlainConnection();
    ~PlainConnection();
    int apSock;
    void connectToAp(std::string apAddress);
    void closeSocket();
    // Asked each second without an answer: true ends the link.
    timeoutCallback timeoutHandler;
    std::vector<uint8_t> sendPrefixPacket(const std::vector<uint8_t> &prefix, const std::vector<uint8_t> &data);
    std::vector<uint8_t> recvPacket();
    std::vector<uint8_t> readBlock(size_t size);
    void readExact(uint8_t *out, size_t size);
    // What the network does not take now leaves with flush() or the next
    // write. Throws on a dead link.
    size_t writeBlock(const std::vector<uint8_t> &data);
    // True when nothing is left to send. A dead link is shut down, for the
    // reader to see.
    bool flush();

private:
    size_t push(const uint8_t *data, size_t size);
    std::mutex outMutex;
    std::vector<uint8_t> left;   // in order (outMutex)
    std::atomic<bool> hasLeft{false};
    // Read ahead: rx[rxPos, rxEnd) (reading thread).
    uint8_t rx[8192];
    size_t rxPos = 0;
    size_t rxEnd = 0;
};

#endif
