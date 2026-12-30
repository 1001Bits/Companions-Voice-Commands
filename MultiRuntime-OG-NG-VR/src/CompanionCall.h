#pragma once

#include <cstdint>
#include <functional>
#include <string_view>

// Game-side handler invoked when a voice CALL event arrives from the Python
// listener. Resolves the requested companion and issues an in-game "walk to
// player" command. Must run on the game thread; main.cpp marshals onto it via
// F4SE::GetTaskInterface().
namespace CompanionCall
{
    // RE::TESFormID is uint32_t — declared here directly to keep this header
    // free of CommonLibF4 includes for callers that only need the accessor.
    using FormID = std::uint32_t;

    void Run(std::string_view requestedName);

    // Register a custom companion at runtime (from custom_companions.json, supplied
    // by the listener over IPC) so Run()/the resolver treat it like a built-in.
    // Call on the game thread. modName = esp/esm; localRefID = 24-bit placed-ref id.
    void RegisterCustom(std::string_view name, std::string_view modName, std::uint32_t localRefID);

    // The companion that's currently "active" for voice commands. Set by Run()
    // on every successful CALL and persists until replaced. Used by the CMD
    // path (TakeJunk / GiveAll / Follow / GoHome) to know which actor to act
    // on. Returns 0 if no companion has been called yet this session.
    FormID GetLastCommandedFid();

    // False on runtimes we don't have engine offsets for (NG / "AE"). CMD
    // handlers that call engine functions should bail when this is false to
    // avoid running OG addresses against NG memory (crash).
    bool RuntimeSupported();

    // Tell the active companion to hold position (kStay) via the full command-
    // install chain — the same path that makes come-here reliably take — with NO
    // auto-reset, so the hold persists until the next command. (The old bare
    // favor got wiped ~10s later by the call's cleanup reset.)
    void IssueHold(FormID fid);

    // Send the active companion to walk to a world position/ref (kMove) via the
    // full command-install chain — like come-here — so they actually path there.
    // No auto-reset: they hold at the spot until the next command. (The bare
    // favor used before didn't drive the AI — same issue Wait had.)
    void IssueGoTo(FormID companionFid, FormID targetFid);

    // True if the actor is a *genuinely recruited* active companion: a member
    // of CurrentCompanionFaction that we did NOT just temporarily enroll for a
    // come-here command. Lets the Follow command decide recruit vs. resume.
    bool IsRecruitedCompanion(FormID fid);

    // Forget that WE put this fid in CurrentCompanionFaction, so the scheduled
    // reset leaves them alone once they are a real follower.
    void ForgetFactionAdd(FormID fid);

    // True if the companion is loaded in the world and within call earshot of the
    // player. Gates recruiting: a name misheard from ambient audio must not enlist
    // someone across the map or someone you have never met.
    bool IsWithinEarshot(FormID fid);

    // TESDataHandler, or nullptr when it cannot be trusted on this runtime.
    // Always use this instead of RE::TESDataHandler::GetSingleton() directly.
    RE::TESDataHandler* SafeDataHandler();

    // Drop a fid from the "we temporarily added it to CurrentCompanionFaction"
    // set. Call after permanently recruiting an actor (Papyrus SetCompanion) so
    // the scheduled come-here reset won't strip its faction membership.

    // Quest-safety checks. IsActorInScene: the NPC is in a scripted dialogue/
    // quest scene — commands should be suppressed so we don't disrupt it.
    // ActorHasQuestPackage: the NPC is running a quest-owned AI package — we
    // should not permanently recruit them (would hijack their quest role).
    bool IsActorInScene(FormID fid);
    bool ActorHasQuestPackage(FormID fid);

    // Command a companion to walk to a world object. activate=true (kInspect)
    // walks there and activates it (terminals); activate=false (kMove) just walks
    // to it so a door opens on arrival (no remote opening from a distance).

    // Walk the companion to a world object (kMove) and auto-activate it (kInspect)
    // only once they're physically close — so doors/terminals are opened/used on
    // arrival, in one command, never from a distance.
    void WalkToAndActivate(FormID companionFid, FormID targetFid);

    // Run onArrival on the game thread once the companion is standing next to
    // the player (~2 m). If already adjacent, runs immediately; otherwise sends
    // them walking to the player (same come-here as a name call) and fires when
    // they reach you. Used so take/give only transfer after the companion has
    // arrived — never from a distance.
    // walkIfFar=true (default): if the companion isn't adjacent, send them to the
    // player and fire onArrival on arrival. walkIfFar=false: only fire if they're
    // ALREADY next to the player, otherwise skip — used by take/give so items
    // can't transfer to a distant companion.
    void WhenNearPlayer(FormID companionFid, std::function<void()> onArrival, bool walkIfFar = true);

    // Automatron robot companions (Ada, built robots) have NO voice lines for the
    // base-game command/greeting topics — their audio lives only under DLCRobot.esm.
    // If the companion is a robot (voice type sourced from DLCRobot.esm), speak the
    // matching DLCRobot topic (greeting when called, "waiting for input" as a command
    // ack) and return true; return false for normal companions so the caller falls
    // back to the usual Fallout4.esm topic. commandAck=false → greeting, true → ack.
    bool SpeakRobotAck(FormID companionFid, bool commandAck);

    // Recruit/dismiss via the engine "player teammate" flag (pure C++; no VM).
    // on=true → the actor permanently follows the player (lightweight follower);
    // on=false → stops following. Also syncs CurrentCompanionFaction membership.
    // Returns false on runtimes where the offset isn't mapped (non-VR).
    bool SetTeammate(FormID fid, bool on);
}
