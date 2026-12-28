#include "MercuryManager.h"
#include "PlayerSupport.h"
#include <algorithm>
#include <chrono>
#include <stdexcept>
#include "Logger.h"
#ifdef VITA
#include <psp2/kernel/processmgr.h>
#endif

// Pauses between two attempts, in RECONNECTION_RETRY_MS: 1, 2, 3, 4, then 5.
#define RECONNECTION_PAUSES 5
// Logins refused, by as many access points, before the credentials are to blame.
#define LOGIN_REFUSALS 5
// How often the console is asked whether it has a network again.
#define NETWORK_POLL_MS 200
// How soon what the network did not take is tried again.
#define FLUSH_RETRY_MS 50

// PlainConnection.cpp
void spotivita_fail_next_write();
// Whether a second connection to the access point got through a second ago, and
// the end of that question.
bool spotivita_network_answers(uint64_t nowMs);
void spotivita_end_probe();

std::map<MercuryType, std::string> MercuryTypeMap({
    {MercuryType::GET, "GET"},
    {MercuryType::SEND, "SEND"},
    {MercuryType::SUB, "SUB"},
    {MercuryType::UNSUB, "UNSUB"},
    });

MercuryManager::MercuryManager(std::unique_ptr<Session> session): bell::Task("mercuryManager", 6 * 1024, 1, 1)
{
    tempMercuryHeader = {};
    this->timeProvider = std::make_shared<TimeProvider>();
    this->callbacks = std::map<uint64_t, mercuryCallback>();
    this->subscriptions = std::map<std::string, mercuryCallback>();
    this->session = std::move(session);
    this->sequenceId = 0x00000001;
    this->audioChunkManager = std::make_unique<AudioChunkManager>();
    this->audioChunkSequence = 0;
    this->audioKeySequence = 0;
        queueSemaphore = std::make_unique<WrappedSemaphore>(200);
    this->lastPingMs = this->lastHeardMs = monotonicMs();

    this->session->shanConn->conn->timeoutHandler = [this]() {
        return this->timeoutHandler();
    };
}

MercuryManager::~MercuryManager()
{
    //pb_release(Header_fields, &tempMercuryHeader);
}

bool MercuryManager::timeoutHandler()
{
    if (!isRunning) return true;
        
    const uint64_t now = monotonicMs();
    // A late ping is an answer owed too: held by a silent Wi-Fi like the others.
    const bool pingLate = now > this->lastPingMs + PING_TIMEOUT_MS;

    // Half a range counts too. Upstream took its first packet for the answer: a
    // link that died after it left a song waiting, 15 s on a Vita.
    if (!pingLate && !this->answerOwed && !this->audioChunkManager->waiting())
    {
        this->owedSinceMs = 0;
        spotivita_end_probe();
        return false;
    }
    if (this->owedSinceMs == 0) this->owedSinceMs = now;
    const uint64_t since = std::max<uint64_t>(this->owedSinceMs, this->lastHeardMs);
    const uint64_t silence = now > since ? now - since : 0;
    if (silence <= (AUDIOCHUNK_TIMEOUT_MS) / 2)
    {
        spotivita_end_probe();
        return false;
    }
    // The console's Wi-Fi goes silent for up to 12 s, then delivers everything
    // at once: a link made meanwhile would only answer later than this one. It
    // is dead when the network answers and it does not.
    const bool network = spotivita_network_answers(now);
    if (silence <= AUDIOCHUNK_TIMEOUT_MS || (!network && silence <= LINK_SILENCE_MS)) return false;
    CSPOT_LOG(debug, "Reconnection required, no answer for %d ms", static_cast<int>(silence));
    spotivita_end_probe();
    return true;
}

// Callers hold sessionMutex.
void MercuryManager::send(uint8_t command, std::vector<uint8_t> &data)
{
    this->session->shanConn->sendPacket(command, data);
    // The cspot thread sends the rest, see updateQueue().
    if (!this->session->shanConn->conn->flush()) wake();
}

bool MercuryManager::flush()
{
    std::lock_guard<std::mutex> guard(sessionMutex);
    return !connected || this->session->shanConn->conn->flush();
}

void MercuryManager::noteRequest()
{
    // A request asked again does not make the silence younger.
    uint64_t none = 0;
    this->owedSinceMs.compare_exchange_strong(none, monotonicMs());
    this->answerOwed = true;
}

