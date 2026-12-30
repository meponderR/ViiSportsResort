#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace mkw::netplay {

inline constexpr uint32_t kMaxPlayers = 4u;
inline constexpr uint32_t kProtocolMagic = 0x5753524Eu; // "WSRN"
inline constexpr uint16_t kProtocolVersion = 1u;
inline constexpr uint16_t kDiscoveryPort = 27887u;
inline constexpr uint32_t kChannelCount = 10u;
inline constexpr uint16_t kChannelBaseHostPort = 27900u; // Channel k (0..9) -> host=27900+2*k, client=27901+2*k

inline constexpr uint16_t ChannelHostPort(uint32_t channelIndex) noexcept {
    return static_cast<uint16_t>(kChannelBaseHostPort + (channelIndex % kChannelCount) * 2u);
}
inline constexpr uint16_t ChannelClientPort(uint32_t channelIndex) noexcept {
    return static_cast<uint16_t>(kChannelBaseHostPort + (channelIndex % kChannelCount) * 2u + 1u);
}

enum class Role : uint8_t {
    Off = 0,
    Host = 1,
    Client = 2,
};

enum class RoomState : uint8_t {
    Free = 0,
    Waiting = 1,
    InMatch = 2,
    LocalPortBusy = 3,
    BuildMismatch = 4,
};

enum class PlatformKind : uint8_t {
    PcVr = 0,
    Quest = 1,
    Other = 2,
};

struct DiscoveredRoom {
    std::string ip;
    std::string name;
    uint16_t host_port = 27900;
    uint16_t client_port = 27901;
    uint8_t channel_index = 0xFF; // 0..9 if preset channel, 0xFF if custom port
    uint8_t current_players = 1;
    uint8_t max_players = 2;
    uint8_t input_delay_frames = 2;
    RoomState state = RoomState::Waiting;
    PlatformKind platform = PlatformKind::PcVr;
    uint32_t build_hash = 0;
    uint64_t session_id = 0;
    uint32_t ping_ms = 0;
    bool compatible = true;
};

struct ChannelStatus {
    uint8_t channel_index = 0; // 0..9
    uint16_t host_port = 27900;
    uint16_t client_port = 27901;
    RoomState state = RoomState::Free;
    uint32_t ping_ms = 0;
    uint8_t current_players = 0;
    uint8_t max_players = 2;
    PlatformKind platform = PlatformKind::PcVr;
    std::string host_ip;
    std::string room_name;
    uint64_t session_id = 0;
    bool compatible = true;
    bool probed = false;
};

enum class HandshakeStage : uint8_t {
    Idle = 0,
    WaitingPeer = 1,
    SyncingFile = 2,
    Ready = 3,
    Failed = 4,
    Cancelled = 5,
};

struct HandshakeStatus {
    HandshakeStage stage = HandshakeStage::Idle;
    int file_index = 0;
    int total_files = 3;
    float file_progress = 0.0f;
    std::string message;
};

struct PeerStatus {
    bool connected = false;
    bool peer_lost = false;
    uint32_t stall_ms = 0;
    uint32_t rtt_ms = 0;
};

struct Config {
    Role role = Role::Off;
    bool deterministic_clock = false; // True automatically when role != Off, or via --deterministic
    uint8_t local_player_index = 0;   // 0..3 (Host defaults to 0, Client defaults to 1)
    uint8_t player_count = 1;         // 1..4 (2 in standard 2P session)
    std::string peer_host = "127.0.0.1";
    uint16_t local_port = 27888;
    uint16_t peer_port = 27889;
    uint32_t input_delay_frames = 2;       // Lockstep input delay (2-3 frames for LAN/Tailscale)
    uint32_t desync_check_interval = 30;   // Compare MEM1+MEM2 hash every N frames (0 = disabled)
    uint64_t fixed_rtc_epoch_seconds = 1767225600ULL; // 2026-01-01 00:00:00 UTC
    std::string user_data_dir;             // Optional --user-data override for 2-process local testing
    uint8_t channel_index = 0;
    std::string room_name;
};

