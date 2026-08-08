#pragma once

#include <cstddef>
#include <cstdint>
#include <cmath>
#include <bit>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace dusk::multiplayer::wire {

constexpr uint32_t kMagic = 0x444C4D31; // DLM1
constexpr uint16_t kVersion = 1;
constexpr size_t kHeaderBytes = 28;
constexpr size_t kMaxPayloadBytes = 1024 * 1024;
constexpr size_t kMaxWorldActors = 2048;
constexpr size_t kMaxEventNameBytes = 63;

enum class Kind : uint8_t {
    Hello = 1,
    Welcome = 2,
    Ping = 3,
    PlayerState = 4,
    WorldSnapshot = 5,
};

struct Packet {
    Kind kind = Kind::Ping;
    uint8_t flags = 0;
    uint64_t sequence = 0;
    uint64_t tick = 0;
    std::vector<uint8_t> payload;
};

struct HelloPayload {
    uint64_t client_id = 0;
};

struct WelcomePayload {
    uint8_t slot = 0;
    uint64_t session_id = 0;
};

struct PlayerStatePayload {
    uint8_t slot = 0;
    uint8_t flags = 0;
    int8_t room = 0;
    int16_t health = 0;
    int16_t angle_y = 0;
    uint16_t mode = 0;
    float pos_x = 0.0f;
    float pos_y = 0.0f;
    float pos_z = 0.0f;
    float speed_x = 0.0f;
    float speed_y = 0.0f;
    float speed_z = 0.0f;
};

struct ActorStatePayload {
    uint32_t net_id = 0;
    uint16_t profile = 0;
    uint16_t set_id = 0;
    uint32_t parameters = 0;
    int8_t room = 0;
    uint8_t argument = 0;
    uint16_t flags = 0;
    int16_t health = 0;
    int16_t angle_x = 0;
    int16_t angle_y = 0;
    int16_t angle_z = 0;
    float pos_x = 0.0f;
    float pos_y = 0.0f;
    float pos_z = 0.0f;
    float scale_x = 1.0f;
    float scale_y = 1.0f;
    float scale_z = 1.0f;
    float speed_x = 0.0f;
    float speed_y = 0.0f;
    float speed_z = 0.0f;
};

struct WorldSnapshotPayload {
    uint64_t stage_id = 0;
    int8_t room = 0;
    uint8_t event_mode = 0;
    uint16_t event_flag = 0;
    uint32_t zone_switches = 0;
    std::string event_name;
    std::vector<ActorStatePayload> actors;
};

inline void append_u16(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back(static_cast<uint8_t>(value));
    out.push_back(static_cast<uint8_t>(value >> 8));
}

inline void append_u32(std::vector<uint8_t>& out, uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<uint8_t>(value >> shift));
    }
}

inline void append_u64(std::vector<uint8_t>& out, uint64_t value) {
    for (unsigned shift = 0; shift < 64; shift += 8) {
        out.push_back(static_cast<uint8_t>(value >> shift));
    }
}

inline void append_f32(std::vector<uint8_t>& out, float value) {
    append_u32(out, std::bit_cast<uint32_t>(value));
}

inline uint16_t read_u16(const uint8_t* data) {
    return static_cast<uint16_t>(data[0]) | static_cast<uint16_t>(data[1]) << 8;
}

inline uint32_t read_u32(const uint8_t* data) {
    uint32_t value = 0;
    for (unsigned shift = 0; shift < 32; shift += 8) {
        value |= static_cast<uint32_t>(data[shift / 8]) << shift;
    }
    return value;
}

inline uint64_t read_u64(const uint8_t* data) {
    uint64_t value = 0;
    for (unsigned shift = 0; shift < 64; shift += 8) {
        value |= static_cast<uint64_t>(data[shift / 8]) << shift;
    }
    return value;
}

inline float read_f32(const uint8_t* data) {
    return std::bit_cast<float>(read_u32(data));
}

inline bool finite(float value) {
    return std::isfinite(value);
}

inline bool finite(const ActorStatePayload& actor) {
    return finite(actor.pos_x) && finite(actor.pos_y) && finite(actor.pos_z) &&
           finite(actor.scale_x) && finite(actor.scale_y) && finite(actor.scale_z) &&
           finite(actor.speed_x) && finite(actor.speed_y) && finite(actor.speed_z);
}

