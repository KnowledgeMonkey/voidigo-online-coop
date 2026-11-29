#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace voidigo {

enum class Action : std::uint16_t {
    Up = 1 << 0,
    Down = 1 << 1,
    Left = 1 << 2,
    Right = 1 << 3,
    Fire = 1 << 4,
    Melee = 1 << 5,
    Dodge = 1 << 6,
    Sprint = 1 << 7,
    Interact = 1 << 8,
    Reload = 1 << 9,
    Ability = 1 << 10,
    Map = 1 << 11,
};

constexpr std::uint16_t kActionMask = 0x0FFF;
constexpr std::int16_t kAimLimit = 32767;

struct InputState {
    std::uint16_t buttons = 0;
    std::int16_t aimX = 0;
    std::int16_t aimY = 0;
};

struct InputFrame {
    std::uint32_t sequence = 0;
    InputState input;
};

// Send fixed-width fields explicitly. The wire format has no platform padding.
using InputPacket = std::array<std::uint8_t, 14>;

constexpr void Write16(InputPacket& bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 8);
}

constexpr std::uint16_t Read16(const InputPacket& bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(bytes[offset] | (static_cast<unsigned>(bytes[offset + 1]) << 8));
}

constexpr std::int16_t DecodeSigned16(std::uint16_t value) {
    const int signedValue = value < 0x8000 ? value : static_cast<int>(value) - 0x10000;
    return static_cast<std::int16_t>(signedValue);
}

constexpr InputPacket EncodeInput(InputFrame frame) {
    InputPacket bytes{'V', 'D', 'G', 1};
    Write16(bytes, 4, static_cast<std::uint16_t>(frame.sequence));
    Write16(bytes, 6, static_cast<std::uint16_t>(frame.sequence >> 16));
    Write16(bytes, 8, frame.input.buttons);
    Write16(bytes, 10, static_cast<std::uint16_t>(frame.input.aimX));
    Write16(bytes, 12, static_cast<std::uint16_t>(frame.input.aimY));
    return bytes;
}

constexpr std::optional<InputFrame> DecodeInput(const InputPacket& bytes) {
    if (bytes[0] != 'V' || bytes[1] != 'D' || bytes[2] != 'G' || bytes[3] != 1) {
        return std::nullopt;
    }
    const auto sequence = static_cast<std::uint32_t>(Read16(bytes, 4)) |
                          (static_cast<std::uint32_t>(Read16(bytes, 6)) << 16);
    const InputState input{Read16(bytes, 8), DecodeSigned16(Read16(bytes, 10)), DecodeSigned16(Read16(bytes, 12))};
    if ((input.buttons & ~kActionMask) || input.aimX < -kAimLimit || input.aimY < -kAimLimit) {
        return std::nullopt;
    }
    return InputFrame{sequence, input};
}

class RemoteInput {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto kTimeout = std::chrono::milliseconds(250);

    bool Receive(const InputPacket& packet, Clock::time_point arrival) {
        const auto decoded = DecodeInput(packet);
        if (!decoded || (last_ && !IsNewer(decoded->sequence, last_->sequence))) {
            return false;
        }
        last_ = decoded;
        arrival_ = arrival;
        return true;
    }

    InputState Current(Clock::time_point now) const {
        // Release the peer's controls after a connection stall.
        return last_ && now - arrival_ < kTimeout ? last_->input : InputState{};
    }

private:
    static constexpr bool IsNewer(std::uint32_t candidate, std::uint32_t previous) {
        const auto difference = candidate - previous;
        return difference != 0 && difference < 0x80000000u;
    }

    std::optional<InputFrame> last_;
    Clock::time_point arrival_{};
};

}  // namespace voidigo
