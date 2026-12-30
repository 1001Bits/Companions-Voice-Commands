#include "PCH.h"
#include "IpcServer.h"

#include <WinSock2.h>
#include <WS2tcpip.h>

#include <atomic>
#include <string>
#include <thread>

#pragma comment(lib, "Ws2_32.lib")

namespace
{
    std::atomic<bool>            g_running{ false };
    std::atomic<SOCKET>          g_listen_sock{ INVALID_SOCKET };
    std::thread                  g_thread;
    IpcServer::CallHandler       g_call_handler;
    IpcServer::CommandHandler    g_cmd_handler;
    bool                         g_wsa_started{ false };

    constexpr int kRecvTimeoutMs = 1000;
    constexpr int kMaxLineBytes  = 256;
    constexpr std::string_view   kCallPrefix = "CALL ";
    constexpr std::string_view   kCmdPrefix  = "CMD ";

    void HandleClient(SOCKET client) noexcept
    {
        DWORD timeout = kRecvTimeoutMs;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO,
            reinterpret_cast<const char*>(&timeout), sizeof(timeout));

        std::string buf;
        buf.reserve(kMaxLineBytes);
        char chunk[64];

        while (buf.size() < kMaxLineBytes) {
            int n = recv(client, chunk, static_cast<int>(sizeof(chunk)), 0);
            if (n <= 0) break;
            buf.append(chunk, chunk + n);
            if (buf.find('\n') != std::string::npos) break;
        }
        closesocket(client);

        const auto nl = buf.find('\n');
        if (nl == std::string::npos) {
            logger::debug("ipc: no newline in {} bytes, dropping", buf.size());
            return;
        }
        std::string_view line(buf.data(), nl);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.remove_suffix(1);
        }

        if (line.size() > kCallPrefix.size() &&
            line.substr(0, kCallPrefix.size()) == kCallPrefix) {
            std::string_view name = line.substr(kCallPrefix.size());
            if (g_call_handler) g_call_handler(name);
            return;
        }
        if (line.size() > kCmdPrefix.size() &&
            line.substr(0, kCmdPrefix.size()) == kCmdPrefix) {
            std::string_view name = line.substr(kCmdPrefix.size());
            if (g_cmd_handler) g_cmd_handler(name);
            return;
        }
        logger::warn("ipc: unknown message: '{}'", line);
    }

    void AcceptLoop(SOCKET listen_sock) noexcept
    {
        while (g_running.load(std::memory_order_acquire)) {
            SOCKET client = accept(listen_sock, nullptr, nullptr);
            if (client == INVALID_SOCKET) {
                if (!g_running.load(std::memory_order_acquire)) break;
                const int err = WSAGetLastError();
                if (err == WSAEINTR || err == WSAENOTSOCK) break;
                logger::warn("ipc: accept failed wsa={}", err);
                continue;
            }
            HandleClient(client);
        }
        logger::info("ipc: accept loop exiting");
    }
}

IpcServer& IpcServer::Get()
{
    static IpcServer instance;
    return instance;
}

IpcServer::~IpcServer()
{
    Stop();
}

bool IpcServer::Start(std::uint16_t port, CallHandler call_handler, CommandHandler cmd_handler)
{
    if (g_running.load(std::memory_order_acquire)) {
        return true;
    }

    if (!g_wsa_started) {
        WSADATA wsa{};
        const int rc = WSAStartup(MAKEWORD(2, 2), &wsa);
        if (rc != 0) {
            logger::error("ipc: WSAStartup failed rc={}", rc);
            return false;
        }
        g_wsa_started = true;
    }

    SOCKET sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) {
        logger::error("ipc: socket() failed wsa={}", WSAGetLastError());
        return false;
    }

    int reuse = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR,
        reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        logger::error("ipc: bind 127.0.0.1:{} failed wsa={}", port, WSAGetLastError());
        closesocket(sock);
        return false;
    }
    if (listen(sock, 4) == SOCKET_ERROR) {
        logger::error("ipc: listen failed wsa={}", WSAGetLastError());
        closesocket(sock);
        return false;
    }

    g_call_handler = std::move(call_handler);
    g_cmd_handler  = std::move(cmd_handler);
    g_listen_sock.store(sock, std::memory_order_release);
    g_running.store(true, std::memory_order_release);
    g_thread = std::thread([sock] { AcceptLoop(sock); });

    logger::info("ipc: listening on 127.0.0.1:{}", port);
    return true;
}

void IpcServer::Stop()
{
    if (!g_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    SOCKET sock = g_listen_sock.exchange(INVALID_SOCKET, std::memory_order_acq_rel);
    if (sock != INVALID_SOCKET) {
        shutdown(sock, SD_BOTH);
        closesocket(sock);
    }
    if (g_thread.joinable()) {
        g_thread.join();
    }
    if (g_wsa_started) {
        WSACleanup();
        g_wsa_started = false;
    }
}
