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
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <string>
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
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "memory.h"

namespace mkw::netplay {
namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kRingSize = 1024;
constexpr uint32_t kBundleFrames = 4;
constexpr size_t kMaxPacketSize = 2048;
constexpr size_t kFileChunkSize = 1024;
constexpr uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;
constexpr uint64_t kGuestTimerHz = 60750000ULL; // Wii time-base ticks per second
constexpr auto kHandshakeTimeout = std::chrono::seconds(30);
constexpr auto kHelloInterval = std::chrono::milliseconds(100);
constexpr auto kRetransmitInterval = std::chrono::milliseconds(15);
constexpr auto kStallWarnAfter = std::chrono::seconds(2);
constexpr auto kChunkAckTimeout = std::chrono::milliseconds(500);
constexpr auto kReadyInterval = std::chrono::milliseconds(500);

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
#pragma pack(pop)

static_assert(sizeof(WireHeader) == 32, "WireHeader layout changed");
static_assert(sizeof(NetPlayerInput) == 192, "NetPlayerInput wire layout changed");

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

SocketHandle g_socket = kInvalidSocket;
bool g_winsockStarted = false;
sockaddr_in g_peerAddr{};
bool g_peerKnown = false;

std::atomic<bool> g_initialized{false};
std::atomic<bool> g_netplayEnabled{false};
std::atomic<bool> g_deterministicActive{false};
std::atomic<bool> g_connected{false};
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

NetPlayerInput g_localInput{};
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
            hash = Fnv1a(ptr, kGxFifoOff, hash);
            hash = Fnv1a(ptr + kGxFifoEnd, kSize - kGxFifoEnd, hash);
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

void CloseSocketLocked() {
    std::lock_guard<std::mutex> lock(g_socketMutex);
    if (g_socket != kInvalidSocket) {
#ifdef _WIN32
        ::closesocket(g_socket);
#else
        ::close(g_socket);
#endif
        g_socket = kInvalidSocket;
    }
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
    int reuse = 1;
    ::setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(localPort);
    if (::bind(sock, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        std::fprintf(stderr, "[netplay] bind port %u failed\n", static_cast<unsigned>(localPort));
#ifdef _WIN32
        ::closesocket(sock);
#else
        ::close(sock);
#endif
        return false;
    }
    if (!SetNonBlocking(sock)) {
        std::fprintf(stderr, "[netplay] failed to set socket non-blocking\n");
#ifdef _WIN32
        ::closesocket(sock);
#else
        ::close(sock);
#endif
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

bool SendPacket(PacketType type, uint32_t frame, uint64_t aux, const void* payload, size_t payloadSize) {
    if (sizeof(WireHeader) + payloadSize > kMaxPacketSize) {
        return false;
    }
    std::array<uint8_t, kMaxPacketSize> buffer{};
    WireHeader header{};
    header.type = static_cast<uint16_t>(type);
    header.frame = frame;
    header.senderSlot = g_localIndex.load(std::memory_order_relaxed);
    header.rumbleMask = LocalRumbleMask();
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

bool RecvPacket(Packet& packet) {
    packet.length = 0;
    std::memset(&packet.from, 0, sizeof(packet.from));
    socklen_t fromLength = static_cast<socklen_t>(sizeof(packet.from));
    int received = 0;
    {
        std::lock_guard<std::mutex> lock(g_socketMutex);
        if (g_socket == kInvalidSocket) {
            return false;
        }
        received = ::recvfrom(g_socket, reinterpret_cast<char*>(packet.bytes.data()),
                              static_cast<int>(packet.bytes.size()), 0,
                              reinterpret_cast<sockaddr*>(&packet.from), &fromLength);
    }
    if (received < static_cast<int>(sizeof(WireHeader))) {
        return false; // WOULDBLOCK / empty / truncated
    }
    packet.length = static_cast<size_t>(received);
    std::memcpy(&packet.header, packet.bytes.data(), sizeof(packet.header));
    if (packet.header.magic != kProtocolMagic || packet.header.version != kProtocolVersion) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_peerAddr = packet.from;
        g_peerKnown = true;
    }
    return true;
}

template <typename T>
bool PayloadAs(const Packet& packet, T& out) {
    if (packet.length < sizeof(WireHeader) + sizeof(T)) {
        return false;
    }
    std::memcpy(&out, packet.bytes.data() + sizeof(WireHeader), sizeof(T));
    return true;
}

void HandleInputBundle(const Packet& packet) {
    if (packet.length < sizeof(WireHeader) + sizeof(uint32_t)) {
        return;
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
            RecordRemoteHash(packet.header.frame, packet.header.aux);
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
                     uint32_t latestFrame) {
    std::vector<uint8_t> payload(sizeof(uint32_t) + count * sizeof(NetPlayerInput));
    std::memcpy(payload.data(), &count, sizeof(count));
    for (uint32_t i = 0; i < count; ++i) {
        std::memcpy(payload.data() + sizeof(uint32_t) + i * sizeof(NetPlayerInput), &entries[i],
                    sizeof(NetPlayerInput));
    }
    return SendPacket(PacketType::InputBundle, latestFrame, 0, payload.data(), payload.size());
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

bool StreamFileHost(uint32_t fileId, const SyncFile& info, const std::array<SyncFile, kSyncFileCount>& files,
                    uint32_t needsMask) {
    for (int attempt = 0; attempt < 3; ++attempt) {
        std::vector<uint8_t> bytes;
        if (!ReadFileBytes(info.hostPath, bytes)) {
            std::fprintf(stderr, "[netplay] host cannot read NAND file to stream: %s\n",
                         info.hostPath.string().c_str());
            return false;
        }
        const uint64_t totalHash = Fnv1a(bytes.data(), bytes.size());
        const uint64_t totalSize = bytes.size();
        const uint32_t chunkCount =
            totalSize == 0 ? 0u : static_cast<uint32_t>((totalSize + kFileChunkSize - 1) / kFileChunkSize);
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
                SendPacket(PacketType::FileChunk, 0, 0, &chunk, sizeof(chunk));
                const auto chunkDeadline = Clock::now() + kChunkAckTimeout;
                while (Clock::now() < chunkDeadline && !acked) {
                    Packet packet;
                    if (RecvPacket(packet)) {
                        const auto type = static_cast<PacketType>(packet.header.type);
                        if (type == PacketType::FileAck) {
                            FileAckPayload ack{};
                            if (PayloadAs(packet, ack) && ack.fileId == fileId && ack.seq == seq) {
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
                failed = true;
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
            return false;
        }
    }
    return false;
}

bool HostHandshake(const std::array<SyncFile, kSyncFileCount>& files) {
    const auto deadline = Clock::now() + kHandshakeTimeout;
    uint32_t needsMask = 0;
    bool haveHello = false;
    while (Clock::now() < deadline && !haveHello) {
        Packet packet;
        if (RecvPacket(packet)) {
            if (static_cast<PacketType>(packet.header.type) == PacketType::Hello) {
                HelloPayload clientHello{};
                if (!PayloadAs(packet, clientHello)) {
                    continue;
                }
                needsMask = 0;
                if (files[0].exists &&
                    (clientHello.settingHash != files[0].hash || clientHello.settingSize != files[0].size)) {
                    needsMask |= 1u << 0;
                }
                if (files[1].exists && (clientHello.rflHash != files[1].hash ||
                                        clientHello.rflSize != files[1].size)) {
                    needsMask |= 1u << 1;
                }
                if (files[2].exists && (clientHello.saveHash != files[2].hash ||
                                        clientHello.saveSize != files[2].size)) {
                    needsMask |= 1u << 2;
                }
                if (clientHello.localIndex < kMaxPlayers) {
                    g_remoteSlot.store(static_cast<uint8_t>(clientHello.localIndex),
                                       std::memory_order_relaxed);
                }
                g_connected.store(true, std::memory_order_relaxed);
                SendHelloPacket(PacketType::HelloAck, files, needsMask);
                std::fprintf(stderr, "[netplay] client connected (player=%u); NAND sync mask=0x%x\n",
                             clientHello.localIndex, needsMask);
                std::fflush(stderr);
                haveHello = true;
            }
            continue;
        }
        WaitReadable(20);
    }
    if (!haveHello) {
        std::fprintf(stderr, "[netplay] handshake timed out waiting for client HELLO on port %u\n",
                     static_cast<unsigned>(g_config.local_port));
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
    const auto readyDeadline = Clock::now() + kHandshakeTimeout;
    auto nextReady = Clock::now();
    while (Clock::now() < readyDeadline) {
        if (Clock::now() >= nextReady) {
            SendHelloPacket(PacketType::Ready, files, 0);
            nextReady = Clock::now() + kReadyInterval;
        }
        Packet packet;
        if (RecvPacket(packet)) {
            const auto type = static_cast<PacketType>(packet.header.type);
            if (type == PacketType::ReadyAck) {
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
    return false;
}

bool ReceiveFileClient(uint32_t fileId, const std::filesystem::path& targetPath, uint64_t& hashOut,
                       uint64_t& sizeOut) {
    for (int attempt = 0; attempt < 3; ++attempt) {
        std::vector<uint8_t> buffer;
        uint64_t totalSize = 0;
        uint64_t totalHash = 0;
        uint32_t chunkCount = 0;
        bool known = false;
        bool restart = false;
        uint32_t expectSeq = 0;
        const auto deadline = Clock::now() + kHandshakeTimeout;
        while (Clock::now() < deadline && !restart) {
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
                        return false;
                    }
                    SendPacket(PacketType::FileDone, 0, 0, &done, sizeof(done));
                    if (done.ok != 0) {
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

bool ClientHandshake(std::array<SyncFile, kSyncFileCount> files) {
    const auto deadline = Clock::now() + kHandshakeTimeout;
    auto nextHello = Clock::now();
    uint32_t needsMask = 0;
    bool haveAck = false;
    while (Clock::now() < deadline && !haveAck) {
        if (Clock::now() >= nextHello) {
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
                AdoptNegotiatedConfig(hostHello);
                needsMask = hostHello.needsMask;
                g_connected.store(true, std::memory_order_relaxed);
                std::fprintf(stderr, "[netplay] host connected; adopting rtc=%llu players=%u delay=%u; NAND sync mask=0x%x\n",
                             static_cast<unsigned long long>(hostHello.rtcEpochSeconds), hostHello.playerCount,
                             hostHello.inputDelayFrames, needsMask);
                std::fflush(stderr);
                haveAck = true;
            }
            continue;
        }
        WaitReadable(10);
    }
    if (!haveAck) {
        std::fprintf(stderr, "[netplay] handshake timed out waiting for host HELLO_ACK at %s:%u\n",
                     g_config.peer_host.c_str(), static_cast<unsigned>(g_config.peer_port));
        return false;
    }
    std::vector<CompletedFile> completed;
    for (uint32_t fileId = 0; fileId < kSyncFileCount; ++fileId) {
        if ((needsMask & (1u << fileId)) == 0) {
            continue;
        }
        uint64_t hash = 0;
        uint64_t size = 0;
        if (!ReceiveFileClient(fileId, files[fileId].hostPath, hash, size)) {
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
    const auto readyDeadline = Clock::now() + kHandshakeTimeout;
    while (Clock::now() < readyDeadline) {
        Packet packet;
        if (RecvPacket(packet)) {
            const auto type = static_cast<PacketType>(packet.header.type);
            if (type == PacketType::Ready) {
                HelloPayload ready{};
                if (PayloadAs(packet, ready)) {
                    AdoptNegotiatedConfig(ready);
                }
                SendHelloPacket(PacketType::ReadyAck, files, 0);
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
    return false;
}

} // namespace

bool Initialize(const Config& config) {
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
        for (auto& rumble : g_slotRumble) {
            rumble.store(false, std::memory_order_relaxed);
        }
        g_localInput = NetPlayerInput{};
        g_localInput.slot = g_config.local_player_index;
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
    if (role != Role::Off) {
        if (!OpenSocket(localPort)) {
            std::fprintf(stderr, "[netplay] failed to open UDP socket on port %u\n",
                         static_cast<unsigned>(localPort));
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
    CloseSocketLocked();
#ifdef _WIN32
    if (g_winsockStarted) {
        ::WSACleanup();
        g_winsockStarted = false;
    }
#endif
    g_initialized.store(false, std::memory_order_relaxed);
    g_connected.store(false, std::memory_order_relaxed);
}

bool PerformHandshakeAndSyncNand(const std::filesystem::path& nandRoot) {
    Role role;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        role = g_config.role;
    }
    if (role == Role::Off) {
        std::fprintf(stderr, "[netplay] handshake skipped (role=off, deterministic=%d)\n",
                     g_deterministicActive.load(std::memory_order_relaxed) ? 1 : 0);
        std::fflush(stderr);
        return true;
    }
    if (!g_initialized.load(std::memory_order_relaxed)) {
        Config copy;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            copy = g_config;
        }
        if (!Initialize(copy)) {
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
        return false;
    }
    const std::array<SyncFile, kSyncFileCount> files = MakeSyncFiles(nandRoot);
    const bool ok = (role == Role::Host) ? HostHandshake(files) : ClientHandshake(files);
    if (ok) {
        g_connected.store(true, std::memory_order_relaxed);
    }
    return ok;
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
    // Advance deterministically on every guest mftb/OSGetTick read within the
    // current frame (clamped below 1 frame) so OSGetTick()-seeded loops like
    // RFL::iUpdateMiddleDBRandom_ generate unique, bit-identical values on both
    // peers instead of spinning forever on a frozen tick.
    const uint64_t base = g_virtualTicks.load(std::memory_order_relaxed);
    const uint64_t cap = std::max<uint64_t>(1u, TicksPerFrame() - 1u);
    const uint64_t sub = g_virtualSubTicks.fetch_add(37u, std::memory_order_relaxed) % cap;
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
    if (role != Role::Off && socketOk) {
        SendInputBundle(bundle, bundleCount, fSend);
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
            while (!RemoteHasFrame(frame)) {
                PollSocket();
                if (RemoteHasFrame(frame)) {
                    break;
                }
                const auto now = Clock::now();
                if (now - lastRetransmit >= kRetransmitInterval) {
                    SendInputBundle(bundle, bundleCount, fSend);
                    lastRetransmit = now;
                }
                if (!warned && now - stallStart > kStallWarnAfter) {
                    std::fprintf(stderr, "[netplay] warning: stalled waiting for remote input frame=%u for over 2s\n",
                                 frame);
                    std::fflush(stderr);
                    warned = true;
                }
                WaitReadable(5);
            }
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
    if (desyncInterval > 0 && frame != 0 && (frame % desyncInterval) == 0) {
        const uint64_t hash = ComputeMem1Hash();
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

} // namespace mkw::netplay
