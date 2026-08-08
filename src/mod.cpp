#include "mods/service.hpp"
#include "mods/svc/config.h"
#include "mods/svc/log.h"

#include "d/actor/d_a_player.h"

#include "remote_collision.hpp"
#include "tcp_transport.hpp"
#include "world_sync.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>

DEFINE_MOD();
IMPORT_SERVICE(ConfigService, svc_config);
IMPORT_SERVICE(LogService, svc_log);

using dusk::multiplayer::TcpTransport;
using dusk::multiplayer::RemotePlayerCollision;
using dusk::multiplayer::WorldSync;
namespace wire = dusk::multiplayer::wire;

namespace {

ConfigVarHandle g_mode;
ConfigVarHandle g_host;
ConfigVarHandle g_port;
TcpTransport g_transport;
std::string g_applied_mode;
std::string g_applied_host;
int64_t g_applied_port = 0;
uint64_t g_sequence = 0;
uint64_t g_frame = 0;
uint64_t g_client_id = 0;
uint64_t g_session_id = 0;
uint8_t g_slot = 0;
bool g_joined = false;
constexpr uint8_t kSlotCount = 9;
std::array<wire::PlayerStatePayload, kSlotCount> g_remote_players{};
std::array<bool, kSlotCount> g_remote_player_valid{};
std::array<RemotePlayerCollision, kSlotCount> g_remote_collisions{};
std::unordered_map<uint64_t, uint8_t> g_client_slots;
std::unordered_map<uint8_t, uint8_t> g_peer_slots;
WorldSync g_world;
bool g_logged_remote_player = false;
bool g_logged_world_snapshot = false;
bool g_logged_collision = false;

uint64_t new_id() {
    return static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) ^
           reinterpret_cast<uintptr_t>(&g_sequence);
}

bool read_string(ConfigVarHandle handle, char* buffer, size_t size) {
    return svc_config->get_string(mod_ctx, handle, buffer, size, nullptr) == MOD_OK;
}

bool read_config(std::string& mode, std::string& host, int64_t& port) {
    char mode_buffer[16]{};
    char host_buffer[256]{};
    if (!read_string(g_mode, mode_buffer, sizeof(mode_buffer)) ||
        !read_string(g_host, host_buffer, sizeof(host_buffer)) ||
        svc_config->get_int(mod_ctx, g_port, &port) != MOD_OK) {
        return false;
    }
    mode = mode_buffer;
    host = host_buffer;
    return port >= 1 && port <= 65535;
}

bool register_config() {
    ConfigVarDesc mode = CONFIG_VAR_DESC_INIT;
    mode.name = "mode";
    mode.type = CONFIG_VAR_STRING;
    mode.default_string = "off";
    if (svc_config->register_var(mod_ctx, &mode, &g_mode) != MOD_OK) {
        return false;
    }

    ConfigVarDesc host = CONFIG_VAR_DESC_INIT;
    host.name = "host";
    host.type = CONFIG_VAR_STRING;
    host.default_string = "127.0.0.1";
    if (svc_config->register_var(mod_ctx, &host, &g_host) != MOD_OK) {
        return false;
    }

    ConfigVarDesc port = CONFIG_VAR_DESC_INIT;
    port.name = "port";
    port.type = CONFIG_VAR_INT;
    port.default_int = 30120;
    return svc_config->register_var(mod_ctx, &port, &g_port) == MOD_OK;
}

void stop_transport() {
    g_transport.stop();
    g_world.reset();
    g_applied_mode.clear();
    g_joined = false;
    g_slot = 0;
    g_remote_player_valid.fill(false);
    g_logged_remote_player = false;
    g_logged_world_snapshot = false;
    g_logged_collision = false;
    g_client_slots.clear();
    g_peer_slots.clear();
}