inline bool encode(const Packet& packet, std::vector<uint8_t>& out) {
    if (packet.payload.size() > kMaxPayloadBytes) {
        return false;
    }

    out.clear();
    out.reserve(kHeaderBytes + packet.payload.size());
    append_u32(out, kMagic);
    append_u16(out, kVersion);
    out.push_back(static_cast<uint8_t>(packet.kind));
    out.push_back(packet.flags);
    append_u64(out, packet.sequence);
    append_u64(out, packet.tick);
    append_u32(out, static_cast<uint32_t>(packet.payload.size()));
    out.insert(out.end(), packet.payload.begin(), packet.payload.end());
    return true;
}

inline bool decode(std::span<const uint8_t> bytes, Packet& out) {
    if (bytes.size() < kHeaderBytes || read_u32(bytes.data()) != kMagic ||
        read_u16(bytes.data() + 4) != kVersion || bytes[6] < static_cast<uint8_t>(Kind::Hello) ||
        bytes[6] > static_cast<uint8_t>(Kind::WorldSnapshot)) {
        return false;
    }

    const uint32_t payload_bytes = read_u32(bytes.data() + 24);
    if (payload_bytes > kMaxPayloadBytes || bytes.size() != kHeaderBytes + payload_bytes) {
        return false;
    }

    out.kind = static_cast<Kind>(bytes[6]);
    out.flags = bytes[7];
    out.sequence = read_u64(bytes.data() + 8);
    out.tick = read_u64(bytes.data() + 16);
    out.payload.assign(bytes.begin() + kHeaderBytes, bytes.end());
    return true;
}

inline std::vector<uint8_t> encode_hello(const HelloPayload& payload) {
    std::vector<uint8_t> out;
    out.reserve(sizeof(payload.client_id));
    append_u64(out, payload.client_id);
    return out;
}

inline bool decode_hello(std::span<const uint8_t> bytes, HelloPayload& out) {
    if (bytes.size() != sizeof(out.client_id)) {
        return false;
    }
    out.client_id = read_u64(bytes.data());
    return true;
}

inline std::vector<uint8_t> encode_welcome(const WelcomePayload& payload) {
    std::vector<uint8_t> out;
    out.reserve(1 + sizeof(payload.session_id));
    out.push_back(payload.slot);
    append_u64(out, payload.session_id);
    return out;
}

inline bool decode_welcome(std::span<const uint8_t> bytes, WelcomePayload& out) {
    if (bytes.size() != 1 + sizeof(out.session_id)) {
        return false;
    }
    out.slot = bytes[0];
    out.session_id = read_u64(bytes.data() + 1);
    return true;
}

inline std::vector<uint8_t> encode_player_state(const PlayerStatePayload& payload) {
    std::vector<uint8_t> out;
    out.reserve(34);
    out.push_back(payload.slot);
    out.push_back(payload.flags);
    out.push_back(static_cast<uint8_t>(payload.room));
    out.push_back(0);
    append_u16(out, static_cast<uint16_t>(payload.health));
    append_u16(out, static_cast<uint16_t>(payload.angle_y));
    append_u16(out, payload.mode);
    append_f32(out, payload.pos_x);
    append_f32(out, payload.pos_y);
    append_f32(out, payload.pos_z);
    append_f32(out, payload.speed_x);
    append_f32(out, payload.speed_y);
    append_f32(out, payload.speed_z);
    return out;
}

inline bool decode_player_state(std::span<const uint8_t> bytes, PlayerStatePayload& out) {
    if (bytes.size() != 34 || bytes[3] != 0) {
        return false;
    }
    out.slot = bytes[0];
    out.flags = bytes[1];
    out.room = static_cast<int8_t>(bytes[2]);
    out.health = static_cast<int16_t>(read_u16(bytes.data() + 4));
    out.angle_y = static_cast<int16_t>(read_u16(bytes.data() + 6));
    out.mode = read_u16(bytes.data() + 8);
    out.pos_x = read_f32(bytes.data() + 10);
    out.pos_y = read_f32(bytes.data() + 14);
    out.pos_z = read_f32(bytes.data() + 18);
    out.speed_x = read_f32(bytes.data() + 22);
    out.speed_y = read_f32(bytes.data() + 26);
    out.speed_z = read_f32(bytes.data() + 30);
    return std::isfinite(out.pos_x) && std::isfinite(out.pos_y) && std::isfinite(out.pos_z) &&
           std::isfinite(out.speed_x) && std::isfinite(out.speed_y) && std::isfinite(out.speed_z);
}