void MercuryManager::noteHeard()
{
    const uint64_t now = monotonicMs();
    if (now > this->lastHeardMs + AUDIOCHUNK_TIMEOUT_MS) this->resumedMs = now;
    this->lastHeardMs = now;
}

uint64_t MercuryManager::unansweredMs(uint64_t askedMs) const
{
    if (this->lastHeardMs <= askedMs) return 0;
    const uint64_t from = std::max<uint64_t>(askedMs, this->resumedMs);
    const uint64_t now = monotonicMs();
    return now > from ? now - from : 0;
}

void MercuryManager::unregisterMercuryCallback(uint64_t seqId)
{
    std::lock_guard<std::recursive_mutex> callbackGuard(callbackMutex);
    auto element = this->callbacks.find(seqId);
    if (element != this->callbacks.end())
    {
        this->callbacks.erase(element);
    }
}

uint32_t MercuryManager::requestAudioKey(std::vector<uint8_t> trackId, std::vector<uint8_t> fileId, audioKeyCallback& audioCallback, const void *owner)
{
    std::lock_guard<std::recursive_mutex> callbackGuard(callbackMutex);
    std::lock_guard<std::mutex> guard(sessionMutex);
    auto buffer = fileId;
    uint32_t sequence = this->audioKeySequence;
    if (!connected) return sequence;
    // Registered before the send: the answer is read on the cspot thread,
    // which is this one or waits for callbackMutex.
    this->keyRequests.add(sequence, audioCallback, owner, monotonicMs());
    // Structure: [FILEID] [TRACKID] [4 BYTES SEQUENCE ID] [0x00, 0x00]
    buffer.insert(buffer.end(), trackId.begin(), trackId.end());
    auto audioKeySequence = pack<uint32_t>(htonl(this->audioKeySequence));
    buffer.insert(buffer.end(), audioKeySequence.begin(), audioKeySequence.end());
    auto suffix = std::vector<uint8_t>({ 0x00, 0x00 });
    buffer.insert(buffer.end(), suffix.begin(), suffix.end());

    // Bump audio key sequence
    this->audioKeySequence += 1;

    // Used for broken connection detection
    noteRequest();
    send(static_cast<uint8_t>(MercuryType::AUDIO_KEY_REQUEST_COMMAND), buffer);
    return sequence;
}

uint32_t MercuryManager::keyRestMs()
{
    std::lock_guard<std::recursive_mutex> callbackGuard(callbackMutex);
    return this->keyRest.leftMs(monotonicMs());
}

// A finished track is deleted after the next one may already have asked for
// its key: only the owner's own requests go.
void MercuryManager::freeAudioKeyCallback(const void *owner)
{
    std::lock_guard<std::recursive_mutex> callbackGuard(callbackMutex);
    this->keyRequests.removeOwner(owner);
}

uint64_t MercuryManager::monotonicMs()
{
#ifdef VITA
    return sceKernelGetProcessTimeWide() / 1000;
#else
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}

void MercuryManager::runLater(uint32_t delayMs, std::function<void()> fn, const void *owner)
{
    // Only the deferred list's own lock: the player thread calls this and must
    // never wait for the cspot thread.
    this->deferredCalls.add(monotonicMs() + delayMs, std::move(fn), owner);
    wake();
}

void MercuryManager::cancelRunLater(const void *owner)
{
    std::lock_guard<std::recursive_mutex> callbackGuard(callbackMutex);
    this->deferredCalls.cancelOwner(owner);
}

void MercuryManager::runDeferredCalls()
{
    std::lock_guard<std::recursive_mutex> callbackGuard(callbackMutex);
    uint64_t now = monotonicMs();
    uint64_t maxId = this->deferredCalls.lastId();
    std::function<void()> fn;
    while (this->deferredCalls.popDue(now, maxId, &fn))
    {
        try
        {
            fn();
        }
        catch (...)
        {
            CSPOT_LOG(error, "deferred call threw (contained)");
        }
        fn = nullptr;
    }
}

