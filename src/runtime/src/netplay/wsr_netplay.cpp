// Phase 0/1 netplay core for ViiSports Resort: deterministic virtual clock,
// UDP lockstep input exchange, NAND handshake/sync, and MEM1 desync checks.
//
// Wire protocol (all integers in packed structs; both peers run this same
// code, little-endian hosts):
//   HELLO / HELLO_ACK / READY / READY_ACK - HelloPayload handshake
//   FILE_BEGIN / FILE_CHUNK / FILE_ACK / FILE_DONE - stop-and-wait NAND sync
//   INPUT_BUNDLE - last 4 local NetPlayerInput frames + rumble mask (header)
//   HASH         - 64-bit FNV-1a MEM1 hash for header.frame (header.aux)

#include "netplay/wsr_netplay.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "hle/audio/ax_dsp.h"
#include "memory.h"

namespace mkw::netplay {
namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kRingSize = 1024;
// Each InputBundle carries the last kBundleFrames local inputs. 8 frames (133 ms at 60 Hz)
// tolerates short UDP loss bursts; anything older is retransmitted on demand when the peer
// asks for it in the bundle header (WireHeader::reserved = oldest frame the sender still needs).
constexpr uint32_t kBundleFrames = 8;
constexpr size_t kMaxPacketSize = 2048;
constexpr size_t kFileChunkSize = 1024;
constexpr uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;
constexpr uint64_t kGuestTimerHz = 60750000ULL; // Wii time-base ticks per second
constexpr auto kHandshakeTimeout = std::chrono::seconds(30);
constexpr auto kHelloInterval = std::chrono::milliseconds(100);
constexpr auto kRetransmitInterval = std::chrono::milliseconds(15);
constexpr auto kStallWarnAfter = std::chrono::seconds(2);
constexpr auto kPeerLostExitAfter = std::chrono::seconds(15);
constexpr auto kChunkAckTimeout = std::chrono::milliseconds(500);
constexpr auto kReadyInterval = std::chrono::milliseconds(500);
constexpr auto kDiscoveryProbeInterval = std::chrono::milliseconds(800);
constexpr auto kDiscoveryReplyWindow = std::chrono::milliseconds(80);
constexpr auto kChannelRemoteTtl = std::chrono::milliseconds(2500);
constexpr auto kDiscoveredRoomTtl = std::chrono::milliseconds(3500);
constexpr uint32_t kPeerLostThresholdMs = 4000u;

enum class PacketType : uint16_t {
    Hello = 1,
    HelloAck = 2,
    FileBegin = 3,
    FileChunk = 4,
    FileAck = 5,
    FileDone = 6,
    Ready = 7,
    ReadyAck = 8,
    InputBundle = 9,
    Hash = 10,
    DiscoverAnnounce = 11,
    DiscoverQuery = 12,
    ChannelProbe = 13,
    ChannelProbeReply = 14,
    StaggeredHash = 15,
};

#pragma pack(push, 1)
struct WireHeader {
    uint32_t magic = kProtocolMagic;
    uint16_t version = kProtocolVersion;
    uint16_t type = 0;
    uint32_t frame = 0;
    uint32_t senderSlot = 0;
    uint32_t rumbleMask = 0;
    uint32_t reserved = 0;
    uint64_t aux = 0; // HASH packet: the frame hash
};

struct HelloPayload {
    uint64_t rtcEpochSeconds = 0;
    uint64_t settingHash = 0;
    uint64_t settingSize = 0;
    uint64_t rflHash = 0;
    uint64_t rflSize = 0;
    uint64_t saveHash = 0;
    uint64_t saveSize = 0;
    uint32_t playerCount = 0;
    uint32_t inputDelayFrames = 0;
    uint32_t localIndex = 0;
    uint32_t localPort = 0;
    uint32_t needsMask = 0; // HELLO_ACK: files the client must receive from the host
    uint32_t reserved = 0;
};

struct FileBeginPayload {
    uint64_t totalSize = 0;
    uint64_t totalHash = 0;
    uint32_t fileId = 0;
    uint32_t chunkCount = 0;
};

struct FileChunkPayload {
    uint64_t offset = 0;
    uint64_t totalSize = 0;
    uint64_t totalHash = 0;
    uint32_t fileId = 0;
    uint32_t seq = 0;
    uint32_t chunkCount = 0;
    uint32_t dataLen = 0;
    uint8_t data[kFileChunkSize] = {};
};

struct FileAckPayload {
    uint32_t fileId = 0;
    uint32_t seq = 0;
    uint32_t reserved = 0;
    uint32_t reserved2 = 0;
};

struct FileDonePayload {
    uint64_t hash = 0;
    uint64_t size = 0;
    uint32_t fileId = 0;
    uint32_t ok = 0;
};

struct DiscoverPayload {
    uint64_t sessionId = 0;
    uint64_t probeTimestampUs = 0;
    uint32_t buildHash = 0;
    uint16_t hostPort = 0;
    uint16_t clientPort = 0;
    uint8_t channelIndex = 0xFF;
    uint8_t currentPlayers = 1;
    uint8_t maxPlayers = 2;
    uint8_t inputDelayFrames = 2;
    uint8_t roomState = 0;
    uint8_t platform = 0;
    uint8_t pad[2] = {0, 0};
    char roomName[32] = {};
};
#pragma pack(pop)

static_assert(sizeof(WireHeader) == 32, "WireHeader layout changed");
static_assert(sizeof(NetPlayerInput) == 192, "NetPlayerInput wire layout changed");
static_assert(sizeof(DiscoverPayload) == 64, "DiscoverPayload layout changed");

struct LocalVrSportState {
    uint8_t vr_sport_flags = 0;
    uint8_t pad[3] = {0, 0, 0};
    float world_mtx[12] = {};
    float stage_xz[2] = {0.0f, 0.0f};
    float swing_power = 0.0f;
    float hit_face_n[3] = {0.0f, 0.0f, 0.0f};
    float yaw = 0.0f;
    float upm = 10.0f;
    uint16_t extra_btn_mask = 0;
    uint16_t extra_btn_values = 0;
};

struct RingEntry {
    bool valid = false;
    NetPlayerInput input{};
};

struct HashState {
    bool hasLocal = false;
    bool hasRemote = false;
    bool compared = false;
    uint64_t local = 0;
    uint64_t remote = 0;
};

struct SyncFile {
    const char* name = "";
    std::filesystem::path relativePath;
    std::filesystem::path hostPath;
    uint64_t hash = 0;
    uint64_t size = 0;
    bool exists = false;
};

#ifdef _WIN32
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
#else
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
#endif

Config g_config;
std::mutex g_mutex;        // guards g_config, rings, inputs, peer address, hash states
std::mutex g_socketMutex;  // guards g_socket
std::mutex g_winsockMutex; // guards g_winsockStarted

SocketHandle g_socket = kInvalidSocket;
bool g_winsockStarted = false;
sockaddr_in g_peerAddr{};
bool g_peerKnown = false;

std::atomic<bool> g_initialized{false};
std::atomic<bool> g_netplayEnabled{false};
std::atomic<bool> g_deterministicActive{false};
std::atomic<bool> g_connected{false};
std::atomic<uint8_t> g_role{0};
std::atomic<uint8_t> g_localIndex{0};
std::atomic<uint8_t> g_playerCount{1};
std::atomic<uint8_t> g_remoteSlot{1};
std::atomic<uint32_t> g_frame{0};
std::atomic<uint32_t> g_frameRateHz{60};
std::atomic<uint64_t> g_originTicks{0};
std::atomic<uint64_t> g_virtualTicks{0};
std::atomic<uint64_t> g_virtualSubTicks{0};
std::atomic<uint64_t> g_virtualMicroseconds{0};
std::atomic<uint64_t> g_rtcEpochSeconds{1767225600ULL};
std::atomic<uint64_t> g_lastSyncHash{0};
std::atomic<uint32_t> g_desyncCount{0};
std::array<std::atomic<bool>, kMaxPlayers> g_slotRumble{false, false, false, false};

// Live peer health / RTT diagnostics
std::atomic<bool> g_peerLost{false};
std::atomic<uint32_t> g_stallMs{0};
std::atomic<uint32_t> g_rttMs{0};
std::atomic<int64_t> g_lastRemotePacketUs{0};
std::atomic<uint32_t> g_lastPeerTsMs32{0};
std::atomic<uint32_t> g_lastPeerTsRecvMs32{0};
// Throttle for on-demand input bundle retransmissions (see HandleInputBundle).
std::atomic<uint32_t> g_lastResendMs32{0};

// Async cancellable handshake state
std::atomic<bool> g_handshakeCancel{false};
std::thread g_handshakeThread;
std::mutex g_handshakeMutex;
HandshakeStatus g_handshakeStatus{};

// Multi-room LAN discovery & 10-channel fast probe state
struct DiscoveredRoomEntry {
    DiscoveredRoom room{};
    Clock::time_point lastSeen{};
    bool hasMeasuredPing = false;
};

std::atomic<uint64_t> g_localSessionId{0};
std::mutex g_discoveryMutex;
std::thread g_discoveryThread;
std::atomic<bool> g_discoveryStop{false};
std::atomic<bool> g_probeNow{false};
SocketHandle g_discoveryProbeSock = kInvalidSocket;
SocketHandle g_discoveryListenSock = kInvalidSocket;
bool g_discoveryHosting = false;
std::string g_discoveryRoomName = "WSR Room";
uint8_t g_discoveryChannelIndex = 0xFF;
uint16_t g_discoveryHostPort = kChannelBaseHostPort;
uint16_t g_discoveryClientPort = kChannelBaseHostPort + 1u;
uint8_t g_discoveryCurrentPlayers = 0;
uint8_t g_discoveryMaxPlayers = 2;
uint8_t g_discoveryInputDelay = 2;
RoomState g_discoveryRoomState = RoomState::Free;
std::string g_discoveryTargetIp;
sockaddr_in g_discoveryTargetAddr{};
bool g_discoveryTargetValid = false;
std::map<std::string, DiscoveredRoomEntry> g_discoveredRooms;
std::array<ChannelStatus, kChannelCount> g_channelStatuses{};
std::array<Clock::time_point, kChannelCount> g_channelLastRemoteSeen{};
std::array<bool, kChannelCount> g_channelHasRemote{};
bool g_channelStatusesInitialized = false;

uint64_t NowSteadyUs() noexcept {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count());
}

uint32_t NowSteadyMs32() noexcept {
    const uint32_t ms = static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count());
    return ms == 0u ? 1u : ms;
}

uint64_t LocalSessionId() noexcept {
    uint64_t id = g_localSessionId.load(std::memory_order_acquire);
    if (id != 0) {
        return id;
    }
    uint64_t candidate = NowSteadyUs();
    try {
        std::random_device rd;
        const uint64_t r1 = static_cast<uint64_t>(rd());
        const uint64_t r2 = static_cast<uint64_t>(rd());
        candidate ^= (r1 << 32) ^ r2;
    } catch (...) {
        candidate ^= 0x9E3779B97F4A7C15ULL;
    }
    if (candidate == 0) {
        candidate = 1;
    }
    uint64_t expected = 0;
    if (g_localSessionId.compare_exchange_strong(expected, candidate, std::memory_order_acq_rel)) {
        return candidate;
    }
    return expected;
}

uint8_t InferChannelIndex(uint16_t hostPort) noexcept {
    if (hostPort >= kChannelBaseHostPort &&
        hostPort < static_cast<uint16_t>(kChannelBaseHostPort + kChannelCount * 2u) &&
        ((hostPort - kChannelBaseHostPort) % 2u) == 0u) {
        return static_cast<uint8_t>((hostPort - kChannelBaseHostPort) / 2u);
    }
    return 0xFFu;
}

std::string FormatIpv4(const sockaddr_in& addr) {
    char buf[INET_ADDRSTRLEN]{};
    if (::inet_ntop(AF_INET, const_cast<in_addr*>(&addr.sin_addr), buf, sizeof(buf)) != nullptr) {
        return std::string(buf);
    }
    return "";
}

void EnsureChannelStatusesInitLocked() {
    if (g_channelStatusesInitialized) {
        return;
    }
    for (uint32_t ch = 0; ch < kChannelCount; ++ch) {
        g_channelStatuses[ch] = ChannelStatus{};
        g_channelStatuses[ch].channel_index = static_cast<uint8_t>(ch);
        g_channelStatuses[ch].host_port = ChannelHostPort(ch);
        g_channelStatuses[ch].client_port = ChannelClientPort(ch);
        g_channelStatuses[ch].state = RoomState::Free;
        g_channelStatuses[ch].probed = false;
        g_channelHasRemote[ch] = false;
    }
    g_channelStatusesInitialized = true;
}

void SetHandshakeStatus(HandshakeStage stage, int fileIndex, int totalFiles, float fileProgress,
                        std::string message) {
    std::lock_guard<std::mutex> lock(g_handshakeMutex);
    g_handshakeStatus.stage = stage;
    g_handshakeStatus.file_index = fileIndex;
    g_handshakeStatus.total_files = totalFiles;
    g_handshakeStatus.file_progress = std::clamp(fileProgress, 0.0f, 1.0f);
    g_handshakeStatus.message = std::move(message);
}

void NoteRemotePacketReceived() noexcept {
    g_lastRemotePacketUs.store(static_cast<int64_t>(NowSteadyUs()), std::memory_order_relaxed);
    g_peerLost.store(false, std::memory_order_relaxed);
}

NetPlayerInput g_localInput{};
uint16_t g_latchedHold = 0;
uint16_t g_latchedExtraButtons = 0;
LocalVrSportState g_localVrSport{};
std::array<NetPlayerInput, kMaxPlayers> g_activeInputs{};
std::array<RingEntry, kRingSize> g_localRing{};
std::array<RingEntry, kRingSize> g_remoteRing{};
std::map<uint32_t, HashState> g_hashStates;

uint64_t Fnv1a(const uint8_t* data, size_t length, uint64_t hash = kFnvOffsetBasis) noexcept {
    for (size_t i = 0; i < length; ++i) {
        hash ^= data[i];
        hash *= kFnvPrime;
    }
    return hash;
}

// 4-way unrolled 64-bit word FNV-1a for high-throughput MEM1 desync hashing (~6-8x faster than
// byte-by-byte FNV-1a, cutting the 24 MiB scan from ~8 ms down to < 1.5 ms with zero microstutter).
uint64_t Fnv1aFast64(const uint8_t* data, size_t length, uint64_t hash = kFnvOffsetBasis) noexcept {
    size_t offset = 0;
    uint64_t h0 = hash;
    uint64_t h1 = kFnvOffsetBasis ^ 0x9e3779b97f4a7c15ULL;
    uint64_t h2 = kFnvOffsetBasis ^ 0xbf58476d1ce4e5b9ULL;
    uint64_t h3 = kFnvOffsetBasis ^ 0x94d049bb133111ebULL;
    for (; offset + 32 <= length; offset += 32) {
        uint64_t w0 = 0;
        uint64_t w1 = 0;
        uint64_t w2 = 0;
        uint64_t w3 = 0;
        std::memcpy(&w0, data + offset, sizeof(w0));
        std::memcpy(&w1, data + offset + 8, sizeof(w1));
        std::memcpy(&w2, data + offset + 16, sizeof(w2));
        std::memcpy(&w3, data + offset + 24, sizeof(w3));
        h0 = (h0 ^ w0) * kFnvPrime;
        h1 = (h1 ^ w1) * kFnvPrime;
        h2 = (h2 ^ w2) * kFnvPrime;
        h3 = (h3 ^ w3) * kFnvPrime;
    }
    hash = ((h0 ^ (h1 * kFnvPrime)) * kFnvPrime) ^ ((h2 ^ (h3 * kFnvPrime)) * kFnvPrime);
    for (; offset + 8 <= length; offset += 8) {
        uint64_t w = 0;
        std::memcpy(&w, data + offset, sizeof(w));
        hash = (hash ^ w) * kFnvPrime;
    }
    for (; offset < length; ++offset) {
        hash = (hash ^ data[offset]) * kFnvPrime;
    }
    return hash;
}

uint64_t Fnv1aFile(const std::filesystem::path& path, uint64_t& sizeOut, bool& existsOut) {
    sizeOut = 0;
    existsOut = false;
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return 0;
    }
    existsOut = true;
    uint64_t hash = kFnvOffsetBasis;
    std::array<uint8_t, 8192> buffer{};
    while (input) {
        input.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize read = input.gcount();
        if (read <= 0) {
            break;
        }
        hash = Fnv1a(buffer.data(), static_cast<size_t>(read), hash);
        sizeOut += static_cast<uint64_t>(read);
    }
    return hash;
}

bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return false;
    }
    input.seekg(0, std::ios::end);
    const std::streampos end = input.tellg();
    if (end < 0) {
        return false;
    }
    out.assign(static_cast<size_t>(end), 0);
    input.seekg(0, std::ios::beg);
    if (!out.empty()) {
        input.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (!input) {
            return false;
        }
    }
    return true;
}

bool WriteFileBytes(const std::filesystem::path& path, const uint8_t* data, size_t length) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            std::fprintf(stderr, "[netplay] cannot create NAND sync directory %s: %s\n",
                         path.parent_path().string().c_str(), ec.message().c_str());
            return false;
        }
    }
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        std::fprintf(stderr, "[netplay] cannot write synced NAND file %s\n", path.string().c_str());
        return false;
    }
    if (length > 0) {
        output.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(length));
    }
    output.close();
    if (!output) {
        std::fprintf(stderr, "[netplay] failed writing synced NAND file %s\n", path.string().c_str());
        return false;
    }
    return true;
}

NetPlayerInput NeutralInput(uint32_t frame, uint32_t slot) {
    NetPlayerInput input{};
    input.frame = frame;
    input.slot = static_cast<uint8_t>(std::min<uint32_t>(slot, kMaxPlayers - 1));
    return input;
}

uint64_t TicksPerFrame() noexcept {
    const uint32_t hz = std::max<uint32_t>(g_frameRateHz.load(std::memory_order_relaxed), 1);
    return kGuestTimerHz / hz;
}

uint64_t MicrosecondsPerFrame() noexcept {
    const uint32_t hz = std::max<uint32_t>(g_frameRateHz.load(std::memory_order_relaxed), 1);
    return 1000000ULL / hz;
}

uint32_t DefaultRemoteSlot(uint32_t localIndex) noexcept {
    if (localIndex >= kMaxPlayers) {
        return 1;
    }
    return (localIndex % 2u == 0u) ? localIndex + 1u : localIndex - 1u;
}

uint32_t LocalRumbleMask() noexcept {
    uint32_t mask = 0;
    for (uint32_t i = 0; i < kMaxPlayers; ++i) {
        if (g_slotRumble[i].load(std::memory_order_relaxed)) {
            mask |= (1u << i);
        }
    }
    return mask;
}

void MergeVrSport(NetPlayerInput& input, const LocalVrSportState& sport) {
    input.vr_sport_flags = static_cast<uint8_t>(input.vr_sport_flags | sport.vr_sport_flags);
    if ((sport.vr_sport_flags & kSportFlagHasMtx) != 0) {
        std::memcpy(input.world_mtx, sport.world_mtx, sizeof(input.world_mtx));
    }
    if ((sport.vr_sport_flags & kSportFlagHasStageXz) != 0) {
        std::memcpy(input.stage_xz, sport.stage_xz, sizeof(input.stage_xz));
    }
    if ((sport.vr_sport_flags & kSportFlagHasHitFace) != 0) {
        std::memcpy(input.hit_face_n, sport.hit_face_n, sizeof(input.hit_face_n));
    }
    if ((sport.vr_sport_flags & kSportFlagHasSwing) != 0) {
        input.swing_power = sport.swing_power;
    }
    if (sport.vr_sport_flags != 0) {
        input.yaw = sport.yaw;
        input.upm = sport.upm;
    }
    if (sport.extra_btn_mask != 0) {
        input.extra_buttons = static_cast<uint16_t>(
            (input.extra_buttons & static_cast<uint16_t>(~sport.extra_btn_mask)) |
            (sport.extra_btn_values & sport.extra_btn_mask));
    }
}

bool RingFind(const std::array<RingEntry, kRingSize>& ring, uint32_t frame, NetPlayerInput& out) {
    const RingEntry& entry = ring[frame % kRingSize];
    if (!entry.valid || entry.input.frame != frame) {
        return false;
    }
    out = entry.input;
    return true;
}

void TryCompareHashLocked(uint32_t frame) {
    const auto it = g_hashStates.find(frame);
    if (it == g_hashStates.end()) {
        return;
    }
    HashState& state = it->second;
    if (!state.hasLocal || !state.hasRemote || state.compared) {
        return;
    }
    state.compared = true;
    g_lastSyncHash.store(state.local, std::memory_order_relaxed);
    if (state.local == state.remote) {
        std::fprintf(stderr, "[netplay] SYNC OK frame=%u hash=0x%016llx\n", frame,
                     static_cast<unsigned long long>(state.local));
    } else {
        g_desyncCount.fetch_add(1, std::memory_order_relaxed);
        std::fprintf(stderr, "[netplay] DESYNC DETECTED frame=%u local=0x%016llx remote=0x%016llx\n",
                     frame, static_cast<unsigned long long>(state.local),
                     static_cast<unsigned long long>(state.remote));
    }
    std::fflush(stderr);
    // Prune long-compared entries so the map stays bounded on long sessions.
    if (frame > 512) {
        g_hashStates.erase(frame - 512);
    }
}

void RecordStaggeredHash(uint32_t frame, uint64_t hash, bool isRemote) {
    struct StaggerEntry {
        uint32_t frame = 0;
        uint64_t local = 0;
        uint64_t remote = 0;
        bool hasLocal = false;
        bool hasRemote = false;
        bool compared = false;
    };
    static std::mutex s_staggerMutex;
    static std::array<StaggerEntry, 64> s_ring{};
    std::lock_guard<std::mutex> lock(s_staggerMutex);
    auto& e = s_ring[frame % s_ring.size()];
    if (e.frame != frame) {
        e = {};
        e.frame = frame;
    }
    if (isRemote) {
        e.remote = hash;
        e.hasRemote = true;
    } else {
        e.local = hash;
        e.hasLocal = true;
    }
    if (e.hasLocal && e.hasRemote && !e.compared) {
        e.compared = true;
        if (e.local != e.remote) {
            constexpr uint32_t kChunks = static_cast<uint32_t>(Memory::kMem1Size / (16u * 1024u));
            constexpr uint32_t kPerFrame = 5u;
            const uint32_t firstChunk = (frame * kPerFrame) % kChunks;
            static uint32_t s_staggerLogs = 0;
            g_desyncCount.fetch_add(1, std::memory_order_relaxed);
            if (s_staggerLogs++ < 32u) {
                std::fprintf(stderr,
                             "[netplay] STAGGERED DESYNC frame=%u chunks=[%u..%u] addr=0x%08X local=0x%016llx remote=0x%016llx\n",
                             frame, firstChunk, firstChunk + kPerFrame - 1u,
                             Memory::kMem1CachedBase + firstChunk * 16u * 1024u,
                             static_cast<unsigned long long>(e.local),
                             static_cast<unsigned long long>(e.remote));
                std::fflush(stderr);
            }
        }
    }
}

uint64_t ComputeStaggeredMem1Hash(uint32_t frame) noexcept {
    constexpr uint32_t kBase = Memory::kMem1CachedBase;
    constexpr size_t kSize = Memory::kMem1Size;
    constexpr size_t kGxFifoOff = 0x007E9200u;
    constexpr size_t kGxFifoEnd = 0x00869200u;
    constexpr size_t kChunk = 16u * 1024u;
    constexpr uint32_t kChunks = static_cast<uint32_t>(kSize / kChunk);
    constexpr uint32_t kPerFrame = 5u;
    uint8_t* ptr = Memory::Contains(kBase, kSize) ? Memory::GetPointer(kBase, kSize) : nullptr;
    if (!ptr) {
        return 0;
    }
    const uint32_t firstChunk = (frame * kPerFrame) % kChunks;
    uint64_t h = kFnvOffsetBasis;
    for (uint32_t k = 0; k < kPerFrame; ++k) {
        const size_t idx = (firstChunk + k) % kChunks;
        const size_t off = idx * kChunk;
        const size_t len = std::min(kChunk, kSize - off);
        if (off >= kGxFifoEnd || off + len <= kGxFifoOff) {
            h = Fnv1aFast64(ptr + off, len, h);
        }
    }
    return h;
}

void RecordLocalHash(uint32_t frame, uint64_t hash) {
    std::lock_guard<std::mutex> lock(g_mutex);
    HashState& state = g_hashStates[frame];
    state.local = hash;
    state.hasLocal = true;
    TryCompareHashLocked(frame);
}

void RecordRemoteHash(uint32_t frame, uint64_t hash) {
    std::lock_guard<std::mutex> lock(g_mutex);
    HashState& state = g_hashStates[frame];
    state.remote = hash;
    state.hasRemote = true;
    TryCompareHashLocked(frame);
}

uint64_t ComputeMem1Hash() {
    constexpr uint32_t kBase = Memory::kMem1CachedBase; // 0x80000000
    constexpr size_t kSize = Memory::kMem1Size;         // 24 MiB
    // Exclude GX FIFO ring (0x807E9200..0x80869200) which is updated asynchronously
    // by the host GX thread at GPU speed.
    constexpr size_t kGxFifoOff = 0x007E9200u;
    constexpr size_t kGxFifoEnd = 0x00869200u;
    uint64_t hash = kFnvOffsetBasis;
    if (Memory::Contains(kBase, kSize)) {
        if (uint8_t* ptr = Memory::GetPointer(kBase, kSize)) {
            hash = Fnv1aFast64(ptr, kGxFifoOff, hash);
            hash = Fnv1aFast64(ptr + kGxFifoEnd, kSize - kGxFifoEnd, hash);
            return hash;
        }
    }
    // Fallback (memory partially mapped): strided scalar reads.
    for (size_t offset = 0; offset + 4 <= kSize; offset += 64) {
        if (offset >= kGxFifoOff && offset < kGxFifoEnd) {
            continue;
        }
        uint32_t value = 0;
        if (!Memory::TryRead32(kBase + static_cast<uint32_t>(offset), value)) {
            continue;
        }
        const uint8_t bytes[4] = {
            static_cast<uint8_t>(value & 0xffu),
            static_cast<uint8_t>((value >> 8) & 0xffu),
            static_cast<uint8_t>((value >> 16) & 0xffu),
            static_cast<uint8_t>((value >> 24) & 0xffu),
        };
        hash = Fnv1a(bytes, sizeof(bytes), hash);
    }
    return hash;
}

// Debug aid: WII_NETPLAY_HASH_DUMP=1 writes a per-16KiB FNV checksum table at every
// desync-check frame (<user-data>/netplay_hash_<role>_<frame>.bin) so two peers' MEM1 can
// be diffed chunk by chunk offline. Costs nothing unless the variable is set.
void DumpMem1ChunkHashes(uint32_t frame) {
    static const bool enabled = [] {
        const char* v = std::getenv("WII_NETPLAY_HASH_DUMP");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    if (!enabled) {
        return;
    }
    constexpr uint32_t kBase = Memory::kMem1CachedBase;
    constexpr size_t kSize = Memory::kMem1Size;
    constexpr size_t kGxFifoOff = 0x007E9200u;
    constexpr size_t kGxFifoEnd = 0x00869200u;
    constexpr size_t kChunk = 16 * 1024;
    uint8_t* ptr = Memory::Contains(kBase, kSize) ? Memory::GetPointer(kBase, kSize) : nullptr;
    if (!ptr) {
        return;
    }
    const auto buildChunkTable = [&](const uint8_t* mem) {
        std::vector<uint32_t> table;
        table.reserve(kSize / kChunk);
        for (size_t off = 0; off < kSize; off += kChunk) {
            const size_t len = std::min(kChunk, kSize - off);
            uint64_t h = kFnvOffsetBasis;
            if (off >= kGxFifoEnd || off + len <= kGxFifoOff) {
                h = Fnv1aFast64(mem + off, len, h);
            }
            table.push_back(static_cast<uint32_t>(h ^ (h >> 32)));
        }
        return table;
    };
    std::string dir;
    Role role = Role::Off;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        dir = g_config.user_data_dir;
        role = g_config.role;
    }
    if (dir.empty()) {
        dir = ".";
    }
    const char* roleName = role == Role::Host ? "host" : "client";
    const auto writeTable = [&](const char* prefix, const std::vector<uint32_t>& data) {
        char name[96];
        std::snprintf(name, sizeof(name), "netplay_%s%s_%u.bin", prefix, roleName, frame);
        std::ofstream out(std::filesystem::path(dir) / name, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size() * sizeof(uint32_t)));
    };
    writeTable("hash_", buildChunkTable(ptr));
    // WII_NETPLAY_VOLATILE_SCAN=1: second table a few ms later; chunks that differ between
    // the two tables are mutated asynchronously by host worker threads (GX / audio DMA).
    static const bool volatileScan = [] {
        const char* v = std::getenv("WII_NETPLAY_VOLATILE_SCAN");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    if (volatileScan) {
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
        writeTable("hash2_", buildChunkTable(ptr));
    }
    // WII_NETPLAY_DUMP_CHUNK=0x006F4000[,0x00720000,...] writes raw 16 KiB of each listed MEM1 chunk for
    // word-level offline diff.
    if (const char* chunkEnv = std::getenv("WII_NETPLAY_DUMP_CHUNK"); chunkEnv != nullptr && chunkEnv[0] != '\0') {
        const char* p = chunkEnv;
        while (*p != '\0') {
            char* end = nullptr;
            const unsigned long off = std::strtoul(p, &end, 0);
            if (end != p && off < kSize) {
                const size_t len = std::min(kChunk, kSize - static_cast<size_t>(off));
                char cname[96];
                std::snprintf(cname, sizeof(cname), "netplay_chunk_%08lx_%s_%u.bin", off, roleName, frame);
                std::ofstream cout(std::filesystem::path(dir) / cname, std::ios::binary | std::ios::trunc);
                cout.write(reinterpret_cast<const char*>(ptr + off), static_cast<std::streamsize>(len));
            }
            if (end == p) {
                break;
            }
            p = (*end == ',') ? end + 1 : end;
        }
    }
    // WII_NETPLAY_DUMP_FULL_FRAMES=300,330 also writes the full 24 MiB MEM1 for those frames.
    const char* fullList = std::getenv("WII_NETPLAY_DUMP_FULL_FRAMES");
    if (fullList != nullptr && fullList[0] != '\0') {
        const char* p = fullList;
        while (*p != '\0') {
            char* end = nullptr;
            const unsigned long wanted = std::strtoul(p, &end, 10);
            if (end != p && wanted == frame) {
                char fullName[96];
                std::snprintf(fullName, sizeof(fullName), "netplay_mem1_%s_%u.bin",
                              role == Role::Host ? "host" : "client", frame);
                std::ofstream full(std::filesystem::path(dir) / fullName, std::ios::binary | std::ios::trunc);
                full.write(reinterpret_cast<const char*>(ptr), static_cast<std::streamsize>(kSize));
                break;
            }
            if (end == p) {
                break;
            }
            p = (*end == ',') ? end + 1 : end;
        }
    }
}

bool ResolvePeerAddress(const std::string& host, uint16_t port, sockaddr_in& out) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;
    addrinfo* result = nullptr;
    const std::string service = std::to_string(port);
    if (getaddrinfo(host.c_str(), service.c_str(), &hints, &result) != 0 || result == nullptr) {
        return false;
    }
    bool found = false;
    for (addrinfo* entry = result; entry != nullptr; entry = entry->ai_next) {
        if (entry->ai_family == AF_INET && entry->ai_addrlen >= sizeof(sockaddr_in)) {
            std::memcpy(&out, entry->ai_addr, sizeof(sockaddr_in));
            found = true;
            break;
        }
    }
    freeaddrinfo(result);
    return found;
}

void CloseRawSocket(SocketHandle& sock) noexcept {
    if (sock != kInvalidSocket) {
#ifdef _WIN32
        ::closesocket(sock);
#else
        ::close(sock);
#endif
        sock = kInvalidSocket;
    }
}

void DisableUdpConnReset(SocketHandle sock) noexcept {
#ifdef _WIN32
    BOOL newBehavior = FALSE;
    DWORD bytesReturned = 0;
    ::WSAIoctl(sock, SIO_UDP_CONNRESET, &newBehavior, sizeof(newBehavior), nullptr, 0, &bytesReturned, nullptr,
               nullptr);
#else
    (void)sock;
#endif
}

void CloseSocketLocked() {
    std::lock_guard<std::mutex> lock(g_socketMutex);
    CloseRawSocket(g_socket);
}