inline std::vector<uint8_t> encode_world_snapshot(const WorldSnapshotPayload& payload) {
    if (payload.event_name.size() > kMaxEventNameBytes ||
        payload.actors.size() > kMaxWorldActors) {
        return {};
    }
    for (const ActorStatePayload& actor : payload.actors) {
        if (actor.net_id == 0 || !finite(actor)) {
            return {};
        }
    }

    constexpr size_t kActorBytes = 60;
    std::vector<uint8_t> out;
    out.reserve(20 + payload.event_name.size() + payload.actors.size() * kActorBytes);
    append_u64(out, payload.stage_id);
    out.push_back(static_cast<uint8_t>(payload.room));
    out.push_back(payload.event_mode);
    append_u16(out, payload.event_flag);
    append_u32(out, payload.zone_switches);
    append_u16(out, static_cast<uint16_t>(payload.actors.size()));
    out.push_back(static_cast<uint8_t>(payload.event_name.size()));
    out.push_back(0);
    out.insert(out.end(), payload.event_name.begin(), payload.event_name.end());
    for (const ActorStatePayload& actor : payload.actors) {
        append_u32(out, actor.net_id);
        append_u16(out, actor.profile);
        append_u16(out, actor.set_id);
        append_u32(out, actor.parameters);
        out.push_back(static_cast<uint8_t>(actor.room));
        out.push_back(actor.argument);
        append_u16(out, actor.flags);
        append_u16(out, static_cast<uint16_t>(actor.health));
        append_u16(out, static_cast<uint16_t>(actor.angle_x));
        append_u16(out, static_cast<uint16_t>(actor.angle_y));
        append_u16(out, static_cast<uint16_t>(actor.angle_z));
        append_f32(out, actor.pos_x);
        append_f32(out, actor.pos_y);
        append_f32(out, actor.pos_z);
        append_f32(out, actor.scale_x);
        append_f32(out, actor.scale_y);
        append_f32(out, actor.scale_z);
        append_f32(out, actor.speed_x);
        append_f32(out, actor.speed_y);
        append_f32(out, actor.speed_z);
    }
    return out;
}

inline bool decode_world_snapshot(std::span<const uint8_t> bytes, WorldSnapshotPayload& out) {
    constexpr size_t kHeaderBytes = 20;
    constexpr size_t kActorBytes = 60;
    if (bytes.size() < kHeaderBytes || bytes[19] != 0) {
        return false;
    }

    const uint16_t actor_count = read_u16(bytes.data() + 16);
    const uint8_t event_name_bytes = bytes[18];
    if (actor_count > kMaxWorldActors || event_name_bytes > kMaxEventNameBytes ||
        bytes.size() < kHeaderBytes + event_name_bytes ||
        (bytes.size() - kHeaderBytes - event_name_bytes) !=
            static_cast<size_t>(actor_count) * kActorBytes) {
        return false;
    }

    out.stage_id = read_u64(bytes.data());
    out.room = static_cast<int8_t>(bytes[8]);
    out.event_mode = bytes[9];
    out.event_flag = read_u16(bytes.data() + 10);
    out.zone_switches = read_u32(bytes.data() + 12);
    out.event_name.assign(reinterpret_cast<const char*>(bytes.data() + kHeaderBytes),
                          event_name_bytes);
    out.actors.clear();
    out.actors.reserve(actor_count);

    size_t offset = kHeaderBytes + event_name_bytes;
    for (uint16_t index = 0; index < actor_count; ++index) {
        const uint8_t* data = bytes.data() + offset;
        ActorStatePayload actor;
        actor.net_id = read_u32(data);
        actor.profile = read_u16(data + 4);
        actor.set_id = read_u16(data + 6);
        actor.parameters = read_u32(data + 8);
        actor.room = static_cast<int8_t>(data[12]);
        actor.argument = data[13];
        actor.flags = read_u16(data + 14);
        actor.health = static_cast<int16_t>(read_u16(data + 16));
        actor.angle_x = static_cast<int16_t>(read_u16(data + 18));
        actor.angle_y = static_cast<int16_t>(read_u16(data + 20));
        actor.angle_z = static_cast<int16_t>(read_u16(data + 22));
        actor.pos_x = read_f32(data + 24);
        actor.pos_y = read_f32(data + 28);
        actor.pos_z = read_f32(data + 32);
        actor.scale_x = read_f32(data + 36);
        actor.scale_y = read_f32(data + 40);
        actor.scale_z = read_f32(data + 44);
        actor.speed_x = read_f32(data + 48);
        actor.speed_y = read_f32(data + 52);
        actor.speed_z = read_f32(data + 56);
        if (actor.net_id == 0 || !finite(actor)) {
            return false;
        }
        out.actors.push_back(actor);
        offset += kActorBytes;
    }
    return true;
}

inline uint32_t payload_bytes(std::span<const uint8_t> header) {
    return header.size() >= kHeaderBytes ? read_u32(header.data() + 24) : 0;
}

} // namespace dusk::multiplayer::wire
