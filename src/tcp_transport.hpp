#pragma once

#include "protocol.hpp"

#include <cstdint>
#include <deque>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace dusk::multiplayer {

class TcpTransport {
public:
    struct ReceivedPacket {
        uint8_t peer_id = 0;
        wire::Packet packet;
    };

    ~TcpTransport();

    bool start_host(uint16_t port);
    bool start_client(const std::string& host, uint16_t port);
    void stop();

    bool running() const;
    bool send(wire::Packet packet);
    bool send_to(uint8_t peer_id, wire::Packet packet);
    std::vector<wire::Packet> drain();
    std::vector<ReceivedPacket> drain_received();
    std::vector<uint8_t> drain_disconnected_peers();
    std::string take_error();

private:
    void run_host(uint16_t port, std::stop_token stop);
    void run_client(std::string host, uint16_t port, std::stop_token stop);
    void run_peer_set(uintptr_t listener, bool host, std::stop_token stop);
    void set_error(std::string message, bool fatal = true);
    void note_error(std::string message);

    mutable std::mutex m_mutex;
    struct OutboundPacket {
        uint8_t peer_id = 0;
        std::vector<uint8_t> bytes;
    };
    std::deque<OutboundPacket> m_outbound;
    std::deque<ReceivedPacket> m_inbound;
    std::deque<uint8_t> m_disconnected_peers;
    std::string m_error;
    std::jthread m_thread;
    bool m_running = false;
};

} // namespace dusk::multiplayer
