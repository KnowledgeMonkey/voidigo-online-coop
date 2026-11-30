#include "peer_input.hpp"
#include "shared_run.hpp"

#include <cstdlib>
#include <iostream>

namespace {
using namespace voidigo;
using namespace std::chrono_literals;

void Require(bool condition, const char* description) {
    if (!condition) {
        std::cerr << description << '\n';
        std::exit(1);
    }
}

constexpr auto kFire = static_cast<std::uint16_t>(Action::Fire);
constexpr auto kLeft = static_cast<std::uint16_t>(Action::Left);

void TestWireFormat() {
    const InputFrame frame{0xBA98FEDCu, {kFire | kLeft, -32767, 32767}};
    const auto bytes = EncodeInput(frame);
    const InputPacket expected{'V', 'D', 'G', 1, 0xDC, 0xFE, 0x98, 0xBA, 0x14, 0, 1, 0x80, 0xFF, 0x7F};
    Require(bytes == expected, "The frame does not match the wire format");
    const auto decoded = DecodeInput(bytes);
    Require(decoded && decoded->sequence == frame.sequence && decoded->input.buttons == frame.input.buttons &&
            decoded->input.aimX == frame.input.aimX && decoded->input.aimY == frame.input.aimY,
            "The frame did not survive a round trip");

    auto invalid = bytes;
    invalid[0] = 'X';
    Require(!DecodeInput(invalid), "A frame with the wrong signature was accepted");
    invalid = bytes;
    invalid[3] = 2;
    Require(!DecodeInput(invalid), "An unsupported wire version was accepted");
    invalid = bytes;
    invalid[9] = 0x80;
    Require(!DecodeInput(invalid), "A reserved action bit was accepted");
    invalid = bytes;
    invalid[10] = 0;
    Require(!DecodeInput(invalid), "An invalid aim component was accepted");
}

void TestRemoteInput() {
    RemoteInput leftPeer;
    RemoteInput rightPeer;
    const auto start = RemoteInput::Clock::time_point{};
    const auto a = EncodeInput({0xFFFFFFFEu, {kFire, -520, 700}});
    const auto b = EncodeInput({0xFFFFFFFFu, {kLeft, 10, -50}});
    const auto c = EncodeInput({0, {kFire, 90, -45}});
    Require(leftPeer.Current(start).buttons == 0, "A new peer must begin with neutral controls");
    Require(leftPeer.Receive(a, start), "The first sequence was rejected");
    Require(leftPeer.Receive(b, start + 1ms), "The next sequence was rejected");
    Require(rightPeer.Receive(a, start + 1ms), "An independent peer could not receive input");
    Require(leftPeer.Current(start + 2ms).buttons == kLeft && rightPeer.Current(start + 2ms).buttons == kFire,
            "The peers shared input state");
    Require(leftPeer.Receive(c, start + 3ms), "The valid sequence wrap was rejected");
    Require(!leftPeer.Receive(b, start + 4ms), "An out-of-order packet was accepted");
    Require(!leftPeer.Receive(c, start + 200ms), "A duplicate refreshed the watchdog");
    Require(leftPeer.Current(start + 252ms).buttons == kFire, "The signal was cleared too early");
    const auto expired = leftPeer.Current(start + 253ms);
    Require(expired.buttons == 0 && expired.aimX == 0 && expired.aimY == 0, "A stalled peer left controls held");
}

void TestSharedRun() {
    constexpr auto seed = 123456789u;
    const auto packet = EncodeSeed({SeedPhase::Offer, seed});
    const auto decoded = DecodeSeed(packet);
    Require(decoded && decoded->phase == SeedPhase::Offer && decoded->seed == seed, "The run seed did not round-trip");
    Require(!DecodeSeed(EncodeSeed({SeedPhase::Begin, 0})), "A zero seed was accepted");
    Require(!DecodeSeed(EncodeSeed({SeedPhase::Accept, 0x80000000u})), "An out-of-range seed was accepted");
    auto invalid = packet;
    invalid[4] = 4;
    Require(!DecodeSeed(invalid), "An unknown run phase was accepted");
    const auto checkpoint = DecodeCheckpoint(EncodeCheckpoint({360, 0x2091AE42}));
    Require(checkpoint && checkpoint->frame == 360 && checkpoint->digest == 0x2091AE42,
            "The run checkpoint did not survive a round trip");
    Require(!DecodeCheckpoint(packet) && IsCheckpointFrame(240) && !IsCheckpointFrame(239),
            "The run packet types or checkpoint schedule overlap");
    const auto areaSeed = SeedForArea(seed, 6, 12);
    Require(areaSeed > 0 && areaSeed <= 0x7FFFFFFFu && areaSeed != SeedForArea(seed, 6, 13) &&
            areaSeed != SeedForArea(seed, 7, 12), "The area seed did not depend on the area's identity");

    RunInputs host;
    RunInputs guest;
    constexpr auto beginning = RunInputs::kDelay;
    Require(!host.Queue(0, {0, {kFire}}), "An input was accepted during neutral padding");
    for (std::uint32_t frame = 0; frame < beginning; ++frame) {
        const auto hostPair = host.Advance();
        const auto guestPair = guest.Advance();
        Require(hostPair && guestPair && (*hostPair)[0].buttons == 0 && (*guestPair)[1].buttons == 0,
                "Both clients should start with the same neutral padding");
    }
    Require(host.Queue(0, {beginning, {kFire}}) && guest.Queue(1, {beginning, {kLeft}}), "Could not queue local input");
    Require(!host.Advance() && !guest.Advance(), "Simulation advanced without both inputs");
    Require(host.Queue(1, {beginning + 1, {}}), "A future input was rejected");
    Require(!host.Advance() && host.NextFrame() == beginning, "Future input was applied to the current frame");
    Require(host.Queue(1, {beginning, {kLeft}}) && guest.Queue(0, {beginning, {kFire}}), "Could not queue peer input");
    Require(!host.Queue(1, {beginning, {}}), "A duplicate replaced an accepted input");
    const auto hostPair = host.Advance();
    const auto guestPair = guest.Advance();
    Require(hostPair && guestPair && (*hostPair)[0].buttons == (*guestPair)[0].buttons &&
            (*hostPair)[1].buttons == (*guestPair)[1].buttons, "The two clients applied different frame orders");
    Require(!host.Queue(0, {beginning, {kFire}}), "A stale input was accepted");
    Require(!host.Queue(1, {beginning + 100, {kLeft}}), "A distant input was accepted");
    Require(host.Queue(0, {beginning + 1, {}}), "Could not queue the next local input");
    const auto release = host.Advance();
    Require(release && (*release)[0].buttons == 0 && (*release)[1].buttons == 0, "A short input pulse became held");
}
}

int main() {
    TestWireFormat();
    TestRemoteInput();
    TestSharedRun();
}
