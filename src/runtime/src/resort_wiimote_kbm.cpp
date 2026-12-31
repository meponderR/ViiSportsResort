// Resortcompiled: virtual Wii Remote with Wii MotionPlus, fed to WSR at the KPAD level.
//
// WSR reads its remote through a newer KPAD (MotionPlus-aware) than Mario Kart Wii, so WiiCompiled's MKW
// KPAD HLE does not apply. What the game actually consumes (traced in main.dol):
//
//   KPADReadEx      0x800CB890  up to 16 KPADStatus (0xF0 each, newest first) per call; the controller
//                               object at 0x80241324 reads chan 0 once per frame and uses every sample
//   KPAD raw copy   0x800CD620  0x40-byte KPADUnifiedWpadStatus per sample; the game's MotionPlus / Nunchuk
//                               subsystems only look at err (+0x29), dev (+0x28) and fmt (+0x3E) there:
//                               MotionPlus is "present" when dev is 5..7 and fmt is 0x10 (WPAD_FMT_MPLS)
//   WPAD MPLS mode  0x800242E0  the game switches MotionPlus on with KPADEnableMpls(chan, 4|5), which only
//                               stores the wish in KPAD state (+0x659), then polls this until it matches
//   WPADProbe       0x80020670  (wpad.cpp) connection + device type
//
// Physical controllers provide measured acceleration and timestamped gyro reports.
// The translated game's own KPAD MotionPlus solver supplies rates, angles and
// direction vectors, including its calibration and direction-revise settings.
// The gyro pointer has a separate body-rate quaternion; cursor projection never
// feeds back into the sports' sensor data.
#include <SDL3/SDL.h>
#include <dolphin/pad.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>

#include "guest_interrupt_context.h"
#include "resort_motion.h"
#include "aurora_events.h"
#include "guest_function_imports.h"
#include <chrono>
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif
extern "C" int g_gxFrameCount;

#include "hle_stubs.h"
#include "input_bindings.h"
#include "memory.h"
#include "ppc_runtime.h"
#include "netplay/wsr_netplay.h"
#include "resort_wiimote.h"
#include "runtime_config.h"
#include "vr/openxr_wii_remote.h"
#include "vr/wsr_vr_scene.h"
#include "wii_remote_input.h"

namespace ResortWiimote {

// ------------------------------------------------------------------------------------------------ guest layout
namespace guest {
constexpr uint32_t kKpadStateBase = 0x8076A718u;   // per-channel KPAD state (lis 0x8077; addi -0x58E8)
constexpr uint32_t kKpadStateStride = 0x668u;
constexpr uint32_t kKpadMplsRequestedMode = 0x659u; // byte written by KPADEnableMpls / KPADDisableMpls

constexpr uint32_t kStatusSize = 0xF0u;
constexpr uint32_t kHold = 0x00, kTrig = 0x04, kRelease = 0x08, kAcc = 0x0C, kAccValue = 0x18,
                   kAccSpeed = 0x1C, kPos = 0x20, kVec = 0x28, kSpeed = 0x30, kHorizon = 0x34,
                   kHoriVec = 0x3C, kHoriSpeed = 0x44, kDist = 0x48, kDistVec = 0x4C, kDistSpeed = 0x50,
                   kAccVertical = 0x54, kDevType = 0x5C, kWpadErr = 0x5D, kDpdValid = 0x5E, kDataFormat = 0x5F,
                   kExStatus = 0x60, kMpls = 0xB0, kMplsAngle = 0xBC, kMplsDirX = 0xC8, kMplsDirY = 0xD4,
                   kMplsDirZ = 0xE0, kTail = 0xEC;

constexpr uint32_t kRawSize = 0x40u;
constexpr uint32_t kRawButton = 0x00, kRawAcc = 0x02, kRawObj = 0x08, kRawDev = 0x28, kRawErr = 0x29,
                   kRawMpStat = 0x36, kRawMpPitch = 0x38, kRawMpYaw = 0x3A, kRawMpRoll = 0x3C, kRawFmt = 0x3E;

constexpr uint8_t kDevCore = 0, kDevFreestyle = 1, kDevMpls = 5, kDevMplsFreestyle = 6;
constexpr uint8_t kFmtCoreAccDpd = 2, kFmtFreestyleAccDpd = 5, kFmtMpls = 0x10;
// Nunchuk part of KPADStatus.ex_status, as in hle/input/kpad.cpp.
constexpr uint32_t kFsStick = 0x60, kFsAcc = 0x68, kFsAccValue = 0x74;
constexpr int32_t kKpadErrNone = 0, kKpadErrNoController = -2;
}  // namespace guest

// WPAD_BUTTON_* (core remote)
enum : uint32_t {
    kBtnLeft = 0x0001, kBtnRight = 0x0002, kBtnDown = 0x0004, kBtnUp = 0x0008, kBtnPlus = 0x0010,
    kBtn2 = 0x0100, kBtn1 = 0x0200, kBtnB = 0x0400, kBtnA = 0x0800, kBtnMinus = 0x1000, kBtnHome = 0x8000,
};

// ------------------------------------------------------------------------------------------------ bindings
// First pass: fixed defaults, printed at startup. (Config.toml remapping comes with the settings page.)
struct KeyBinding { SDL_Scancode key; uint32_t button; };
constexpr std::array<KeyBinding, 19> kKeyBindings = {{
    {SDL_SCANCODE_Z, kBtnA},        {SDL_SCANCODE_X, kBtnB},
    {SDL_SCANCODE_1, kBtn1},        {SDL_SCANCODE_2, kBtn2},
    {SDL_SCANCODE_RETURN, kBtnPlus}, {SDL_SCANCODE_EQUALS, kBtnPlus},
    {SDL_SCANCODE_MINUS, kBtnMinus}, {SDL_SCANCODE_BACKSPACE, kBtnMinus},
    {SDL_SCANCODE_H, kBtnHome},
    {SDL_SCANCODE_Q, kBtnMinus},   {SDL_SCANCODE_E, kBtnPlus},
    {SDL_SCANCODE_UP, kBtnUp},      {SDL_SCANCODE_DOWN, kBtnDown},
    {SDL_SCANCODE_LEFT, kBtnLeft},  {SDL_SCANCODE_RIGHT, kBtnRight},
    {SDL_SCANCODE_W, kBtnUp},       {SDL_SCANCODE_S, kBtnDown},
    {SDL_SCANCODE_A, kBtnLeft},     {SDL_SCANCODE_D, kBtnRight},
}};
constexpr SDL_Scancode kKeyShake = SDL_SCANCODE_SPACE;
constexpr SDL_Scancode kKeyTilt = SDL_SCANCODE_LSHIFT;
constexpr SDL_Scancode kKeyRecenter = SDL_SCANCODE_R;
// Mouse: left = A, right = B, middle = Tilt (same as Left Shift), wheel = roll.

// ------------------------------------------------------------------------------------------------ tuning
constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;
constexpr double kSampleHz = 200.0;              // Wii Remote report rate KPAD sees
constexpr double kHalfFovX = 20.0 * kDeg;        // yaw that takes the pointer to the screen edge
constexpr double kHalfFovY = 15.0 * kDeg;
constexpr double kTiltDegPerPixel = 0.35;        // mouse sensitivity while tilting
constexpr double kRollDegPerWheelStep = 12.0;
constexpr double kMaxPitch = 85.0 * kDeg;
constexpr double kReturnTau = 0.08;              // seconds; ease back to the mouse pointer after a tilt
constexpr double kShakeHz = 6.0;
constexpr double kShakeG = 2.6;
constexpr double kLeverM = 0.12;                 // wrist -> accelerometer distance for motion acceleration
constexpr double kGravity = 9.81;
constexpr double kMplsUnitRadPerSec = 2.0 * kPi; // KPAD mpls/angle: 1.0 = one revolution (per second)
constexpr float kDist = 1.5f;                     // metres to the sensor bar
constexpr double kSwingRate = 10.0;       // rad/s quick-swing yaw/pitch rate (J/L/I/K)
constexpr double kSwingYawMax = 0.95;     // rad bounded swing excursion
constexpr double kSwingPitchMax = 0.75;   // rad
constexpr double kSwingRampTau = 0.035;   // seconds to ramp swing velocity up
constexpr double kSwingReturnTau = 0.08;  // seconds easing a swing back to rest

// Sign conventions of KPAD's MotionPlus output relative to our remote frame (X right, Y up out of the button
// face, Z towards the player; the remote points along -Z). Overridable with RESORT_MPLS_SIGNS="sx,sy,sz" and
// RESORT_MPLS_DIRSIGN=±1 while we confirm them against the game.
struct Conventions { double gyro[3] = {1, 1, 1}; double dir = 1; };

// ------------------------------------------------------------------------------------------------ math
using Vec3 = ResortMotion::Vec;
struct Mat3 { double m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}; };

Vec3 Cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
double Len(Vec3 a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }

Mat3 Mul(const Mat3& a, const Mat3& b) {
    Mat3 r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            r.m[i][j] = 0;
            for (int k = 0; k < 3; ++k) r.m[i][j] += a.m[i][k] * b.m[k][j];
        }
    return r;
}
Mat3 Transpose(const Mat3& a) {
    Mat3 r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r.m[i][j] = a.m[j][i];
    return r;
}
Vec3 Apply(const Mat3& a, Vec3 v) {
    return {a.m[0][0] * v.x + a.m[0][1] * v.y + a.m[0][2] * v.z, a.m[1][0] * v.x + a.m[1][1] * v.y + a.m[1][2] * v.z,
            a.m[2][0] * v.x + a.m[2][1] * v.y + a.m[2][2] * v.z};
}
Vec3 Column(const Mat3& a, int c) { return {a.m[0][c], a.m[1][c], a.m[2][c]}; }
// Our simulation uses X right, Y out of the button face, Z toward the
// player. KPAD's Wii Remote frame uses X left, Y toward the player, Z out of
// the button face. This is a proper basis rotation, not three unrelated signs.
Vec3 ToWii(Vec3 v) { return {-v.x, v.z, v.y}; }
Vec3 WiiDir(const Mat3& r, int axis) {
    if (axis == 0) return ToWii(Column(r, 0) * -1.0);
    return ToWii(Column(r, axis == 1 ? 2 : 1));
}
Mat3 RotX(double t) { Mat3 r; r.m[1][1] = std::cos(t); r.m[1][2] = -std::sin(t); r.m[2][1] = std::sin(t); r.m[2][2] = std::cos(t); return r; }
Mat3 RotY(double t) { Mat3 r; r.m[0][0] = std::cos(t); r.m[0][2] = std::sin(t); r.m[2][0] = -std::sin(t); r.m[2][2] = std::cos(t); return r; }
Mat3 RotZ(double t) { Mat3 r; r.m[0][0] = std::cos(t); r.m[0][1] = -std::sin(t); r.m[1][0] = std::sin(t); r.m[1][1] = std::cos(t); return r; }

// Remote -> world rotation from aim angles: yaw right+, pitch up+, roll right (clockwise as seen by the player)+.
Mat3 Orientation(double yaw, double pitch, double roll) { return Mul(Mul(RotY(-yaw), RotX(pitch)), RotZ(-roll)); }

// Body-frame angular velocity (rad/s) that takes `a` to `b` in `dt` seconds.
Vec3 AngularVelocity(const Mat3& a, const Mat3& b, double dt) {
    const Mat3 d = Mul(Transpose(a), b);
    Vec3 w{(d.m[2][1] - d.m[1][2]) * 0.5, (d.m[0][2] - d.m[2][0]) * 0.5, (d.m[1][0] - d.m[0][1]) * 0.5};
    const double s = Len(w);
    if (s > 1e-9) {
        const double c = std::clamp((d.m[0][0] + d.m[1][1] + d.m[2][2] - 1.0) * 0.5, -1.0, 1.0);
        w = w * (std::atan2(s, c) / s);
    }
    return w * (1.0 / dt);
}

// ------------------------------------------------------------------------------------------------ state
struct Sample {
    uint32_t hold = 0;
    Mat3 R;                 // remote -> world
    Vec3 gyro;              // body rad/s
    Vec3 angle;
    double dt = 0.005;
    std::array<uint32_t,15> mpls{};
    bool sdkMpls = false;
    Vec3 acc;               // KPAD acc (g, "gravity direction" convention: (0,-1,0) at rest)
    double posX = 0, posY = 0;
    bool pointerValid = false;
    double roll = 0;
    double stickX = 0, stickY = 0;  // Nunchuk
    Vec3 nunchukAcc{0.0, -1.0, 0.0};
};

struct Remote {
    bool announced = false;
    Conventions conv;
    // aim
    double yaw = 0, pitch = 0, roll = 0;
    bool tilting = false;
    double easeLeft = 0;         // seconds of easing back to the mouse after a tilt
    double wheelSteps = 0;
    // time
    std::chrono::steady_clock::time_point lastRead{};
    double simTime = 0;          // seconds of simulated remote time
    double shakeStart = -1;
    // derived history
    Sample last;
    Mat3 prevR;
    Vec3 prevGyro;
    Vec3 angle;                  // integrated, KPAD units
    uint32_t prevHold = 0;
    double prevPosX = 0, prevPosY = 0, prevDist = kDist;
    // newest-first ring of generated samples for the raw copy
    std::array<Sample, 16> recent{};
    std::unordered_map<uint32_t, uint32_t> prevHoldByBuffer;   // KPAD reader buffer -> hold it last saw
    bool log = false;
    uint32_t recentCount = 0;
    SDL_JoystickID activeGamepad = 0;
    SDL_JoystickID sensorEnabledFor = 0;
    SDL_JoystickID accelEnabledFor = 0;
    struct SensorReport { uint64_t time; Vec3 gyro,acc; };
    std::deque<SensorReport> sensors;
    Vec3 sensorAcc{0,-1,0};
    ResortMotion::Quaternion pointerPose;
    ResortMotion::Bias bias;
    uint64_t sensorTime = 0;
    double binTime = 0;
    Vec3 binGyro;
    bool recenterHeld = false;
    bool openxrActive = false;
    bool openxrAnnounced = false;
    bool openxrHasRefYaw = false;
    Mat3 golfFrozenR{};          // Golf: the remote orientation held still (StepOpenXR, scene 14)
    bool golfFrozenValid = false;
    double openxrRefYaw = 0.0;
    bool mouseReleasedByUser = false;
    int bowlGrace = 0;             // Bowling B-hold grace reads (was function-local static in StepOpenXR)
    bool calibratingPrev = false;  // last MotionPlus calibration state (was function-local static)
    int stepFrame = -1;
    uint64_t batch = 0;
    std::unordered_map<uint32_t,uint64_t> readerBatch;
    // Keyboard/mouse virtual MotionPlus pose (netplay publishing + offline swings).
    double kbSwingYaw = 0, kbSwingPitch = 0, kbSwingYawVel = 0, kbSwingPitchVel = 0;
    double kbTime = 0, kbShakeStart = -1;
    Vec3 kbPrevGyro{};
    bool kbTilting = false;
    double kbLastMouseX = 0, kbLastMouseY = 0;
    bool kbLastMouseValid = false;
    SDL_Window* kbLastMouseWindow = nullptr;
};