void MercuryManager::expireAudioKeys()
{
    std::lock_guard<std::recursive_mutex> callbackGuard(callbackMutex);
    std::vector<std::pair<uint32_t, spotivita::AudioKeyTable<audioKeyCallback>::Entry>> expired;
    this->keyRequests.takeExpired([this](uint64_t sentAtMs) { return unansweredMs(sentAtMs) >= AUDIO_KEY_TIMEOUT_MS; },
                                  &expired);
    for (auto &request : expired)
    {
        CSPOT_LOG(error, "Audio key request %u got no answer", request.first);
        // Same layout as a failure packet: [sequence id] [error code].
        auto data = pack<uint32_t>(htonl(request.first));
        auto code = pack<uint16_t>(htons(spotivita::kKeyTimeoutCode));
        data.insert(data.end(), code.begin(), code.end());
        if (request.second.callback != nullptr)
        {
            request.second.callback(false, data);
        }
    }
}

std::shared_ptr<AudioChunk> MercuryManager::fetchAudioChunk(std::vector<uint8_t> fileId, std::vector<uint8_t>& audioKey, uint16_t index)
{
    return this->fetchAudioChunk(fileId, audioKey, index * AUDIO_CHUNK_SIZE / 4, (index + 1) * AUDIO_CHUNK_SIZE / 4);
}

std::shared_ptr<AudioChunk> MercuryManager::fetchAudioChunk(std::vector<uint8_t> fileId, std::vector<uint8_t>& audioKey, uint32_t startPos, uint32_t endPos)
{
    std::lock_guard<std::mutex> guard(sessionMutex);
    if (!connected)
    {
        auto chunk = std::make_shared<AudioChunk>(this->audioChunkSequence, audioKey, startPos * 4, endPos * 4);
        chunk->fail(true);
        return chunk;
    }
    auto sampleStartBytes = pack<uint32_t>(htonl(startPos));
    auto sampleEndBytes = pack<uint32_t>(htonl(endPos));

    auto buffer = pack<uint16_t>(htons(this->audioChunkSequence));
    auto hardcodedData = std::vector<uint8_t>(
        { 0x00, 0x01, // Channel num, currently just hardcoded to 1
         0x00, 0x00,
         0x00, 0x00, 0x00, 0x00, // bytes magic
         0x00, 0x00, 0x9C, 0x40,
         0x00, 0x02, 0x00, 0x00 });
    buffer.insert(buffer.end(), hardcodedData.begin(), hardcodedData.end());
    buffer.insert(buffer.end(), fileId.begin(), fileId.end());
    buffer.insert(buffer.end(), sampleStartBytes.begin(), sampleStartBytes.end());
    buffer.insert(buffer.end(), sampleEndBytes.begin(), sampleEndBytes.end());

    // Registered and dated before the send: the answer comes in on another
    // thread. Upstream did both after it, so a fast answer was dropped (the
    // player waited for it forever) and its date outlived it (a reconnect).
    auto chunk = this->audioChunkManager->registerNewChunk(this->audioChunkSequence, audioKey, startPos, endPos);
    this->audioChunkSequence += 1;
    noteRequest();
    send(static_cast<uint8_t>(MercuryType::AUDIO_CHUNK_REQUEST_COMMAND), buffer);
    return chunk;
}

bool MercuryManager::waitForNetwork()
{
    if (this->networkUp == nullptr || this->networkUp()) return isRunning;
    CSPOT_LOG(info, "No network, waiting for it");
    while (isRunning && !this->networkUp()) usleep(NETWORK_POLL_MS * 1000);
    CSPOT_LOG(info, "The network is back");
    return isRunning;
}

