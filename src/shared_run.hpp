#pragma once

#include "peer_input.hpp"

namespace voidigo {

enum class SeedPhase : std::uint8_t { Offer = 1, Accept, Begin };

struct SeedMessage {
    SeedPhase phase;
    std::uint32_t seed;
};

constexpr InputPacket EncodeSeed(SeedMessage message) {
    InputPacket packet{'V', 'D', 'S', 1, static_cast<std::uint8_t>(message.phase)};
    Write16(packet, 6, static_cast<std::uint16_t>(message.seed));
    Write16(packet, 8, static_cast<std::uint16_t>(message.seed >> 16));
    return packet;
}

constexpr std::optional<SeedMessage> DecodeSeed(const InputPacket& packet) {
    if (packet[0] != 'V' || packet[1] != 'D' || packet[2] != 'S' || packet[3] != 1 || packet[5] != 0 ||
        Read16(packet, 10) != 0 || Read16(packet, 12) != 0) {
        return std::nullopt;
    }
    if (packet[4] < static_cast<std::uint8_t>(SeedPhase::Offer) || packet[4] > static_cast<std::uint8_t>(SeedPhase::Begin)) {
        return std::nullopt;
    }
    const auto seed = static_cast<std::uint32_t>(Read16(packet, 6)) |
                      (static_cast<std::uint32_t>(Read16(packet, 8)) << 16);
    if (seed == 0 || seed > 0x7FFFFFFFu) {
        return std::nullopt;
    }
    return SeedMessage{static_cast<SeedPhase>(packet[4]), seed};
}

struct RunCheckpoint {
    std::uint32_t frame;
    std::uint32_t digest;
};

constexpr InputPacket EncodeCheckpoint(RunCheckpoint checkpoint) {
    InputPacket packet{'V', 'D', 'C', 1};
    Write16(packet, 4, static_cast<std::uint16_t>(checkpoint.frame));
    Write16(packet, 6, static_cast<std::uint16_t>(checkpoint.frame >> 16));
    Write16(packet, 8, static_cast<std::uint16_t>(checkpoint.digest));
    Write16(packet, 10, static_cast<std::uint16_t>(checkpoint.digest >> 16));
    return packet;
}

constexpr std::optional<RunCheckpoint> DecodeCheckpoint(const InputPacket& packet) {
    if (packet[0] != 'V' || packet[1] != 'D' || packet[2] != 'C' || packet[3] != 1 || Read16(packet, 12) != 0) {
        return std::nullopt;
    }
    const auto frame = static_cast<std::uint32_t>(Read16(packet, 4)) |
                       (static_cast<std::uint32_t>(Read16(packet, 6)) << 16);
    const auto digest = static_cast<std::uint32_t>(Read16(packet, 8)) |
                        (static_cast<std::uint32_t>(Read16(packet, 10)) << 16);
    return RunCheckpoint{frame, digest};
}

constexpr bool IsCheckpointFrame(std::uint32_t frame) { return frame >= 240 && frame % 120 == 0; }

constexpr std::uint32_t SeedForArea(std::uint32_t runSeed, std::uint32_t world, std::uint32_t area) {
    auto seed = runSeed ^ (world * 0x9E3779B9u) ^ (area * 0x85EBCA6Bu);
    seed = (seed ^ (seed >> 16)) * 0x7FEB352Du;
    seed = (seed ^ (seed >> 15)) * 0x846CA68Bu;
    seed = (seed ^ (seed >> 16)) & 0x7FFFFFFFu;
    return seed ? seed : 1;
}

// Store delayed input by simulation frame. A missing input holds the simulation at its current frame.
class RunInputs {
public:
    static constexpr std::uint32_t kDelay = 4;

    std::uint32_t NextFrame() const { return nextFrame_; }

    bool Queue(int slot, InputFrame frame) {
        const auto ahead = frame.sequence - nextFrame_;
        if (slot < 0 || slot > 1 || ahead >= kCapacity || (!started_ && nextFrame_ < kDelay && frame.sequence < kDelay)) {
            return false;
        }
        auto& pending = frames_[slot][frame.sequence % kCapacity];
        if (pending) {
            return false;
        }
        pending = frame.input;
        return true;
    }

    std::optional<std::array<InputState, 2>> Advance() {
        if (nextFrame_ < kDelay && !started_) {
            ++nextFrame_;
            return std::array<InputState, 2>{};
        }
        const auto index = nextFrame_ % kCapacity;
        auto& first = frames_[0][index];
        auto& second = frames_[1][index];
        if (!first || !second) {
            return std::nullopt;
        }
        const std::array<InputState, 2> pair{*first, *second};
        first.reset();
        second.reset();
        started_ = true;
        ++nextFrame_;
        return pair;
    }

private:
    static constexpr std::size_t kCapacity = 32;
    std::array<std::optional<InputState>, kCapacity> frames_[2]{};
    std::uint32_t nextFrame_ = 0;
    bool started_ = false;
};

}  // namespace voidigo