bool capture_player_state(uint8_t slot, wire::PlayerStatePayload& out) {
    daPy_py_c* player = daPy_getPlayerActorClass();
    if (player == nullptr) {
        return false;
    }

    out.slot = slot;
    out.room = player->current.roomNo;
    out.health = player->health;
    out.angle_y = player->current.angle.y;
    out.mode = player->mMode;
    out.pos_x = player->current.pos.x;
    out.pos_y = player->current.pos.y;
    out.pos_z = player->current.pos.z;
    out.speed_x = player->speed.x;
    out.speed_y = player->speed.y;
    out.speed_z = player->speed.z;
    return true;
}

void send_player_state() {
    if (!g_joined) {
        return;
    }

    wire::PlayerStatePayload state;
    if (!capture_player_state(g_slot, state)) {
        return;
    }

    wire::Packet packet;
    packet.kind = wire::Kind::PlayerState;
    packet.sequence = ++g_sequence;
    packet.tick = g_frame;
    packet.payload = wire::encode_player_state(state);
    g_transport.send(std::move(packet));
}

void send_world_snapshot() {
    if (g_applied_mode != "host") {
        return;
    }
    wire::Packet packet;
    packet.kind = wire::Kind::WorldSnapshot;
    packet.sequence = ++g_sequence;
    packet.tick = g_frame;
    packet.payload = wire::encode_world_snapshot(g_world.capture());
    if (!packet.payload.empty()) {
        g_transport.send(std::move(packet));
    }
}

uint8_t allocate_slot(uint64_t client_id) {
    if (const auto existing = g_client_slots.find(client_id); existing != g_client_slots.end()) {
        return existing->second;
    }
    for (uint8_t slot = 1; slot < kSlotCount; ++slot) {
        if (std::find_if(g_client_slots.begin(), g_client_slots.end(),
                         [slot](const auto& entry) { return entry.second == slot; }) ==
            g_client_slots.end()) {
            g_client_slots[client_id] = slot;
            return slot;
        }
    }
    return 0;
}

void submit_remote_collisions() {
    for (uint8_t slot = 0; slot < kSlotCount; ++slot) {
        if (slot != g_slot && g_remote_player_valid[slot]) {
            if (g_remote_collisions[slot].submit(g_remote_players[slot]) && !g_logged_collision) {
                g_logged_collision = true;
                svc_log->info(mod_ctx, "multiplayer remote player collision resolved");
            }
        }
    }
}

void apply_config() {
    std::string mode;
    std::string host;
    int64_t port = 0;
    if (!read_config(mode, host, port)) {
        svc_log->warn(mod_ctx, "invalid multiplayer configuration");
        stop_transport();
        return;
    }

    if (mode == "off") {
        stop_transport();
        return;
    }
    if (mode != "host" && mode != "client") {
        svc_log->warn(mod_ctx, "multiplayer.mode must be off, host, or client");
        stop_transport();
        return;
    }

    if (mode == g_applied_mode && host == g_applied_host && port == g_applied_port) {
        return;
    }

    stop_transport();
    const bool started = mode == "host"
        ? g_transport.start_host(static_cast<uint16_t>(port))
        : g_transport.start_client(host, static_cast<uint16_t>(port));
    if (!started) {
        svc_log->error(mod_ctx, "failed to start multiplayer transport");
        return;
    }
    g_applied_mode = mode;
    g_applied_host = host;
    g_applied_port = port;
    g_joined = mode == "host";
    g_slot = 0;
    svc_log->info(mod_ctx, mode == "host" ? "multiplayer host listening" : "multiplayer client connecting");

    if (mode == "client") {
        wire::Packet hello;
        hello.kind = wire::Kind::Hello;
        hello.sequence = ++g_sequence;
        hello.payload = wire::encode_hello({g_client_id});
        g_transport.send(std::move(hello));
    }
}

} // namespace