// Bit flags for NetPlayerInput::flags
inline constexpr uint8_t kInputFlagValid = 1u << 0;
inline constexpr uint8_t kInputFlagPointerValid = 1u << 1;
inline constexpr uint8_t kInputFlagOrientValid = 1u << 2;
inline constexpr uint8_t kInputFlagAngVelValid = 1u << 3;
inline constexpr uint8_t kInputFlagLinVelValid = 1u << 4;
inline constexpr uint8_t kInputFlagVrActive = 1u << 5;
inline constexpr uint8_t kInputFlagRumbleRequest = 1u << 6;

// Bit flags for NetPlayerInput::extra_buttons
inline constexpr uint16_t kExtraBtnRecenter = 1u << 0;
inline constexpr uint16_t kExtraBtnRightGrip = 1u << 1;
inline constexpr uint16_t kExtraBtnRightB = 1u << 2;
inline constexpr uint16_t kExtraBtnLeftGrip = 1u << 3;
inline constexpr uint16_t kExtraBtnLeftX = 1u << 4;
inline constexpr uint16_t kExtraBtnLeftMenu = 1u << 5;
inline constexpr uint16_t kExtraBtnSwordHandLeft = 1u << 6;
inline constexpr uint16_t kExtraBtnGuard = 1u << 7;

// Bit flags for NetPlayerInput::vr_sport_flags
inline constexpr uint8_t kSportFlagHasMtx = 1u << 0;
inline constexpr uint8_t kSportFlagHasStageXz = 1u << 1;
inline constexpr uint8_t kSportFlagHasHitFace = 1u << 2;
inline constexpr uint8_t kSportFlagHasSwing = 1u << 3;

// Per-frame input + 6DoF VR sport state for one player slot.
// Packed POD so it can be serialized directly into UDP lockstep packets.
struct NetPlayerInput {
    uint32_t frame = 0;
    uint8_t slot = 0;
    uint8_t flags = 0;
    uint16_t extra_buttons = 0;
    uint16_t hold = 0;
    uint16_t reserved = 0;