// One remote per WPAD channel (0..3). Offline/netplay-off only channel 0 is ever
// bound (see VirtualRemoteActive), which preserves the old singleton behaviour.
std::array<Remote, 4> g_remotes{};
Remote* g_currentRemote = &g_remotes[0];
uint32_t g_currentChan = 0;
Remote& CurrentRemote() { return *g_currentRemote; }
uint32_t CurrentChannel() { return g_currentChan; }
struct RemoteScope {
    Remote* previousRemote;
    uint32_t previousChan;
    RemoteScope(Remote& remote, uint32_t chan)
        : previousRemote(g_currentRemote), previousChan(g_currentChan) {
        g_currentRemote = &remote;
        g_currentChan = chan;
    }
    ~RemoteScope() {
        g_currentRemote = previousRemote;
        g_currentChan = previousChan;
    }
};
void LoadConventions() {
    if (const char* s = std::getenv("RESORT_MPLS_SIGNS")) {
        double a = 1, b = 1, c = 1;
        if (std::sscanf(s, "%lf,%lf,%lf", &a, &b, &c) == 3) CurrentRemote().conv.gyro[0] = a, CurrentRemote().conv.gyro[1] = b, CurrentRemote().conv.gyro[2] = c;
    }
    if (const char* s = std::getenv("RESORT_MPLS_DIRSIGN")) CurrentRemote().conv.dir = std::atof(s) < 0 ? -1 : 1;
}

void Announce() {
    if (CurrentRemote().announced) return;
    CurrentRemote().announced = true;
    LoadConventions();
    CurrentRemote().log = std::getenv("RESORT_WIIMOTE_LOG") != nullptr;
#if defined(__ANDROID__)
    if (!CurrentRemote().log) {
        char logProp[PROP_VALUE_MAX]{};
        CurrentRemote().log = __system_property_get("debug.wiicompiled.wiimotelog", logProp) > 0 &&
                              logProp[0] == '1';
    }
#endif
    std::fprintf(stderr,
                 "[wiimote] virtual Wii Remote + MotionPlus on channel %u (keyboard/mouse or DualSense)\n"
                 "[wiimote]   pointer: mouse | A: left click / Z | B: right click / X | 1 / 2: 1 / 2\n"
                 "[wiimote]   +: Enter / = | -: Backspace / - | Home: H | D-pad: arrows / WASD\n"
                 "[wiimote]   tilt (MotionPlus): hold Left Shift + mouse, wheel rolls | shake: Space\n"
                 "[wiimote]   C: A+B | J/L/I/K: swing | WASD: stick/D-pad | Q/E: -/+ | R: recenter\n"
                 "[wiimote]   netplay 2-window: mouse free between windows unless Left Shift held (tilt)\n",
                 g_currentChan);
}

SDL_Gamepad* DualSenseGamepad() {
    const int32_t index = PADGetIndexForPort(0);
    if (index < 0) return nullptr;
    SDL_Gamepad* pad = PADGetSDLGamepadForIndex(static_cast<uint32_t>(index));
    return pad && SDL_GetGamepadType(pad) == SDL_GAMEPAD_TYPE_PS5 &&
                   SDL_GamepadHasSensor(pad, SDL_SENSOR_GYRO) ? pad : nullptr;
}

bool OpenXRWiiRemoteActive(mkw::vr::OpenXRWiiRemoteSample* out = nullptr);

bool VirtualRemoteActive(uint32_t chan) {
    if (chan >= 4) return false;
    if (mkw::netplay::IsNetplayEnabled()) return mkw::netplay::IsActiveSlot(chan);
    // OpenXR Touch controllers or a virtual remote stand in on channel 0 unless a non-VR BT remote is active.
    return chan == 0 && (OpenXRWiiRemoteActive() || !WiiRemoteInput::IsRemoteChannel(0));
}

uint8_t RequestedMplsMode(uint32_t chan) {
    return Memory::Read8(guest::kKpadStateBase + chan * guest::kKpadStateStride + guest::kKpadMplsRequestedMode);
}

// The virtual remote has a Nunchuk while the game asks for one, and always in the sports that need it: Power Cruising (5),
// Archery (6) and Cycling (16).
bool NunchukAttached() {
    const int scene = mkw::vr::WsrVRCurrentSceneId();
    return mkw::vr::WsrVRGameWantsNunchuk() || scene == 5 || scene == 6 || scene == 16;
}

// The game's MotionPlus calibration ("Place the Wii Remote on a level surface and keep it still") is running on channel
// 0. It ends after 40 samples in a row whose rates differ by at most 0.0002 (0x80277FC0), which no hand can do.
// Controller list 0x801C4AB8: count +0x18, array +0x1C; the controller's MotionPlus object is at +0x1150, with +0x0C
// connected, +0x14 a MotionPlus found and +0x3E calibrating (set by 0x80284D58, cleared by 0x80285164).
bool MplsCalibrating(uint32_t chan) {
    const uint32_t list = Memory::Read32(0x806F50A8u);
    if (list == 0u || !Memory::Contains(list, 0x20u)) return false;
    const uint32_t count = Memory::Read32(list + 0x18u);
    if (count == 0u || chan >= count) return false;
    const uint32_t array = Memory::Read32(list + 0x1Cu);
    const uint32_t controller =
        array != 0u && Memory::Contains(array + chan * 4u, 4u) ? Memory::Read32(array + chan * 4u) : 0u;
    if (controller == 0u || !Memory::Contains(controller, 0x1154u)) return false;
    const uint32_t mpls = Memory::Read32(controller + 0x1150u);
    return mpls != 0u && Memory::Contains(mpls, 0x48u) && Memory::Read8(mpls + 0x0Cu) != 0u &&
           Memory::Read8(mpls + 0x14u) != 0u && Memory::Read8(mpls + 0x3Eu) != 0u;
}

// Power Cruising, Canoeing, the planes and Cycling get the MotionPlus axes in the game's own order. The other
// sports get Y and Z exchanged (WiiDir), which swaps roll and yaw; they were tuned in a headset that way.
bool OwnMplsAxes() {
    const int scene = mkw::vr::WsrVRCurrentSceneId();
    return scene == 5 || scene == 10 || scene == 13 || scene == 16;
}

uint8_t VirtualDevice(bool mpls) {
    const bool nunchuk = NunchukAttached();
    return mpls ? (nunchuk ? guest::kDevMplsFreestyle : guest::kDevMpls)
                : (nunchuk ? guest::kDevFreestyle : guest::kDevCore);
}

uint8_t VirtualFormat(bool mpls) {
    return mpls ? guest::kFmtMpls : NunchukAttached() ? guest::kFmtFreestyleAccDpd : guest::kFmtCoreAccDpd;
}

// ------------------------------------------------------------------------------------------------ host input
struct HostInput {
    bool focused = false;
    bool controller = false;
    uint32_t hold = 0;
    bool tilt = false, shake = false, recenter = false;
    Vec3 gyro;
    Vec3 acc;
    bool accValid = false;
    double mouseX = 0, mouseY = 0;   // -1..1, +y down
    double relX = 0, relY = 0;
    double stickX = 0, stickY = 0;  // WASD / left stick, -1..1 (+y up)
    int swingYawDir = 0, swingPitchDir = 0;  // J/L yaw, K/I pitch quick swings (-1..1)
    double wheelSteps = 0;                   // wheel steps consumed by this read
    SDL_Window* window = nullptr;
    int w = 1, h = 1;
    int vpX = 0, vpY = 0, vpW = 1, vpH = 1;
};

// CLI automation hook for the desktop player (no window focus involved): when RESORT_SYNTH_INPUT names a readable
// text file, its key=value tokens replace the keyboard/mouse state so a test runner can drive menus, pointers and
// gestures independently of which window has OS focus. Rewrite the file to change the state; an empty file, a
// missing file or `active=0` falls back to the normal SDL input.
//   hold=a+b          buttons: a b 1 2 plus minus home up down left right (or a numeric mask, 0x..)
//   mouse=0.5,-0.25   IR pointer, -1..1 (+y down), the same units as the mouse pointer
//   stick=0,0         Nunchuk stick, -1..1 (+y up)
//   swing=1,0         quick MotionPlus swings: yaw direction (J/L) and pitch direction (K/I), each -1..1
//   tilt=0 shake=0 recenter=0 wheel=0
bool ReadSynthHostFile(HostInput& out) {
    static const std::string path = [] {
        const char* env = std::getenv("RESORT_SYNTH_INPUT");
        return env != nullptr ? std::string(env) : std::string();
    }();
    if (path.empty()) return false;
    static HostInput s_latched{};
    static bool s_hasLatched = false;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        if (s_hasLatched) {
            out = s_latched;
            return true;
        }
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    HostInput in;
    in.focused = true;
    bool active = false;
    bool explicitOff = false;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n' || text[i] == ';')) ++i;
        std::size_t j = i;
        while (j < text.size() && text[j] != ' ' && text[j] != '\t' && text[j] != '\r' && text[j] != '\n' && text[j] != ';') ++j;
        if (j == i) break;
        const std::string token = text.substr(i, j - i);
        i = j;
        const std::size_t eq = token.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = token.substr(0, eq);
        const std::string value = token.substr(eq + 1);
        if (key == "active") {
            if (value == "0" || value == "false") {
                explicitOff = true;
                s_hasLatched = false;
                return false;
            }
            active = true;
        } else if (key == "hold") {
            active = true;
            in.hold = 0;
            std::size_t p = 0;
            while (p <= value.size()) {
                std::size_t q = value.find('+', p);
                if (q == std::string::npos) q = value.size();
                const std::string name = value.substr(p, q - p);
                uint32_t bit = 0;
                if (name == "a") bit = kBtnA;
                else if (name == "b") bit = kBtnB;
                else if (name == "1") bit = kBtn1;
                else if (name == "2") bit = kBtn2;
                else if (name == "plus" || name == "+") bit = kBtnPlus;
                else if (name == "minus" || name == "-") bit = kBtnMinus;
                else if (name == "home") bit = kBtnHome;
                else if (name == "up") bit = kBtnUp;
                else if (name == "down") bit = kBtnDown;
                else if (name == "left") bit = kBtnLeft;
                else if (name == "right") bit = kBtnRight;
                else if (!name.empty()) bit = static_cast<uint32_t>(std::strtoul(name.c_str(), nullptr, 0));
                in.hold |= bit;
                if (q == value.size()) break;
                p = q + 1;
            }
        } else if (key == "mouse") {
            double x = 0.0, y = 0.0;
            if (std::sscanf(value.c_str(), "%lf,%lf", &x, &y) == 2) {
                active = true;
                in.mouseX = std::clamp(x, -1.0, 1.0);
                in.mouseY = std::clamp(y, -1.0, 1.0);
            }
        } else if (key == "stick") {
            double x = 0.0, y = 0.0;
            if (std::sscanf(value.c_str(), "%lf,%lf", &x, &y) == 2) {
                active = true;
                in.stickX = std::clamp(x, -1.0, 1.0);
                in.stickY = std::clamp(y, -1.0, 1.0);
            }
        } else if (key == "swing") {
            int yaw = 0, pitch = 0;
            if (std::sscanf(value.c_str(), "%d,%d", &yaw, &pitch) == 2) {
                active = true;
                in.swingYawDir = std::clamp(yaw, -1, 1);
                in.swingPitchDir = std::clamp(pitch, -1, 1);
            }
        } else if (key == "tilt" || key == "shake" || key == "recenter") {
            active = true;
            const bool on = std::atoi(value.c_str()) != 0;
            if (key == "tilt") in.tilt = on;
            else if (key == "shake") in.shake = on;
            else in.recenter = on;
        } else if (key == "wheel") {
            active = true;
            in.wheelSteps = std::atof(value.c_str());
        }
    }
    if (!active) {
        if (!explicitOff && s_hasLatched) {
            out = s_latched;
            return true;
        }
        return false;
    }
    s_latched = in;
    s_hasLatched = true;
    out = in;
    return true;
}