bool SetNonBlocking(SocketHandle sock) {
#ifdef _WIN32
    u_long mode = 1;
    return ::ioctlsocket(sock, FIONBIO, &mode) == 0;
#else
    const int flags = ::fcntl(sock, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    return ::fcntl(sock, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

bool EnsureWinsock() {
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(g_winsockMutex);
    if (g_winsockStarted) {
        return true;
    }
    WSADATA data{};
    const int result = ::WSAStartup(MAKEWORD(2, 2), &data);
    if (result != 0) {
        std::fprintf(stderr, "[netplay] WSAStartup failed: %d\n", result);
        return false;
    }
    g_winsockStarted = true;
#endif
    return true;
}

bool OpenSocket(uint16_t localPort) {
    if (!EnsureWinsock()) {
        return false;
    }
    const SocketHandle sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == kInvalidSocket) {
        std::fprintf(stderr, "[netplay] socket() failed\n");
        return false;
    }
#ifdef _WIN32
    int exclusive = 1;
    ::setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
#endif
    DisableUdpConnReset(sock);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(localPort);
    if (::bind(sock, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        std::fprintf(stderr, "[netplay] bind port %u failed\n", static_cast<unsigned>(localPort));
        SocketHandle tmp = sock;
        CloseRawSocket(tmp);
        return false;
    }
    if (!SetNonBlocking(sock)) {
        std::fprintf(stderr, "[netplay] failed to set socket non-blocking\n");
        SocketHandle tmp = sock;
        CloseRawSocket(tmp);
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(g_socketMutex);
        g_socket = sock;
    }
    return true;
}

bool SocketValid() {
    std::lock_guard<std::mutex> lock(g_socketMutex);
    return g_socket != kInvalidSocket;
}

void WaitReadable(int milliseconds) {
    SocketHandle sock;
    {
        std::lock_guard<std::mutex> lock(g_socketMutex);
        sock = g_socket;
    }
    if (sock == kInvalidSocket) {
        std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
        return;
    }
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(sock, &readable);
    timeval timeout{};
    timeout.tv_sec = milliseconds / 1000;
    timeout.tv_usec = (milliseconds % 1000) * 1000;
#ifdef _WIN32
    const int result = ::select(static_cast<int>(sock) + 1, &readable, nullptr, nullptr, &timeout);
#else
    const int result = ::select(sock + 1, &readable, nullptr, nullptr, &timeout);
#endif
    if (result <= 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

bool SendPacketOnSocket(SocketHandle sock, const sockaddr_in& dest, PacketType type, uint32_t frame, uint64_t aux,
                        const void* payload, size_t payloadSize, uint32_t reserved = 0) {
    if (sock == kInvalidSocket || sizeof(WireHeader) + payloadSize > kMaxPacketSize) {
        return false;
    }
    std::array<uint8_t, kMaxPacketSize> buffer{};
    WireHeader header{};
    header.type = static_cast<uint16_t>(type);
    header.frame = frame;
    header.senderSlot = g_localIndex.load(std::memory_order_relaxed);
    header.rumbleMask = LocalRumbleMask();
    header.reserved = reserved;
    header.aux = aux;
    std::memcpy(buffer.data(), &header, sizeof(header));
    if (payloadSize > 0 && payload != nullptr) {
        std::memcpy(buffer.data() + sizeof(WireHeader), payload, payloadSize);
    }
    const size_t totalLen = sizeof(WireHeader) + payloadSize;
    const int sent = ::sendto(sock, reinterpret_cast<const char*>(buffer.data()), static_cast<int>(totalLen), 0,
                              reinterpret_cast<const sockaddr*>(&dest), sizeof(dest));
    return sent == static_cast<int>(totalLen);
}

bool SendLockstepPacketTo(const sockaddr_in& dest, PacketType type, uint32_t frame, uint64_t aux, const void* payload,
                          size_t payloadSize, uint32_t reserved = 0) {
    std::lock_guard<std::mutex> lock(g_socketMutex);
    return SendPacketOnSocket(g_socket, dest, type, frame, aux, payload, payloadSize, reserved);
}

bool SendRaw(const uint8_t* data, size_t length) {
    sockaddr_in peer{};
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_peerKnown) {
            return false;
        }
        peer = g_peerAddr;
    }
    std::lock_guard<std::mutex> lock(g_socketMutex);
    if (g_socket == kInvalidSocket) {
        return false;
    }
    const int sent = ::sendto(g_socket, reinterpret_cast<const char*>(data), static_cast<int>(length), 0,
                              reinterpret_cast<sockaddr*>(&peer), sizeof(peer));
    return sent == static_cast<int>(length);
}

bool SendPacket(PacketType type, uint32_t frame, uint64_t aux, const void* payload, size_t payloadSize,
                uint32_t reserved = 0) {
    if (sizeof(WireHeader) + payloadSize > kMaxPacketSize) {
        return false;
    }
    std::array<uint8_t, kMaxPacketSize> buffer{};
    WireHeader header{};
    header.type = static_cast<uint16_t>(type);
    header.frame = frame;
    header.senderSlot = g_localIndex.load(std::memory_order_relaxed);
    header.rumbleMask = LocalRumbleMask();
    header.reserved = reserved;
    header.aux = aux;
    std::memcpy(buffer.data(), &header, sizeof(header));
    if (payloadSize > 0 && payload != nullptr) {
        std::memcpy(buffer.data() + sizeof(WireHeader), payload, payloadSize);
    }
    return SendRaw(buffer.data(), sizeof(WireHeader) + payloadSize);
}

struct Packet {
    WireHeader header{};
    std::array<uint8_t, kMaxPacketSize> bytes{};
    size_t length = 0;
    sockaddr_in from{};
};

template <typename T>
bool PayloadAs(const Packet& packet, T& out) {
    if (packet.length < sizeof(WireHeader) + sizeof(T)) {
        return false;
    }
    std::memcpy(&out, packet.bytes.data() + sizeof(WireHeader), sizeof(T));
    return true;
}

DiscoverPayload MakeLocalDiscoverPayload(uint64_t probeTimestampUs) {
    DiscoverPayload payload{};
    payload.sessionId = LocalSessionId();
    payload.probeTimestampUs = probeTimestampUs;
    payload.buildHash = BuildHash();
    payload.platform = static_cast<uint8_t>(LocalPlatformKind());

    bool useDiscovery = false;
    std::string roomName;
    RoomState state = RoomState::Waiting;
    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        useDiscovery = g_discoveryHosting;
        if (useDiscovery) {
            payload.hostPort = g_discoveryHostPort;
            payload.clientPort = g_discoveryClientPort;
            payload.channelIndex = g_discoveryChannelIndex;
            payload.currentPlayers = g_discoveryCurrentPlayers;
            payload.maxPlayers = g_discoveryMaxPlayers;
            payload.inputDelayFrames = g_discoveryInputDelay;
            state = g_discoveryRoomState;
            roomName = g_discoveryRoomName;
        }
    }
    if (!useDiscovery) {
        std::lock_guard<std::mutex> lock(g_mutex);
        payload.hostPort = g_config.local_port;
        payload.channelIndex = InferChannelIndex(g_config.local_port);
        payload.clientPort = payload.channelIndex < kChannelCount
                                 ? ChannelClientPort(payload.channelIndex)
                                 : g_config.peer_port;
        payload.maxPlayers = g_config.player_count;
        payload.currentPlayers = g_connected.load(std::memory_order_relaxed) ? g_config.player_count : 1u;
        payload.inputDelayFrames = static_cast<uint8_t>(std::min<uint32_t>(g_config.input_delay_frames, 255u));
        state = g_connected.load(std::memory_order_relaxed) ? RoomState::InMatch : RoomState::Waiting;
        roomName = g_config.room_name.empty() ? "WSR Room" : g_config.room_name;
    }
    if (payload.channelIndex >= kChannelCount) {
        payload.channelIndex = InferChannelIndex(payload.hostPort);
    }
    if (state == RoomState::Free) {
        state = g_connected.load(std::memory_order_relaxed) ? RoomState::InMatch : RoomState::Waiting;
    }
    if (payload.currentPlayers == 0) {
        payload.currentPlayers = 1;
    }
    payload.roomState = static_cast<uint8_t>(state);
    if (roomName.empty()) {
        roomName = "WSR Room";
    }
    const size_t copyLen = std::min(roomName.size(), sizeof(payload.roomName) - 1);
    std::memcpy(payload.roomName, roomName.data(), copyLen);
    payload.roomName[copyLen] = '\0';
    return payload;
}

bool RecvPacketOnSocket(SocketHandle sock, Packet& packet) {
    if (sock == kInvalidSocket) {
        return false;
    }
    for (int attempt = 0; attempt < 32; ++attempt) {
        packet.length = 0;
        std::memset(&packet.from, 0, sizeof(packet.from));
        socklen_t fromLength = static_cast<socklen_t>(sizeof(packet.from));
        const int received = ::recvfrom(sock, reinterpret_cast<char*>(packet.bytes.data()),
                                        static_cast<int>(packet.bytes.size()), 0,
                                        reinterpret_cast<sockaddr*>(&packet.from), &fromLength);
        if (received < 0) {
#ifdef _WIN32
            const int err = ::WSAGetLastError();
            if (err == WSAECONNRESET || err == WSAEMSGSIZE) {
                continue;
            }
#endif
            return false;
        }
        if (received < static_cast<int>(sizeof(WireHeader))) {
            continue;
        }
        packet.length = static_cast<size_t>(received);
        std::memcpy(&packet.header, packet.bytes.data(), sizeof(packet.header));
        if (packet.header.magic != kProtocolMagic || packet.header.version != kProtocolVersion) {
            continue;
        }
        return true;
    }
    return false;
}

bool RecvPacketFrom(Packet& packet, sockaddr_in& senderAddr) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(g_socketMutex);
        ok = RecvPacketOnSocket(g_socket, packet);
    }
    if (ok) {
        senderAddr = packet.from;
    }
    return ok;
}

bool RecvPacket(Packet& packet) {
    for (int i = 0; i < 64; ++i) {
        sockaddr_in sender{};
        if (!RecvPacketFrom(packet, sender)) {
            return false;
        }
        const auto type = static_cast<PacketType>(packet.header.type);
        if (type == PacketType::ChannelProbe) {
            if (static_cast<Role>(g_role.load(std::memory_order_relaxed)) == Role::Host) {
                DiscoverPayload req{};
                PayloadAs(packet, req);
                const DiscoverPayload reply = MakeLocalDiscoverPayload(req.probeTimestampUs);
                SendLockstepPacketTo(sender, PacketType::ChannelProbeReply, 0, 0, &reply, sizeof(reply));
            }
            continue;
        }
        if (type == PacketType::DiscoverAnnounce || type == PacketType::DiscoverQuery ||
            type == PacketType::ChannelProbeReply) {
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (type == PacketType::Hello && g_connected.load(std::memory_order_relaxed) &&
                g_config.role == Role::Host && g_peerKnown &&
                (g_peerAddr.sin_addr.s_addr != sender.sin_addr.s_addr || g_peerAddr.sin_port != sender.sin_port)) {
                // Do not let an unrelated late joiner hijack an active match peer address.
                continue;
            }
            g_peerAddr = sender;
            g_peerKnown = true;
        }
        return true;
    }
    return false;
}

bool SendInputBundle(const std::array<NetPlayerInput, kBundleFrames>& entries, uint32_t count,
                     uint32_t latestFrame, uint32_t wantFrame);
void ResendInputsFrom(uint32_t wantFrame);

void HandleInputBundle(const Packet& packet) {
    if (packet.length < sizeof(WireHeader) + sizeof(uint32_t)) {
        return;
    }
    NoteRemotePacketReceived();
    const uint32_t peerWantFrame = packet.header.reserved;
    if (packet.header.aux != 0) {
        const uint32_t nowMs = NowSteadyMs32();
        const uint32_t peerTs = static_cast<uint32_t>(packet.header.aux & 0xFFFFFFFFULL);
        const uint32_t echoedTs = static_cast<uint32_t>((packet.header.aux >> 32) & 0xFFFFFFFFULL);
        if (peerTs != 0) {
            g_lastPeerTsMs32.store(peerTs, std::memory_order_relaxed);
            g_lastPeerTsRecvMs32.store(nowMs, std::memory_order_relaxed);
        }
        if (echoedTs != 0) {
            const uint32_t sampleRtt = nowMs - echoedTs;
            if (sampleRtt <= 5000u) {
                g_rttMs.store(sampleRtt, std::memory_order_relaxed);
            }
        }
    }
    uint32_t count = 0;
    std::memcpy(&count, packet.bytes.data() + sizeof(WireHeader), sizeof(count));
    count = std::min<uint32_t>(count, kBundleFrames);
    const size_t needed = sizeof(WireHeader) + sizeof(uint32_t) + count * sizeof(NetPlayerInput);
    if (packet.length < needed) {
        return;
    }
    const uint32_t senderSlot = packet.header.senderSlot;
    NetPlayerInput entries[kBundleFrames];
    for (uint32_t i = 0; i < count; ++i) {
        std::memcpy(&entries[i],
                    packet.bytes.data() + sizeof(WireHeader) + sizeof(uint32_t) + i * sizeof(NetPlayerInput),
                    sizeof(NetPlayerInput));
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (uint32_t i = 0; i < count; ++i) {
            RingEntry& slot = g_remoteRing[entries[i].frame % kRingSize];
            slot.valid = true;
            slot.input = entries[i];
        }
    }
    if (senderSlot < kMaxPlayers) {
        g_remoteSlot.store(static_cast<uint8_t>(senderSlot), std::memory_order_relaxed);
        const bool rumble = ((packet.header.rumbleMask >> senderSlot) & 1u) != 0;
        g_slotRumble[senderSlot].store(rumble, std::memory_order_relaxed);
    }
    // The peer told us which frame it is still waiting for. If a burst of UDP loss moved
    // our sliding bundle window past that frame, send a targeted bundle starting there from
    // our local ring so the lockstep never deadlocks permanently on a lost packet.
    if (peerWantFrame != 0) {
        ResendInputsFrom(peerWantFrame);
    }
}

void ResendInputsFrom(uint32_t wantFrame) {
    std::array<NetPlayerInput, kBundleFrames> entries{};
    uint32_t count = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_config.role == Role::Off) {
            return;
        }
        for (uint32_t i = 0; i < kBundleFrames; ++i) {
            NetPlayerInput entry{};
            if (!RingFind(g_localRing, wantFrame + i, entry)) {
                break;
            }
            entries[count++] = entry;
        }
    }
    if (count == 0) {
        return;
    }
    // Throttle: repeated requests while the retransmission is in flight must not
    // turn into a packet storm. InputBundle is retransmitted every ~15 ms while stalled.
    const uint32_t nowMs = NowSteadyMs32();
    const uint32_t lastMs = g_lastResendMs32.load(std::memory_order_relaxed);
    if (lastMs != 0 && static_cast<uint32_t>(nowMs - lastMs) < 10u) {
        return;
    }
    g_lastResendMs32.store(nowMs, std::memory_order_relaxed);
    SendInputBundle(entries, count, entries[count - 1].frame, 0);
}

void PollSocket() {
    for (int i = 0; i < 128; ++i) {
        Packet packet;
        if (!RecvPacket(packet)) {
            return;
        }
        switch (static_cast<PacketType>(packet.header.type)) {
        case PacketType::InputBundle:
            HandleInputBundle(packet);
            break;
        case PacketType::Hash:
            NoteRemotePacketReceived();
            RecordRemoteHash(packet.header.frame, packet.header.aux);
            break;
        case PacketType::StaggeredHash:
            NoteRemotePacketReceived();
            RecordStaggeredHash(packet.header.frame, packet.header.aux, true);
            break;
        default:
            break;
        }
    }
}

bool RemoteHasFrame(uint32_t frame) {
    std::lock_guard<std::mutex> lock(g_mutex);
    NetPlayerInput ignored{};
    return RingFind(g_remoteRing, frame, ignored);
}

bool SendInputBundle(const std::array<NetPlayerInput, kBundleFrames>& entries, uint32_t count,
                     uint32_t latestFrame, uint32_t wantFrame) {
    count = std::min<uint32_t>(count, kBundleFrames);
    std::vector<uint8_t> payload(sizeof(uint32_t) + count * sizeof(NetPlayerInput));
    std::memcpy(payload.data(), &count, sizeof(count));
    for (uint32_t i = 0; i < count; ++i) {
        std::memcpy(payload.data() + sizeof(uint32_t) + i * sizeof(NetPlayerInput), &entries[i],
                    sizeof(NetPlayerInput));
    }
    const uint32_t nowMs = NowSteadyMs32();
    const uint32_t peerTs = g_lastPeerTsMs32.load(std::memory_order_relaxed);
    const uint32_t peerRecvMs = g_lastPeerTsRecvMs32.load(std::memory_order_relaxed);
    uint32_t echoedTs = 0;
    if (peerTs != 0 && peerRecvMs != 0) {
        const uint32_t holdMs = nowMs - peerRecvMs;
        if (holdMs <= 5000u) {
            echoedTs = peerTs + holdMs;
            if (echoedTs == 0) {
                echoedTs = 1u;
            }
        }
    }
    const uint64_t aux = (static_cast<uint64_t>(echoedTs) << 32) | static_cast<uint64_t>(nowMs);
    return SendPacket(PacketType::InputBundle, latestFrame, aux, payload.data(), payload.size(), wantFrame);
}

