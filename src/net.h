// Minimal Winsock UDP helpers.
#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

struct Winsock {
    Winsock() { WSADATA d; if (WSAStartup(MAKEWORD(2, 2), &d)) throw std::runtime_error("WSAStartup failed"); }
    ~Winsock() { WSACleanup(); }
};

class UdpSender {
public:
    explicit UdpSender(const std::string& hostPort) {
        const auto colon = hostPort.rfind(':');
        if (colon == std::string::npos) throw std::runtime_error("expected HOST:PORT, got " + hostPort);
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        if (getaddrinfo(hostPort.substr(0, colon).c_str(), hostPort.substr(colon + 1).c_str(), &hints, &res))
            throw std::runtime_error("cannot resolve " + hostPort);
        std::memcpy(&to_, res->ai_addr, sizeof to_);
        freeaddrinfo(res);
        s_ = socket(AF_INET, SOCK_DGRAM, 0);
        if (s_ == INVALID_SOCKET) throw std::runtime_error("cannot create UDP socket");
        const BOOL on = TRUE;
        setsockopt(s_, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&on), sizeof on);
    }
    ~UdpSender() { closesocket(s_); }
    UdpSender(const UdpSender&) = delete;
    template <class Packet> void send(const Packet& p) {
        sendto(s_, reinterpret_cast<const char*>(p.data()), int(p.size()), 0, reinterpret_cast<sockaddr*>(&to_), sizeof to_);
    }
private:
    SOCKET s_;
    sockaddr_in to_{};
};

class UdpReceiver {
public:
    explicit UdpReceiver(int port) {
        s_ = socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(u_short(port));
        if (s_ == INVALID_SOCKET || bind(s_, reinterpret_cast<sockaddr*>(&a), sizeof a))
            throw std::runtime_error("cannot listen on UDP port " + std::to_string(port));
        const DWORD timeoutMs = 200;  // lets the receive loop notice shutdown
        setsockopt(s_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof timeoutMs);
    }
    ~UdpReceiver() { closesocket(s_); }
    UdpReceiver(const UdpReceiver&) = delete;
    int receive(uint8_t* buf, int size) { return recv(s_, reinterpret_cast<char*>(buf), size, 0); }  // <= 0: nothing
private:
    SOCKET s_;
};
