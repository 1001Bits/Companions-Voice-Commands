#pragma once

#include <cstdint>
#include <functional>
#include <string_view>

// TCP server for voice events from the external Python listener.
//
// Wire format: each TCP connection delivers one ASCII line of the form
//     CALL <name>\n     <- call companion by name
//     CMD  <name>\n     <- imperative command (TakeJunk, Follow, GoHome, ...)
// The server accepts short-lived connections on a worker thread and invokes
// the registered handler for each parsed line. Handlers run on the worker
// thread; they must marshal any game-state work onto the main thread via
// F4SE::GetTaskInterface()->AddTask(...).
class IpcServer
{
public:
    using CallHandler    = std::function<void(std::string_view name)>;
    using CommandHandler = std::function<void(std::string_view name)>;

    static IpcServer& Get();

    // Bind to 127.0.0.1:port and spawn the accept-loop thread. Idempotent;
    // returns true if running after the call.
    bool Start(std::uint16_t port, CallHandler call_handler, CommandHandler cmd_handler);

    // Close the listening socket and join the worker thread. Safe to call
    // multiple times. (F4SE plugins lack a clean unload path, so this is
    // mostly for completeness — the OS reclaims the thread on process exit.)
    void Stop();

private:
    IpcServer() = default;
    ~IpcServer();
    IpcServer(const IpcServer&) = delete;
    IpcServer& operator=(const IpcServer&) = delete;
};