constexpr uint32_t kSyncFileCount = 3u;

std::array<SyncFile, kSyncFileCount> MakeSyncFiles(const std::filesystem::path& nandRoot) {
    std::array<SyncFile, kSyncFileCount> files{};
    files[0].name = "setting.txt";
    files[0].relativePath = std::filesystem::path("title") / "00000001" / "00000002" / "data" / "setting.txt";
    files[1].name = "RFL_DB.dat";
    files[1].relativePath = std::filesystem::path("shared2") / "menu" / "FaceLib" / "RFL_DB.dat";
    files[2].name = "Sports2.dat";
    files[2].relativePath = std::filesystem::path("title") / "00010004" / "525a5450" / "data" / "Sports2.dat";
    for (auto& file : files) {
        file.hostPath = nandRoot / file.relativePath;
        file.hash = Fnv1aFile(file.hostPath, file.size, file.exists);
    }
    return files;
}

HelloPayload MakeHelloPayload(const std::array<SyncFile, kSyncFileCount>& files, uint32_t needsMask) {
    HelloPayload payload{};
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        payload.rtcEpochSeconds = g_config.fixed_rtc_epoch_seconds;
        payload.playerCount = g_config.player_count;
        payload.inputDelayFrames = g_config.input_delay_frames;
        payload.localIndex = g_config.local_player_index;
        payload.localPort = g_config.local_port;
    }
    payload.settingHash = files[0].hash;
    payload.settingSize = files[0].size;
    payload.rflHash = files[1].hash;
    payload.rflSize = files[1].size;
    payload.saveHash = files[2].hash;
    payload.saveSize = files[2].size;
    payload.needsMask = needsMask;
    payload.reserved = BuildHash();
    return payload;
}

void AdoptNegotiatedConfig(const HelloPayload& payload) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (payload.rtcEpochSeconds != 0) {
        g_config.fixed_rtc_epoch_seconds = payload.rtcEpochSeconds;
        g_rtcEpochSeconds.store(payload.rtcEpochSeconds, std::memory_order_relaxed);
        const uint64_t maxTicks = std::numeric_limits<uint64_t>::max();
        const uint64_t origin = payload.rtcEpochSeconds > (maxTicks / kGuestTimerHz)
                                    ? maxTicks - kGuestTimerHz
                                    : payload.rtcEpochSeconds * kGuestTimerHz;
        g_originTicks.store(origin, std::memory_order_relaxed);
        if (g_frame.load(std::memory_order_relaxed) == 0) {
            g_virtualTicks.store(origin, std::memory_order_relaxed);
        }
    }
    if (payload.playerCount >= 1 && payload.playerCount <= kMaxPlayers) {
        g_config.player_count = static_cast<uint8_t>(payload.playerCount);
        g_playerCount.store(static_cast<uint8_t>(payload.playerCount), std::memory_order_relaxed);
    }
    g_config.input_delay_frames = payload.inputDelayFrames;
    if (payload.localIndex < kMaxPlayers) {
        g_remoteSlot.store(static_cast<uint8_t>(payload.localIndex), std::memory_order_relaxed);
    }
}

bool SendHelloPacket(PacketType type, const std::array<SyncFile, kSyncFileCount>& files, uint32_t needsMask) {
    const HelloPayload payload = MakeHelloPayload(files, needsMask);
    return SendPacket(type, 0, 0, &payload, sizeof(payload));
}

void LogHandshakeComplete(const std::array<SyncFile, kSyncFileCount>& files) {
    std::fprintf(stderr,
                 "[netplay] handshake complete role=%s rtc=%llu players=%u delay=%u "
                 "setting_hash=0x%016llx setting_size=%llu rfl_hash=0x%016llx rfl_size=%llu "
                 "save_hash=0x%016llx save_size=%llu\n",
                 g_config.role == Role::Host ? "host" : "client",
                 static_cast<unsigned long long>(g_rtcEpochSeconds.load(std::memory_order_relaxed)),
                 static_cast<unsigned>(g_playerCount.load(std::memory_order_relaxed)),
                 static_cast<unsigned>(g_config.input_delay_frames),
                 static_cast<unsigned long long>(files[0].hash),
                 static_cast<unsigned long long>(files[0].size),
                 static_cast<unsigned long long>(files[1].hash),
                 static_cast<unsigned long long>(files[1].size),
                 static_cast<unsigned long long>(files[2].hash),
                 static_cast<unsigned long long>(files[2].size));
    std::fflush(stderr);
}

bool HandshakeCancelled() noexcept {
    return g_handshakeCancel.load(std::memory_order_acquire);
}

bool StreamFileHost(uint32_t fileId, const SyncFile& info, const std::array<SyncFile, kSyncFileCount>& files,
                    uint32_t needsMask) {
    const int uiFileIdx = static_cast<int>(fileId) + 1;
    const std::string syncMsg = std::string("Syncing ") + info.name + "...";
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (HandshakeCancelled()) {
            SetHandshakeStatus(HandshakeStage::Cancelled, uiFileIdx, static_cast<int>(kSyncFileCount), 0.0f,
                               "Handshake cancelled");
            return false;
        }
        std::vector<uint8_t> bytes;
        if (!ReadFileBytes(info.hostPath, bytes)) {
            std::fprintf(stderr, "[netplay] host cannot read NAND file to stream: %s\n",
                         info.hostPath.string().c_str());
            SetHandshakeStatus(HandshakeStage::Failed, uiFileIdx, static_cast<int>(kSyncFileCount), 0.0f,
                               std::string("Cannot read ") + info.name);
            return false;
        }
        const uint64_t totalHash = Fnv1a(bytes.data(), bytes.size());
        const uint64_t totalSize = bytes.size();
        const uint32_t chunkCount =
            totalSize == 0 ? 0u : static_cast<uint32_t>((totalSize + kFileChunkSize - 1) / kFileChunkSize);
        SetHandshakeStatus(HandshakeStage::SyncingFile, uiFileIdx, static_cast<int>(kSyncFileCount),
                           chunkCount == 0 ? 1.0f : 0.0f, syncMsg);
        FileBeginPayload begin{};
        begin.totalSize = totalSize;
        begin.totalHash = totalHash;
        begin.fileId = fileId;
        begin.chunkCount = chunkCount;
        SendPacket(PacketType::FileBegin, 0, 0, &begin, sizeof(begin));
        std::fprintf(stderr, "[netplay] streaming %s (%llu bytes, %u chunks) to client\n", info.name,
                     static_cast<unsigned long long>(totalSize), chunkCount);
        std::fflush(stderr);
        bool failed = false;
        for (uint32_t seq = 0; seq < chunkCount && !failed; ++seq) {
            if (HandshakeCancelled()) {
                SetHandshakeStatus(HandshakeStage::Cancelled, uiFileIdx, static_cast<int>(kSyncFileCount),
                                   static_cast<float>(seq) / static_cast<float>(chunkCount), "Handshake cancelled");
                return false;
            }
            FileChunkPayload chunk{};
            chunk.offset = static_cast<uint64_t>(seq) * kFileChunkSize;
            chunk.totalSize = totalSize;
            chunk.totalHash = totalHash;
            chunk.fileId = fileId;
            chunk.seq = seq;
            chunk.chunkCount = chunkCount;
            const size_t remaining = bytes.size() - static_cast<size_t>(chunk.offset);
            chunk.dataLen = static_cast<uint32_t>(std::min(kFileChunkSize, remaining));
            std::memcpy(chunk.data, bytes.data() + static_cast<size_t>(chunk.offset), chunk.dataLen);
            bool acked = false;
            for (int sendAttempt = 0; sendAttempt < 60 && !acked; ++sendAttempt) {
                if (HandshakeCancelled()) {
                    SetHandshakeStatus(HandshakeStage::Cancelled, uiFileIdx, static_cast<int>(kSyncFileCount),
                                       static_cast<float>(seq) / static_cast<float>(chunkCount),
                                       "Handshake cancelled");
                    return false;
                }
                SendPacket(PacketType::FileChunk, 0, 0, &chunk, sizeof(chunk));
                const auto chunkDeadline = Clock::now() + kChunkAckTimeout;
                while (Clock::now() < chunkDeadline && !acked) {
                    if (HandshakeCancelled()) {
                        SetHandshakeStatus(HandshakeStage::Cancelled, uiFileIdx, static_cast<int>(kSyncFileCount),
                                           static_cast<float>(seq) / static_cast<float>(chunkCount),
                                           "Handshake cancelled");
                        return false;
                    }
                    Packet packet;
                    if (RecvPacket(packet)) {
                        const auto type = static_cast<PacketType>(packet.header.type);
                        if (type == PacketType::FileAck) {
                            FileAckPayload ack{};
                            if (PayloadAs(packet, ack) && ack.fileId == fileId && ack.seq == seq) {
                                NoteRemotePacketReceived();
                                acked = true;
                            }
                        } else if (type == PacketType::Hello) {
                            SendHelloPacket(PacketType::HelloAck, files, needsMask);
                        }
                        continue;
                    }
                    WaitReadable(20);
                }
            }
            if (!acked) {
                std::fprintf(stderr, "[netplay] timed out waiting for ACK of %s chunk %u\n", info.name, seq);
                SetHandshakeStatus(HandshakeStage::Failed, uiFileIdx, static_cast<int>(kSyncFileCount),
                                   static_cast<float>(seq) / static_cast<float>(chunkCount),
                                   std::string("Timed out syncing ") + info.name);
                failed = true;
            } else {
                SetHandshakeStatus(HandshakeStage::SyncingFile, uiFileIdx, static_cast<int>(kSyncFileCount),
                                   static_cast<float>(seq + 1u) / static_cast<float>(chunkCount), syncMsg);
            }
        }
        if (failed) {
            return false;
        }
        const auto doneDeadline = Clock::now() + std::chrono::seconds(10);
        auto nextDoneResend = Clock::now() + kReadyInterval;
        bool restart = false;
        bool done = false;
        while (Clock::now() < doneDeadline && !done && !restart) {
            if (HandshakeCancelled()) {
                SetHandshakeStatus(HandshakeStage::Cancelled, uiFileIdx, static_cast<int>(kSyncFileCount), 1.0f,
                                   "Handshake cancelled");
                return false;
            }
            if (Clock::now() >= nextDoneResend) {
                // The client's FILE_DONE may have been lost; resending the
                // last chunk (or BEGIN for an empty file) makes it resend DONE.
                if (chunkCount > 0) {
                    FileChunkPayload last{};
                    last.offset = static_cast<uint64_t>(chunkCount - 1) * kFileChunkSize;
                    last.totalSize = totalSize;
                    last.totalHash = totalHash;
                    last.fileId = fileId;
                    last.seq = chunkCount - 1;
                    last.chunkCount = chunkCount;
                    const size_t remaining = bytes.size() - static_cast<size_t>(last.offset);
                    last.dataLen = static_cast<uint32_t>(std::min(kFileChunkSize, remaining));
                    std::memcpy(last.data, bytes.data() + static_cast<size_t>(last.offset), last.dataLen);
                    SendPacket(PacketType::FileChunk, 0, 0, &last, sizeof(last));
                } else {
                    SendPacket(PacketType::FileBegin, 0, 0, &begin, sizeof(begin));
                }
                nextDoneResend = Clock::now() + kReadyInterval;
            }
            Packet packet;
            if (RecvPacket(packet)) {
                const auto type = static_cast<PacketType>(packet.header.type);
                if (type == PacketType::FileDone) {
                    FileDonePayload donePayload{};
                    if (PayloadAs(packet, donePayload) && donePayload.fileId == fileId) {
                        NoteRemotePacketReceived();
                        if (donePayload.ok != 0) {
                            done = true;
                        } else {
                            std::fprintf(stderr, "[netplay] client rejected %s hash; restarting stream\n",
                                         info.name);
                            restart = true;
                        }
                    }
                } else if (type == PacketType::Hello) {
                    SendHelloPacket(PacketType::HelloAck, files, needsMask);
                }
                continue;
            }
            WaitReadable(20);
        }
        if (done) {
            std::fprintf(stderr, "[netplay] %s synced to client\n", info.name);
            std::fflush(stderr);
            return true;
        }
        if (!restart) {
            std::fprintf(stderr, "[netplay] timed out waiting for client FILE_DONE for %s\n", info.name);
            SetHandshakeStatus(HandshakeStage::Failed, uiFileIdx, static_cast<int>(kSyncFileCount), 1.0f,
                               std::string("Timed out finalizing ") + info.name);
            return false;
        }
    }
    return false;
}

bool HostHandshake(const std::array<SyncFile, kSyncFileCount>& files, bool waitIndefinitelyForPeer) {
    SetDiscoveryRoomState(RoomState::Waiting, 1);
    uint16_t localPort = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        localPort = g_config.local_port;
    }
    SetHandshakeStatus(HandshakeStage::WaitingPeer, 0, static_cast<int>(kSyncFileCount), 0.0f,
                       "Waiting for peer on port " + std::to_string(localPort) + "...");
    const auto deadline = Clock::now() + kHandshakeTimeout;
    uint32_t needsMask = 0;
    bool haveHello = false;
    while ((waitIndefinitelyForPeer || Clock::now() < deadline) && !haveHello) {
        if (HandshakeCancelled()) {
            SetHandshakeStatus(HandshakeStage::Cancelled, 0, static_cast<int>(kSyncFileCount), 0.0f,
                               "Handshake cancelled");
            return false;
        }
        Packet packet;
        if (RecvPacket(packet)) {
            if (static_cast<PacketType>(packet.header.type) == PacketType::Hello) {
                HelloPayload clientHello{};
                if (!PayloadAs(packet, clientHello)) {
                    continue;
                }
                if (clientHello.reserved != 0 && clientHello.reserved != BuildHash()) {
                    std::fprintf(stderr,
                                 "[netplay] build hash mismatch from client: remote=0x%08x local=0x%08x\n",
                                 clientHello.reserved, BuildHash());
                    std::fflush(stderr);
                    // Send HelloAck so the client also detects the version mismatch immediately.
                    SendHelloPacket(PacketType::HelloAck, files, 0);
                    SetHandshakeStatus(HandshakeStage::Failed, 0, static_cast<int>(kSyncFileCount), 0.0f,
                                       "Version mismatch between peers");
                    return false;
                }
                // Low bits 0..2: host files the client must receive (missing or different on the client).
                // Bits 8..10: host has no such file but the client does -> the client deletes its local
                // copy so both peers boot from the exact same NAND state. An old save/RFL_DB on one
                // side only used to start a permanent desync right after the handshake.
                needsMask = 0;
                const bool hostHas[3] = {files[0].exists, files[1].exists, files[2].exists};
                const uint64_t clientHash[3] = {clientHello.settingHash, clientHello.rflHash, clientHello.saveHash};
                const uint64_t clientSize[3] = {clientHello.settingSize, clientHello.rflSize, clientHello.saveSize};
                for (uint32_t fileId = 0; fileId < kSyncFileCount; ++fileId) {
                    if (hostHas[fileId]) {
                        if (clientHash[fileId] != files[fileId].hash || clientSize[fileId] != files[fileId].size) {
                            needsMask |= 1u << fileId;
                        }
                    } else if (clientSize[fileId] != 0 || clientHash[fileId] != 0) {
                        needsMask |= 1u << (8u + fileId);
                    }
                }
                if (clientHello.localIndex < kMaxPlayers) {
                    g_remoteSlot.store(static_cast<uint8_t>(clientHello.localIndex),
                                       std::memory_order_relaxed);
                }
                NoteRemotePacketReceived();
                g_connected.store(true, std::memory_order_relaxed);
                SendHelloPacket(PacketType::HelloAck, files, needsMask);
                std::fprintf(stderr,
                             "[netplay] client connected (player=%u); NAND sync mask=0x%x (send=0x%x delete=0x%x)\n",
                             clientHello.localIndex, needsMask, needsMask & 0xFFu, (needsMask >> 8) & 0xFFu);
                std::fflush(stderr);
                haveHello = true;
            }
            continue;
        }
        WaitReadable(20);
    }
    if (!haveHello) {
        std::fprintf(stderr, "[netplay] handshake timed out waiting for client HELLO on port %u\n",
                     static_cast<unsigned>(localPort));
        SetHandshakeStatus(HandshakeStage::Failed, 0, static_cast<int>(kSyncFileCount), 0.0f,
                           "Timed out waiting for peer");
        return false;
    }
    for (uint32_t fileId = 0; fileId < kSyncFileCount; ++fileId) {
        if ((needsMask & (1u << fileId)) == 0) {
            continue;
        }
        if (!StreamFileHost(fileId, files[fileId], files, needsMask)) {
            return false;
        }
    }
    SetHandshakeStatus(HandshakeStage::SyncingFile, static_cast<int>(kSyncFileCount),
                       static_cast<int>(kSyncFileCount), 1.0f, "Finalizing connection...");
    const auto readyDeadline = Clock::now() + kHandshakeTimeout;
    auto nextReady = Clock::now();
    auto lastReadySentAt = Clock::now();
    bool readySent = false;
    while (Clock::now() < readyDeadline) {
        if (HandshakeCancelled()) {
            SetHandshakeStatus(HandshakeStage::Cancelled, static_cast<int>(kSyncFileCount),
                               static_cast<int>(kSyncFileCount), 1.0f, "Handshake cancelled");
            return false;
        }
        if (Clock::now() >= nextReady) {
            lastReadySentAt = Clock::now();
            readySent = true;
            SendHelloPacket(PacketType::Ready, files, 0);
            nextReady = Clock::now() + kReadyInterval;
        }
        Packet packet;
        if (RecvPacket(packet)) {
            const auto type = static_cast<PacketType>(packet.header.type);
            if (type == PacketType::ReadyAck) {
                NoteRemotePacketReceived();
                if (readySent) {
                    const auto rttMs = static_cast<uint32_t>(
                        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - lastReadySentAt).count());
                    g_rttMs.store(rttMs, std::memory_order_relaxed);
                }
                SetDiscoveryRoomState(RoomState::InMatch, g_playerCount.load(std::memory_order_relaxed));
                SetHandshakeStatus(HandshakeStage::Ready, static_cast<int>(kSyncFileCount),
                                   static_cast<int>(kSyncFileCount), 1.0f, "Connected");
                LogHandshakeComplete(files);
                return true;
            }
            if (type == PacketType::Hello) {
                // The client never saw our HELLO_ACK (e.g. no files to stream);
                // answer its HELLO again so it can reach the READY wait.
                SendHelloPacket(PacketType::HelloAck, files, needsMask);
            }
            continue;
        }
        WaitReadable(20);
    }
    std::fprintf(stderr, "[netplay] handshake timed out waiting for client READY_ACK\n");
    SetHandshakeStatus(HandshakeStage::Failed, static_cast<int>(kSyncFileCount),
                       static_cast<int>(kSyncFileCount), 1.0f, "Timed out waiting for peer ready");
    return false;
}