HostInput ReadHost() {
    {
        HostInput synth;
        if (ReadSynthHostFile(synth)) return synth;
    }
    HostInput in;
    in.window = SDL_GetKeyboardFocus();
    if (!in.window) in.window = SDL_GetMouseFocus();  // 2-window netplay: hover-point before click
    in.focused = in.window != nullptr && !InputBindings::InputBlocked();
    SDL_Gamepad* pad = DualSenseGamepad();
    const SDL_JoystickID padId = pad ? SDL_GetGamepadID(pad) : 0;
    if (padId != CurrentRemote().activeGamepad) {
        CurrentRemote().activeGamepad = padId;
        CurrentRemote().yaw = CurrentRemote().pitch = CurrentRemote().roll = 0;
        CurrentRemote().prevR = Mat3{};
        CurrentRemote().prevGyro = {};
        CurrentRemote().angle = {};
        CurrentRemote().easeLeft = 0;
        CurrentRemote().tilting = false;
        CurrentRemote().wheelSteps = 0;
        CurrentRemote().sensors.clear();
        CurrentRemote().sensorTime = 0;
        CurrentRemote().binTime = 0;
        CurrentRemote().binGyro = {};
        CurrentRemote().pointerPose = {};
        CurrentRemote().bias = {};
        CurrentRemote().recenterHeld = false;
        if (in.window) SDL_SetWindowRelativeMouseMode(in.window, false);
    }
    if (pad && !in.focused) {
        in.controller=true;
        CurrentRemote().sensors.clear();CurrentRemote().sensorTime=0;
        CurrentRemote().binTime=0;CurrentRemote().binGyro={};
        return in;
    }
    if (pad && in.focused) {
        in.controller = true;
        if (CurrentRemote().sensorEnabledFor != padId && SDL_SetGamepadSensorEnabled(pad, SDL_SENSOR_GYRO, true)) {
            CurrentRemote().sensorEnabledFor = padId;
        }
        float gyro[3]{};
        if (SDL_GamepadSensorEnabled(pad, SDL_SENSOR_GYRO) &&
            SDL_GetGamepadSensorData(pad, SDL_SENSOR_GYRO, gyro, 3) &&
            std::isfinite(gyro[0]) && std::isfinite(gyro[1]) && std::isfinite(gyro[2]) &&
            std::max({std::fabs(gyro[0]), std::fabs(gyro[1]), std::fabs(gyro[2])}) < 30.0f) {
            const auto deadzone = [](float value) {
                const float mag = std::fabs(value);
                return mag < 0.025f ? 0.0 : static_cast<double>(std::copysign(mag - 0.025f, value));
            };
            in.gyro = {deadzone(gyro[0]), deadzone(gyro[1]), deadzone(gyro[2])};
        }
        if (SDL_GamepadHasSensor(pad, SDL_SENSOR_ACCEL)) {
            if (CurrentRemote().accelEnabledFor != padId && SDL_SetGamepadSensorEnabled(pad, SDL_SENSOR_ACCEL, true)) {
                CurrentRemote().accelEnabledFor = padId;
            }
            float acc[3]{};
            if (SDL_GetGamepadSensorData(pad, SDL_SENSOR_ACCEL, acc, 3) &&
                std::isfinite(acc[0]) && std::isfinite(acc[1]) && std::isfinite(acc[2])) {
                // SDL sensor axes are fixed to the pad, irrespective of tilt.
                // Map support force directly to KPAD; do not subtract a
                // baseline gravity vector or add simulated wrist acceleration.
                in.acc = ResortMotion::kpadAccel({acc[0], acc[1], acc[2]});
                in.accValid = Len(in.acc) > 0.2 && Len(in.acc) < 5.0;
            }
        }
        const auto button = [&](SDL_GamepadButton b) { return SDL_GetGamepadButton(pad, b); };
        if (button(SDL_GAMEPAD_BUTTON_SOUTH)) in.hold |= kBtnA;
        if (button(SDL_GAMEPAD_BUTTON_EAST) ||
            SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 10000) in.hold |= kBtnB;
        if (button(SDL_GAMEPAD_BUTTON_WEST)) in.hold |= kBtn1;
        if (button(SDL_GAMEPAD_BUTTON_NORTH)) in.hold |= kBtn2;
        if (button(SDL_GAMEPAD_BUTTON_START)) in.hold |= kBtnPlus;
        if (button(SDL_GAMEPAD_BUTTON_BACK)) in.hold |= kBtnMinus;
        if (button(SDL_GAMEPAD_BUTTON_GUIDE)) in.hold |= kBtnHome;
        if (button(SDL_GAMEPAD_BUTTON_DPAD_UP)) in.hold |= kBtnUp;
        if (button(SDL_GAMEPAD_BUTTON_DPAD_DOWN)) in.hold |= kBtnDown;
        if (button(SDL_GAMEPAD_BUTTON_DPAD_LEFT)) in.hold |= kBtnLeft;
        if (button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) in.hold |= kBtnRight;
        const float axisX = static_cast<float>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX)) / 32767.0f;
        const float axisY = static_cast<float>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY)) / 32767.0f;
        in.stickX = std::fabs(axisX) > 0.15f ? axisX : 0.0;
        in.stickY = std::fabs(axisY) > 0.15f ? -axisY : 0.0;
        in.shake = button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        in.recenter = button(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
        return in;
    }
    float mx = 0, my = 0;
    const SDL_MouseButtonFlags mouse = SDL_GetMouseState(&mx, &my);
    float rx = 0, ry = 0;
    SDL_GetRelativeMouseState(&rx, &ry);
    in.wheelSteps = CurrentRemote().wheelSteps;
    CurrentRemote().wheelSteps = 0;
    if (!in.focused) {
        CurrentRemote().kbLastMouseValid = false;
        return in;
    }
    SDL_GetWindowSize(in.window, &in.w, &in.h);
    ResortWiimote::ComputePointerViewportRect(in.w, in.h, in.vpX, in.vpY, in.vpW, in.vpH);
    in.mouseX = std::clamp(2.0 * (mx - in.vpX) / std::max(1, in.vpW) - 1.0, -1.0, 1.0);
    in.mouseY = std::clamp(2.0 * (my - in.vpY) / std::max(1, in.vpH) - 1.0, -1.0, 1.0);
    // Relative deltas: SDL's relative state while the window is grabbed (offline
    // tilt), else the absolute-position delta so netplay tilting works ungrabbed.
    if (CurrentRemote().tilting) {
        in.relX = rx;
        in.relY = ry;
        CurrentRemote().kbLastMouseValid = false;
    } else {
        if (CurrentRemote().kbLastMouseValid && CurrentRemote().kbLastMouseWindow == in.window) {
            in.relX = mx - CurrentRemote().kbLastMouseX;
            in.relY = my - CurrentRemote().kbLastMouseY;
        }
        CurrentRemote().kbLastMouseX = mx;
        CurrentRemote().kbLastMouseY = my;
        CurrentRemote().kbLastMouseWindow = in.window;
        CurrentRemote().kbLastMouseValid = true;
    }
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    auto down = [&](SDL_Scancode s) { return keys && s < count && keys[s]; };
    for (const auto& b : kKeyBindings)
        if (down(b.key)) in.hold |= b.button;
    if (mouse & SDL_BUTTON_LMASK) in.hold |= kBtnA;
    if (mouse & SDL_BUTTON_RMASK) in.hold |= kBtnB;
    if (down(SDL_SCANCODE_C)) in.hold |= kBtnA | kBtnB;  // C: A+B simultaneous combo
    in.stickX = (down(SDL_SCANCODE_D) ? 1.0 : 0.0) - (down(SDL_SCANCODE_A) ? 1.0 : 0.0);
    in.stickY = (down(SDL_SCANCODE_W) ? 1.0 : 0.0) - (down(SDL_SCANCODE_S) ? 1.0 : 0.0);
    in.swingYawDir = (down(SDL_SCANCODE_L) ? 1 : 0) - (down(SDL_SCANCODE_J) ? 1 : 0);
    in.swingPitchDir = (down(SDL_SCANCODE_I) ? 1 : 0) - (down(SDL_SCANCODE_K) ? 1 : 0);
    in.tilt = down(kKeyTilt) || (mouse & SDL_BUTTON_MMASK);
    in.shake = down(kKeyShake);
    in.recenter = down(kKeyRecenter);
    return in;
}

bool OpenXRWiiRemoteActive(mkw::vr::OpenXRWiiRemoteSample* out) {
    if (InputBindings::InputBlocked()) return false;
    mkw::vr::OpenXRWiiRemoteSample sample{};
    if (!mkw::vr::OpenXRReadWiiRemote(sample)) return false;
    if (out != nullptr) *out = sample;
    return true;
}

Mat3 Mat3FromQuat(const std::array<float, 4>& q) {
    double x = q[0], y = q[1], z = q[2], w = q[3];
    const double normSq = x * x + y * y + z * z + w * w;
    if (!std::isfinite(normSq) || normSq <= 1e-12) return Mat3{};
    const double invNorm = 1.0 / std::sqrt(normSq);
    x *= invNorm;
    y *= invNorm;
    z *= invNorm;
    w *= invNorm;
    Mat3 r;
    const double xx = x * x, yy = y * y, zz = z * z;
    const double xy = x * y, xz = x * z, yz = y * z;
    const double wx = w * x, wy = w * y, wz = w * z;
    r.m[0][0] = 1.0 - 2.0 * (yy + zz);
    r.m[0][1] = 2.0 * (xy - wz);
    r.m[0][2] = 2.0 * (xz + wy);
    r.m[1][0] = 2.0 * (xy + wz);
    r.m[1][1] = 1.0 - 2.0 * (xx + zz);
    r.m[1][2] = 2.0 * (yz - wx);
    r.m[2][0] = 2.0 * (xz - wy);
    r.m[2][1] = 2.0 * (yz + wx);
    r.m[2][2] = 1.0 - 2.0 * (xx + yy);
    return r;
}

// Inverse of Mat3FromQuat ([x,y,z,w] -> matrix above): robust branch by largest
// diagonal, normalised, canonical w >= 0. Matrix round-trips through
// Mat3FromQuat for every finite rotation.
std::array<float, 4> QuatFromMat3(const Mat3& r) {
    double x = 0.0, y = 0.0, z = 0.0, w = 1.0;
    const double trace = r.m[0][0] + r.m[1][1] + r.m[2][2];
    if (trace > 0.0) {
        const double s = std::sqrt(trace + 1.0) * 2.0;
        w = 0.25 * s;
        x = (r.m[2][1] - r.m[1][2]) / s;
        y = (r.m[0][2] - r.m[2][0]) / s;
        z = (r.m[1][0] - r.m[0][1]) / s;
    } else if (r.m[0][0] > r.m[1][1] && r.m[0][0] > r.m[2][2]) {
        const double s = std::sqrt(1.0 + r.m[0][0] - r.m[1][1] - r.m[2][2]) * 2.0;
        w = (r.m[2][1] - r.m[1][2]) / s;
        x = 0.25 * s;
        y = (r.m[0][1] + r.m[1][0]) / s;
        z = (r.m[0][2] + r.m[2][0]) / s;
    } else if (r.m[1][1] > r.m[2][2]) {
        const double s = std::sqrt(1.0 + r.m[1][1] - r.m[0][0] - r.m[2][2]) * 2.0;
        w = (r.m[0][2] - r.m[2][0]) / s;
        x = (r.m[0][1] + r.m[1][0]) / s;
        y = 0.25 * s;
        z = (r.m[1][2] + r.m[2][1]) / s;
    } else {
        const double s = std::sqrt(1.0 + r.m[2][2] - r.m[0][0] - r.m[1][1]) * 2.0;
        w = (r.m[1][0] - r.m[0][1]) / s;
        x = (r.m[0][2] + r.m[2][0]) / s;
        y = (r.m[1][2] + r.m[2][1]) / s;
        z = 0.25 * s;
    }
    const double norm = std::sqrt(x * x + y * y + z * z + w * w);
    if (!std::isfinite(norm) || norm <= 1e-12) return {0.0f, 0.0f, 0.0f, 1.0f};
    x /= norm; y /= norm; z /= norm; w /= norm;
    if (w < 0.0) { x = -x; y = -y; z = -z; w = -w; }
    return {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z), static_cast<float>(w)};
}

// One axis of a quick swing: velocity ramps to +/-kSwingRate while held, the
// offset is bounded, and on release it eases back to rest (slowly enough that
// the return does not read as a counter-swing).
void UpdateSwingOffset(double& offset, double& vel, int dir, double maxVel, double maxOffset, double dt) {
    if (dir != 0) {
        const double target = static_cast<double>(dir) * maxVel;
        vel += (target - vel) * (1.0 - std::exp(-dt / kSwingRampTau));
        offset += vel * dt;
    } else {
        const double returnVel = std::clamp(-offset * 4.0, -0.5 * maxVel, 0.5 * maxVel);
        vel += (returnVel - vel) * (1.0 - std::exp(-dt / kSwingReturnTau));
        offset += vel * dt;
        if (std::fabs(offset) < 0.002 && std::fabs(vel) < 0.05) { offset = 0.0; vel = 0.0; }
    }
    if (offset > maxOffset) { offset = maxOffset; if (vel > 0.0) vel *= 0.2; }
    if (offset < -maxOffset) { offset = -maxOffset; if (vel < 0.0) vel *= 0.2; }
}

struct KbPose {
    Mat3 R;
    Vec3 gyro;
    Vec3 acc{0.0, -1.0, 0.0};
    double roll = 0.0;
};

