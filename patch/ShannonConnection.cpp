#include "ShannonConnection.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <mutex>
#include <sys/socket.h>
#include "Logger.h"

ShannonConnection::ShannonConnection()
{
}

ShannonConnection::~ShannonConnection()
{
}

void ShannonConnection::wrapConnection(std::shared_ptr<PlainConnection> conn, std::vector<uint8_t> &sendKey, std::vector<uint8_t> &recvKey)
{
    this->conn = conn;

    this->sendCipher = std::make_unique<Shannon>();
    this->recvCipher = std::make_unique<Shannon>();

    // Set keys
    this->sendCipher->key(sendKey);
    this->recvCipher->key(recvKey);

    // Set initial nonce
    this->sendCipher->nonce(0);
    this->recvCipher->nonce(0);
}

// VITA PATCH: a failed write used to throw with writeMutex still locked. The
// next ping reply then blocked the recv thread for good (Spotify silent until
// the app restarts), and a throw on the player thread went through libvorbis
// and aborted. Now a failed write shuts the socket down and returns: the recv
// thread sees the closed link and reconnects, and the reconnect fails pending
// chunks, which their readers ask for again.
void ShannonConnection::sendPacket(uint8_t cmd, std::vector<uint8_t> &data)
{
    std::lock_guard<WrappedMutex> guard(this->writeMutex);
    // [command] [size] [data] [mac], in one buffer.
    const size_t body = 3 + data.size();
    std::vector<uint8_t> packet(body + MAC_SIZE);
    packet[0] = cmd;
    packet[1] = static_cast<uint8_t>(data.size() >> 8);
    packet[2] = static_cast<uint8_t>(data.size());
    std::copy(data.begin(), data.end(), packet.begin() + 3);

    this->sendCipher->encrypt(packet.data(), body);
    this->sendCipher->finish(packet.data() + body, MAC_SIZE);

    // Update the nonce
    this->sendNonce += 1;
    this->sendCipher->nonce(this->sendNonce);

    try
    {
        // One write: with TCP_NODELAY each one leaves as its own packet.
        this->conn->writeBlock(packet);
    }
    catch (const std::exception &e)
    {
        CSPOT_LOG(error, "Shannon write failed (%s), dropping the link", e.what());
        if (this->conn->apSock >= 0)
        {
            shutdown(this->conn->apSock, SHUT_RDWR);
        }
    }
}

std::unique_ptr<Packet> ShannonConnection::recvPacket()
{
    std::lock_guard<WrappedMutex> guard(this->readMutex);
    // Receive 3 bytes, cmd + uint16 size
    uint8_t head[3];
    this->conn->readExact(head, sizeof(head));
    this->recvCipher->decrypt(head, sizeof(head));

    // Read and decode if the packet has an actual body
    std::vector<uint8_t> packetData((head[1] << 8) | head[2]);
    if (!packetData.empty())
    {
        this->conn->readExact(packetData.data(), packetData.size());
        this->recvCipher->decrypt(packetData.data(), packetData.size());
    }

    // Read mac
    uint8_t mac[MAC_SIZE];
    this->conn->readExact(mac, MAC_SIZE);

    // Generate mac
    uint8_t mac2[MAC_SIZE];
    this->recvCipher->finish(mac2, MAC_SIZE);

    if (memcmp(mac, mac2, MAC_SIZE) != 0)
    {
        // VITA PATCH: a MAC mismatch means the stream cipher is desynced and
        // every subsequent read is garbage. The upstream code only logged and
        // kept reading, which spun this thread in a tight error loop (and on
        // the Vita starved the GUI thread mid-GPU-frame, wedging the whole
        // console). Throw instead: MercuryManager already catches
        // runtime_error from recvPacket and runs its reconnection path, which
        // rebuilds the session with fresh Shannon keys and resubscribes.
        CSPOT_LOG(error, "Shannon read: Mac doesn't match, resetting connection");
        throw std::runtime_error("shannon mac mismatch");
    }

    // Update the nonce
    this->recvNonce += 1;
    this->recvCipher->nonce(this->recvNonce);

    return std::make_unique<Packet>(head[0], std::move(packetData));
}