// Receive thread, the only one that replaces the session.
void MercuryManager::reconnect()
{
    std::unique_ptr<Session> lost;
    {
        std::lock_guard<std::mutex> guard(this->sessionMutex);
        this->connected = false;
        this->answerOwed = false;
        this->owedSinceMs = 0;
        lost = std::move(this->session);
    }
    // Every range asked before `connected` changed is registered by now.
    this->audioChunkManager->failAllChunks();
    {
        // No answer comes for these keys either, which is not a refusal: the
        // track is loaded again once the link is back.
        std::lock_guard<std::recursive_mutex> callbackGuard(callbackMutex);
        this->keyRequests.removeOwner(nullptr);
    }
    if (lost != nullptr && lost->authBlob != nullptr) this->lastAuthBlob = lost->authBlob;
    lost.reset();   // closes the socket

    int failures = 0;
    int refusals = 0;
    while (waitForNetwork())
    {
        CSPOT_LOG(debug, "Trying to reconnect...");
        bool declined = false;
        try
        {
            auto fresh = std::make_unique<Session>();
            fresh->connectWithRandomAp();
            // Upstream took a refusal for a login, lost the link at once and
            // came back without a pause.
            declined = fresh->authenticate(this->lastAuthBlob).empty();
            if (declined) throw std::runtime_error("Login refused");
            this->lastPingMs = this->lastHeardMs = monotonicMs();
            fresh->shanConn->conn->timeoutHandler = [this]() {
                return this->timeoutHandler();
            };
            std::lock_guard<std::mutex> guard(this->sessionMutex);
            this->session = std::move(fresh);
            this->connected = true;
            CSPOT_LOG(debug, "Reconnected successfuly :)");
            return;
        }
        catch (...)
        {
        }
        if (declined && ++refusals == LOGIN_REFUSALS)
        {
            // Upstream asked for ever, and the screen said nothing.
            CSPOT_LOG(error, "Spotify refuses this login, giving up");
            // Told first: a wait that ends on `refused` is a failed song, and the
            // queue would move on before it stops.
            if (this->loginRefused != nullptr) this->loginRefused();
            this->refused = true;
            while (isRunning) usleep(NETWORK_POLL_MS * 1000);
            return;
        }
        // A refusal does not change in a second: always the longest pause.
        failures = declined ? RECONNECTION_PAUSES : std::min(failures + 1, RECONNECTION_PAUSES);
        const uint32_t pauseMs = failures * (RECONNECTION_RETRY_MS);
        CSPOT_LOG(debug, "Reconnection failed, will retry in %d ms", static_cast<int>(pauseMs));
        // Cut short by a network that goes: the next try is when it is back.
        const uint64_t until = monotonicMs() + pauseMs;
        while (isRunning && monotonicMs() < until && (this->networkUp == nullptr || this->networkUp()))
        {
            usleep(std::min<uint32_t>(NETWORK_POLL_MS, pauseMs) * 1000);
        }
    }
}

void MercuryManager::checkLink()
{
    mercuryCallback unused = [](std::unique_ptr<MercuryResponse>) {};
    // No such song. "Not found" is an answer like another.
    this->execute(MercuryType::GET, "hm://metadata/3/track/00000000000000000000000000000000", unused);
}

bool MercuryManager::dropLink(bool writeOnly)
{
    std::unique_lock<std::mutex> guard(this->sessionMutex, std::try_to_lock);
    if (!guard.owns_lock() || this->session == nullptr || this->session->shanConn == nullptr ||
        this->session->shanConn->conn == nullptr || this->session->shanConn->conn->apSock < 0)
    {
        return false;
    }
    if (writeOnly)
    {
        CSPOT_LOG(info, "devkit: the next write on the AP link fails");
        spotivita_fail_next_write();
        return true;
    }
    CSPOT_LOG(info, "devkit: dropping the AP link");
    shutdown(this->session->shanConn->conn->apSock, SHUT_RDWR);
    return true;
}

void MercuryManager::runTask()
{
    std::scoped_lock lock(this->runningMutex);
    // Listen for mercury replies and handle them accordingly
    isRunning = true;
    while (isRunning)
    {
        std::unique_ptr<Packet> packet;
        try
        {
            packet = this->session->shanConn->recvPacket();
            noteHeard();
        }
        catch (...)
        {
            if (!isRunning) break;
            // The receiver resumes reading while the cspot thread restores
            // the subscription. Never unwind out of this thread.
            this->reconnect();
            try {
                this->reconnectedCallback();
            } catch (...) {
                CSPOT_LOG(error, "reconnectedCallback threw (contained)");
            }
            continue;
        }
        if (static_cast<MercuryType>(packet->command) == MercuryType::PING) // @TODO: Handle time synchronization through ping
        {
            this->timeProvider->syncWithPingPacket(packet->data);

            this->lastPingMs = monotonicMs();
            this->session->shanConn->sendPacket(0x49, packet->data);
        }
        else if (static_cast<MercuryType>(packet->command) == MercuryType::AUDIO_CHUNK_SUCCESS_RESPONSE ||
                 static_cast<MercuryType>(packet->command) == MercuryType::AUDIO_CHUNK_FAILURE_RESPONSE)
        {
            // updateQueue can be waiting on this very header. A failure
            // must release the wait from the receive side too.
            this->answerOwed = false;
            bool failed = static_cast<MercuryType>(packet->command) == MercuryType::AUDIO_CHUNK_FAILURE_RESPONSE;
            this->audioChunkManager->handleChunkData(std::move(packet->data), failed);
        }
        else
        {
            {
                std::lock_guard<std::mutex> lock(packetMutex);
                this->queue.push_back(std::move(packet));
            }
            this->queueSemaphore->give();
        }
    }
}