// Advance the keyboard/mouse virtual pose by one frame: mouse aim base, Left
// Shift tilt deltas, wheel roll, J/L/I/K swing offsets, shake. Returns the
// Orientation() pose plus analytic body gyro and accelerometer (gravity +
// wrist lever/sensor impulse), mirroring StepFromHost's offline maths.
KbPose AdvanceKbVirtualPose(Remote& r, const HostInput& host, double dt) {
    dt = std::clamp(dt, 1.0 / 240.0, 0.1);
    const bool recentered = host.recenter;
    double startYaw = r.yaw, startPitch = r.pitch, startRoll = r.roll;
    if (recentered) {
        r.yaw = r.pitch = r.roll = 0.0;
        r.kbSwingYaw = r.kbSwingPitch = r.kbSwingYawVel = r.kbSwingPitchVel = 0.0;
        r.easeLeft = 0.0;
        startYaw = startPitch = startRoll = 0.0;
    }
    if (!recentered) r.roll += host.wheelSteps * kRollDegPerWheelStep * kDeg;

    const bool tilting = host.focused && host.tilt && !recentered;
    if (tilting) {
        r.kbTilting = true;
        r.yaw += std::clamp(host.relX, -400.0, 400.0) * kTiltDegPerPixel * kDeg;
        r.pitch -= std::clamp(host.relY, -400.0, 400.0) * kTiltDegPerPixel * kDeg;
    } else {
        if (r.kbTilting) { r.kbTilting = false; r.easeLeft = 0.25; }
        if (host.focused && !recentered) {
            const double targetYaw = std::atan(host.mouseX * std::tan(kHalfFovX));
            const double targetPitch = std::atan(-host.mouseY * std::tan(kHalfFovY));
            if (r.easeLeft > 0.0) {
                const double k = 1.0 - std::exp(-dt / kReturnTau);
                r.yaw += std::remainder(targetYaw - r.yaw, 2.0 * kPi) * k;
                r.pitch += (targetPitch - r.pitch) * k;
                r.easeLeft -= dt;
            } else {
                r.yaw = targetYaw;
                r.pitch = targetPitch;
            }
        }
    }
    if (recentered) r.easeLeft = 0.25;  // ease back to the mouse from next frame
    r.pitch = std::clamp(r.pitch, -kMaxPitch, kMaxPitch);
    r.yaw = std::remainder(r.yaw, 2.0 * kPi);
    r.roll = std::remainder(r.roll, 2.0 * kPi);

    UpdateSwingOffset(r.kbSwingYaw, r.kbSwingYawVel, host.swingYawDir, kSwingRate, kSwingYawMax, dt);
    UpdateSwingOffset(r.kbSwingPitch, r.kbSwingPitchVel, host.swingPitchDir, kSwingRate, kSwingPitchMax, dt);
    if (recentered) r.kbSwingYaw = r.kbSwingPitch = r.kbSwingYawVel = r.kbSwingPitchVel = 0.0;

    double yawRate = std::remainder(r.yaw - startYaw, 2.0 * kPi) / dt + r.kbSwingYawVel;
    double pitchRate = (r.pitch - startPitch) / dt + r.kbSwingPitchVel;
    const double rollRate = std::remainder(r.roll - startRoll, 2.0 * kPi) / dt;

    const double totalYaw = std::remainder(r.yaw + r.kbSwingYaw, 2.0 * kPi);
    const double totalPitch = std::clamp(r.pitch + r.kbSwingPitch, -kMaxPitch, kMaxPitch);
    const double totalRoll = r.roll;

    // Body gyro of Orientation(yaw,pitch,roll) = RotY(-yaw) RotX(pitch) RotZ(-roll):
    // pre-roll (pitchRate, -yawRate*cos(pitch), yawRate*sin(pitch)-rollRate).
    const double wy0 = -yawRate * std::cos(totalPitch);
    const double cr = std::cos(totalRoll), sr = std::sin(totalRoll);
    Vec3 gyro{cr * pitchRate - sr * wy0, sr * pitchRate + cr * wy0, yawRate * std::sin(totalPitch) - rollRate};
    if (recentered) gyro = {};
    gyro.x = std::clamp(gyro.x, -25.0, 25.0);
    gyro.y = std::clamp(gyro.y, -25.0, 25.0);
    gyro.z = std::clamp(gyro.z, -25.0, 25.0);
    if (!std::isfinite(gyro.x) || !std::isfinite(gyro.y) || !std::isfinite(gyro.z)) gyro = {};

    KbPose pose;
    pose.R = Orientation(totalYaw, totalPitch, totalRoll);
    pose.gyro = gyro;
    pose.roll = totalRoll;
    Vec3 acc = Apply(Transpose(pose.R), Vec3{0.0, -1.0, 0.0});
    if (!recentered) {
        const Vec3 alpha = (gyro - r.kbPrevGyro) * (1.0 / dt);
        const Vec3 lever{0.0, 0.0, -kLeverM};
        const Vec3 aLin = Cross(alpha, lever) + Cross(gyro, Cross(gyro, lever));
        acc = acc - aLin * (1.0 / kGravity);
    }
    r.kbTime += dt;
    if (host.shake && r.kbShakeStart < 0.0) r.kbShakeStart = r.kbTime;
    if (!host.shake) r.kbShakeStart = -1.0;
    if (r.kbShakeStart >= 0.0) {
        const double ph = 2.0 * kPi * kShakeHz * (r.kbTime - r.kbShakeStart);
        acc = acc + Vec3{0.0, kShakeG * std::sin(ph), 0.5 * kShakeG * std::sin(ph)};
    }
    const auto clampAcc = [](double v, double fallback) {
        return std::isfinite(v) ? std::clamp(v, -3.5, 3.5) : fallback;
    };
    acc.x = clampAcc(acc.x, 0.0);
    acc.y = clampAcc(acc.y, -1.0);
    acc.z = clampAcc(acc.z, 0.0);
    pose.acc = acc;
    r.kbPrevGyro = gyro;
    return pose;
}

// ------------------------------------------------------------------------------------------------ netplay input conversion
// Local capture -> NetPlayerInput (published so AdvanceDeterministicFrame can send it) and
// synchronized NetPlayerInput -> OpenXRWiiRemoteSample (fed to StepOpenXR for every slot,
// local and remote alike, so both peers step identical inputs).
void PublishLocalFromXr(const mkw::vr::OpenXRWiiRemoteSample& xr, uint32_t chan) {
    mkw::netplay::NetPlayerInput in{};
    in.frame = mkw::netplay::CurrentFrame();
    in.slot = static_cast<uint8_t>(chan);
    in.flags = mkw::netplay::kInputFlagValid | mkw::netplay::kInputFlagVrActive;
    if (xr.pointer_valid) in.flags |= mkw::netplay::kInputFlagPointerValid;
    if (xr.orientation_valid) in.flags |= mkw::netplay::kInputFlagOrientValid;
    if (xr.angular_velocity_valid) in.flags |= mkw::netplay::kInputFlagAngVelValid;
    if (xr.linear_velocity_valid) in.flags |= mkw::netplay::kInputFlagLinVelValid;
    in.hold = static_cast<uint16_t>(xr.hold & 0xFFFFu);
    if (xr.recenter) in.extra_buttons |= mkw::netplay::kExtraBtnRecenter;
    if (xr.right_grip) in.extra_buttons |= mkw::netplay::kExtraBtnRightGrip;
    if (xr.right_b) in.extra_buttons |= mkw::netplay::kExtraBtnRightB;
    if (xr.left_grip) in.extra_buttons |= mkw::netplay::kExtraBtnLeftGrip;
    if (xr.left_x) in.extra_buttons |= mkw::netplay::kExtraBtnLeftX;
    if (xr.left_menu) in.extra_buttons |= mkw::netplay::kExtraBtnLeftMenu;
    in.stick[0] = xr.stick[0]; in.stick[1] = xr.stick[1];
    in.right_stick[0] = xr.right_stick[0]; in.right_stick[1] = xr.right_stick[1];
    for (int i = 0; i < 3; ++i) {
        in.acc[i] = xr.acc[i];
        in.nunchuk_acc[i] = xr.nunchuk_acc[i];
        in.angular_velocity[i] = xr.angular_velocity[i];
        in.linear_velocity[i] = xr.linear_velocity[i];
    }
    for (int i = 0; i < 4; ++i) in.orientation[i] = xr.orientation[i];
    in.pointer[0] = xr.pointer[0]; in.pointer[1] = xr.pointer[1];
    in.horizon[0] = xr.horizon[0]; in.horizon[1] = xr.horizon[1];
    mkw::netplay::PublishLocalInput(in);
}

void PublishLocalFromHost(const HostInput& host, uint32_t chan, double dt) {
    if (chan >= 4) return;
    mkw::netplay::NetPlayerInput in{};
    in.frame = mkw::netplay::CurrentFrame();
    in.slot = static_cast<uint8_t>(chan);
    in.flags = mkw::netplay::kInputFlagValid;
    in.hold = static_cast<uint16_t>(host.hold & 0xFFFFu);
    if (host.recenter) in.extra_buttons |= mkw::netplay::kExtraBtnRecenter;
    in.stick[0] = static_cast<float>(std::clamp(host.stickX, -1.0, 1.0));
    in.stick[1] = static_cast<float>(std::clamp(host.stickY, -1.0, 1.0));
    if (host.controller) {
        in.flags |= mkw::netplay::kInputFlagAngVelValid;
        in.angular_velocity[0] = static_cast<float>(host.gyro.x);
        in.angular_velocity[1] = static_cast<float>(host.gyro.y);
        in.angular_velocity[2] = static_cast<float>(host.gyro.z);
        if (host.accValid) {
            in.acc[0] = static_cast<float>(host.acc.x);
            in.acc[1] = static_cast<float>(host.acc.y);
            in.acc[2] = static_cast<float>(host.acc.z);
        }
        in.nunchuk_acc[0] = in.acc[0]; in.nunchuk_acc[1] = in.acc[1]; in.nunchuk_acc[2] = in.acc[2];
    } else {
        // Full MotionPlus + Nunchuk publishing: virtual orientation (mouse aim +
        // Shift tilt + wheel roll + J/L/I/K swings), analytic gyro, gravity +
        // swing/shake accelerometer, WASD stick, horizon from roll.
        const KbPose pose = AdvanceKbVirtualPose(g_remotes[chan], host, dt);
        in.flags |= mkw::netplay::kInputFlagOrientValid | mkw::netplay::kInputFlagAngVelValid;
        const std::array<float, 4> q = QuatFromMat3(pose.R);
        for (int i = 0; i < 4; ++i) in.orientation[i] = q[static_cast<size_t>(i)];
        in.angular_velocity[0] = static_cast<float>(pose.gyro.x);
        in.angular_velocity[1] = static_cast<float>(pose.gyro.y);
        in.angular_velocity[2] = static_cast<float>(pose.gyro.z);
        in.acc[0] = static_cast<float>(pose.acc.x);
        in.acc[1] = static_cast<float>(pose.acc.y);
        in.acc[2] = static_cast<float>(pose.acc.z);
        in.nunchuk_acc[0] = in.acc[0]; in.nunchuk_acc[1] = in.acc[1]; in.nunchuk_acc[2] = in.acc[2];
        in.horizon[0] = static_cast<float>(std::cos(pose.roll));
        in.horizon[1] = static_cast<float>(-std::sin(pose.roll));
        if (host.focused) {
            in.flags |= mkw::netplay::kInputFlagPointerValid;
            in.pointer[0] = static_cast<float>(std::clamp(host.mouseX, -1.0, 1.0));
            in.pointer[1] = static_cast<float>(std::clamp(host.mouseY, -1.0, 1.0));
        }
    }
    mkw::netplay::PublishLocalInput(in);
}

mkw::vr::OpenXRWiiRemoteSample XrFromNet(const mkw::netplay::NetPlayerInput& in) {
    mkw::vr::OpenXRWiiRemoteSample xr{};
    xr.hold = in.hold;
    xr.stick = {in.stick[0], in.stick[1]};
    xr.right_stick = {in.right_stick[0], in.right_stick[1]};
    xr.acc = {in.acc[0], in.acc[1], in.acc[2]};
    xr.nunchuk_acc = {in.nunchuk_acc[0], in.nunchuk_acc[1], in.nunchuk_acc[2]};
    xr.orientation = {in.orientation[0], in.orientation[1], in.orientation[2], in.orientation[3]};
    xr.orientation_valid = (in.flags & mkw::netplay::kInputFlagOrientValid) != 0;
    xr.angular_velocity = {in.angular_velocity[0], in.angular_velocity[1], in.angular_velocity[2]};
    xr.angular_velocity_valid = (in.flags & mkw::netplay::kInputFlagAngVelValid) != 0;
    xr.linear_velocity = {in.linear_velocity[0], in.linear_velocity[1], in.linear_velocity[2]};
    xr.linear_velocity_valid = (in.flags & mkw::netplay::kInputFlagLinVelValid) != 0;
    xr.pointer_valid = (in.flags & mkw::netplay::kInputFlagPointerValid) != 0;
    xr.pointer = {in.pointer[0], in.pointer[1]};
    xr.horizon = {in.horizon[0], in.horizon[1]};
    xr.recenter = (in.extra_buttons & mkw::netplay::kExtraBtnRecenter) != 0;
    xr.right_grip = (in.extra_buttons & mkw::netplay::kExtraBtnRightGrip) != 0;
    xr.right_b = (in.extra_buttons & mkw::netplay::kExtraBtnRightB) != 0;
    xr.left_grip = (in.extra_buttons & mkw::netplay::kExtraBtnLeftGrip) != 0;
    xr.left_x = (in.extra_buttons & mkw::netplay::kExtraBtnLeftX) != 0;
    xr.left_menu = (in.extra_buttons & mkw::netplay::kExtraBtnLeftMenu) != 0;
    return xr;
}

uint32_t StepController(const HostInput& in, uint32_t chan);
uint32_t StepFromHost(uint32_t maxSamples, double dt, uint32_t chan, const HostInput& in);
void ProcessMotionPlus(Sample& s, uint32_t channel = 0);

