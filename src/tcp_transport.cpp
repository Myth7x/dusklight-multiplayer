#include "tcp_transport.hpp"

#include <array>
#include <chrono>
#include <cerrno>
#include <cstring>
#include <algorithm>

#ifdef _WIN32
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "Ws2_32.lib")
using socket_t = SOCKET;
constexpr socket_t kInvalidSocket = INVALID_SOCKET;
static void close_socket(socket_t socket) { closesocket(socket); }
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
constexpr socket_t kInvalidSocket = -1;
static void close_socket(socket_t socket) { close(socket); }
#endif

namespace dusk::multiplayer {
namespace {

#ifdef _WIN32
bool start_windows_sockets() {
    WSADATA data{};
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
}
#endif

bool send_all(socket_t socket, const uint8_t* data, size_t size) {
    while (size > 0) {
        const int sent = send(socket, reinterpret_cast<const char*>(data), static_cast<int>(size), 0);
        if (sent <= 0) {
            return false;
        }
        data += sent;
        size -= static_cast<size_t>(sent);
    }
    return true;
}

bool connect_socket(const std::string& host, uint16_t port, socket_t& out) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    const std::string service = std::to_string(port);
    addrinfo* addresses = nullptr;
    if (getaddrinfo(host.c_str(), service.c_str(), &hints, &addresses) != 0) {
        return false;
    }

    for (addrinfo* address = addresses; address != nullptr; address = address->ai_next) {
        socket_t socket = static_cast<socket_t>(::socket(
            address->ai_family, address->ai_socktype, address->ai_protocol));
        if (socket == kInvalidSocket) {
            continue;
        }
        if (::connect(socket, address->ai_addr, static_cast<int>(address->ai_addrlen)) == 0) {
            out = socket;
            freeaddrinfo(addresses);
            return true;
        }
        close_socket(socket);
    }

    freeaddrinfo(addresses);
    return false;
}

socket_t make_listener(uint16_t port) {
    socket_t socket = static_cast<socket_t>(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (socket == kInvalidSocket) {
        return kInvalidSocket;
    }

    int reuse = 1;
    setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
        listen(socket, 1) != 0) {
        close_socket(socket);
        return kInvalidSocket;
    }
    return socket;
}

} // namespace

TcpTransport::~TcpTransport() {
    stop();
}

bool TcpTransport::start_host(uint16_t port) {
    stop();
    {
        std::lock_guard lock(m_mutex);
        m_running = true;
        m_error.clear();
    }
    m_thread = std::jthread([this, port](std::stop_token stop) { run_host(port, stop); });
    return true;
}

bool TcpTransport::start_client(const std::string& host, uint16_t port) {
    stop();
    {
        std::lock_guard lock(m_mutex);
        m_running = true;
        m_error.clear();
    }
    m_thread = std::jthread([this, host, port](std::stop_token stop) {
        run_client(host, port, stop);
    });
    return true;
}

void TcpTransport::stop() {
    if (m_thread.joinable()) {
        m_thread.request_stop();
        m_thread.join();
    }
    std::lock_guard lock(m_mutex);
    m_running = false;
    m_outbound.clear();
    m_inbound.clear();
    m_disconnected_peers.clear();
}

bool TcpTransport::running() const {
    std::lock_guard lock(m_mutex);
    return m_running;
}

bool TcpTransport::send(wire::Packet packet) {
    return send_to(0, std::move(packet));
}

bool TcpTransport::send_to(uint8_t peer_id, wire::Packet packet) {
    std::vector<uint8_t> encoded;
    if (!wire::encode(packet, encoded)) {
        return false;
    }
    std::lock_guard lock(m_mutex);
    if (!m_running || m_outbound.size() >= 256) {
        return false;
    }
    m_outbound.push_back({peer_id, std::move(encoded)});
    return true;
}

std::vector<wire::Packet> TcpTransport::drain() {
    std::vector<wire::Packet> packets;
    for (ReceivedPacket& received : drain_received()) {
        packets.push_back(std::move(received.packet));
    }
    return packets;
}

