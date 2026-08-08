#include "../src/protocol.hpp"

#include <cassert>
#include <cstdint>
#include <vector>
#include <cmath>

int main() {
    dusk::multiplayer::wire::Packet input;
    input.kind = dusk::multiplayer::wire::Kind::Hello;
    input.flags = 3;
    input.sequence = 42;
    input.tick = 99;
    input.payload = {0, 1, 2, 255};

    std::vector<uint8_t> encoded;
    assert(dusk::multiplayer::wire::encode(input, encoded));

    dusk::multiplayer::wire::Packet output;
    assert(dusk::multiplayer::wire::decode(encoded, output));
    assert(output.kind == input.kind);
    assert(output.flags == input.flags);
    assert(output.sequence == input.sequence);
    assert(output.tick == input.tick);
    assert(output.payload == input.payload);

    encoded[0] ^= 1;
    assert(!dusk::multiplayer::wire::decode(encoded, output));

    using namespace dusk::multiplayer::wire;
    const HelloPayload hello{0x1234567890abcdef};
    HelloPayload hello_out;
    assert(decode_hello(encode_hello(hello), hello_out));
    assert(hello_out.client_id == hello.client_id);

    WelcomePayload welcome{1, 0x0102030405060708};
    WelcomePayload welcome_out;
    assert(decode_welcome(encode_welcome(welcome), welcome_out));
    assert(welcome_out.slot == welcome.slot);
    assert(welcome_out.session_id == welcome.session_id);

    PlayerStatePayload player;
    player.slot = 1;
    player.room = -3;
    player.health = 42;
    player.angle_y = -120;
    player.mode = 7;
    player.pos_x = 1.5f;
    player.pos_y = -2.25f;
    player.pos_z = 3.75f;
    player.speed_x = 0.25f;
    player.speed_y = -0.5f;
    player.speed_z = 1.0f;
    PlayerStatePayload player_out;
    assert(decode_player_state(encode_player_state(player), player_out));
    assert(player_out.slot == player.slot);
    assert(player_out.room == player.room);
    assert(player_out.health == player.health);
    assert(player_out.angle_y == player.angle_y);
    assert(player_out.mode == player.mode);
    assert(std::abs(player_out.pos_x - player.pos_x) < 0.001f);
    assert(std::abs(player_out.speed_y - player.speed_y) < 0.001f);

    WorldSnapshotPayload snapshot;
    snapshot.stage_id = 0x0102030405060708;
    snapshot.room = 2;
    snapshot.event_mode = 4;
    snapshot.event_flag = 9;
    snapshot.zone_switches = 0x80000001;
    snapshot.event_name = "demo_event";
    ActorStatePayload actor;
    actor.net_id = 17;
    actor.profile = 0x1234;
    actor.set_id = 5;
    actor.parameters = 0xaabbccdd;
    actor.room = 2;
    actor.argument = 6;
    actor.flags = 3;
    actor.health = 12;
    actor.angle_y = -300;
    actor.pos_x = 10.0f;
    actor.scale_y = 2.0f;
    actor.speed_z = -1.0f;
    snapshot.actors.push_back(actor);
    WorldSnapshotPayload snapshot_out;
    const std::vector<uint8_t> snapshot_bytes = encode_world_snapshot(snapshot);
    assert(!snapshot_bytes.empty());
    assert(decode_world_snapshot(snapshot_bytes, snapshot_out));
    assert(snapshot_out.stage_id == snapshot.stage_id);
    assert(snapshot_out.event_name == snapshot.event_name);
    assert(snapshot_out.zone_switches == snapshot.zone_switches);
    assert(snapshot_out.actors.size() == 1);
    assert(snapshot_out.actors[0].net_id == actor.net_id);
    assert(snapshot_out.actors[0].parameters == actor.parameters);
    assert(std::abs(snapshot_out.actors[0].scale_y - actor.scale_y) < 0.001f);

    snapshot_out.actors[0].pos_x = NAN;
    assert(encode_world_snapshot(snapshot_out).empty());
}