uint32_t StepOpenXR(uint32_t maxSamples, const mkw::vr::OpenXRWiiRemoteSample& xr, double dt, uint32_t chan,
                     bool preservePublishedPose = false) {
    Remote& r = CurrentRemote();
    // Single-player headset/scene policy (WsrVR*) reads local headset state that
    // differs between peers. In netplay, disable asymmetric local-only mutations
    // inside StepOpenXR so both peers produce bit-identical KPAD state for every
    // channel 0..3; offline, channel 0 keeps full local policy.
    const bool netplay = mkw::netplay::IsNetplayEnabled();
    const bool localPolicy = !netplay && (chan == 0);
    if (!r.openxrActive) {
        r.openxrActive = true;
        if (r.tilting) {
            r.tilting = false;
            if (SDL_Window* win = SDL_GetKeyboardFocus()) SDL_SetWindowRelativeMouseMode(win, false);
        }
        r.prevR = Mat3{};
        r.prevGyro = {};
        r.angle = {};
        r.recenterHeld = false;
        r.openxrHasRefYaw = false;
        r.openxrRefYaw = 0.0;
        if (!r.openxrAnnounced) {
            r.openxrAnnounced = true;
            if (netplay) {
                std::fprintf(stderr,
                             "[wiimote] netplay synchronized Wii Remote + MotionPlus active on channel %u\n", chan);
            } else {
                std::fprintf(stderr,
                             "[wiimote] OpenXR 6DoF Touch Controllers active on channel %u (Direct 6DoF pose + velocity)\n", chan);
            }
        }
    }

    const int32_t sceneId = mkw::vr::WsrVRCurrentSceneId();
    // Golf: taking the club with both hands presses B and recentres the remote; A is held only while
    // the club head is at the ball (contact-gated swing, user 2026-12-14).
    const uint32_t golfAddress = (localPolicy && sceneId == 14) ? mkw::vr::WsrVRGolfAddressPulse() : 0u;
    const bool wantRecenter = xr.recenter || (sceneId >= 4 && xr.right_b) || (golfAddress & 4u) != 0u;
    Mat3 rawR = xr.orientation_valid ? Mat3FromQuat(xr.orientation) : r.prevR;
    // Golf contact-gated swing: while both hands hold the club, the remote is the right controller as
    // if fixed on the drawn club (wsr_vr_policy.cpp GolfClubStepLocked), so the game swings that club.
    float golfCorr[9];
    const bool golfVirtual =
        localPolicy && sceneId == 14 && xr.orientation_valid && mkw::vr::WsrVRGolfRemoteCorrection(golfCorr);
    if (golfVirtual) {
        Mat3 c;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) c.m[i][j] = golfCorr[i * 3 + j];
        rawR = Mul(rawR, c);
    }
    // (The Golf auto-recenter keeps the yaw reference: at address the controller points down and has
    // no usable horizontal heading.)
    if (!preservePublishedPose && sceneId != 4 && (!r.openxrHasRefYaw || (wantRecenter && !r.recenterHeld && (golfAddress & 4u) == 0u)) &&
        xr.orientation_valid) {
        const double fwdX = -rawR.m[0][2];
        const double fwdZ = -rawR.m[2][2];
        if (fwdX * fwdX + fwdZ * fwdZ > 1e-6) {
            r.openxrRefYaw = std::atan2(fwdX, -fwdZ);
            r.openxrHasRefYaw = true;
        }
    }
    if (wantRecenter && !r.recenterHeld) {
        r.angle = {};
        if (localPolicy && sceneId == 4) {
            mkw::vr::WsrVRRecenterSwordplayRig();
        }
        if (localPolicy && sceneId == 11) {
            mkw::vr::WsrVRPngResetHeight();
        }
        GuestInterruptCallbackContext call;
        call.get()->gpr[3] = chan;
        MKW_GUEST_FUNC(800CE180)(call.get());
    }
    r.recenterHeld = wantRecenter;

    uint32_t hold = xr.hold;
    // Table Tennis first person: the left stick walks the player (wsr_vr_policy.cpp), not the D-pad.
    if (sceneId != 4 && !(localPolicy && sceneId == 11 && mkw::vr::WsrVRPngFirstPersonActive()) &&
        !(localPolicy && mkw::vr::WsrVRBskFirstPersonActive())) {
        if (xr.stick[0] < -0.55f) hold |= kBtnLeft;
        if (xr.stick[0] > 0.55f) hold |= kBtnRight;
        if (xr.stick[1] > 0.55f) hold |= kBtnUp;
        if (xr.stick[1] < -0.55f) hold |= kBtnDown;
    }

    if (sceneId == 4 || sceneId == 7 || sceneId == 8 || sceneId == 9) {
        // Swordplay (4), Frisbee Dog (7) & Bowling (9): Right Grip or Right Trigger presses B,
        // and Right B is dedicated to recenter rather than C.
        // Swordplay in first person: the grips switch the sword hand and arm Speed Slice (wsr_vr_policy.cpp).
        const bool swfGrips = localPolicy && mkw::vr::WsrVRSwfFirstPersonActive();
        if (xr.right_grip && !swfGrips) hold |= kBtnB;
        if (swfGrips) hold &= ~mkw::vr::wii_remote::kButtonMinus;
        if (localPolicy && mkw::vr::WsrVRBskFirstPersonActive() &&
            (xr.left_grip || (hold & mkw::vr::wii_remote::kButtonZ))) {
            hold |= kBtnB;  // Basketball: either hand
        }
        if (sceneId == 9) {
            // A quick swing can end before the game has seen B at all: keep B until its analyser has thrown.
            // 5 reads of grace cover the frames until the launch is seen (WsrVRBowlHoldB).
            if (hold & kBtnB) {
                r.bowlGrace = 5;
            } else if (r.bowlGrace > 0 ||
                       (localPolicy && mkw::vr::WsrVRBowlHoldB())) {
                r.bowlGrace = std::max(0, r.bowlGrace - 1);
                if (localPolicy && mkw::vr::WsrVRBowlFirstPersonActive()) hold |= kBtnB;
            }
        }
        // Basketball: with the ball, grip and trigger only hold and throw it.
        if (localPolicy && mkw::vr::WsrVRBskHoldsBall()) hold &= ~kBtnB;
        if (localPolicy && sceneId == 7 && mkw::vr::WsrVRFldBlockPickupB()) {
            hold &= ~kBtnB;
        }
        hold &= ~mkw::vr::wii_remote::kButtonC;
    } else if (sceneId >= 4) {
        hold &= ~mkw::vr::wii_remote::kButtonC;
    }
    if (!preservePublishedPose && (sceneId == 14 || sceneId == 12 || sceneId == 5 || sceneId == 10 || sceneId == 13 || sceneId == 16 ||
        (localPolicy && sceneId == 6 && mkw::vr::WsrVRArcFirstPersonActive()))) {
        // Wakeboarding: both hands grip the tow handle, and Minus (left X) chooses free cruising. Held down by the
        // grip, X would be no new press.
        // Archery: the left hand grips the bow.
        // Golf: both grip buttons take hold of the club (wsr_vr_policy.cpp GolfClubStepLocked), so the
        // left grip must not also press Minus (wii_remote::RemoteButtons maps left squeeze -> Minus).
        hold &= ~mkw::vr::wii_remote::kButtonMinus;
    }
    // User (2026-12-14 / 2026-12-19): Minus on left X; + stays on the left Menu button across all scenes.
    if (!preservePublishedPose) hold &= ~mkw::vr::wii_remote::kButtonPlus;
    if (xr.left_menu) hold |= mkw::vr::wii_remote::kButtonPlus;
    if (xr.left_x) hold |= mkw::vr::wii_remote::kButtonMinus;
    if (localPolicy && mkw::vr::WsrVRBskFirstPersonActive()) {
        // The left grip and trigger hold the ball and left X jumps (wsr_vr_policy.cpp).
        hold &= ~(mkw::vr::wii_remote::kButtonMinus | mkw::vr::wii_remote::kButtonZ);
    }
    if (sceneId == 13) {
        // The planes: the left trigger boosts (VehPlaneInput). The game's own Z would fire the blaster, as A does.
        hold &= ~mkw::vr::wii_remote::kButtonZ;
    }
    bool arcFrozen = false;
    if (sceneId == 6) {
        // Archery: the hands press A (bow up) and Z (string drawn), wsr_vr_archery.cpp. The remote stands still
        // meanwhile: the game lets the string down again when it moves for long.
        bool arcA = false, arcZ = false;
        if (localPolicy && mkw::vr::WsrVRArcButtons(xr.right_grip || (xr.hold & kBtnB) != 0u, arcA, arcZ)) {
            hold &= ~(mkw::vr::wii_remote::kButtonZ | kBtnB);
            if (arcA) hold |= mkw::vr::wii_remote::kButtonA;
            if (arcZ) hold |= mkw::vr::wii_remote::kButtonZ;
            arcFrozen = arcA;
        }
    }
    if (sceneId == 14) {
        // Hold-A step-up (wsr_vr_policy.cpp): at address A is ours; the game's own A would step the
        // golfer toward the ball and fight the step-up.
        if (localPolicy && mkw::vr::WsrVRGolfOwnsAButton()) hold &= ~mkw::vr::wii_remote::kButtonA;
        if (golfAddress & 1u) hold |= mkw::vr::wii_remote::kButtonA;
        if (golfAddress & 2u) hold |= mkw::vr::wii_remote::kButtonB;
    }

    const Mat3 refRot = preservePublishedPose ? Mat3{} : ((localPolicy && sceneId == 4)
                            ? RotY(static_cast<double>(mkw::vr::WsrVRSwordplayYawOffset()))
                            : RotY(r.openxrRefYaw));
    Mat3 targetR = xr.orientation_valid ? Mul(refRot, rawR) : r.prevR;
    // Skydiving: the Mii takes the controller's own pose in the world, whatever the game's camera does.
    float omkR[9], omkSeat[9];
    const bool omkVirtual = localPolicy && sceneId == 17 && mkw::vr::WsrVROmkRemotePose(omkR, omkSeat);
    if (omkVirtual) {
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) targetR.m[i][j] = omkR[i * 3 + j];
    }
    // Wakeboarding: the remote is the tow handle between the two hands.
    float wkbR[9];
    const bool wkbVirtual = localPolicy && sceneId == 12 && mkw::vr::WsrVRWkbRemotePose(wkbR);
    if (wkbVirtual) {
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) targetR.m[i][j] = wkbR[i * 3 + j];
    }
    // The vehicle sports: a remote made from both hands (wsr_vr_vehicles.cpp).
    float vehR[9], vehAcc[3], vehNunchuk[3];
    const bool vehVirtual = localPolicy && mkw::vr::WsrVRVehRemotePose(vehR, vehAcc, vehNunchuk);
    if (vehVirtual) {
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) targetR.m[i][j] = vehR[i * 3 + j];
    }
    Vec3 gyro{};
    const bool angularValid = xr.angular_velocity_valid &&
                              std::isfinite(xr.angular_velocity[0]) &&
                              std::isfinite(xr.angular_velocity[1]) &&
                              std::isfinite(xr.angular_velocity[2]) &&
                              std::max({std::fabs(xr.angular_velocity[0]), std::fabs(xr.angular_velocity[1]),
                                        std::fabs(xr.angular_velocity[2])}) < 30.0f;
    if (omkVirtual || wkbVirtual || vehVirtual || ((sceneId == 4 || golfVirtual) && xr.orientation_valid)) {
        // (Golf: the gyro must match the virtual club orientation, not the raw controller's body frame.)
        gyro = AngularVelocity(r.prevR, targetR, dt);
    } else if (angularValid) {
        const auto deadzone = [](float v) {
            const float mag = std::fabs(v);
            return mag < 0.02f ? 0.0 : static_cast<double>(std::copysign(mag - 0.02f, v));
        };
        gyro = {deadzone(xr.angular_velocity[0]), deadzone(xr.angular_velocity[1]),
                deadzone(xr.angular_velocity[2])};
    } else if (xr.orientation_valid) {
        gyro = AngularVelocity(r.prevR, targetR, dt);
    }

    Vec3 acc{0.0, -1.0, 0.0};
    if (std::isfinite(xr.acc[0]) && std::isfinite(xr.acc[1]) && std::isfinite(xr.acc[2])) {
        acc = {xr.acc[0], xr.acc[1], xr.acc[2]};
    }
    if (omkVirtual) {
        Mat3 seatR;  // gravity as the turned remote would feel it
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) seatR.m[i][j] = omkSeat[i * 3 + j];
        acc = Apply(Transpose(targetR), Apply(seatR, acc));
    }
    if (wkbVirtual) {
        acc = Apply(Transpose(targetR), Vec3{0.0, -1.0, 0.0});  // held still: flicks go in at the game's input step
    }
    if (vehVirtual) acc = {vehAcc[0], vehAcc[1], vehAcc[2]};
    // Golf (user, 2026-12-15): shots come only from our club-face contact (wsr_vr_policy.cpp
    // WsrVRObserveGolfShotState), so the game's remote never moves: its swing detection sees nothing.
    // While the game calibrates the MotionPlus the remote lies still and level, wherever the hand is.
    const bool calibrating = MplsCalibrating(chan);
    if (calibrating != r.calibratingPrev) {
        r.calibratingPrev = calibrating;
        std::fprintf(stderr, "[wiimote] MotionPlus calibration %s\n", calibrating ? "started, remote held still" : "done");
    }
    // Netplay keyboard/mouse poses are published complete: never freeze/clobber
    // their orientation or accelerometer here (deterministic on both peers).
    const bool golfFrozen = !preservePublishedPose && (sceneId == 14 || arcFrozen || calibrating);
    Mat3 golfR = targetR;
    if (golfFrozen) {
        if (!r.golfFrozenValid) {
            r.golfFrozenR = targetR;
            r.golfFrozenValid = true;
        }
        golfR = r.golfFrozenR;
        gyro = {};
        acc = {0.0, -1.0, 0.0};
    } else {
        r.golfFrozenValid = false;
    }
    if (!calibrating && xr.linear_velocity_valid &&
        std::isfinite(xr.linear_velocity[0]) &&
        std::isfinite(xr.linear_velocity[1]) &&
        std::isfinite(xr.linear_velocity[2])) {
        const Vec3 vWorld{xr.linear_velocity[0], xr.linear_velocity[1], xr.linear_velocity[2]};
        const Vec3 vRel = Apply(refRot, vWorld);
        if (sceneId == 4) {
            // 6DoF Swordplay: blend arm swing / thrust linear velocity into KPAD accelerometer.
            const Vec3 vBody = Apply(Transpose(targetR), vRel);
            acc.x = std::clamp(acc.x + vBody.x * 0.45, -3.5, 3.5);
            acc.y = std::clamp(acc.y + vBody.y * 0.45, -3.5, 3.5);
            acc.z = std::clamp(acc.z + vBody.z * 0.45, -3.5, 3.5);
        } else if (sceneId == 9) {
            // 6DoF Bowling: map forward arm swing speed (-vRel.z) onto swing throw energy.
            const double forwardSpeed = std::max(0.0, -vRel.z);
            acc.y = std::clamp(acc.y - forwardSpeed * 0.65, -3.5, 3.5);
            acc.z = std::clamp(acc.z - forwardSpeed * 0.45, -3.5, 3.5);
        }
    }

    const uint32_t n = std::clamp<uint32_t>(static_cast<uint32_t>(std::lround(dt * kSampleHz)), 1u, maxSamples);
    const double sdt = dt / n;
    const double horizonX = std::isfinite(xr.horizon[0]) ? static_cast<double>(xr.horizon[0]) : 1.0;
    const double horizonY = std::isfinite(xr.horizon[1]) ? static_cast<double>(xr.horizon[1]) : 0.0;
    const double roll = std::atan2(-horizonY, horizonX);
    bool pointerValid = xr.pointer_valid && std::isfinite(xr.pointer[0]) && std::isfinite(xr.pointer[1]);
    double posX = pointerValid ? static_cast<double>(xr.pointer[0]) : 0.0;
    double posY = pointerValid ? static_cast<double>(xr.pointer[1]) : 0.0;
    if (localPolicy && sceneId == 7 && mkw::vr::WsrVRFldPickupAimOverride()) {
        pointerValid = true;
        posX = 0.0;
        posY = 0.0;
    }

    const Vec3 prevGyro = r.prevGyro;
    std::array<Sample, 16> gen{};
    for (uint32_t i = 0; i < n; ++i) {
        // Trapezoid/linear ramp across sub-samples removes the 200 Hz staircase while keeping
        // identical deterministic output on both netplay peers (no extra latency).
        const double alpha = static_cast<double>(i + 1u) / static_cast<double>(n);
        const Vec3 stepGyro{
            prevGyro.x + (gyro.x - prevGyro.x) * alpha,
            prevGyro.y + (gyro.y - prevGyro.y) * alpha,
            prevGyro.z + (gyro.z - prevGyro.z) * alpha,
        };
        Sample s;
        s.hold = hold;
        s.R = golfR;
        s.gyro = stepGyro;
        s.acc = acc;
        s.dt = sdt;
        s.posX = posX;
        s.posY = posY;
        s.pointerValid = pointerValid;
        s.roll = roll;
        s.stickX = std::clamp(static_cast<double>(xr.stick[0]), -1.0, 1.0);
        s.stickY = std::clamp(static_cast<double>(xr.stick[1]), -1.0, 1.0);
        s.nunchukAcc = {xr.nunchuk_acc[0], xr.nunchuk_acc[1], xr.nunchuk_acc[2]};
        if (vehVirtual) s.nunchukAcc = {vehNunchuk[0], vehNunchuk[1], vehNunchuk[2]};
        s.sdkMpls = false;  // Direct 6DoF pose + velocity -> KPAD MotionPlus fields without 3DoF gyro drift.
        r.simTime += sdt;
        r.angle = r.angle + s.gyro * (sdt / kMplsUnitRadPerSec);
        s.angle = r.angle;
        gen[i] = s;
    }
    r.prevR = golfR;
    r.prevGyro = gyro;
    for (uint32_t i = 0; i < n; ++i) r.recent[i] = gen[n - 1 - i];
    r.recentCount = n;
    return n;
}