std::vector<TcpTransport::ReceivedPacket> TcpTransport::drain_received() {
    std::lock_guard lock(m_mutex);
    std::vector<ReceivedPacket> packets;
    packets.reserve(m_inbound.size());
    while (!m_inbound.empty()) {
        packets.push_back(std::move(m_inbound.front()));
        m_inbound.pop_front();
    }
    return packets;
}

std::vector<uint8_t> TcpTransport::drain_disconnected_peers() {
    std::lock_guard lock(m_mutex);
    std::vector<uint8_t> peers;
    peers.reserve(m_disconnected_peers.size());
    while (!m_disconnected_peers.empty()) {
        peers.push_back(m_disconnected_peers.front());
        m_disconnected_peers.pop_front();
    }
    return peers;
}

std::string TcpTransport::take_error() {
    std::lock_guard lock(m_mutex);
    std::string error = std::move(m_error);
    m_error.clear();
    return error;
}

void TcpTransport::set_error(std::string message, bool fatal) {
    std::lock_guard lock(m_mutex);
    if (m_error.empty()) {
        m_error = std::move(message);
    }
    if (fatal) {
        m_running = false;
    }
}

void TcpTransport::note_error(std::string message) {
    set_error(std::move(message), false);
}

void TcpTransport::run_host(uint16_t port, std::stop_token stop) {
#ifdef _WIN32
    if (!start_windows_sockets()) {
        set_error("WSAStartup failed");
        return;
    }
#endif
    const socket_t listener = make_listener(port);
    if (listener == kInvalidSocket) {
        set_error("failed to listen on loopback port " + std::to_string(port));
#ifdef _WIN32
        WSACleanup();
#endif
        return;
    }

    run_peer_set(static_cast<uintptr_t>(listener), true, stop);
    close_socket(listener);
#ifdef _WIN32
    WSACleanup();
#endif
}