void MercuryManager::stop() {
    std::scoped_lock stop(this->stopMutex); 
    CSPOT_LOG(debug, "Stopping mercury manager");
    isRunning = false;
    audioChunkManager->close();
    std::scoped_lock lock(this->runningMutex);
    CSPOT_LOG(debug, "mercury stopped");
}

void MercuryManager::wake() {
    this->queueSemaphore->give();
}

// Upstream handled one packet per pass and slept 10 ms twice around it: up to
// 100 wake-ups a second with nothing to do, and 20 ms per packet in a burst.
void MercuryManager::updateQueue(uint32_t maxWaitMs) {
    runDeferredCalls();
    expireAudioKeys();
    bool pending;
    {
        std::lock_guard<std::mutex> lock(packetMutex);
        pending = !this->queue.empty();
    }
    // A callback that threw leaves the packets after it for this pass.
    if (!pending) {
        if (!flush()) maxWaitMs = std::min<uint32_t>(maxWaitMs, FLUSH_RETRY_MS);
        if (queueSemaphore->twait(this->deferredCalls.dueInMs(monotonicMs(), maxWaitMs)) != 0) return;
        // Every packet and wake-up counted: one pass answers them all.
        while (queueSemaphore->twait(0) == 0) {}
    }
    while (std::unique_ptr<Packet> packet = nextPacket()) {
        handlePacket(*packet);
    }
}

std::unique_ptr<Packet> MercuryManager::nextPacket() {
    std::lock_guard<std::mutex> lock(packetMutex);
    if (this->queue.empty()) return nullptr;
    std::unique_ptr<Packet> packet = std::move(this->queue.front());
    this->queue.pop_front();
    return packet;
}

void MercuryManager::handlePacket(Packet &packet) {
    CSPOT_LOG(debug, "Received packet with code %d of length %d", packet.command, packet.data.size());
    switch (static_cast<MercuryType>(packet.command))
    {
    case MercuryType::COUNTRY_CODE_RESPONSE:
    {
        if (packet.data.size() < 2) break;
        memcpy(countryCode, packet.data.data(), 2);
        CSPOT_LOG(debug, "Received country code: %.2s", countryCode);
        break;
    }
    case MercuryType::AUDIO_KEY_FAILURE_RESPONSE:
    case MercuryType::AUDIO_KEY_SUCCESS_RESPONSE:
    {
        this->answerOwed = false;

        if (packet.data.size() < 4)
        {
            break;
        }
        // First four bytes mark the sequence id
        auto seqId = ntohl(extract<uint32_t>(packet.data, 0));
        std::lock_guard<std::recursive_mutex> callbackGuard(callbackMutex);
        auto success = static_cast<MercuryType>(packet.command) == MercuryType::AUDIO_KEY_SUCCESS_RESPONSE;
        if (success) this->keyRest.given();
        else if (packet.data.size() >= 6 && ntohs(extract<uint16_t>(packet.data, 4)) == spotivita::kKeyThrottledCode)
            this->keyRest.refused(monotonicMs());
        // Moved out first: the callback may request another key.
        spotivita::AudioKeyTable<audioKeyCallback>::Entry request;
        if (this->keyRequests.take(seqId, &request) && request.callback != nullptr)
        {
            request.callback(success, packet.data);
        }
        else
        {
            CSPOT_LOG(debug, "Audio key answer %u: nobody waits for it", seqId);
        }
        break;
    }
    case MercuryType::SEND:
    case MercuryType::SUB:
    case MercuryType::UNSUB:
    {
        this->answerOwed = false;
        auto response = std::make_unique<MercuryResponse>(packet.data);
        if (response->parts.size() > 0)
        {
            CSPOT_LOG(debug, " MercuryType::UNSUB response->parts[0].size() = %d", response->parts[0].size());
        }
        std::lock_guard<std::recursive_mutex> callbackGuard(callbackMutex);
        auto element = this->callbacks.find(response->sequenceId);
        if (element != this->callbacks.end())
        {
            mercuryCallback callback = std::move(element->second);
            this->callbacks.erase(element);
            callback(std::move(response));
        }
        break;
    }
    case MercuryType::SUBRES:
    {
        auto response = std::make_unique<MercuryResponse>(packet.data);

        auto uri = std::string(response->mercuryHeader.uri);
        if (this->subscriptions.count(uri) > 0)
        {
            this->subscriptions[uri](std::move(response));
            //this->subscriptions.erase(std::string(response->mercuryHeader.uri));
        }
        break;
    }
    default:
        break;
    }
}

