#ifndef MERCURY_MANAGER_H
#define MERCURY_MANAGER_H

#include <map>
#include <string>
#include <functional>
#include <vector>
#include <mutex>
#include "ShannonConnection.h"
#include "MercuryResponse.h"
#include "Packet.h"
#include "Utils.h"
#include "MercuryManager.h"
#include "AudioChunk.h"
#include "AudioChunkManager.h"
#include <atomic>
#include <deque>
#include "Task.h"
#include "platform/WrappedSemaphore.h"
#include "TimeProvider.h"
#include "Session.h"
#include <NanoPBHelper.h>
#include "protobuf/mercury.pb.h"
#include <stdint.h>
#include <memory>
#include "MercuryManagerSupport.h"
#include "PlayerSupport.h"

#ifndef AUDIOCHUNK_TIMEOUT_MS   // tests/playback/run.sh has shorter ones
#define PING_TIMEOUT_MS 2 * 60 * 1000 + 5000
#define AUDIOCHUNK_TIMEOUT_MS 5 * 1000
// Pause after a first failure. The next ones wait longer, up to five times this.
#define RECONNECTION_RETRY_MS 1000
// The longest silence of a link that may still live, see timeoutHandler().
#define LINK_SILENCE_MS 15 * 1000
// Spotivita: a key request with no answer by then fails with kKeyTimeoutCode
// and its track retries.
#define AUDIO_KEY_TIMEOUT_MS 8 * 1000
#endif

typedef std::function<void(std::unique_ptr<MercuryResponse>)> mercuryCallback;
typedef std::function<void(bool, std::vector<uint8_t>)> audioKeyCallback;
typedef std::function<void()> voidCallback;

#define AUDIO_CHUNK_SIZE 0x20000

enum class MercuryType : uint8_t
{
  SUB = 0xb3,
  UNSUB = 0xb4,
  SUBRES = 0xb5,
  SEND = 0xb2,
  GET = 0xFF, // Shitty workaround, it's value is actually same as SEND
  PING = 0x04,
  PONG_ACK = 0x4a,
  AUDIO_CHUNK_REQUEST_COMMAND = 0x08,
  AUDIO_CHUNK_SUCCESS_RESPONSE = 0x09,
  AUDIO_CHUNK_FAILURE_RESPONSE = 0x0A,
  AUDIO_KEY_REQUEST_COMMAND = 0x0C,
  AUDIO_KEY_SUCCESS_RESPONSE = 0x0D,
  AUDIO_KEY_FAILURE_RESPONSE = 0x0E,
  COUNTRY_CODE_RESPONSE = 0x1B,
};

extern std::map<MercuryType, std::string> MercuryTypeMap;

class MercuryManager : public bell::Task
{
private:
  Header tempMercuryHeader;
  std::map<uint64_t, mercuryCallback> callbacks;
  // Guards session and connected. Not held while a new link is made: upstream
  // did, and every command then waited for the Wi-Fi to come back.
  std::mutex sessionMutex;
  std::atomic<bool> connected{true};
  std::atomic<bool> refused{false};
  std::mutex runningMutex;
  std::mutex stopMutex;
  std::map<std::string, mercuryCallback> subscriptions;
  std::unique_ptr<Session> session;
  std::shared_ptr<LoginBlob> lastAuthBlob; 
  std::unique_ptr<AudioChunkManager> audioChunkManager;
  std::deque<std::unique_ptr<Packet>> queue;
  std::mutex packetMutex;
  std::unique_ptr<WrappedSemaphore> queueSemaphore;
  // A link that owes an answer and says nothing. All in monotonicMs(): the
  // server-synced clock jumped at the first ping when the console's was off,
  // which read as a dead link.
  std::atomic<bool> answerOwed{false};
  std::atomic<uint64_t> owedSinceMs{0};   // 0: nothing is
  std::atomic<uint64_t> lastHeardMs{0};
  std::atomic<uint64_t> lastPingMs{0};
  // The first word after a silence.
  std::atomic<uint64_t> resumedMs{0};
  void send(uint8_t command, std::vector<uint8_t> &data);
  void noteRequest();
  void noteHeard();
  uint64_t sequenceId;
  uint32_t audioKeySequence;
  // Spotivita: one entry per pending key request, answered by sequence id.
  spotivita::AudioKeyTable<audioKeyCallback> keyRequests;
  spotivita::KeyRest keyRest;
  spotivita::DeferredCalls deferredCalls;
  // Spotivita: callbacks, key callbacks and deferred calls are called on the
  // cspot thread (updateQueue) while the player thread deletes a finished
  // track, which unregisters them. Taken before sessionMutex, held while a
  // callback runs, so a track's destructor waits for its callback to return.
  std::recursive_mutex callbackMutex;
  void runDeferredCalls();
  void expireAudioKeys();