// ------------------------------------------------------------------------------------------------ simulation
// Frame dt: fixed deterministic step when the virtual clock owns time, else wall clock (unchanged offline).
double FrameDt() {
    Remote& r = CurrentRemote();
    if (mkw::netplay::IsDeterministicClockActive()) {
        const uint32_t hz = mkw::netplay::VirtualFrameRate();
        return hz != 0 ? 1.0 / static_cast<double>(hz) : 1.0 / 60.0;
    }
    const auto now = std::chrono::steady_clock::now();
    double dt = r.lastRead.time_since_epoch().count() == 0 ? 1.0 / 60.0
                                                           : std::chrono::duration<double>(now - r.lastRead).count();
    r.lastRead = now;
    return std::clamp(dt, 1.0 / kSampleHz, 0.1);
}

uint32_t StepFromHost(uint32_t maxSamples, double dt, uint32_t chan, const HostInput& hostIn) {
    HostInput in = hostIn;
    Remote& r = CurrentRemote();
    const uint32_t n = std::clamp<uint32_t>(static_cast<uint32_t>(std::lround(dt * kSampleHz)), 1u, maxSamples);
    if (in.controller) return StepController(in, chan);

    // Pointer / tilt target for the end of this frame.
    const double startYaw = r.yaw, startPitch = r.pitch, startRoll = r.roll;
    double endYaw = r.yaw, endPitch = r.pitch, endRoll = r.roll + in.wheelSteps * kRollDegPerWheelStep * kDeg;
    r.wheelSteps = 0;
    if (in.recenter) endYaw = endPitch = endRoll = 0;
    // Quick MotionPlus swings (J/L/I/K): bounded offsets on top of the aim base,
    // easing back to rest so repeated slashes stay centred on the pointer.
    const double swingStartYaw = in.recenter ? 0.0 : r.kbSwingYaw;
    const double swingStartPitch = in.recenter ? 0.0 : r.kbSwingPitch;
    if (in.recenter) r.kbSwingYaw = r.kbSwingPitch = r.kbSwingYawVel = r.kbSwingPitchVel = 0.0;
    UpdateSwingOffset(r.kbSwingYaw, r.kbSwingYawVel, in.swingYawDir, kSwingRate, kSwingYawMax, dt);
    UpdateSwingOffset(r.kbSwingPitch, r.kbSwingPitchVel, in.swingPitchDir, kSwingRate, kSwingPitchMax, dt);
    if (in.recenter) r.kbSwingYaw = r.kbSwingPitch = r.kbSwingYawVel = r.kbSwingPitchVel = 0.0;
    const double swingEndYaw = r.kbSwingYaw;
    const double swingEndPitch = r.kbSwingPitch;

    if (in.focused && in.tilt) {
        if (!r.tilting) {
            r.tilting = true;
            SDL_SetWindowRelativeMouseMode(in.window, true);
            in.relX = in.relY = 0;  // drop the jump from switching modes
        }
        endYaw += in.relX * kTiltDegPerPixel * kDeg;
        endPitch -= in.relY * kTiltDegPerPixel * kDeg;
    } else {
        if (r.tilting) {
            r.tilting = false;
            r.easeLeft = 0.25;
            if (in.window) {
                SDL_SetWindowRelativeMouseMode(in.window, false);
                // Put the OS cursor where the remote now points, so easing back causes no jump.
                const double px = std::tan(r.yaw) / std::tan(kHalfFovX), py = -std::tan(r.pitch) / std::tan(kHalfFovY);
                if (std::fabs(px) <= 1 && std::fabs(py) <= 1)
                    SDL_WarpMouseInWindow(in.window,
                                          static_cast<float>(in.vpX + (px + 1) * 0.5 * in.vpW),
                                          static_cast<float>(in.vpY + (py + 1) * 0.5 * in.vpH));
            }
        }
        if (in.focused) {
            // The pointer follows the mouse 1:1; only right after a tilt (aim may be off-screen) ease back so the
            // MotionPlus does not report a violent snap.
            const double targetYaw = std::atan(in.mouseX * std::tan(kHalfFovX));
            const double targetPitch = std::atan(-in.mouseY * std::tan(kHalfFovY));
            if (r.easeLeft > 0) {
                const double k = 1.0 - std::exp(-dt / kReturnTau);
                endYaw += std::remainder(targetYaw - endYaw, 2 * kPi) * k;
                endPitch += (targetPitch - endPitch) * k;
                r.easeLeft -= dt;
            } else {
                endYaw = targetYaw;
                endPitch = targetPitch;
            }
        }
    }
    // Limit mouse aim only; the physical pad uses an unrestricted quaternion.
    endPitch = std::clamp(endPitch, -kMaxPitch, kMaxPitch);
    endYaw = std::remainder(endYaw, 2 * kPi);
    endRoll = std::remainder(endRoll, 2 * kPi);

    if (in.shake && r.shakeStart < 0) r.shakeStart = r.simTime;
    if (!in.shake) r.shakeStart = -1;

    // Generate n samples across the frame, oldest first, then store newest first.
    std::array<Sample, 16> gen{};
    const double sdt = dt / n;
    for (uint32_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i + 1) / n;
        Sample s;
        s.hold = in.hold;
        const double yaw = startYaw + std::remainder(endYaw - startYaw, 2 * kPi) * t + swingStartYaw + (swingEndYaw - swingStartYaw) * t;
        const double pitch = std::clamp(startPitch + (endPitch - startPitch) * t + swingStartPitch + (swingEndPitch - swingStartPitch) * t, -kMaxPitch, kMaxPitch);
        const double roll = startRoll + std::remainder(endRoll - startRoll, 2 * kPi) * t;
        s.R = Orientation(yaw, pitch, roll);
        s.roll = roll;
        s.stickX = std::clamp(in.stickX, -1.0, 1.0);
        s.stickY = std::clamp(in.stickY, -1.0, 1.0);
        s.gyro = AngularVelocity(r.prevR, s.R, sdt);
        r.simTime += sdt;

        // Accelerometer: gravity direction in the remote frame, minus the motion of the tip (lever along -Z).
        const Vec3 alpha = (s.gyro - r.prevGyro) * (1.0 / sdt);
        const Vec3 lever{0, 0, -kLeverM};
        const Vec3 aLin = Cross(alpha, lever) + Cross(s.gyro, Cross(s.gyro, lever));
        s.acc = Apply(Transpose(s.R), Vec3{0, -1, 0}) - aLin * (1.0 / kGravity);
        if (r.shakeStart >= 0) {
            const double ph = 2 * kPi * kShakeHz * (r.simTime - r.shakeStart);
            s.acc = s.acc + Vec3{0, kShakeG * std::sin(ph), 0.5 * kShakeG * std::sin(ph)};
        }

        // Pointer: where the aim ray crosses the screen plane.
        const Vec3 fwd = Column(s.R, 2) * -1.0;
        if (fwd.z < -0.2) {
            const double ax = std::atan2(fwd.x, -fwd.z), ay = std::atan2(fwd.y, -fwd.z);
            s.posX = std::tan(ax) / std::tan(kHalfFovX);
            s.posY = -std::tan(ay) / std::tan(kHalfFovY);
            s.pointerValid = std::fabs(s.posX) <= 1.15 && std::fabs(s.posY) <= 1.15;
        }
        r.angle = r.angle + s.gyro * (sdt / kMplsUnitRadPerSec);
        s.angle = r.angle;
        s.dt = sdt;
        if (RequestedMplsMode(chan)) ProcessMotionPlus(s, chan);
        r.prevR = s.R;
        r.prevGyro = s.gyro;
        gen[i] = s;
    }
    r.yaw = endYaw;
    r.pitch = endPitch;
    r.roll = endRoll;
    for (uint32_t i = 0; i < n; ++i) r.recent[i] = gen[n - 1 - i];
    r.recentCount = n;
    return n;
}

// ------------------------------------------------------------------------------------------------ guest writes
void WriteVec3(uint32_t a, Vec3 v) {
    Memory::WriteFloat32(a, static_cast<float>(v.x));
    Memory::WriteFloat32(a + 4, static_cast<float>(v.y));
    Memory::WriteFloat32(a + 8, static_cast<float>(v.z));
}
void WriteVec2(uint32_t a, double x, double y) {
    Memory::WriteFloat32(a, static_cast<float>(x));
    Memory::WriteFloat32(a + 4, static_cast<float>(y));
}
void Zero(uint32_t a, uint32_t size) {
    for (uint32_t o = 0; o < size; o += 4) Memory::Write32(a + o, 0);
}