void TcpTransport::run_client(std::string host, uint16_t port, std::stop_token stop) {
#ifdef _WIN32
    if (!start_windows_sockets()) {
        set_error("WSAStartup failed");
        return;
    }
#endif

    while (!stop.stop_requested()) {
        socket_t socket = kInvalidSocket;
        if (!connect_socket(host, port, socket)) {
            note_error("failed to connect to " + host + ":" + std::to_string(port));
            for (int attempt = 0; attempt < 10 && !stop.stop_requested(); ++attempt) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }
        run_peer_set(static_cast<uintptr_t>(socket), false, stop);
        if (!stop.stop_requested()) {
            for (int attempt = 0; attempt < 10 && !stop.stop_requested(); ++attempt) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
    }
#ifdef _WIN32
    WSACleanup();
#endif
}

void TcpTransport::run_peer_set(uintptr_t listener_value, bool host, std::stop_token stop) {
    struct Peer {
        uint8_t id = 0;
        socket_t socket = kInvalidSocket;
        std::vector<uint8_t> receive_buffer;
        std::deque<std::vector<uint8_t>> outbound;
    };

    constexpr size_t kMaxPeers = 8;
    const socket_t listener = static_cast<socket_t>(listener_value);
    std::vector<Peer> peers;
    uint8_t next_peer_id = 1;
    if (!host) {
        peers.push_back({1, listener, {}, {}});
    }
    std::array<uint8_t, 16 * 1024> receive_chunk{};

    auto receive_packets = [&](Peer& peer) {
        const int received = recv(peer.socket, reinterpret_cast<char*>(receive_chunk.data()),
                                  static_cast<int>(receive_chunk.size()), 0);
        if (received <= 0) {
            return false;
        }
        peer.receive_buffer.insert(peer.receive_buffer.end(), receive_chunk.begin(),
                                   receive_chunk.begin() + received);

        while (peer.receive_buffer.size() >= wire::kHeaderBytes) {
            const uint32_t payload_size = wire::payload_bytes(peer.receive_buffer);
            if (payload_size > wire::kMaxPayloadBytes) {
                note_error("packet payload too large");
                return false;
            }
            const size_t packet_size = wire::kHeaderBytes + payload_size;
            if (peer.receive_buffer.size() < packet_size) {
                break;
            }

            wire::Packet packet;
            if (!wire::decode(std::span(peer.receive_buffer.data(), packet_size), packet)) {
                note_error("invalid packet");
                return false;
            }
            {
                std::lock_guard lock(m_mutex);
                if (m_inbound.size() < 4096) {
                    m_inbound.push_back({peer.id, std::move(packet)});
                }
            }
            // ponytail: compact small control packets; switch to a ring buffer after snapshot traffic exists.
            peer.receive_buffer.erase(peer.receive_buffer.begin(),
                                      peer.receive_buffer.begin() + packet_size);
        }
        return true;
    };

    while (!stop.stop_requested()) {
        std::deque<OutboundPacket> outbound;
        {
            std::lock_guard lock(m_mutex);
            outbound.swap(m_outbound);
        }
        for (auto& packet : outbound) {
            for (Peer& peer : peers) {
                if ((packet.peer_id == 0 || packet.peer_id == peer.id) &&
                    peer.outbound.size() < 256) {
                    if (packet.peer_id == 0) {
                        peer.outbound.push_back(packet.bytes);
                    } else {
                        peer.outbound.push_back(std::move(packet.bytes));
                    }
                }
            }
        }

        fd_set readable;
        fd_set writable;
        FD_ZERO(&readable);
        FD_ZERO(&writable);
        int max_fd = 0;
        if (host) {
            FD_SET(listener, &readable);
#ifndef _WIN32
            max_fd = listener;
#endif
        }
        for (const Peer& peer : peers) {
            FD_SET(peer.socket, &readable);
            if (!peer.outbound.empty()) {
                FD_SET(peer.socket, &writable);
            }
#ifndef _WIN32
            max_fd = std::max(max_fd, peer.socket);
#endif
        }

        timeval timeout{0, 50'000};
#ifdef _WIN32
        const int ready = select(0, &readable, &writable, nullptr, &timeout);
#else
        const int ready = select(max_fd + 1, &readable, &writable, nullptr, &timeout);
#endif
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            set_error("socket select failed");
            break;
        }

        if (host && FD_ISSET(listener, &readable)) {
            sockaddr_storage address{};
            socklen_t address_size = sizeof(address);
            const socket_t client = accept(listener, reinterpret_cast<sockaddr*>(&address), &address_size);
            if (client != kInvalidSocket) {
                if (peers.size() < kMaxPeers) {
                    peers.push_back({next_peer_id++, client, {}, {}});
                } else {
                    close_socket(client);
                    note_error("multiplayer peer limit reached");
                }
            }
        }

        for (size_t i = 0; i < peers.size();) {
            Peer& peer = peers[i];
            bool disconnected = false;
            if (FD_ISSET(peer.socket, &writable)) {
                while (!peer.outbound.empty()) {
                    const auto& packet = peer.outbound.front();
                    if (!send_all(peer.socket, packet.data(), packet.size())) {
                        disconnected = true;
                        break;
                    }
                    peer.outbound.pop_front();
                }
            }
            if (!disconnected && FD_ISSET(peer.socket, &readable) && !receive_packets(peer)) {
                disconnected = true;
            }
            if (!disconnected) {
                ++i;
                continue;
            }

            close_socket(peer.socket);
            if (host) {
                std::lock_guard lock(m_mutex);
                if (m_disconnected_peers.size() < 64) {
                    m_disconnected_peers.push_back(peer.id);
                }
            }
            peers.erase(peers.begin() + static_cast<ptrdiff_t>(i));
            if (host) {
                note_error("multiplayer peer disconnected");
            } else {
                note_error("socket closed");
                break;
            }
        }
    }

    for (Peer& peer : peers) {
        close_socket(peer.socket);
    }
}

} // namespace dusk::multiplayer