bool ReceiveFileClient(uint32_t fileId, const char* fileName, const std::filesystem::path& targetPath,
                       uint64_t& hashOut, uint64_t& sizeOut) {
    const int uiFileIdx = static_cast<int>(fileId) + 1;
    const std::string recvMsg = std::string("Syncing ") + fileName + "...";
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (HandshakeCancelled()) {
            SetHandshakeStatus(HandshakeStage::Cancelled, uiFileIdx, static_cast<int>(kSyncFileCount), 0.0f,
                               "Handshake cancelled");
            return false;
        }
        SetHandshakeStatus(HandshakeStage::SyncingFile, uiFileIdx, static_cast<int>(kSyncFileCount), 0.0f, recvMsg);
        std::vector<uint8_t> buffer;
        uint64_t totalSize = 0;
        uint64_t totalHash = 0;
        uint32_t chunkCount = 0;
        bool known = false;
        bool restart = false;
        uint32_t expectSeq = 0;
        const auto deadline = Clock::now() + kHandshakeTimeout;
        while (Clock::now() < deadline && !restart) {
            if (HandshakeCancelled()) {
                const float prog = chunkCount > 0 ? static_cast<float>(expectSeq) / static_cast<float>(chunkCount) : 0.0f;
                SetHandshakeStatus(HandshakeStage::Cancelled, uiFileIdx, static_cast<int>(kSyncFileCount), prog,
                                   "Handshake cancelled");
                return false;
            }
            Packet packet;
            if (!RecvPacket(packet)) {
                WaitReadable(20);
                continue;
            }
            const auto type = static_cast<PacketType>(packet.header.type);
            if (type == PacketType::FileBegin) {
                FileBeginPayload begin{};
                if (!PayloadAs(packet, begin)) {
                    continue;
                }
                NoteRemotePacketReceived();
                if (begin.fileId != fileId) {
                    // Duplicate BEGIN for a file we already completed and whose
                    // FILE_DONE was lost: answer DONE again from the BEGIN totals.
                    FileDonePayload done{};
                    done.fileId = begin.fileId;
                    done.hash = begin.totalHash;
                    done.size = begin.totalSize;
                    done.ok = 1;
                    SendPacket(PacketType::FileDone, 0, 0, &done, sizeof(done));
                    continue;
                }
                known = true;
                totalSize = begin.totalSize;
                totalHash = begin.totalHash;
                chunkCount = begin.chunkCount;
                buffer.assign(static_cast<size_t>(totalSize), 0);
                expectSeq = 0;
                if (chunkCount == 0) {
                    const uint64_t hash = Fnv1a(buffer.data(), buffer.size());
                    FileDonePayload done{};
                    done.fileId = fileId;
                    done.hash = hash;
                    done.size = totalSize;
                    done.ok = (hash == totalHash) ? 1u : 0u;
                    if (done.ok != 0 && !WriteFileBytes(targetPath, buffer.data(), buffer.size())) {
                        SetHandshakeStatus(HandshakeStage::Failed, uiFileIdx, static_cast<int>(kSyncFileCount), 1.0f,
                                           std::string("Failed writing ") + fileName);
                        return false;
                    }
                    SendPacket(PacketType::FileDone, 0, 0, &done, sizeof(done));
                    if (done.ok != 0) {
                        SetHandshakeStatus(HandshakeStage::SyncingFile, uiFileIdx, static_cast<int>(kSyncFileCount),
                                           1.0f, recvMsg);
                        hashOut = hash;
                        sizeOut = totalSize;
                        return true;
                    }
                    restart = true;
                }
            } else if (type == PacketType::FileChunk) {
                FileChunkPayload chunk{};
                if (!PayloadAs(packet, chunk)) {
                    continue;
                }
                NoteRemotePacketReceived();
                if (chunk.fileId != fileId) {
                    // Duplicate chunk for a completed file (its FILE_DONE was
                    // lost and the host resent): answer DONE from the chunk totals.
                    FileDonePayload done{};
                    done.fileId = chunk.fileId;
                    done.hash = chunk.totalHash;
                    done.size = chunk.totalSize;
                    done.ok = 1;
                    SendPacket(PacketType::FileDone, 0, 0, &done, sizeof(done));
                    continue;
                }
                if (!known) {
                    known = true;
                    totalSize = chunk.totalSize;
                    totalHash = chunk.totalHash;
                    chunkCount = chunk.chunkCount;
                    buffer.assign(static_cast<size_t>(totalSize), 0);
                }
                if (chunk.seq == expectSeq) {
                    const size_t offset = static_cast<size_t>(chunk.offset);
                    const size_t length = std::min<size_t>(chunk.dataLen, kFileChunkSize);
                    if (offset + length > buffer.size()) {
                        buffer.resize(offset + length);
                    }
                    if (length > 0) {
                        std::memcpy(buffer.data() + offset, chunk.data, length);
                    }
                    ++expectSeq;
                    const float prog = chunkCount > 0 ? static_cast<float>(expectSeq) / static_cast<float>(chunkCount)
                                                      : 1.0f;
                    SetHandshakeStatus(HandshakeStage::SyncingFile, uiFileIdx, static_cast<int>(kSyncFileCount), prog,
                                       recvMsg);
                    FileAckPayload ack{};
                    ack.fileId = fileId;
                    ack.seq = chunk.seq;
                    SendPacket(PacketType::FileAck, 0, 0, &ack, sizeof(ack));
                    const bool complete = chunkCount > 0 ? (expectSeq >= chunkCount)
                                                         : (totalSize > 0 && expectSeq * kFileChunkSize >= totalSize);
                    if (complete) {
                        if (buffer.size() > totalSize) {
                            buffer.resize(static_cast<size_t>(totalSize));
                        }
                        const uint64_t hash = Fnv1a(buffer.data(), buffer.size());
                        FileDonePayload done{};
                        done.fileId = fileId;
                        done.hash = hash;
                        done.size = totalSize;
                        done.ok = (hash == totalHash) ? 1u : 0u;
                        if (done.ok != 0) {
                            if (!WriteFileBytes(targetPath, buffer.data(), buffer.size())) {
                                SetHandshakeStatus(HandshakeStage::Failed, uiFileIdx, static_cast<int>(kSyncFileCount),
                                                   1.0f, std::string("Failed writing ") + fileName);
                                return false;
                            }
                            hashOut = hash;
                            sizeOut = totalSize;
                        }
                        SendPacket(PacketType::FileDone, 0, 0, &done, sizeof(done));
                        if (done.ok != 0) {
                            return true;
                        }
                        std::fprintf(stderr, "[netplay] synced NAND file hash mismatch; requesting resend\n");
                        std::fflush(stderr);
                        restart = true;
                    }
                } else if (chunk.seq < expectSeq) {
                    FileAckPayload ack{};
                    ack.fileId = fileId;
                    ack.seq = chunk.seq;
                    SendPacket(PacketType::FileAck, 0, 0, &ack, sizeof(ack));
                }
                // seq > expectSeq: dropped; the host's stop-and-wait retransmits.
            }
            // Duplicate HELLO_ACK / other packets are ignored here.
        }
        if (!restart) {
            std::fprintf(stderr, "[netplay] timed out receiving NAND file id=%u\n", fileId);
            SetHandshakeStatus(HandshakeStage::Failed, uiFileIdx, static_cast<int>(kSyncFileCount), 0.0f,
                               std::string("Timed out receiving ") + fileName);
            return false;
        }
    }
    return false;
}

struct CompletedFile {
    uint32_t fileId = 0;
    uint64_t hash = 0;
    uint64_t size = 0;
};

bool ClientHandshake(std::array<SyncFile, kSyncFileCount> files, bool waitIndefinitelyForPeer) {
    std::string peerHost;
    uint16_t peerPort = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        peerHost = g_config.peer_host;
        peerPort = g_config.peer_port;
    }
    SetHandshakeStatus(HandshakeStage::WaitingPeer, 0, static_cast<int>(kSyncFileCount), 0.0f,
                       "Connecting to " + peerHost + ":" + std::to_string(peerPort) + "...");
    const auto deadline = Clock::now() + kHandshakeTimeout;
    auto nextHello = Clock::now();
    auto lastHelloSentAt = Clock::now();
    bool helloSent = false;
    uint32_t needsMask = 0;
    bool haveAck = false;
    while ((waitIndefinitelyForPeer || Clock::now() < deadline) && !haveAck) {
        if (HandshakeCancelled()) {
            SetHandshakeStatus(HandshakeStage::Cancelled, 0, static_cast<int>(kSyncFileCount), 0.0f,
                               "Handshake cancelled");
            return false;
        }
        if (Clock::now() >= nextHello) {
            lastHelloSentAt = Clock::now();
            helloSent = true;
            SendHelloPacket(PacketType::Hello, files, 0);
            nextHello = Clock::now() + kHelloInterval;
        }
        Packet packet;
        if (RecvPacket(packet)) {
            if (static_cast<PacketType>(packet.header.type) == PacketType::HelloAck) {
                HelloPayload hostHello{};
                if (!PayloadAs(packet, hostHello)) {
                    continue;
                }
                if (hostHello.reserved != 0 && hostHello.reserved != BuildHash()) {
                    std::fprintf(stderr,
                                 "[netplay] build hash mismatch from host: remote=0x%08x local=0x%08x\n",
                                 hostHello.reserved, BuildHash());
                    std::fflush(stderr);
                    SetHandshakeStatus(HandshakeStage::Failed, 0, static_cast<int>(kSyncFileCount), 0.0f,
                                       "Version mismatch between peers");
                    return false;
                }
                if (helloSent) {
                    const auto rttMs = static_cast<uint32_t>(
                        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - lastHelloSentAt).count());
                    g_rttMs.store(rttMs, std::memory_order_relaxed);
                }
                NoteRemotePacketReceived();
                AdoptNegotiatedConfig(hostHello);
                needsMask = hostHello.needsMask;
                g_connected.store(true, std::memory_order_relaxed);
                std::fprintf(stderr, "[netplay] host connected; adopting rtc=%llu players=%u delay=%u; "
                             "NAND sync mask=0x%x (recv=0x%x delete=0x%x)\n",
                             static_cast<unsigned long long>(hostHello.rtcEpochSeconds), hostHello.playerCount,
                             hostHello.inputDelayFrames, needsMask, needsMask & 0xFFu, (needsMask >> 8) & 0xFFu);
                std::fflush(stderr);
                haveAck = true;
            }
            continue;
        }
        WaitReadable(20);
    }
    if (!haveAck) {
        std::fprintf(stderr, "[netplay] handshake timed out waiting for host HELLO_ACK at %s:%u\n",
                     peerHost.c_str(), static_cast<unsigned>(peerPort));
        SetHandshakeStatus(HandshakeStage::Failed, 0, static_cast<int>(kSyncFileCount), 0.0f,
                           "Timed out connecting to host");
        return false;
    }
    const uint32_t recvMask = needsMask & 0xFFu;
    const uint32_t deleteMask = (needsMask >> 8) & 0xFFu;
    if (deleteMask != 0) {
        for (uint32_t fileId = 0; fileId < kSyncFileCount; ++fileId) {
            if ((deleteMask & (1u << fileId)) == 0) {
                continue;
            }
            std::error_code ec;
            const bool removed = std::filesystem::remove(files[fileId].hostPath, ec);
            // The save banner is generated together with Sports2.dat; a stale banner from an
            // earlier save would otherwise survive on the client while the host creates a new one.
            if (fileId == 2) {
                std::error_code bannerEc;
                std::filesystem::remove(files[fileId].hostPath.parent_path() / "banner.bin", bannerEc);
            }
            std::fprintf(stderr, "[netplay] host has no %s; %s local copy so both NANDs match\n",
                         files[fileId].name, removed ? "removed" : "left absent");
            files[fileId].exists = false;
            files[fileId].hash = 0;
            files[fileId].size = 0;
        }
        std::fflush(stderr);
    }
    std::vector<CompletedFile> completed;
    for (uint32_t fileId = 0; fileId < kSyncFileCount; ++fileId) {
        if ((recvMask & (1u << fileId)) == 0) {
            continue;
        }
        uint64_t hash = 0;
        uint64_t size = 0;
        if (!ReceiveFileClient(fileId, files[fileId].name, files[fileId].hostPath, hash, size)) {
            return false;
        }
        completed.push_back(CompletedFile{fileId, hash, size});
        files[fileId].hash = hash;
        files[fileId].size = size;
        files[fileId].exists = true;
        std::fprintf(stderr, "[netplay] received %s from host (%llu bytes)\n", files[fileId].name,
                     static_cast<unsigned long long>(size));
        std::fflush(stderr);
    }
    SetHandshakeStatus(HandshakeStage::SyncingFile, static_cast<int>(kSyncFileCount),
                       static_cast<int>(kSyncFileCount), 1.0f, "Waiting for host ready...");
    const auto readyDeadline = Clock::now() + kHandshakeTimeout;
    while (waitIndefinitelyForPeer || Clock::now() < readyDeadline) {
        if (HandshakeCancelled()) {
            SetHandshakeStatus(HandshakeStage::Cancelled, static_cast<int>(kSyncFileCount),
                               static_cast<int>(kSyncFileCount), 1.0f, "Handshake cancelled");
            return false;
        }
        Packet packet;
        if (RecvPacket(packet)) {
            const auto type = static_cast<PacketType>(packet.header.type);
            if (type == PacketType::Ready) {
                NoteRemotePacketReceived();
                HelloPayload ready{};
                if (PayloadAs(packet, ready)) {
                    AdoptNegotiatedConfig(ready);
                }
                SendHelloPacket(PacketType::ReadyAck, files, 0);
                SetHandshakeStatus(HandshakeStage::Ready, static_cast<int>(kSyncFileCount),
                                   static_cast<int>(kSyncFileCount), 1.0f, "Connected");
                LogHandshakeComplete(files);
                return true;
            }
            if (type == PacketType::FileBegin) {
                FileBeginPayload begin{};
                if (PayloadAs(packet, begin)) {
                    for (const CompletedFile& doneInfo : completed) {
                        if (doneInfo.fileId == begin.fileId) {
                            FileDonePayload done{};
                            done.fileId = doneInfo.fileId;
                            done.hash = doneInfo.hash;
                            done.size = doneInfo.size;
                            done.ok = 1;
                            SendPacket(PacketType::FileDone, 0, 0, &done, sizeof(done));
                            break;
                        }
                    }
                }
            }
            if (type == PacketType::FileChunk) {
                FileChunkPayload chunk{};
                if (PayloadAs(packet, chunk)) {
                    for (const CompletedFile& doneInfo : completed) {
                        if (doneInfo.fileId == chunk.fileId) {
                            FileDonePayload done{};
                            done.fileId = doneInfo.fileId;
                            done.hash = doneInfo.hash;
                            done.size = doneInfo.size;
                            done.ok = 1;
                            SendPacket(PacketType::FileDone, 0, 0, &done, sizeof(done));
                            break;
                        }
                    }
                }
            }
            continue;
        }
        WaitReadable(20);
    }
    std::fprintf(stderr, "[netplay] handshake timed out waiting for host READY\n");
    SetHandshakeStatus(HandshakeStage::Failed, static_cast<int>(kSyncFileCount),
                       static_cast<int>(kSyncFileCount), 1.0f, "Timed out waiting for host ready");
    return false;
}