void WriteStatus(uint32_t a, const Sample& s, const Sample* older, bool mpls, uint32_t& prevHold) {
    Remote& r = CurrentRemote();
    Zero(a, guest::kStatusSize);
    Memory::Write32(a + guest::kHold, s.hold);
    Memory::Write32(a + guest::kTrig, s.hold & ~prevHold);
    Memory::Write32(a + guest::kRelease, prevHold & ~s.hold);
    prevHold = s.hold;

    WriteVec3(a + guest::kAcc, s.acc);
    Memory::WriteFloat32(a + guest::kAccValue, static_cast<float>(Len(s.acc)));
    Memory::WriteFloat32(a + guest::kAccSpeed, static_cast<float>(older ? Len(s.acc - older->acc) : 0.0));

    if (s.pointerValid) {
        const double vx = older && older->pointerValid ? s.posX - older->posX : 0;
        const double vy = older && older->pointerValid ? s.posY - older->posY : 0;
        WriteVec2(a + guest::kPos, s.posX, s.posY);
        WriteVec2(a + guest::kVec, vx, vy);
        Memory::WriteFloat32(a + guest::kSpeed, static_cast<float>(std::sqrt(vx * vx + vy * vy)));
        r.prevPosX = s.posX;
        r.prevPosY = s.posY;
    } else {
        WriteVec2(a + guest::kPos, r.prevPosX, r.prevPosY);
    }
    WriteVec2(a + guest::kHorizon, std::cos(s.roll), -std::sin(s.roll));
    Memory::WriteFloat32(a + guest::kDist, kDist);
    // acc_vertical: the gravity direction projected on the remote's Y/Z plane.
    WriteVec2(a + guest::kAccVertical, -s.acc.y, s.acc.z);

    Memory::Write8(a + guest::kDevType, VirtualDevice(mpls));
    Memory::Write8(a + guest::kWpadErr, 0);
    Memory::Write8(a + guest::kDpdValid, s.pointerValid ? 2 : 0);
    Memory::Write8(a + guest::kDataFormat, VirtualFormat(mpls));
    if (NunchukAttached()) {
        WriteVec2(a + guest::kFsStick, s.stickX, s.stickY);
        WriteVec3(a + guest::kFsAcc, s.nunchukAcc);
        Memory::WriteFloat32(a + guest::kFsAccValue, static_cast<float>(Len(s.nunchukAcc)));
    }

    if (mpls && s.sdkMpls) {
        for (uint32_t i=0;i<s.mpls.size();++i) Memory::Write32(a+guest::kMpls+i*4,s.mpls[i]);
    } else if (mpls) {
        if (OwnMplsAxes()) {
            // The game's solver (0x800CFCB0) uses X right, Y up, Z back; these are the world's axes as the remote sees them.
            const Mat3 world = Transpose(s.R);
            WriteVec3(a + guest::kMpls, s.gyro * (-1.0 / kMplsUnitRadPerSec));
            WriteVec3(a + guest::kMplsAngle, s.angle * -1.0);
            WriteVec3(a + guest::kMplsDirX, Column(world, 0));
            WriteVec3(a + guest::kMplsDirY, Column(world, 1));
            WriteVec3(a + guest::kMplsDirZ, Column(world, 2));
            return;
        }
        const Conventions& c = r.conv;
        const Vec3 rate = ToWii(s.gyro);
        const Vec3 angle = ToWii(s.angle);
        const Vec3 g{rate.x * c.gyro[0], rate.y * c.gyro[1], rate.z * c.gyro[2]};
        WriteVec3(a + guest::kMpls, g * (1.0 / kMplsUnitRadPerSec));
        WriteVec3(a + guest::kMplsAngle, Vec3{angle.x * c.gyro[0], angle.y * c.gyro[1], angle.z * c.gyro[2]});
        WriteVec3(a + guest::kMplsDirX, WiiDir(s.R, 0) * c.dir);
        WriteVec3(a + guest::kMplsDirY, WiiDir(s.R, 1) * c.dir);
        WriteVec3(a + guest::kMplsDirZ, WiiDir(s.R, 2) * c.dir);
    }
}

uint16_t RawAcc(double g) { return static_cast<uint16_t>(std::clamp(512.0 + g * 100.0, 0.0, 1023.0)); }

void WriteRaw(uint32_t a, const Sample& s, bool mpls) {
    Zero(a, guest::kRawSize);
    Memory::Write16(a + guest::kRawButton, static_cast<uint16_t>(s.hold & 0xFFFF));
    Memory::Write16(a + guest::kRawAcc + 0, RawAcc(-s.acc.x));
    Memory::Write16(a + guest::kRawAcc + 2, RawAcc(s.acc.z));
    Memory::Write16(a + guest::kRawAcc + 4, RawAcc(-s.acc.y));
    // Two sensor-bar dots on the IR camera (1024x768), mirrored like the real camera image.
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t o = a + guest::kRawObj + i * 8;
        if (i < 2 && s.pointerValid) {
            const double side = i == 0 ? -1.0 : 1.0;
            const double cx = 512.0 - s.posX * 384.0, cy = 384.0 - s.posY * 288.0;
            const double dx = side * 90.0 * std::cos(s.roll), dy = side * 90.0 * std::sin(s.roll);
            Memory::Write16(o + 0, static_cast<uint16_t>(std::clamp(cx + dx, 0.0, 1023.0)));
            Memory::Write16(o + 2, static_cast<uint16_t>(std::clamp(cy + dy, 0.0, 767.0)));
            Memory::Write16(o + 4, 4);
            Memory::Write8(o + 6, static_cast<uint8_t>(i));
        } else {
            Memory::Write16(o + 0, 0x3FF);
            Memory::Write16(o + 2, 0x3FF);
        }
    }
    Memory::Write8(a + guest::kRawDev, VirtualDevice(mpls));
    Memory::Write8(a + guest::kRawErr, 0);
    if (mpls) {
        const Vec3 wii = ResortMotion::wiiGyro(s.gyro);
        const auto pitch = ResortMotion::encode(wii.x);
        const auto yaw = ResortMotion::encode(wii.z);
        const auto roll = ResortMotion::encode(wii.y);
        // Unified WPAD flags are slow roll/pitch/yaw at bits 1/2/3.
        Memory::Write8(a + guest::kRawMpStat, 0x01 | (roll.slow?2:0) | (pitch.slow?4:0) | (yaw.slow?8:0));
        Memory::Write16(a + guest::kRawMpPitch, pitch.value);
        Memory::Write16(a + guest::kRawMpYaw, yaw.value);
        Memory::Write16(a + guest::kRawMpRoll, roll.value);
    }
    Memory::Write8(a + guest::kRawFmt, VirtualFormat(mpls));
}

// Run WSR's MotionPlus solver once per new sensor sample. Its work area is
// also used by the game's KPADResetMpls / direction and calibration functions.
void ProcessMotionPlus(Sample& s, uint32_t channel) {
    GuestInterruptCallbackContext call;
    CpuContext* ctx=call.get();
    if(!Memory::Contains(ctx->gpr[13]-15184,4))return;
    const uint32_t base=Memory::Read32(ctx->gpr[13]-15184);
    if (!base || channel >= 4) return;
    const uint32_t work=base + channel * 3504u;
    if(!Memory::Contains(work,3504) || !Memory::Contains(ctx->gpr[1]-0x1000,0x1000))return;
    const uint32_t scratch=ctx->gpr[1]-0x300;
    ctx->gpr[1]-=0x400;
    WriteRaw(scratch,s,true);
    Zero(scratch+0x40,0x80);
    WriteVec3(scratch+0x40+12,s.acc);
    // The virtual cursor is not an optical measurement of the physical pad:
    // do not let it revise the sports pose or recenter a swing behind the user.
    Memory::Write8(scratch+0x40+94,0);
    uint32_t old[3];
    for(int i=0;i<3;i++)old[i]=Memory::Read32(work+3488+i*4);
    Memory::Write32(work+3488,scratch);
    Memory::Write32(work+3492,scratch);
    Memory::Write32(work+3496,0);
    ctx->gpr[3]=channel;ctx->gpr[4]=scratch+0xc0;
    ctx->gpr[5]=2;ctx->gpr[6]=1;ctx->gpr[7]=scratch+0x40;
    ctx->fpr[1].d=s.dt;
    MKW_GUEST_FUNC(800CFCB0)(ctx);
    for(int i=0;i<3;i++)Memory::Write32(work+3488+i*4,old[i]);
    for(uint32_t i=0;i<s.mpls.size();i++)s.mpls[i]=Memory::Read32(scratch+0xc0+i*4);
    s.sdkMpls=true;
}

uint32_t StepController(const HostInput& in, uint32_t chan) {
    Remote& r=CurrentRemote();
    if(in.recenter && !r.recenterHeld) {
        r.pointerPose={};
        GuestInterruptCallbackContext call;
        call.get()->gpr[3]=chan;
        MKW_GUEST_FUNC(800CE180)(call.get());
    }
    r.recenterHeld=in.recenter;
    std::deque<Sample> generated;
    const auto emit=[&](Vec3 gyro,Vec3 acc,double dt) {
        Sample s;
        s.hold=in.hold;s.gyro=gyro;s.acc=acc;s.dt=dt;
        for(int i=0;i<3;i++) {
            const Vec3 axis=r.pointerPose.rotate(i==0?Vec3{1,0,0}:i==1?Vec3{0,1,0}:Vec3{0,0,1});
            s.R.m[0][i]=axis.x;s.R.m[1][i]=axis.y;s.R.m[2][i]=axis.z;
        }
        const Vec3 forward=r.pointerPose.rotate({0,0,-1});
        if(forward.z<-.2) {
            s.posX=forward.x/-forward.z/std::tan(kHalfFovX);
            s.posY=-forward.y/-forward.z/std::tan(kHalfFovY);
            s.pointerValid=std::abs(s.posX)<=1.15 && std::abs(s.posY)<=1.15;
        }
        s.roll=std::atan2(s.R.m[0][1],s.R.m[1][1]);
        r.angle=r.angle+gyro*(dt/kMplsUnitRadPerSec);s.angle=r.angle;
        if(RequestedMplsMode(chan))ProcessMotionPlus(s, chan);
        generated.push_back(s);
        if(generated.size()>16)generated.pop_front();
    };
    while(!r.sensors.empty()) {
        const auto report=r.sensors.front();r.sensors.pop_front();
        if(r.sensorTime && report.time<=r.sensorTime)continue;
        double dt=r.sensorTime?static_cast<double>(report.time-r.sensorTime)*1e-9:0;
        r.sensorTime=report.time;
        if(dt<=0 || dt>.05) {r.binTime=0;r.binGyro={};continue;}
        const Vec3 gyro=r.bias.correct(report.gyro,report.acc,dt);
        while(dt>1e-9) {
            const double part=std::min(dt,1.0/kSampleHz-r.binTime);
            r.pointerPose.integrate(gyro,part);
            r.binGyro=r.binGyro+gyro*part;
            r.binTime+=part;dt-=part;
            if(r.binTime>=1.0/kSampleHz-1e-9) {
                emit(r.binGyro*(1.0/r.binTime),report.acc,r.binTime);
                r.binTime=0;r.binGyro={};
            }
        }
    }
    // No new sensor report means no new angular motion. Reusing the last
    // nonzero rate here causes the sword/pointer to keep rotating after a swing.
    if(generated.empty())emit({},in.accValid?in.acc:r.sensorAcc,1.0/kSampleHz);
    const uint32_t n=static_cast<uint32_t>(generated.size());
    for(uint32_t i=0;i<n;i++)r.recent[i]=generated[n-1-i];
    r.recentCount=n;
    return n;
}

// Live (offline) step: OpenXR sample if present, else the host keyboard/mouse/gamepad path.
uint32_t StepLive(uint32_t maxSamples, uint32_t chan, double dt) {
    Remote& r = CurrentRemote();
    mkw::vr::OpenXRWiiRemoteSample xr{};
    if (OpenXRWiiRemoteActive(&xr)) return StepOpenXR(maxSamples, xr, dt, chan);
    r.openxrActive = false;
    return StepFromHost(maxSamples, dt, chan, ReadHost());
}

// Advances one channel by one frame and returns how many 200 Hz samples were emitted.
// Netplay off + deterministic off: byte-for-byte the old live behaviour on channel 0.
uint32_t Step(uint32_t maxSamples, uint32_t chan) {
    const double dt = FrameDt();
    if (!mkw::netplay::IsNetplayEnabled()) return StepLive(maxSamples, chan, dt);

    const uint32_t localChan = static_cast<uint32_t>(mkw::netplay::LocalPlayerIndex());
    const bool isLocal = chan == localChan;
    mkw::vr::OpenXRWiiRemoteSample xrLive{};
    bool haveXrLive = false;
    HostInput hostLive{};
    bool haveHostLive = false;
    if (isLocal) {
        if (OpenXRWiiRemoteActive(&xrLive)) {
            PublishLocalFromXr(xrLive, chan);
            haveXrLive = true;
        } else {
            hostLive = ReadHost();
            PublishLocalFromHost(hostLive, chan, dt);
            haveHostLive = true;
        }
    }
    mkw::netplay::NetPlayerInput netIn{};
    if (mkw::netplay::ReadSlotInput(chan, netIn) &&
        (netIn.flags & mkw::netplay::kInputFlagValid) != 0) {
        const mkw::vr::OpenXRWiiRemoteSample xrSync = XrFromNet(netIn);
        return StepOpenXR(maxSamples, xrSync, dt, chan,
                   (netIn.flags & mkw::netplay::kInputFlagVrActive) == 0);
    }
    // Lockstep pipeline not filled yet (first input_delay_frames): BOTH local and
    // remote slots MUST step the exact same neutral sample through StepOpenXR so
    // Host and Client stay bit-identical from frame 0.
    mkw::vr::OpenXRWiiRemoteSample neutral{};
    neutral.acc = {0.0f, -1.0f, 0.0f};
    neutral.nunchuk_acc = {0.0f, -1.0f, 0.0f};
    neutral.horizon = {1.0f, 0.0f};
    return StepOpenXR(maxSamples, neutral, dt, chan, /*preservePublishedPose=*/true);
}

// ------------------------------------------------------------------------------------------------ public hooks
uint32_t LocalChannel() {
    return mkw::netplay::IsNetplayEnabled()
               ? static_cast<uint32_t>(mkw::netplay::LocalPlayerIndex())
               : 0u;
}

bool IsLocalChannel(uint32_t chan) { return chan == LocalChannel(); }

bool TiltKeyDown() {
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    return keys != nullptr && SDL_SCANCODE_LSHIFT < count && keys[SDL_SCANCODE_LSHIFT];
}

bool CursorShouldHide() {
    const uint32_t chan = LocalChannel();
    if (mkw::netplay::IsNetplayEnabled()) {
        // 2-window local testing: keep the mouse free between the Host and
        // Client windows; grab/hide only while actively tilting (Left Shift).
        return VirtualRemoteActive(chan) && !OpenXRWiiRemoteActive() && !DualSenseGamepad() &&
               SDL_GetKeyboardFocus() != nullptr && !InputBindings::InputBlocked() &&
               !g_remotes[chan].mouseReleasedByUser && TiltKeyDown();
    }
    return VirtualRemoteActive(chan) && !OpenXRWiiRemoteActive() && !DualSenseGamepad() &&
           SDL_GetKeyboardFocus() != nullptr && !InputBindings::InputBlocked() &&
           !g_remotes[chan].mouseReleasedByUser;
}

bool MouseShouldGrab() {
    return CursorShouldHide();
}

