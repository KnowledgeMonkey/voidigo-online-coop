#include "peer_input.hpp"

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
}

int main() {
    TestWireFormat();
    TestRemoteInput();
}