bool ResolveTargetIp(const std::string& ipText, sockaddr_in& out) {
    std::memset(&out, 0, sizeof(out));
    size_t begin = 0;
    while (begin < ipText.size() && std::isspace(static_cast<unsigned char>(ipText[begin]))) {
        ++begin;
    }
    size_t end = ipText.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(ipText[end - 1]))) {
        --end;
    }
    if (begin >= end) {
        return false;
    }
    const std::string trimmed = ipText.substr(begin, end - begin);
    out.sin_family = AF_INET;
    if (::inet_pton(AF_INET, trimmed.c_str(), &out.sin_addr) == 1) {
        return true;
    }
    return ResolvePeerAddress(trimmed, 0, out);
}

void HandleDiscoveryPacket(SocketHandle recvSock, const Packet& packet) {
    const auto type = static_cast<PacketType>(packet.header.type);
    if (type == PacketType::DiscoverQuery || type == PacketType::ChannelProbe) {
        bool hosting = false;
        {
            std::lock_guard<std::mutex> lock(g_discoveryMutex);
            hosting = g_discoveryHosting;
        }
        if (!hosting) {
            return;
        }
        DiscoverPayload req{};
        PayloadAs(packet, req);
        const DiscoverPayload reply = MakeLocalDiscoverPayload(req.probeTimestampUs);
        const PacketType replyType =
            (type == PacketType::DiscoverQuery) ? PacketType::DiscoverAnnounce : PacketType::ChannelProbeReply;
        SendPacketOnSocket(recvSock, packet.from, replyType, 0, 0, &reply, sizeof(reply));
        return;
    }
    if (type != PacketType::DiscoverAnnounce && type != PacketType::ChannelProbeReply) {
        return;
    }
    DiscoverPayload payload{};
    if (!PayloadAs(packet, payload)) {
        return;
    }
    const uint64_t ownSession = LocalSessionId();
    if (payload.sessionId != 0 && payload.sessionId == ownSession) {
        return; // Ignore our own probes/announcements in remote discovery lists
    }
    const std::string senderIp = FormatIpv4(packet.from);
    if (senderIp.empty()) {
        return;
    }
    bool hasPing = false;
    uint32_t pingMs = 0;
    if (payload.probeTimestampUs != 0) {
        const uint64_t nowUs = NowSteadyUs();
        if (nowUs >= payload.probeTimestampUs && (nowUs - payload.probeTimestampUs) < 10000000ULL) {
            const uint64_t deltaUs = nowUs - payload.probeTimestampUs;
            pingMs = static_cast<uint32_t>(deltaUs / 1000ULL);
            if (deltaUs > 0 && pingMs == 0 && senderIp != "127.0.0.1") {
                pingMs = 1u;
            }
            hasPing = true;
        }
    }
    const bool compatible = (payload.buildHash == 0 || payload.buildHash == BuildHash());
    RoomState state = (payload.roomState <= static_cast<uint8_t>(RoomState::BuildMismatch))
                          ? static_cast<RoomState>(payload.roomState)
                          : RoomState::Waiting;
    if (!compatible) {
        state = RoomState::BuildMismatch;
    }
    const PlatformKind platform = (payload.platform <= static_cast<uint8_t>(PlatformKind::Other))
                                      ? static_cast<PlatformKind>(payload.platform)
                                      : PlatformKind::Other;
    const uint8_t ch =
        (payload.channelIndex < kChannelCount) ? payload.channelIndex : InferChannelIndex(payload.hostPort);
    size_t nameLen = 0;
    while (nameLen < sizeof(payload.roomName) && payload.roomName[nameLen] != '\0') {
        ++nameLen;
    }
    std::string roomName(payload.roomName, nameLen);
    if (roomName.empty()) {
        roomName = "WSR Room";
    }
    const uint16_t hostPort = payload.hostPort != 0 ? payload.hostPort : kChannelBaseHostPort;
    const uint16_t clientPort = payload.clientPort != 0
                                    ? payload.clientPort
                                    : (ch < kChannelCount ? ChannelClientPort(ch) : static_cast<uint16_t>(hostPort + 1u));
    const auto now = Clock::now();
    const std::string key = payload.sessionId != 0
                                ? ("sid:" + std::to_string(payload.sessionId))
                                : (senderIp + ":" + std::to_string(hostPort));

    std::lock_guard<std::mutex> lock(g_discoveryMutex);
    EnsureChannelStatusesInitLocked();
    DiscoveredRoomEntry& entry = g_discoveredRooms[key];
    const bool keepLoopback = (entry.room.ip == "127.0.0.1" && senderIp != "127.0.0.1" &&
                               payload.sessionId != 0 && entry.room.session_id == payload.sessionId);
    if (!keepLoopback) {
        entry.room.ip = senderIp;
    }
    entry.room.name = roomName;
    entry.room.host_port = hostPort;
    entry.room.client_port = clientPort;
    entry.room.channel_index = ch;
    entry.room.current_players = payload.currentPlayers;
    entry.room.max_players = payload.maxPlayers;
    entry.room.input_delay_frames = payload.inputDelayFrames;
    entry.room.state = state;
    entry.room.platform = platform;
    entry.room.build_hash = payload.buildHash;
    entry.room.session_id = payload.sessionId;
    entry.room.compatible = compatible;
    if (hasPing) {
        entry.room.ping_ms = pingMs;
        entry.hasMeasuredPing = true;
    }
    entry.lastSeen = now;

    if (ch < kChannelCount) {
        const bool ownHosted = g_discoveryHosting && g_discoveryChannelIndex == ch;
        if (!ownHosted) {
            ChannelStatus& cs = g_channelStatuses[ch];
            const bool sameSession = (payload.sessionId != 0 && cs.session_id == payload.sessionId);
            const bool keepChanLoopback = sameSession && cs.host_ip == "127.0.0.1" && senderIp != "127.0.0.1";
            cs.channel_index = ch;
            cs.host_port = ChannelHostPort(ch);
            cs.client_port = ChannelClientPort(ch);
            cs.state = state;
            cs.current_players = payload.currentPlayers;
            cs.max_players = payload.maxPlayers;
            cs.platform = platform;
            if (!keepChanLoopback) {
                cs.host_ip = senderIp;
            }
            cs.room_name = roomName;
            cs.session_id = payload.sessionId;
            cs.compatible = compatible;
            if (hasPing) {
                cs.ping_ms = pingMs;
            } else if (!sameSession) {
                cs.ping_ms = 0;
            }
            cs.probed = true;
            g_channelLastRemoteSeen[ch] = now;
            g_channelHasRemote[ch] = true;
        }
    }
}

void DrainDiscoverySockets(SocketHandle probeSock, SocketHandle listenSock, int waitMs) {
    fd_set readable;
    FD_ZERO(&readable);
    SocketHandle maxSock = kInvalidSocket;
    if (probeSock != kInvalidSocket) {
        FD_SET(probeSock, &readable);
        maxSock = probeSock;
    }
    if (listenSock != kInvalidSocket) {
        FD_SET(listenSock, &readable);
        if (maxSock == kInvalidSocket || listenSock > maxSock) {
            maxSock = listenSock;
        }
    }
    if (maxSock == kInvalidSocket) {
        std::this_thread::sleep_for(std::chrono::milliseconds(waitMs));
        return;
    }
    timeval timeout{};
    timeout.tv_sec = waitMs / 1000;
    timeout.tv_usec = (waitMs % 1000) * 1000;
#ifdef _WIN32
    const int ready = ::select(static_cast<int>(maxSock) + 1, &readable, nullptr, nullptr, &timeout);
#else
    const int ready = ::select(maxSock + 1, &readable, nullptr, nullptr, &timeout);
#endif
    if (ready <= 0) {
        return;
    }
    if (probeSock != kInvalidSocket && FD_ISSET(probeSock, &readable)) {
        for (int i = 0; i < 64; ++i) {
            Packet packet;
            if (!RecvPacketOnSocket(probeSock, packet)) {
                break;
            }
            HandleDiscoveryPacket(probeSock, packet);
        }
    }
    if (listenSock != kInvalidSocket && FD_ISSET(listenSock, &readable)) {
        for (int i = 0; i < 64; ++i) {
            Packet packet;
            if (!RecvPacketOnSocket(listenSock, packet)) {
                break;
            }
            HandleDiscoveryPacket(listenSock, packet);
        }
    }
}

void SendDiscoveryProbeSweep(SocketHandle probeSock) {
    if (probeSock == kInvalidSocket) {
        return;
    }
    bool hosting = false;
    bool targetValid = false;
    sockaddr_in targetAddr{};
    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        hosting = g_discoveryHosting;
        targetValid = g_discoveryTargetValid;
        targetAddr = g_discoveryTargetAddr;
    }

    sockaddr_in bcastAddr{};
    bcastAddr.sin_family = AF_INET;
    bcastAddr.sin_addr.s_addr = htonl(INADDR_BROADCAST);

    sockaddr_in loopbackAddr{};
    loopbackAddr.sin_family = AF_INET;
    loopbackAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    // 1. If hosting, broadcast DiscoverAnnounce on kDiscoveryPort.
    if (hosting) {
        bcastAddr.sin_port = htons(kDiscoveryPort);
        const DiscoverPayload announce = MakeLocalDiscoverPayload(0);
        SendPacketOnSocket(probeSock, bcastAddr, PacketType::DiscoverAnnounce, 0, 0, &announce, sizeof(announce));
    }

    // 2. Send DiscoverQuery to LAN broadcast (and optional unicast target IP).
    {
        DiscoverPayload query{};
        query.sessionId = LocalSessionId();
        query.probeTimestampUs = NowSteadyUs();
        query.buildHash = BuildHash();
        query.platform = static_cast<uint8_t>(LocalPlatformKind());
        bcastAddr.sin_port = htons(kDiscoveryPort);
        SendPacketOnSocket(probeSock, bcastAddr, PacketType::DiscoverQuery, 0, 0, &query, sizeof(query));
        if (targetValid) {
            sockaddr_in unicast = targetAddr;
            unicast.sin_port = htons(kDiscoveryPort);
            SendPacketOnSocket(probeSock, unicast, PacketType::DiscoverQuery, 0, 0, &query, sizeof(query));
        }
    }

    // 3. Fast 10-channel occupancy probe to 127.0.0.1, 255.255.255.255, and optional unicast target IP.
    const bool sendUnicastChannel = targetValid && targetAddr.sin_addr.s_addr != htonl(INADDR_LOOPBACK);
    for (uint32_t ch = 0; ch < kChannelCount; ++ch) {
        const uint16_t hostPort = ChannelHostPort(ch);
        DiscoverPayload probe{};
        probe.sessionId = LocalSessionId();
        probe.probeTimestampUs = NowSteadyUs();
        probe.buildHash = BuildHash();
        probe.hostPort = hostPort;
        probe.clientPort = ChannelClientPort(ch);
        probe.channelIndex = static_cast<uint8_t>(ch);
        probe.platform = static_cast<uint8_t>(LocalPlatformKind());

        loopbackAddr.sin_port = htons(hostPort);
        SendPacketOnSocket(probeSock, loopbackAddr, PacketType::ChannelProbe, 0, 0, &probe, sizeof(probe));

        bcastAddr.sin_port = htons(hostPort);
        SendPacketOnSocket(probeSock, bcastAddr, PacketType::ChannelProbe, 0, 0, &probe, sizeof(probe));

        if (sendUnicastChannel) {
            sockaddr_in unicast = targetAddr;
            unicast.sin_port = htons(hostPort);
            SendPacketOnSocket(probeSock, unicast, PacketType::ChannelProbe, 0, 0, &probe, sizeof(probe));
        }
    }
}

void RefreshChannelAvailabilityAndPrune() {
    const auto now = Clock::now();
    std::array<bool, kChannelCount> needPortCheck{};
    uint8_t ownHostCh = 0xFF;

    // Check if lockstep host is running even if StartDiscovery was called with hosting=false
    uint16_t activeLockstepHostPort = 0;
    uint8_t activeLockstepMaxPlayers = 2;
    std::string activeLockstepRoomName;
    if (static_cast<Role>(g_role.load(std::memory_order_relaxed)) == Role::Host && SocketValid()) {
        std::lock_guard<std::mutex> lock(g_mutex);
        activeLockstepHostPort = g_config.local_port;
        activeLockstepMaxPlayers = g_config.player_count;
        activeLockstepRoomName = g_config.room_name;
    }

    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        EnsureChannelStatusesInitLocked();

        for (auto it = g_discoveredRooms.begin(); it != g_discoveredRooms.end();) {
            if ((now - it->second.lastSeen) > kDiscoveredRoomTtl) {
                it = g_discoveredRooms.erase(it);
            } else {
                ++it;
            }
        }

        if (g_discoveryHosting && g_discoveryChannelIndex < kChannelCount) {
            ownHostCh = g_discoveryChannelIndex;
        } else if (activeLockstepHostPort != 0) {
            ownHostCh = InferChannelIndex(activeLockstepHostPort);
        }

        for (uint32_t ch = 0; ch < kChannelCount; ++ch) {
            if (ch == ownHostCh) {
                ChannelStatus& cs = g_channelStatuses[ch];
                cs.channel_index = static_cast<uint8_t>(ch);
                cs.host_port = ChannelHostPort(ch);
                cs.client_port = ChannelClientPort(ch);
                RoomState localState = g_discoveryHosting ? g_discoveryRoomState
                                                          : (g_connected.load(std::memory_order_relaxed)
                                                                 ? RoomState::InMatch
                                                                 : RoomState::Waiting);
                if (localState == RoomState::Free) {
                    localState = g_connected.load(std::memory_order_relaxed) ? RoomState::InMatch : RoomState::Waiting;
                }
                cs.state = localState;
                cs.ping_ms = 0;
                cs.current_players = g_discoveryHosting
                                         ? (g_discoveryCurrentPlayers > 0 ? g_discoveryCurrentPlayers : 1u)
                                         : (g_connected.load(std::memory_order_relaxed)
                                                ? g_playerCount.load(std::memory_order_relaxed)
                                                : 1u);
                cs.max_players = g_discoveryHosting ? g_discoveryMaxPlayers : activeLockstepMaxPlayers;
                cs.platform = LocalPlatformKind();
                cs.host_ip = "127.0.0.1";
                cs.room_name = g_discoveryHosting
                                   ? g_discoveryRoomName
                                   : (activeLockstepRoomName.empty() ? "WSR Room" : activeLockstepRoomName);
                cs.session_id = LocalSessionId();
                cs.compatible = true;
                cs.probed = true;
                needPortCheck[ch] = false;
            } else if (g_channelHasRemote[ch] && (now - g_channelLastRemoteSeen[ch]) <= kChannelRemoteTtl) {
                needPortCheck[ch] = false;
            } else {
                g_channelHasRemote[ch] = false;
                needPortCheck[ch] = true;
            }
        }
    }

    std::array<bool, kChannelCount> portFree{};
    for (uint32_t ch = 0; ch < kChannelCount; ++ch) {
        if (needPortCheck[ch]) {
            portFree[ch] = IsLocalUdpPortFree(ChannelHostPort(ch));
        }
    }

    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        for (uint32_t ch = 0; ch < kChannelCount; ++ch) {
            if (!needPortCheck[ch] || g_channelHasRemote[ch] || ch == ownHostCh) {
                continue;
            }
            ChannelStatus& cs = g_channelStatuses[ch];
            cs.channel_index = static_cast<uint8_t>(ch);
            cs.host_port = ChannelHostPort(ch);
            cs.client_port = ChannelClientPort(ch);
            cs.state = portFree[ch] ? RoomState::Free : RoomState::LocalPortBusy;
            cs.ping_ms = 0;
            cs.current_players = 0;
            cs.max_players = 2;
            cs.platform = LocalPlatformKind();
            cs.host_ip.clear();
            cs.room_name.clear();
            cs.session_id = 0;
            cs.compatible = true;
            cs.probed = true;
        }
    }
}