  std::unique_ptr<Packet> nextPacket();
  void handlePacket(Packet &packet);
  void runTask();
  // False once the player stops.
  bool waitForNetwork();
public:
  MercuryManager(std::unique_ptr<Session> session);
  ~MercuryManager();
  std::atomic<bool> isRunning = false;
  voidCallback reconnectedCallback;
  // Receive thread: Spotify refused the credentials several times in a row, and
  // no new link is tried any more.
  voidCallback loginRefused;
  // Whether the console has a network at all. Without one a new link is not
  // tried, and it is as soon as the network is back.
  std::function<bool()> networkUp;
  uint16_t audioChunkSequence;
  std::shared_ptr<TimeProvider> timeProvider;
  char countryCode[2] = {};   // zeros until Spotify says it

  bool timeoutHandler();
  // False from the loss of the link until the next login. Meanwhile execute()
  // and requestAudioKey() send nothing, fetchAudioChunk() returns a failed
  // chunk, and reconnectedCallback has to ask again for what still matters.
  bool isConnected() const { return connected; }
  // The login is refused for good: isConnected() stays false.
  bool gaveUp() const { return refused; }
  // Tries again what the network has not taken. True when nothing is left.
  bool flush();
  uint64_t execute(MercuryType method, std::string uri, mercuryCallback &callback, mercuryCallback &subscription, mercuryParts &payload);
  uint64_t execute(MercuryType method, std::string uri, mercuryCallback &callback, mercuryCallback &subscription);
  uint64_t execute(MercuryType method, std::string uri, mercuryCallback &callback, mercuryParts &payload);
  uint64_t execute(MercuryType method, std::string uri, mercuryCallback &callback);
  // One pass of the cspot thread: calls that are due, then every packet that
  // arrived. Sleeps up to maxWaitMs when there is nothing to do.
  void updateQueue(uint32_t maxWaitMs = 10);
  // Ends the sleep of updateQueue (any thread).
  void wake();
  void stop();
  void handleQueue();
  // Returns the request's sequence id. The callback runs once on the cspot
  // thread: the answer, or a failure with kKeyTimeoutCode after
  // AUDIO_KEY_TIMEOUT_MS, unless freeAudioKeyCallback(owner) drops it first.
  uint32_t requestAudioKey(std::vector<uint8_t> trackId, std::vector<uint8_t> fileId, audioKeyCallback &audioCallback, const void *owner = nullptr);
  // How long Spotify wants no key request, for any song. 0: one may go.
  uint32_t keyRestMs();
  std::shared_ptr<AudioChunk> fetchAudioChunk(std::vector<uint8_t> fileId, std::vector<uint8_t> &audioKey, uint16_t index);
  std::shared_ptr<AudioChunk> fetchAudioChunk(std::vector<uint8_t> fileId, std::vector<uint8_t> &audioKey, uint32_t startPos, uint32_t endPos);
  // Audio packets that arrived so far, for any range of any song.
  uint32_t audioPackets() const { return audioChunkManager->packets; }
  void unregisterAudioCallback(uint16_t seqId);
  void unregisterMercuryCallback(uint64_t seqId);
  // Drops the pending key requests of owner (all of them when null).
  void freeAudioKeyCallback(const void *owner = nullptr);
  // Spotivita: runs fn on the cspot thread, from updateQueue, under the
  // callback lock, delayMs from now at the earliest. Safe from any thread.
  void runLater(uint32_t delayMs, std::function<void()> fn, const void *owner);
  // Drops owner's pending runLater calls, waiting for one that runs now.
  void cancelRunLater(const void *owner);
  // Milliseconds on a monotonic clock (not the server-synced one).
  static uint64_t monotonicMs();
  // How long a link that talks has left a request of `askedMs` without answer:
  // a silence of the whole link counts for nothing, timeoutHandler has it.
  uint64_t unansweredMs(uint64_t askedMs) const;
  void reconnect();
  // Spotivita: asks for something small, so that a link that died in silence
  // while the console slept owes an answer. timeoutHandler() has it from there.
  void checkLink();
  // Spotivita devkit: shuts the AP socket down, as a Wi-Fi loss would, or with
  // writeOnly makes the next send fail. False while a reconnect runs.
  bool dropLink(bool writeOnly = false);
};

#endif
