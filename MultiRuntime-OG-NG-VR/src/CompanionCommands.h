#pragma once

#include <cstdint>
#include <string_view>

// Voice-command handlers (distinct from companion-by-name calls handled by
// CompanionCall::Run). Each command operates on the *implicit* target: the
// last-called companion, falling back to whoever is currently in
// CurrentCompanionFaction.
//
// Wire side: lines arriving as "CMD <name>\n" via the IpcServer get routed
// here. <name> is one of: TakeJunk, GiveAll, Follow, GoHome.
namespace CompanionCommands
{
    void Run(std::string_view command);

    // If fid is Dogmeat, play a bark (he has no dialogue) via the Papyrus bridge.
    // No-op for any other companion. Used for his command/call acknowledgements.
    void BarkDogmeat(std::uint32_t fid);
}