    float stick[2] = {0.0f, 0.0f};
    float right_stick[2] = {0.0f, 0.0f};
    float acc[3] = {0.0f, -1.0f, 0.0f};
    float nunchuk_acc[3] = {0.0f, -1.0f, 0.0f};
    float orientation[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float angular_velocity[3] = {0.0f, 0.0f, 0.0f};
    float linear_velocity[3] = {0.0f, 0.0f, 0.0f};
    float pointer[2] = {0.0f, 0.0f};
    float horizon[2] = {1.0f, 0.0f};

    // 6DoF VR sport extension (Swordplay sword/stageXZ, Table Tennis paddle/hitFace)
    uint8_t vr_sport_flags = 0;
    uint8_t pad[3] = {0, 0, 0};
    float world_mtx[12] = {};
    float stage_xz[2] = {0.0f, 0.0f};
    float swing_power = 0.0f;
    float hit_face_n[3] = {0.0f, 0.0f, 0.0f};
    float yaw = 0.0f;
    float upm = 10.0f;
};

// --- Lifecycle & Configuration ---

// Configures netplay/deterministic mode from parsed CLI args and Config.toml.
// Must be called early in RuntimeMain before NAND/OS/VI initialization.
bool Initialize(const Config& config);
void Shutdown();

// Connects Host <-> Client over UDP, negotiates RTC epoch, player count & input delay,
// and verifies/syncs RFL_DB.dat + setting.txt in nandRoot so both instances boot identically.
bool PerformHandshakeAndSyncNand(const std::filesystem::path& nandRoot);

bool IsNetplayEnabled() noexcept;
bool IsDeterministicClockActive() noexcept;
const Config& GetConfig() noexcept;
uint8_t LocalPlayerIndex() noexcept;
uint8_t PlayerCount() noexcept;
bool IsRemoteSlot(uint32_t chan) noexcept;
bool IsActiveSlot(uint32_t chan) noexcept;
const std::string& UserDataDirOverride() noexcept;

// --- Deterministic Virtual Clock (Phase 1) ---

// Fixed VI frame rate (60 Hz NTSC / 50 Hz PAL). Default 60 Hz until VI sets format.
void SetVirtualFrameRate(uint32_t hz) noexcept;
uint32_t VirtualFrameRate() noexcept;

// Called once per VI retrace boundary when deterministic/netplay mode is active.
// Exchanges UDP lockstep inputs for the upcoming frame, updates per-slot inputs,
// advances virtual ticks by exactly 1 frame, and runs periodic RAM checksum verification.
void AdvanceDeterministicFrame();

uint32_t CurrentFrame() noexcept;
uint64_t GetVirtualTimeBaseOriginTicks() noexcept;
uint64_t GetVirtualTimeBaseTicks() noexcept;
uint64_t GetVirtualTimeBaseTicksWithSubTick() noexcept;
uint64_t GetVirtualMicroseconds() noexcept;
int64_t GetVirtualUtcSeconds() noexcept;

// --- Per-Slot Input & VR Sport State Exchange (Phases 2-5) ---

// Local input producer (resort_wiimote_kbm / openxr_input) publishes the latest local sample
// so AdvanceDeterministicFrame() can snapshot and send it for frame + input_delay_frames.
void PublishLocalInput(const NetPlayerInput& input) noexcept;

// Local VR sport hooks (Swordplay, Table Tennis, etc.) publish their 6DoF sport state
// to be piggybacked onto the next outgoing NetPlayerInput packet.
void PublishLocalVrSportState(uint8_t vr_sport_flags,
                              const float world_mtx[12],
                              const float stage_xz[2],
                              float swing_power,
                              const float hit_face_n[3],
                              float yaw,
                              float upm,
                              uint16_t extra_btn_mask = 0u,
                              uint16_t extra_btn_values = 0u) noexcept;

// Guest consumers (resort_wiimote_kbm / wsr_vr_swordplay / wsr_vr_table_tennis) read the
// lockstep-synchronized input for the current frame for any active slot (0..3).
bool ReadSlotInput(uint32_t chan, NetPlayerInput& out) noexcept;

// Rumble routing: guest WPADControlMotor writes per-slot rumble; netplay forwards remote
// slot rumble bits back to the owning peer so only the owning headset vibrates.
void SetSlotRumble(uint32_t chan, bool on) noexcept;
bool GetLocalRumble() noexcept;

// Diagnostics
uint64_t LastSyncHash() noexcept;
uint32_t DesyncCount() noexcept;

// --- Discovery, 10-Channel Probe, Async Handshake & Peer Status ---

uint32_t BuildHash() noexcept;
PlatformKind LocalPlatformKind() noexcept;
bool IsLocalUdpPortFree(uint16_t port) noexcept;

bool StartDiscovery(bool hosting, const std::string& roomName, uint8_t channelIndex,
                    uint16_t lockstepHostPort, uint8_t maxPlayers, uint8_t inputDelayFrames,
                    const std::string& targetUnicastIp = "");
void UpdateDiscoveryTargetIp(const std::string& targetUnicastIp);
void SetDiscoveryRoomState(RoomState state, uint8_t currentPlayers);
void TriggerFastChannelProbeNow();
void StopDiscovery();
std::vector<DiscoveredRoom> GetDiscoveredRooms();
std::array<ChannelStatus, kChannelCount> GetChannelStatuses();

bool BeginAsyncHandshake(const std::filesystem::path& nandRoot);
void CancelAsyncHandshake();
HandshakeStatus GetHandshakeStatus();

PeerStatus GetPeerStatus() noexcept;

} // namespace mkw::netplay