void MercuryManager::handleQueue()
{
    while (isRunning)
    {
        this->updateQueue();
    }
    
    std::scoped_lock lock(this->stopMutex);
}

uint64_t MercuryManager::execute(MercuryType method, std::string uri, mercuryCallback& callback, mercuryCallback& subscription, mercuryParts& payload)
{
    if (!isRunning) return -1;
    std::lock_guard<std::recursive_mutex> callbackGuard(callbackMutex);
    std::lock_guard<std::mutex> guard(sessionMutex);
    if (!connected) return -1;
    // Construct mercury header

    CSPOT_LOG(debug, "executing MercuryType %s", MercuryTypeMap[method].c_str());
    pbPutString(uri, tempMercuryHeader.uri);
    pbPutString(MercuryTypeMap[method], tempMercuryHeader.method);

    tempMercuryHeader.has_method = true;
    tempMercuryHeader.has_uri = true;

    // GET and SEND are actually the same. Therefore the override
    // The difference between them is only in header's method
    if (method == MercuryType::GET)
    {
        method = MercuryType::SEND;
        // A song waits for this answer. Upstream dated the key and the audio
        // only: next on a silent link loaded until the ping was late, 2 min.
        noteRequest();
    }

    auto headerBytes = pbEncode(Header_fields, &tempMercuryHeader);

    // Register a subscription when given method is called
    if (method == MercuryType::SUB)
    {
        this->subscriptions.insert({ uri, subscription });
    }

    this->callbacks.insert({ sequenceId, callback });

    // Structure: [Sequence size] [SequenceId] [0x1] [Payloads number]
    // [Header size] [Header] [Payloads (size + data)]

    // Pack sequenceId
    auto sequenceIdBytes = pack<uint64_t>(hton64(this->sequenceId));
    auto sequenceSizeBytes = pack<uint16_t>(htons(sequenceIdBytes.size()));

    sequenceIdBytes.insert(sequenceIdBytes.begin(), sequenceSizeBytes.begin(), sequenceSizeBytes.end());
    sequenceIdBytes.push_back(0x01);

    auto payloadNum = pack<uint16_t>(htons(payload.size() + 1));
    sequenceIdBytes.insert(sequenceIdBytes.end(), payloadNum.begin(), payloadNum.end());

    auto headerSizePayload = pack<uint16_t>(htons(headerBytes.size()));
    sequenceIdBytes.insert(sequenceIdBytes.end(), headerSizePayload.begin(), headerSizePayload.end());
    sequenceIdBytes.insert(sequenceIdBytes.end(), headerBytes.begin(), headerBytes.end());

    // Encode all the payload parts
    for (int x = 0; x < payload.size(); x++)
    {
        headerSizePayload = pack<uint16_t>(htons(payload[x].size()));
        sequenceIdBytes.insert(sequenceIdBytes.end(), headerSizePayload.begin(), headerSizePayload.end());
        sequenceIdBytes.insert(sequenceIdBytes.end(), payload[x].begin(), payload[x].end());
    }

    // Bump sequence id
    this->sequenceId += 1;

    send(static_cast<std::underlying_type<MercuryType>::type>(method), sequenceIdBytes);

    return this->sequenceId - 1;
}

uint64_t MercuryManager::execute(MercuryType method, std::string uri, mercuryCallback& callback, mercuryParts& payload)
{
    mercuryCallback subscription = nullptr;
    return this->execute(method, uri, callback, subscription, payload);
}

uint64_t MercuryManager::execute(MercuryType method, std::string uri, mercuryCallback& callback, mercuryCallback& subscription)
{
    auto payload = mercuryParts(0);
    return this->execute(method, uri, callback, subscription, payload);
}

uint64_t MercuryManager::execute(MercuryType method, std::string uri, mercuryCallback& callback)
{
    auto payload = mercuryParts(0);
    return this->execute(method, uri, callback, payload);
}