void ComputePointerViewportRect(int winW, int winH, int& outX, int& outY, int& outW, int& outH) {
    const int safeW = std::max(1, winW);
    const int safeH = std::max(1, winH);
    if (!RuntimeConfigFile::ForceAspectEnabled(true)) {
        outX = 0;
        outY = 0;
        outW = safeW;
        outH = safeH;
        return;
    }
    const double targetAspect = RuntimeConfigFile::WidescreenEnabled(true) ? (16.0 / 9.0) : (4.0 / 3.0);
    int vpW = safeW;
    int vpH = std::min(safeH, std::max(1, static_cast<int>(std::lround(static_cast<double>(vpW) / targetAspect))));
    if (vpH == safeH) {
        vpW = std::min(safeW, std::max(1, static_cast<int>(std::lround(static_cast<double>(vpH) * targetAspect))));
    }
    outX = (safeW - vpW) / 2;
    outY = (safeH - vpH) / 2;
    outW = vpW;
    outH = vpH;
}

bool DualSenseActive() { return VirtualRemoteActive(LocalChannel()) && DualSenseGamepad() != nullptr; }

const char* ActiveInputName() {
    if (WiiRemoteInput::IsRemoteChannel(LocalChannel())) return "Wii Remote (Bluetooth)";
    if (OpenXRWiiRemoteActive()) return "OpenXR Touch Controllers (Wii Remote + MotionPlus)";
    return DualSenseActive() ? "DualSense gyro" : "Keyboard and mouse";
}

void HandleSdlEvent(const SDL_Event& ev) {
    Remote& local = g_remotes[LocalChannel()];
    if (ev.type == SDL_EVENT_GAMEPAD_SENSOR_UPDATE && ev.gsensor.which == local.activeGamepad &&
        !InputBindings::InputBlocked()) {
        const auto& e = ev.gsensor;
        const Vec3 data{e.data[0],e.data[1],e.data[2]};
        if (std::isfinite(data.x) && std::isfinite(data.y) && std::isfinite(data.z)) {
            if(e.sensor == SDL_SENSOR_ACCEL && Len(data)<60) {
                local.sensorAcc = ResortMotion::kpadAccel(data);
                // SDL's HIDAPI reports gyro before accel at the same device timestamp.
                if(!local.sensors.empty() && local.sensors.back().time==e.sensor_timestamp)
                    local.sensors.back().acc=local.sensorAcc;
            } else if(e.sensor == SDL_SENSOR_GYRO && Len(data)<40) {
                if(local.sensors.size()==512)local.sensors.pop_front();
                local.sensors.push_back({e.sensor_timestamp,ResortMotion::bodyGyro(data),local.sensorAcc});
            }
        }
    }
    if (ev.type == SDL_EVENT_MOUSE_WHEEL && !DualSenseGamepad() && !InputBindings::InputBlocked()) {
        const float y = ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -ev.wheel.y : ev.wheel.y;
        local.wheelSteps += y;
    }
    if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat && ev.key.scancode == SDL_SCANCODE_F9 &&
        !InputBindings::InputBlocked()) {
        local.mouseReleasedByUser = !local.mouseReleasedByUser;
        if (local.mouseReleasedByUser && local.tilting) {
            local.tilting = false;
            if (SDL_Window* w = SDL_GetWindowFromID(ev.key.windowID)) SDL_SetWindowRelativeMouseMode(w, false);
        }
    }
    if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && local.mouseReleasedByUser &&
        !InputBindings::InputBlocked() && !DualSenseGamepad()) {
        local.mouseReleasedByUser = false;
    }
    if (ev.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        local.mouseReleasedByUser = false;
        if (local.tilting) {
            local.tilting = false;
        }
        if (SDL_Window* w = SDL_GetWindowFromID(ev.window.windowID)) {
            SDL_SetWindowRelativeMouseMode(w, false);
            SDL_SetWindowMouseRect(w, nullptr);
            SDL_SetWindowMouseGrab(w, false);
        }
    }
}

// WPADProbe for the virtual remote. Returns false when chan is not ours.
bool Probe(uint32_t chan, uint32_t typePtr, int32_t& result) {
    if (!VirtualRemoteActive(chan)) return false;
    RemoteScope remote(g_remotes[chan], chan);
    Announce();
    if (typePtr) Memory::Write32(typePtr, VirtualDevice(RequestedMplsMode(chan) != 0));
    result = 0;
    return true;
}

bool IsVirtualRemote(uint32_t chan) { return VirtualRemoteActive(chan); }

}  // namespace ResortWiimote

using namespace ResortWiimote;

// WPAD's calibration getter normally reads hardware control blocks that
// WPADInit HLE never creates. Supply the same signed calibration used by
// Dolphin: pitch/yaw scales decrease, roll increases, zero is 8192.
extern "C" void WPADGetMplsCalibration_HLE(uint32_t chan,uint32_t fast,uint32_t slow) {
    if(!VirtualRemoteActive(chan)) {
        if(chan>=4)return;
        const uint32_t control=Memory::Read32(0x807083D0+chan*4);
        if(fast && slow && control) {
            for(uint32_t i=0;i<28;i+=4) {
                Memory::Write32(fast+i,Memory::Read32(control+2208+i));
                Memory::Write32(slow+i,Memory::Read32(control+2236+i));
            }
        }
        return;
    }
    for(int b=0;b<2;b++) {
        uint32_t out=b?slow:fast;
        if(!out)continue;
        for(int axis=0;axis<3;axis++) {
            Memory::WriteFloat32(out+axis*8,8192);
            Memory::WriteFloat32(out+axis*8+4,axis==2?4352:-4352);
        }
        Memory::Write32(out+24,b?270:1200);
    }
}
PPC_NATIVE_OVERRIDE_VOID(80025830, WPADGetMplsCalibration_HLE,
                         (uint32_t chan,uint32_t fast,uint32_t slow),(chan,fast,slow));

// Complete the virtual MotionPlus activation/calibration command immediately.
// Without its callback KPAD remains in the short startup bias-learning phase,
// which absorbs a sustained swing after about 225 ms.
extern "C" int32_t WPADControlMpls_HLE(uint32_t chan,uint32_t mode,uint32_t callback) {
    (void)mode;
    const int32_t result=VirtualRemoteActive(chan)?0:-1;
    if(callback && TranslatedFunctionRegistry::FindByAddressPtr(callback)) {
        GuestInterruptCallbackContext call;
        call.get()->gpr[3]=chan;call.get()->gpr[4]=static_cast<uint32_t>(result);
        InvokeIndirectCpu(callback,call.get());
    }
    return result;
}
PPC_NATIVE_OVERRIDE(800254C0, WPADControlMpls_HLE, int32_t,
                    (uint32_t chan,uint32_t mode,uint32_t callback),(chan,mode,callback));

// KPADReadEx(chan, KPADStatus* buf, u32 len, s32* err, BOOL keepLastOnNoData) -> number of samples
extern "C" int32_t KPADReadEx_HLE(uint32_t chan, uint32_t buf, uint32_t len, uint32_t errPtr, uint32_t keepLast) {
    if (chan >= 4) {
        if (buf != 0 && len != 0) {
            Zero(buf, guest::kStatusSize);
            Memory::Write8(buf + guest::kDevType, 0xFD);   // WPAD_DEV_NOT_FOUND, as KPAD does
            Memory::Write8(buf + guest::kWpadErr, 0xFF);
        }
        if (errPtr) Memory::Write32(errPtr, static_cast<uint32_t>(guest::kKpadErrNoController));
        return 0;
    }
    RemoteScope remote(g_remotes[chan], chan);
    (void)keepLast;
    int32_t err = guest::kKpadErrNone;
    int32_t written = 0;
    try {
        if (!VirtualRemoteActive(chan) || buf == 0 || len == 0) {
            err = guest::kKpadErrNoController;
            if (buf != 0 && len != 0) {
                Zero(buf, guest::kStatusSize);
                Memory::Write8(buf + guest::kDevType, 0xFD);   // WPAD_DEV_NOT_FOUND, as KPAD does
                Memory::Write8(buf + guest::kWpadErr, 0xFF);
            }
        } else {
            Announce();
            const bool mpls = RequestedMplsMode(chan) != 0;
            // Several readers poll KPAD every frame (EGG::CoreController at 0x801C4728 and the game's own
            // controller at 0x802412F8, each with its own buffer). Advance the remote once per frame and hand every
            // reader the same samples; button edges are tracked per reader buffer so each one sees the press.
            const int stepKey = mkw::netplay::IsDeterministicClockActive()
                                    ? static_cast<int>(mkw::netplay::CurrentFrame())
                                    : g_gxFrameCount;
            if (CurrentRemote().recentCount == 0 || CurrentRemote().stepFrame != stepKey) {
                Step(16, chan);
                CurrentRemote().stepFrame = stepKey;
                ++CurrentRemote().batch;
            }
            if (CurrentRemote().readerBatch[buf] == CurrentRemote().batch) {
                if (errPtr) Memory::Write32(errPtr, static_cast<uint32_t>(-1));
                return 0;
            }
            CurrentRemote().readerBatch[buf] = CurrentRemote().batch;
            const uint32_t n = std::min<uint32_t>(std::min<uint32_t>(len, 16), CurrentRemote().recentCount);
            // Buttons are sampled once per host frame, so every sample of this read has the same hold. The game
            // (0x80241670) takes hold/trig/release from status[0] only, so the edge for this frame goes on the
            // newest sample; the older ones carry hold with no edges (no double presses for code that ORs them).
            uint32_t& readerPrevHold = CurrentRemote().prevHoldByBuffer[buf];
            for (int32_t i = static_cast<int32_t>(n) - 1; i >= 0; --i) {
                const Sample* older = (i + 1 < static_cast<int32_t>(n)) ? &CurrentRemote().recent[i + 1] : nullptr;
                uint32_t edgeBase = i == 0 ? readerPrevHold : CurrentRemote().recent[i].hold;
                WriteStatus(buf + static_cast<uint32_t>(i) * guest::kStatusSize, CurrentRemote().recent[i], older, mpls,
                            edgeBase);
            }
            if (CurrentRemote().log && CurrentRemote().recent[0].hold != readerPrevHold) {
                std::fprintf(stderr, "[wiimote] read chan=%u buf=0x%08X n=%u hold 0x%04X -> 0x%04X mpls=%d ptr=(%.2f,%.2f)%s\n",
                             chan, buf, n, readerPrevHold, CurrentRemote().recent[0].hold, mpls ? 1 : 0,
                             CurrentRemote().recent[0].posX, CurrentRemote().recent[0].posY,
                             CurrentRemote().recent[0].pointerValid ? "" : " offscreen");
            }
            readerPrevHold = CurrentRemote().recent[0].hold;
            // KPAD keeps a copy of the newest status at the start of its channel state.
            const uint32_t state = guest::kKpadStateBase + chan * guest::kKpadStateStride;
            for (uint32_t o = 0; o < guest::kStatusSize; o += 4) Memory::Write32(state + o, Memory::Read32(buf + o));
            written = static_cast<int32_t>(n);
        }
        if (errPtr) Memory::Write32(errPtr, static_cast<uint32_t>(err));
    } catch (const Memory::AccessViolation&) {
        return 0;
    }
    return written;
}
PPC_NATIVE_OVERRIDE(800CB890, KPADReadEx_HLE, int32_t,
                    (uint32_t chan, uint32_t buf, uint32_t len, uint32_t errPtr, uint32_t keepLast),
                    (chan, buf, len, errPtr, keepLast));

// KPAD raw sample copy (KPADGetUnifiedWpadStatus): count 0x40-byte samples, newest first.
extern "C" void KPADGetUnifiedWpadStatus_HLE(uint32_t chan, uint32_t dst, uint32_t count) {
    if (chan >= 4) {
        try {
            count = std::min<uint32_t>(count, 16);
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t a = dst + i * guest::kRawSize;
                Zero(a, guest::kRawSize);
                Memory::Write8(a + guest::kRawDev, 0xFD);
                Memory::Write8(a + guest::kRawErr, 0xFF);
            }
        } catch (const Memory::AccessViolation&) {
        }
        return;
    }
    RemoteScope remote(g_remotes[chan], chan);
    try {
        count = std::min<uint32_t>(count, 16);
        const bool active = VirtualRemoteActive(chan);
        const bool mpls = active && RequestedMplsMode(chan) != 0;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t a = dst + i * guest::kRawSize;
            if (!active) {
                Zero(a, guest::kRawSize);
                Memory::Write8(a + guest::kRawDev, 0xFD);
                Memory::Write8(a + guest::kRawErr, 0xFF);  // WPAD_ERR_NO_CONTROLLER
                continue;
            }
            const uint32_t idx = std::min(i, CurrentRemote().recentCount ? CurrentRemote().recentCount - 1 : 0);
            WriteRaw(a, CurrentRemote().recent[idx], mpls);
        }
    } catch (const Memory::AccessViolation&) {
    }
}
PPC_NATIVE_OVERRIDE_VOID(800CD620, KPADGetUnifiedWpadStatus_HLE, (uint32_t chan, uint32_t dst, uint32_t count),
                         (chan, dst, count));

// WPAD MotionPlus mode query (reads the control block's dev/mode on hardware). The virtual MotionPlus switches
// instantly to whatever mode KPADEnableMpls asked for.
extern "C" uint32_t WPADGetMplsStatus_HLE(uint32_t chan) {
    if (!VirtualRemoteActive(chan)) return 0;
    try {
        return RequestedMplsMode(chan);
    } catch (const Memory::AccessViolation&) {
        return 0;
    }
}
PPC_NATIVE_OVERRIDE(800242E0, WPADGetMplsStatus_HLE, uint32_t, (uint32_t chan), (chan));

// WPADIsDpdEnabled: the HLE'd WPADInit never builds control blocks for the translated getter to read.
extern "C" uint32_t WPADIsDpdEnabled_HLE(uint32_t chan) { return VirtualRemoteActive(chan) ? 1u : 0u; }
PPC_NATIVE_OVERRIDE(80022F90, WPADIsDpdEnabled_HLE, uint32_t, (uint32_t chan), (chan));