extern "C" {

MOD_EXPORT ModResult mod_initialize(ModError*) {
    if (!register_config()) {
        return MOD_ERROR;
    }
    g_client_id = new_id();
    g_session_id = new_id();
    svc_log->info(mod_ctx, "multiplayer transport ready; set mod config mode to host or client");
    return MOD_OK;
}

MOD_EXPORT ModResult mod_update(ModError*) {
    ++g_frame;
    apply_config();

    for (const uint8_t peer_id : g_transport.drain_disconnected_peers()) {
        const auto peer = g_peer_slots.find(peer_id);
        if (peer == g_peer_slots.end()) {
            continue;
        }
        const uint8_t slot = peer->second;
        g_remote_player_valid[slot] = false;
        g_peer_slots.erase(peer);
        for (auto it = g_client_slots.begin(); it != g_client_slots.end(); ++it) {
            if (it->second == slot) {
                g_client_slots.erase(it);
                break;
            }
        }
    }

    for (TcpTransport::ReceivedPacket& received : g_transport.drain_received()) {
        wire::Packet& packet = received.packet;
        if (packet.kind == wire::Kind::Hello && g_applied_mode == "host") {
            wire::HelloPayload hello;
            if (!wire::decode_hello(packet.payload, hello)) {
                svc_log->warn(mod_ctx, "invalid multiplayer hello");
                continue;
            }

            const uint8_t slot = allocate_slot(hello.client_id);
            if (slot == 0) {
                svc_log->warn(mod_ctx, "multiplayer slot limit reached");
                continue;
            }
            g_peer_slots[received.peer_id] = slot;
            wire::Packet welcome;
            welcome.kind = wire::Kind::Welcome;
            welcome.sequence = ++g_sequence;
            welcome.payload = wire::encode_welcome({slot, g_session_id});
            g_transport.send_to(received.peer_id, std::move(welcome));
            svc_log->info(mod_ctx, "multiplayer client joined");
        } else if (packet.kind == wire::Kind::Welcome && g_applied_mode == "client") {
            wire::WelcomePayload welcome;
            if (!wire::decode_welcome(packet.payload, welcome) || welcome.slot == 0 ||
                welcome.slot >= kSlotCount) {
                svc_log->warn(mod_ctx, "invalid multiplayer welcome");
                continue;
            }
            g_slot = welcome.slot;
            g_joined = true;
            svc_log->info(mod_ctx, "multiplayer host accepted client");
        } else if (packet.kind == wire::Kind::PlayerState) {
            wire::PlayerStatePayload state;
            if (!wire::decode_player_state(packet.payload, state)) {
                svc_log->warn(mod_ctx, "invalid multiplayer player state");
                continue;
            }
            if (g_applied_mode == "host") {
                const auto peer = g_peer_slots.find(received.peer_id);
                if (peer == g_peer_slots.end()) {
                    continue;
                }
                state.slot = peer->second;
                g_remote_players[state.slot] = state;
                g_remote_player_valid[state.slot] = true;
                packet.payload = wire::encode_player_state(state);
                g_transport.send(std::move(packet));
            } else if (state.slot < kSlotCount && state.slot != g_slot) {
                g_remote_players[state.slot] = state;
                g_remote_player_valid[state.slot] = true;
                if (!g_logged_remote_player) {
                    g_logged_remote_player = true;
                    svc_log->info(mod_ctx, "multiplayer remote player state received");
                }
            }
        } else if (packet.kind == wire::Kind::WorldSnapshot && g_applied_mode == "client") {
            wire::WorldSnapshotPayload snapshot;
            if (!wire::decode_world_snapshot(packet.payload, snapshot)) {
                svc_log->warn(mod_ctx, "invalid multiplayer world snapshot");
                continue;
            }
            g_world.apply(snapshot);
            if (!g_logged_world_snapshot) {
                g_logged_world_snapshot = true;
                svc_log->info(mod_ctx, "multiplayer world snapshot applied");
            }
        }
    }

    if ((g_frame % 3) == 0) {
        send_player_state();
    }
    if ((g_frame % 6) == 0) {
        send_world_snapshot();
    }
    submit_remote_collisions();

    if (const std::string error = g_transport.take_error(); !error.empty()) {
        svc_log->warn(mod_ctx, error.c_str());
    }
    return MOD_OK;
}

MOD_EXPORT ModResult mod_shutdown(ModError*) {
    stop_transport();
    return MOD_OK;
}

}