void DiscoveryWorkerLoop(SocketHandle probeSock, SocketHandle listenSock) {
    auto lastProbeAt = Clock::now() - kDiscoveryProbeInterval;
    bool pendingRefresh = false;
    Clock::time_point refreshAt{};
    while (!g_discoveryStop.load(std::memory_order_acquire)) {
        const auto now = Clock::now();
        const bool forced = g_probeNow.exchange(false, std::memory_order_acq_rel);
        if (forced || (now - lastProbeAt) >= kDiscoveryProbeInterval) {
            SendDiscoveryProbeSweep(probeSock);
            lastProbeAt = Clock::now();
            pendingRefresh = true;
            refreshAt = lastProbeAt + kDiscoveryReplyWindow;
        }
        DrainDiscoverySockets(probeSock, listenSock, 25);
        if (pendingRefresh && Clock::now() >= refreshAt) {
            RefreshChannelAvailabilityAndPrune();
            pendingRefresh = false;
        }
    }
}

bool PerformHandshakeInternal(const std::filesystem::path& nandRoot, bool waitIndefinitelyForPeer) {
    Role role;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        role = g_config.role;
    }
    if (role == Role::Off) {
        std::fprintf(stderr, "[netplay] handshake skipped (role=off, deterministic=%d)\n",
                     g_deterministicActive.load(std::memory_order_relaxed) ? 1 : 0);
        std::fflush(stderr);
        SetHandshakeStatus(HandshakeStage::Ready, static_cast<int>(kSyncFileCount),
                           static_cast<int>(kSyncFileCount), 1.0f, "Offline");
        return true;
    }
    if (!g_initialized.load(std::memory_order_relaxed)) {
        Config copy;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            copy = g_config;
        }
        if (!Initialize(copy)) {
            SetHandshakeStatus(HandshakeStage::Failed, 0, static_cast<int>(kSyncFileCount), 0.0f,
                               "Failed to bind UDP port");
            return false;
        }
    }
    if (!SocketValid()) {
        uint16_t localPort = 0;
        std::string peerHost;
        uint16_t peerPort = 0;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            localPort = g_config.local_port;
            peerHost = g_config.peer_host;
            peerPort = g_config.peer_port;
        }
        if (!OpenSocket(localPort)) {
            SetHandshakeStatus(HandshakeStage::Failed, 0, static_cast<int>(kSyncFileCount), 0.0f,
                               "Failed to bind UDP port " + std::to_string(localPort));
            return false;
        }
        sockaddr_in peer{};
        if (ResolvePeerAddress(peerHost, peerPort, peer)) {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_peerAddr = peer;
            g_peerKnown = true;
        }
    }
    if (nandRoot.empty()) {
        std::fprintf(stderr, "[netplay] handshake failed: empty NAND root\n");
        SetHandshakeStatus(HandshakeStage::Failed, 0, static_cast<int>(kSyncFileCount), 0.0f,
                           "Empty NAND root");
        return false;
    }
    const std::array<SyncFile, kSyncFileCount> files = MakeSyncFiles(nandRoot);
    const bool ok = (role == Role::Host) ? HostHandshake(files, waitIndefinitelyForPeer)
                                         : ClientHandshake(files, waitIndefinitelyForPeer);
    if (ok) {
        g_connected.store(true, std::memory_order_relaxed);
    } else if (!HandshakeCancelled()) {
        g_connected.store(false, std::memory_order_relaxed);
    }
    return ok;
}

} // namespace

bool Initialize(const Config& config) {
    CancelAsyncHandshake();
    Role role = config.role;
    uint16_t localPort = config.local_port;
    std::string peerHost;
    uint16_t peerPort = config.peer_port;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        CloseSocketLocked();
        g_config = config;
        if (g_config.player_count == 0) {
            g_config.player_count = 1;
        }
        if (g_config.player_count > kMaxPlayers) {
            g_config.player_count = static_cast<uint8_t>(kMaxPlayers);
        }
        if (g_config.local_player_index >= kMaxPlayers) {
            g_config.local_player_index = g_config.role == Role::Client ? 1 : 0;
        }
        if (g_config.input_delay_frames > kRingSize - 16) {
            std::fprintf(stderr, "[netplay] input_delay_frames %u clamped to %u (ring size)\n",
                         g_config.input_delay_frames, kRingSize - 16);
            g_config.input_delay_frames = kRingSize - 16;
        }
        g_config.deterministic_clock = config.deterministic_clock || g_config.role != Role::Off;
        role = g_config.role;
        localPort = g_config.local_port;
        peerHost = g_config.peer_host;
        peerPort = g_config.peer_port;
        g_role.store(static_cast<uint8_t>(role), std::memory_order_relaxed);
        g_localIndex.store(g_config.local_player_index, std::memory_order_relaxed);
        g_playerCount.store(g_config.player_count, std::memory_order_relaxed);
        g_remoteSlot.store(static_cast<uint8_t>(DefaultRemoteSlot(g_config.local_player_index)),
                           std::memory_order_relaxed);
        g_frame.store(0, std::memory_order_relaxed);
        g_frameRateHz.store(60, std::memory_order_relaxed);
        const uint64_t rtc = g_config.fixed_rtc_epoch_seconds;
        const uint64_t maxTicks = std::numeric_limits<uint64_t>::max();
        const uint64_t origin = rtc > (maxTicks / kGuestTimerHz) ? maxTicks - kGuestTimerHz : rtc * kGuestTimerHz;
        g_rtcEpochSeconds.store(rtc, std::memory_order_relaxed);
        g_originTicks.store(origin, std::memory_order_relaxed);
        g_virtualTicks.store(origin, std::memory_order_relaxed);
        g_virtualSubTicks.store(0, std::memory_order_relaxed);
        g_virtualMicroseconds.store(0, std::memory_order_relaxed);
        g_lastSyncHash.store(0, std::memory_order_relaxed);
        g_desyncCount.store(0, std::memory_order_relaxed);
        g_connected.store(false, std::memory_order_relaxed);
        g_peerLost.store(false, std::memory_order_relaxed);
        g_stallMs.store(0, std::memory_order_relaxed);
        g_rttMs.store(0, std::memory_order_relaxed);
        g_lastRemotePacketUs.store(0, std::memory_order_relaxed);
        g_lastPeerTsMs32.store(0, std::memory_order_relaxed);
        g_lastPeerTsRecvMs32.store(0, std::memory_order_relaxed);
        for (auto& rumble : g_slotRumble) {
            rumble.store(false, std::memory_order_relaxed);
        }
        g_localInput = NetPlayerInput{};
        g_localInput.slot = g_config.local_player_index;
        g_latchedHold = 0;
        g_latchedExtraButtons = 0;
        g_localVrSport = LocalVrSportState{};
        for (uint32_t i = 0; i < kMaxPlayers; ++i) {
            g_activeInputs[i] = NeutralInput(0, i);
        }
        g_localRing = {};
        g_remoteRing = {};
        g_hashStates.clear();
        std::memset(&g_peerAddr, 0, sizeof(g_peerAddr));
        g_peerKnown = false;
    }
    SetHandshakeStatus(HandshakeStage::Idle, 0, static_cast<int>(kSyncFileCount), 0.0f, "");
    if (role != Role::Off) {
        if (!OpenSocket(localPort)) {
            std::fprintf(stderr, "[netplay] failed to open UDP socket on port %u\n",
                         static_cast<unsigned>(localPort));
            g_role.store(static_cast<uint8_t>(Role::Off), std::memory_order_relaxed);
            g_initialized.store(false, std::memory_order_relaxed);
            g_netplayEnabled.store(false, std::memory_order_relaxed);
            g_deterministicActive.store(false, std::memory_order_relaxed);
            return false;
        }
        sockaddr_in peer{};
        if (ResolvePeerAddress(peerHost, peerPort, peer)) {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_peerAddr = peer;
            g_peerKnown = true;
        } else {
            std::fprintf(stderr, "[netplay] warning: cannot resolve peer %s:%u yet; will learn it from packets\n",
                         peerHost.c_str(), static_cast<unsigned>(peerPort));
        }
    }
    g_netplayEnabled.store(role != Role::Off, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_deterministicActive.store(g_config.deterministic_clock, std::memory_order_relaxed);
    }
    g_initialized.store(true, std::memory_order_relaxed);
    std::fprintf(stderr,
                 "[netplay] initialized role=%s deterministic=%d local_port=%u peer=%s:%u player=%u players=%u delay=%u desync_interval=%u user_data=%s\n",
                 role == Role::Host ? "host" : (role == Role::Client ? "client" : "off"),
                 g_deterministicActive.load(std::memory_order_relaxed) ? 1 : 0,
                 static_cast<unsigned>(localPort), peerHost.c_str(), static_cast<unsigned>(peerPort),
                 static_cast<unsigned>(g_localIndex.load(std::memory_order_relaxed)),
                 static_cast<unsigned>(g_playerCount.load(std::memory_order_relaxed)),
                 static_cast<unsigned>(config.input_delay_frames), config.desync_check_interval,
                 config.user_data_dir.c_str());
    std::fflush(stderr);
    return true;
}

void Shutdown() {
    CancelAsyncHandshake();
    StopDiscovery();
    CloseSocketLocked();
#ifdef _WIN32
    {
        std::lock_guard<std::mutex> lock(g_winsockMutex);
        if (g_winsockStarted) {
            ::WSACleanup();
            g_winsockStarted = false;
        }
    }
#endif
    g_role.store(static_cast<uint8_t>(Role::Off), std::memory_order_relaxed);
    g_initialized.store(false, std::memory_order_relaxed);
    g_netplayEnabled.store(false, std::memory_order_relaxed);
    g_connected.store(false, std::memory_order_relaxed);
    g_peerLost.store(false, std::memory_order_relaxed);
    g_stallMs.store(0, std::memory_order_relaxed);
    g_rttMs.store(0, std::memory_order_relaxed);
}

bool PerformHandshakeAndSyncNand(const std::filesystem::path& nandRoot) {
    CancelAsyncHandshake();
    g_handshakeCancel.store(false, std::memory_order_release);
    return PerformHandshakeInternal(nandRoot, /*waitIndefinitelyForPeer=*/false);
}

bool IsNetplayEnabled() noexcept {
    return g_netplayEnabled.load(std::memory_order_relaxed);
}

bool IsDeterministicClockActive() noexcept {
    return g_deterministicActive.load(std::memory_order_relaxed);
}

const Config& GetConfig() noexcept {
    return g_config;
}

uint8_t LocalPlayerIndex() noexcept {
    return g_localIndex.load(std::memory_order_relaxed);
}

uint8_t PlayerCount() noexcept {
    return g_playerCount.load(std::memory_order_relaxed);
}

bool IsRemoteSlot(uint32_t chan) noexcept {
    return chan < kMaxPlayers && chan < g_playerCount.load(std::memory_order_relaxed) &&
           chan != g_localIndex.load(std::memory_order_relaxed);
}

bool IsActiveSlot(uint32_t chan) noexcept {
    return chan < kMaxPlayers && chan < g_playerCount.load(std::memory_order_relaxed);
}

const std::string& UserDataDirOverride() noexcept {
    return g_config.user_data_dir;
}

void SetVirtualFrameRate(uint32_t hz) noexcept {
    if (hz > 0) {
        g_frameRateHz.store(hz, std::memory_order_relaxed);
    }
}

uint32_t VirtualFrameRate() noexcept {
    return g_frameRateHz.load(std::memory_order_relaxed);
}

uint32_t CurrentFrame() noexcept {
    return g_frame.load(std::memory_order_relaxed);
}

uint64_t GetVirtualTimeBaseOriginTicks() noexcept {
    return g_originTicks.load(std::memory_order_relaxed);
}

uint64_t GetVirtualTimeBaseTicks() noexcept {
    return g_virtualTicks.load(std::memory_order_relaxed);
}

uint64_t GetVirtualTimeBaseTicksWithSubTick() noexcept {
    // Advance deterministically per thread/frame so host-side polls never perturb the guest
    // thread's subtick sequence (e.g. RFL::iUpdateMiddleDBRandom_).
    thread_local uint32_t s_tlFrame = UINT32_MAX;
    thread_local uint64_t s_tlSub = 0;
    const uint32_t frame = g_frame.load(std::memory_order_relaxed);
    if (frame != s_tlFrame) {
        s_tlFrame = frame;
        s_tlSub = 0;
    }
    const uint64_t base = g_virtualTicks.load(std::memory_order_relaxed);
    const uint64_t cap = std::max<uint64_t>(1u, TicksPerFrame() - 1u);
    const uint64_t sub = s_tlSub % cap;
    s_tlSub += 37u;
    return base + sub;
}

uint64_t GetVirtualMicroseconds() noexcept {
    return g_virtualMicroseconds.load(std::memory_order_relaxed);
}

int64_t GetVirtualUtcSeconds() noexcept {
    const int64_t epoch = static_cast<int64_t>(g_rtcEpochSeconds.load(std::memory_order_relaxed));
    const int64_t elapsed = static_cast<int64_t>(g_virtualMicroseconds.load(std::memory_order_relaxed) / 1000000ULL);
    return epoch + elapsed;
}

