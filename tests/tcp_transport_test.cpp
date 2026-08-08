#include "../src/tcp_transport.hpp"

#include <cassert>
#include <chrono>
#include <thread>

namespace {

template <class Predicate>
bool wait_for(Predicate predicate) {
    for (int i = 0; i < 200; ++i) {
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
    dusk::multiplayer::TcpTransport client;
    assert(host.start_host(39121));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    assert(client.start_client("127.0.0.1", 39121));

    dusk::multiplayer::wire::Packet hello;
    hello.kind = dusk::multiplayer::wire::Kind::Hello;
    hello.sequence = 1;
    hello.payload = dusk::multiplayer::wire::encode_hello({1234});
    assert(client.send(hello));

    dusk::multiplayer::wire::Packet received;
    assert(wait_for([&] {
        auto packets = host.drain();
        if (packets.empty()) {
            return false;
        }
        received = std::move(packets.front());
        return true;
    }));
    assert(received.kind == dusk::multiplayer::wire::Kind::Hello);
    assert(received.sequence == 1);
    dusk::multiplayer::wire::HelloPayload hello_payload;
    assert(dusk::multiplayer::wire::decode_hello(received.payload, hello_payload));
    assert(hello_payload.client_id == 1234);

    dusk::multiplayer::wire::Packet welcome;
    welcome.kind = dusk::multiplayer::wire::Kind::Welcome;
    welcome.sequence = 2;
    welcome.payload = dusk::multiplayer::wire::encode_welcome({1, 5678});
    assert(host.send(welcome));

    dusk::multiplayer::wire::Packet received_welcome;
    assert(wait_for([&] {
        auto packets = client.drain();
        if (packets.empty() || packets.front().kind != dusk::multiplayer::wire::Kind::Welcome) {
            return false;
        }
        received_welcome = std::move(packets.front());
        return true;
    }));
    dusk::multiplayer::wire::WelcomePayload welcome_payload;
    assert(dusk::multiplayer::wire::decode_welcome(received_welcome.payload, welcome_payload));
    assert(welcome_payload.slot == 1);
    assert(welcome_payload.session_id == 5678);

    dusk::multiplayer::wire::PlayerStatePayload state;
    state.slot = 1;
    state.pos_x = 12.0f;
    state.health = 3;
    dusk::multiplayer::wire::Packet state_packet;
    state_packet.kind = dusk::multiplayer::wire::Kind::PlayerState;
    state_packet.sequence = 3;
    state_packet.payload = dusk::multiplayer::wire::encode_player_state(state);
    assert(client.send(state_packet));
    assert(wait_for([&] {
        auto packets = host.drain();
        if (packets.empty() || packets.front().kind != dusk::multiplayer::wire::Kind::PlayerState) {
            return false;
        }
        dusk::multiplayer::wire::PlayerStatePayload received_state;
        return dusk::multiplayer::wire::decode_player_state(packets.front().payload, received_state) &&
               received_state.slot == 1 && received_state.health == 3;
    }));
}
