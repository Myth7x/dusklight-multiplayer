#include "../src/tcp_transport.hpp"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <thread>
#include <utility>
#include <vector>

namespace {

template <class Predicate>
bool wait_for(Predicate predicate) {
    for (int i = 0; i < 300; ++i) {
        if (predicate()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

} // namespace

int main() {
    dusk::multiplayer::TcpTransport host;
    dusk::multiplayer::TcpTransport client_one;
    dusk::multiplayer::TcpTransport client_two;
    assert(host.start_host(39122));
    assert(client_one.start_client("127.0.0.1", 39122));
    assert(client_two.start_client("127.0.0.1", 39122));

    for (uint64_t id : {101ULL, 202ULL}) {
        dusk::multiplayer::wire::Packet hello;
        hello.kind = dusk::multiplayer::wire::Kind::Hello;
        hello.sequence = id;
        hello.payload = dusk::multiplayer::wire::encode_hello({id});
        assert((id == 101 ? client_one : client_two).send(std::move(hello)));
    }

    std::vector<dusk::multiplayer::TcpTransport::ReceivedPacket> hellos;
    assert(wait_for([&] {
        auto packets = host.drain_received();
        hellos.insert(hellos.end(), std::make_move_iterator(packets.begin()),
                      std::make_move_iterator(packets.end()));
        return hellos.size() >= 2;
    }));
    assert(std::count_if(hellos.begin(), hellos.end(), [](const auto& received) {
               return received.packet.kind == dusk::multiplayer::wire::Kind::Hello;
           }) == 2);

    uint8_t peer_one = 0;
    uint8_t peer_two = 0;
    for (const auto& received : hellos) {
        dusk::multiplayer::wire::HelloPayload hello;
        assert(dusk::multiplayer::wire::decode_hello(received.packet.payload, hello));
        if (hello.client_id == 101) {
            peer_one = received.peer_id;
        } else if (hello.client_id == 202) {
            peer_two = received.peer_id;
        }
    }
    assert(peer_one != 0 && peer_two != 0 && peer_one != peer_two);

    for (const auto& target : std::vector<std::pair<uint8_t, uint8_t>>{{peer_one, 1}, {peer_two, 2}}) {
        dusk::multiplayer::wire::Packet welcome;
        welcome.kind = dusk::multiplayer::wire::Kind::Welcome;
        welcome.payload = dusk::multiplayer::wire::encode_welcome({target.second, 404});
        assert(host.send_to(target.first, std::move(welcome)));
    }
    assert(wait_for([&] {
        auto packets = client_one.drain();
        return std::any_of(packets.begin(), packets.end(), [](const auto& packet) {
            dusk::multiplayer::wire::WelcomePayload welcome;
            return packet.kind == dusk::multiplayer::wire::Kind::Welcome &&
                   dusk::multiplayer::wire::decode_welcome(packet.payload, welcome) &&
                   welcome.slot == 1;
        });
    }));
    assert(wait_for([&] {
        auto packets = client_two.drain();
        return std::any_of(packets.begin(), packets.end(), [](const auto& packet) {
            dusk::multiplayer::wire::WelcomePayload welcome;
            return packet.kind == dusk::multiplayer::wire::Kind::Welcome &&
                   dusk::multiplayer::wire::decode_welcome(packet.payload, welcome) &&
                   welcome.slot == 2;
        });
    }));

    dusk::multiplayer::wire::Packet broadcast;
    broadcast.kind = dusk::multiplayer::wire::Kind::Ping;
    broadcast.sequence = 303;
    broadcast.payload = {7, 8, 9};
    assert(host.send(broadcast));

    auto got_broadcast = [](dusk::multiplayer::TcpTransport& client) {
        auto packets = client.drain();
        return std::any_of(packets.begin(), packets.end(), [](const auto& packet) {
            return packet.kind == dusk::multiplayer::wire::Kind::Ping && packet.sequence == 303;
        });
    };
    bool one_received = false;
    bool two_received = false;
    assert(wait_for([&] {
        one_received = one_received || got_broadcast(client_one);
        two_received = two_received || got_broadcast(client_two);
        return one_received && two_received;
    }));

    for (uint8_t slot : {1, 2}) {
        dusk::multiplayer::wire::PlayerStatePayload state;
        state.slot = slot;
        state.pos_x = static_cast<float>(slot * 10);
        dusk::multiplayer::wire::Packet update;
        update.kind = dusk::multiplayer::wire::Kind::PlayerState;
        update.sequence = slot;
        update.payload = dusk::multiplayer::wire::encode_player_state(state);
        assert((slot == 1 ? client_one : client_two).send(std::move(update)));
    }

    std::vector<uint8_t> slots;
    assert(wait_for([&] {
        for (auto& packet : host.drain()) {
            if (packet.kind != dusk::multiplayer::wire::Kind::PlayerState) {
                continue;
            }
            dusk::multiplayer::wire::PlayerStatePayload state;
            if (dusk::multiplayer::wire::decode_player_state(packet.payload, state)) {
                slots.push_back(state.slot);
            }
        }
        return slots.size() >= 2;
    }));
    assert(std::find(slots.begin(), slots.end(), 1) != slots.end());
    assert(std::find(slots.begin(), slots.end(), 2) != slots.end());
}