void AdvanceDeterministicFrame() {
    const uint32_t frame = g_frame.load(std::memory_order_relaxed);
    Role role = Role::Off;
    uint32_t delay = 0;
    uint32_t desyncInterval = 0;
    uint32_t localIndex = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        role = g_config.role;
        delay = g_config.input_delay_frames;
        desyncInterval = g_config.desync_check_interval;
        localIndex = g_config.local_player_index;
    }
    const uint32_t fSend = frame + delay;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        NetPlayerInput snapshot = g_localInput;
        // OR in any button taps that opened and closed between lockstep frames, then clear.
        snapshot.hold = static_cast<uint16_t>(snapshot.hold | g_latchedHold);
        snapshot.extra_buttons = static_cast<uint16_t>(snapshot.extra_buttons | g_latchedExtraButtons);
        g_latchedHold = 0;
        g_latchedExtraButtons = 0;
        snapshot.frame = fSend;
        snapshot.slot = static_cast<uint8_t>(localIndex);
        MergeVrSport(snapshot, g_localVrSport);
        RingEntry& entry = g_localRing[fSend % kRingSize];
        entry.valid = true;
        entry.input = snapshot;
    }
    std::array<NetPlayerInput, kBundleFrames> bundle{};
    uint32_t bundleCount = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (int32_t k = static_cast<int32_t>(kBundleFrames) - 1; k >= 0; --k) {
            const int64_t target = static_cast<int64_t>(fSend) - k;
            if (target < 0) {
                continue;
            }
            NetPlayerInput entry{};
            if (RingFind(g_localRing, static_cast<uint32_t>(target), entry)) {
                bundle[bundleCount++] = entry;
            } else {
                bundle[bundleCount++] = NeutralInput(static_cast<uint32_t>(target), localIndex);
            }
        }
    }
    const bool socketOk = SocketValid();
    const uint32_t wantFrame = (role != Role::Off && socketOk && frame >= delay) ? frame : 0u;
    if (role != Role::Off && socketOk) {
        SendInputBundle(bundle, bundleCount, fSend, wantFrame);
        PollSocket();
    }
    if (role != Role::Off && frame >= delay) {
        if (!socketOk) {
            std::fprintf(stderr, "[netplay] error: socket unavailable at frame %u; continuing with neutral remote input\n",
                         frame);
            std::fflush(stderr);
        } else {
            const auto stallStart = Clock::now();
            auto lastRetransmit = stallStart;
            bool warned = false;
            g_stallMs.store(0, std::memory_order_relaxed);
            while (!RemoteHasFrame(frame)) {
                if (!SocketValid() || !g_initialized.load(std::memory_order_relaxed)) {
                    break;
                }
                PollSocket();
                if (RemoteHasFrame(frame)) {
                    break;
                }
                const auto now = Clock::now();
                const uint32_t elapsedMs = static_cast<uint32_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - stallStart).count());
                g_stallMs.store(elapsedMs, std::memory_order_relaxed);
                if (elapsedMs >= kPeerLostThresholdMs) {
                    g_peerLost.store(true, std::memory_order_relaxed);
                }
                if (now - lastRetransmit >= kRetransmitInterval) {
                    SendInputBundle(bundle, bundleCount, fSend, wantFrame);
                    lastRetransmit = now;
                }
                if (!warned && now - stallStart > kStallWarnAfter) {
                    std::fprintf(stderr, "[netplay] warning: stalled waiting for remote input frame=%u for over 2s\n",
                                 frame);
                    std::fflush(stderr);
                    warned = true;
                }
                if (now - stallStart >= kPeerLostExitAfter) {
                    // The other player is really gone (closed the game / lost the network for
                    // 15 s even with on-demand retransmission). Closing cleanly beats freezing
                    // this window (and the headset) forever with no way out.
                    std::fprintf(stderr, "[netplay] peer lost for 15s while waiting for frame=%u; closing session\n",
                                 frame);
                    std::fflush(stderr);
                    std::_Exit(0);
                }
                WaitReadable(5);
            }
            g_stallMs.store(0, std::memory_order_relaxed);
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (uint32_t i = 0; i < kMaxPlayers; ++i) {
            g_activeInputs[i] = NeutralInput(frame, i);
        }
        NetPlayerInput localFrame{};
        if (RingFind(g_localRing, frame, localFrame)) {
            g_activeInputs[localIndex] = localFrame;
        }
        if (role != Role::Off && frame >= delay) {
            NetPlayerInput remoteFrame{};
            if (RingFind(g_remoteRing, frame, remoteFrame)) {
                uint32_t remoteSlot = remoteFrame.slot < kMaxPlayers
                                          ? remoteFrame.slot
                                          : DefaultRemoteSlot(localIndex);
                if (remoteSlot == localIndex) {
                    remoteSlot = DefaultRemoteSlot(localIndex);
                }
                g_activeInputs[remoteSlot] = remoteFrame;
            }
        }
        for (uint32_t i = 0; i < kMaxPlayers; ++i) {
            g_activeInputs[i].frame = frame;
            g_activeInputs[i].slot = static_cast<uint8_t>(i);
        }
    }
    // Incremental zero-stutter MEM1 sweep: 5 chunks (80 KiB/frame, ~0.04 ms on Quest),
    // covering all 24 MiB every ~308 frames when monolithic desync_check_interval is 0.
    // Opt-in via WII_NETPLAY_STAGGERED_HASH=1 so mixed Quest+PC sessions never false-alarm
    // on host-side VR culling flags.
    static const bool s_staggeredHash = [] {
        const char* v = std::getenv("WII_NETPLAY_STAGGERED_HASH");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    if (s_staggeredHash && role != Role::Off && frame != 0) {
        const uint64_t sh = ComputeStaggeredMem1Hash(frame);
        RecordStaggeredHash(frame, sh, false);
        SendPacket(PacketType::StaggeredHash, frame, sh, nullptr, 0);
    }
    if (desyncInterval > 0 && frame != 0 && (frame % desyncInterval) == 0) {
        // The AX mix worker runs on its own thread and writes voice/FX state into MEM1.
        // Join it before sampling so the hash does not race an in-flight audio frame.
        // (GPU/frame-worker writes can still race the scan, so an occasional DESYNC log on
        // an otherwise healthy session is diagnostic noise, not a gameplay divergence.)
        const auto t0 = Clock::now();
        AxDspHle::JoinMixWorker();
        // (A GX-thread fence before hashing was tried and reverted: the GX thread can lag hundreds of ms at a
        // scene boundary, so waiting for it stalls the lockstep and the hash without it samples GX-written
        // guest buffers asynchronously. GX-written regions are handled by excluding/qualifying them instead.)
        const auto t1 = Clock::now();
        const uint64_t hash = ComputeMem1Hash();
        const auto t2 = Clock::now();
        const double joinMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        const double hashMs = std::chrono::duration<double, std::milli>(t2 - t1).count();
        std::fprintf(stderr, "[netplay] desync-hash frame=%u join_ms=%.2f hash_ms=%.2f total_ms=%.2f\n",
                     frame, joinMs, hashMs, joinMs + hashMs);
        DumpMem1ChunkHashes(frame);
        if (role != Role::Off) {
            RecordLocalHash(frame, hash);
            SendPacket(PacketType::Hash, frame, hash, nullptr, 0);
        } else {
            g_lastSyncHash.store(hash, std::memory_order_relaxed);
        }
    }
    g_virtualTicks.fetch_add(TicksPerFrame(), std::memory_order_relaxed);
    g_virtualSubTicks.store(0, std::memory_order_relaxed);
    g_virtualMicroseconds.fetch_add(MicrosecondsPerFrame(), std::memory_order_relaxed);
    g_frame.store(frame + 1, std::memory_order_relaxed);
}

void PublishLocalInput(const NetPlayerInput& input) noexcept {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_latchedHold = static_cast<uint16_t>(g_latchedHold | input.hold);
    g_latchedExtraButtons = static_cast<uint16_t>(g_latchedExtraButtons | input.extra_buttons);
    g_localInput = input;
    g_localInput.slot = g_localIndex.load(std::memory_order_relaxed);
}

void PublishLocalVrSportState(uint8_t vr_sport_flags, const float world_mtx[12], const float stage_xz[2],
                              float swing_power, const float hit_face_n[3], float yaw, float upm,
                              uint16_t extra_btn_mask, uint16_t extra_btn_values) noexcept {
    std::lock_guard<std::mutex> lock(g_mutex);
    LocalVrSportState sport{};
    sport.vr_sport_flags = vr_sport_flags;
    if (world_mtx != nullptr) {
        std::memcpy(sport.world_mtx, world_mtx, sizeof(sport.world_mtx));
    }
    if (stage_xz != nullptr) {
        std::memcpy(sport.stage_xz, stage_xz, sizeof(sport.stage_xz));
    }
    if (hit_face_n != nullptr) {
        std::memcpy(sport.hit_face_n, hit_face_n, sizeof(sport.hit_face_n));
    }
    sport.swing_power = swing_power;
    sport.yaw = yaw;
    sport.upm = upm;
    sport.extra_btn_mask = extra_btn_mask;
    sport.extra_btn_values = extra_btn_values;
    g_localVrSport = sport;
}

bool ReadSlotInput(uint32_t chan, NetPlayerInput& out) noexcept {
    if (chan >= kMaxPlayers) {
        out = NeutralInput(0, 0);
        return false;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    out = g_activeInputs[chan];
    return IsActiveSlot(chan);
}

void SetSlotRumble(uint32_t chan, bool on) noexcept {
    if (chan < kMaxPlayers) {
        g_slotRumble[chan].store(on, std::memory_order_relaxed);
    }
}

bool GetLocalRumble() noexcept {
    return g_slotRumble[g_localIndex.load(std::memory_order_relaxed) % kMaxPlayers]
        .load(std::memory_order_relaxed);
}

uint64_t LastSyncHash() noexcept {
    return g_lastSyncHash.load(std::memory_order_relaxed);
}

uint32_t DesyncCount() noexcept {
    return g_desyncCount.load(std::memory_order_relaxed);
}

uint32_t BuildHash() noexcept {
    constexpr std::string_view kTag = "WSR-VR-NETPLAY-V2-PARITY";
    uint32_t hash = 2166136261u;
    for (unsigned char c : kTag) {
        hash ^= static_cast<uint32_t>(c);
        hash *= 16777619u;
    }
    return hash == 0u ? 1u : hash;
}

PlatformKind LocalPlatformKind() noexcept {
#if defined(__ANDROID__)
    return PlatformKind::Quest;
#else
    return PlatformKind::PcVr;
#endif
}

bool IsLocalUdpPortFree(uint16_t port) noexcept {
    if (port == 0) {
        return false;
    }
    if (!EnsureWinsock()) {
        return false;
    }
    SocketHandle sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == kInvalidSocket) {
        return false;
    }
#ifdef _WIN32
    int exclusive = 1;
    ::setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    const bool free = (::bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    CloseRawSocket(sock);
    return free;
}

bool StartDiscovery(bool hosting, const std::string& roomName, uint8_t channelIndex, uint16_t lockstepHostPort,
                    uint8_t maxPlayers, uint8_t inputDelayFrames, const std::string& targetUnicastIp) {
    StopDiscovery();
    if (!EnsureWinsock()) {
        return false;
    }
    (void)LocalSessionId();

    SocketHandle probeSock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (probeSock == kInvalidSocket) {
        std::fprintf(stderr, "[netplay] discovery probe socket() failed\n");
        return false;
    }
    {
        int broadcast = 1;
        ::setsockopt(probeSock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&broadcast),
                     sizeof(broadcast));
        DisableUdpConnReset(probeSock);
        sockaddr_in anyAddr{};
        anyAddr.sin_family = AF_INET;
        anyAddr.sin_addr.s_addr = htonl(INADDR_ANY);
        anyAddr.sin_port = htons(0);
        if (::bind(probeSock, reinterpret_cast<sockaddr*>(&anyAddr), sizeof(anyAddr)) != 0 ||
            !SetNonBlocking(probeSock)) {
            std::fprintf(stderr, "[netplay] discovery ephemeral probe socket bind/nonblock failed\n");
            CloseRawSocket(probeSock);
            return false;
        }
    }

    // Best-effort listener on kDiscoveryPort (non-fatal if another local window already holds it).
    SocketHandle listenSock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (listenSock != kInvalidSocket) {
        int reuse = 1;
        ::setsockopt(listenSock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
#ifdef SO_REUSEPORT
        ::setsockopt(listenSock, SOL_SOCKET, SO_REUSEPORT, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
#endif
        int broadcast = 1;
        ::setsockopt(listenSock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&broadcast),
                     sizeof(broadcast));
        DisableUdpConnReset(listenSock);
        sockaddr_in listenAddr{};
        listenAddr.sin_family = AF_INET;
        listenAddr.sin_addr.s_addr = htonl(INADDR_ANY);
        listenAddr.sin_port = htons(kDiscoveryPort);
        if (::bind(listenSock, reinterpret_cast<sockaddr*>(&listenAddr), sizeof(listenAddr)) != 0 ||
            !SetNonBlocking(listenSock)) {
            CloseRawSocket(listenSock);
        }
    }

    sockaddr_in targetAddr{};
    const bool targetValid = ResolveTargetIp(targetUnicastIp, targetAddr);

    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        EnsureChannelStatusesInitLocked();
        g_discoveryProbeSock = probeSock;
        g_discoveryListenSock = listenSock;
        g_discoveryHosting = hosting;
        g_discoveryRoomName = roomName.empty() ? "WSR Room" : roomName;
        g_discoveryChannelIndex =
            channelIndex < kChannelCount ? channelIndex : InferChannelIndex(lockstepHostPort);
        g_discoveryHostPort = lockstepHostPort != 0 ? lockstepHostPort : kChannelBaseHostPort;
        g_discoveryClientPort = g_discoveryChannelIndex < kChannelCount
                                    ? ChannelClientPort(g_discoveryChannelIndex)
                                    : static_cast<uint16_t>(g_discoveryHostPort + 1u);
        g_discoveryMaxPlayers = std::clamp<uint8_t>(maxPlayers, 1u, static_cast<uint8_t>(kMaxPlayers));
        g_discoveryCurrentPlayers = hosting ? 1u : 0u;
        g_discoveryInputDelay = inputDelayFrames;
        g_discoveryRoomState = hosting ? RoomState::Waiting : RoomState::Free;
        g_discoveryTargetIp = targetUnicastIp;
        g_discoveryTargetAddr = targetAddr;
        g_discoveryTargetValid = targetValid;
    }

    g_discoveryStop.store(false, std::memory_order_release);
    g_probeNow.store(true, std::memory_order_release);
    g_discoveryThread = std::thread(DiscoveryWorkerLoop, probeSock, listenSock);
    return true;
}

void UpdateDiscoveryTargetIp(const std::string& targetUnicastIp) {
    sockaddr_in targetAddr{};
    const bool targetValid = ResolveTargetIp(targetUnicastIp, targetAddr);
    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        g_discoveryTargetIp = targetUnicastIp;
        g_discoveryTargetAddr = targetAddr;
        g_discoveryTargetValid = targetValid;
    }
    g_probeNow.store(true, std::memory_order_release);
}

void SetDiscoveryRoomState(RoomState state, uint8_t currentPlayers) {
    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        g_discoveryRoomState = state;
        g_discoveryCurrentPlayers = currentPlayers;
    }
    g_probeNow.store(true, std::memory_order_release);
}

void TriggerFastChannelProbeNow() {
    g_probeNow.store(true, std::memory_order_release);
}

void StopDiscovery() {
    g_discoveryStop.store(true, std::memory_order_release);
    if (g_discoveryThread.joinable()) {
        g_discoveryThread.join();
    }
    std::lock_guard<std::mutex> lock(g_discoveryMutex);
    CloseRawSocket(g_discoveryProbeSock);
    CloseRawSocket(g_discoveryListenSock);
    g_discoveryHosting = false;
    g_discoveryRoomState = RoomState::Free;
    g_discoveryCurrentPlayers = 0;
}

std::vector<DiscoveredRoom> GetDiscoveredRooms() {
    const auto now = Clock::now();
    const uint64_t ownSession = LocalSessionId();
    std::vector<DiscoveredRoom> rooms;
    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        for (auto it = g_discoveredRooms.begin(); it != g_discoveredRooms.end();) {
            if ((now - it->second.lastSeen) > kDiscoveredRoomTtl) {
                it = g_discoveredRooms.erase(it);
                continue;
            }
            if (it->second.room.session_id == 0 || it->second.room.session_id != ownSession) {
                rooms.push_back(it->second.room);
            }
            ++it;
        }
    }
    std::sort(rooms.begin(), rooms.end(), [](const DiscoveredRoom& a, const DiscoveredRoom& b) {
        if (a.compatible != b.compatible) {
            return a.compatible && !b.compatible;
        }
        const bool aJoinable = (a.state == RoomState::Waiting);
        const bool bJoinable = (b.state == RoomState::Waiting);
        if (aJoinable != bJoinable) {
            return aJoinable && !bJoinable;
        }
        if (a.channel_index != b.channel_index) {
            return a.channel_index < b.channel_index;
        }
        if (a.ping_ms != b.ping_ms) {
            return a.ping_ms < b.ping_ms;
        }
        return a.ip < b.ip;
    });
    return rooms;
}

std::array<ChannelStatus, kChannelCount> GetChannelStatuses() {
    std::lock_guard<std::mutex> lock(g_discoveryMutex);
    EnsureChannelStatusesInitLocked();
    return g_channelStatuses;
}

bool BeginAsyncHandshake(const std::filesystem::path& nandRoot) {
    CancelAsyncHandshake();
    g_handshakeCancel.store(false, std::memory_order_release);

    Role role = Role::Off;
    uint16_t localPort = 0;
    std::string peerHost;
    uint16_t peerPort = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        role = g_config.role;
        localPort = g_config.local_port;
        peerHost = g_config.peer_host;
        peerPort = g_config.peer_port;
    }
    if (role == Role::Off) {
        SetHandshakeStatus(HandshakeStage::Ready, static_cast<int>(kSyncFileCount),
                           static_cast<int>(kSyncFileCount), 1.0f, "Offline");
        return true;
    }
    const std::string initMsg =
        (role == Role::Host) ? ("Waiting for peer on port " + std::to_string(localPort) + "...")
                             : ("Connecting to " + peerHost + ":" + std::to_string(peerPort) + "...");
    SetHandshakeStatus(HandshakeStage::WaitingPeer, 0, static_cast<int>(kSyncFileCount), 0.0f, initMsg);

    g_handshakeThread = std::thread([nandRoot]() {
        (void)PerformHandshakeInternal(nandRoot, /*waitIndefinitelyForPeer=*/true);
    });
    return true;
}

void CancelAsyncHandshake() {
    g_handshakeCancel.store(true, std::memory_order_release);
    if (g_handshakeThread.joinable()) {
        g_handshakeThread.join();
    }
    std::lock_guard<std::mutex> lock(g_handshakeMutex);
    if (g_handshakeStatus.stage == HandshakeStage::WaitingPeer ||
        g_handshakeStatus.stage == HandshakeStage::SyncingFile) {
        g_handshakeStatus.stage = HandshakeStage::Cancelled;
        g_handshakeStatus.message = "Handshake cancelled";
    }
}

HandshakeStatus GetHandshakeStatus() {
    std::lock_guard<std::mutex> lock(g_handshakeMutex);
    return g_handshakeStatus;
}

PeerStatus GetPeerStatus() noexcept {
    PeerStatus status{};
    status.connected = g_connected.load(std::memory_order_relaxed);
    status.peer_lost = g_peerLost.load(std::memory_order_relaxed);
    status.stall_ms = g_stallMs.load(std::memory_order_relaxed);
    status.rtt_ms = g_rttMs.load(std::memory_order_relaxed);
    return status;
}

} // namespace mkw::netplay
