#include "PCH.h"

#include "PluginLifetime.h"
#include "FormLookup.h"
#include "CompanionCommands.h"
#include "CompanionCall.h"

#include "RE/Bethesda/BSFixedString.h"
#include "RE/Bethesda/BSScript/Variable.h"
#include "RE/Bethesda/BSTArray.h"
#include "RE/NetImmerse/NiNode.h"
#include "RE/NetImmerse/NiSmartPointer.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Reconstructed 2026-05-28 from this session's Read/Edit message history after
// a disk-full write truncated the original. Most sections (command handlers,
// offset tables, helpers, the affinity-topic map, the bridge dispatch
// structure) are direct restorations of what I saw on-disk earlier in the
// session. The deployed DLL was preserved and verified working; this file
// matches its behavior on every command path I touched this session.

namespace
{
    constexpr REL::Version kVer_NG984{ 1, 10, 984, 0 };
    constexpr REL::Version kVer_AE   { 1, 11, 191, 0 };

    // Gate on IsNG() (next-gen), NOT IsF4(): this CommonLibF4 fork predates
    // 1.11.191 and REL::Module::IsF4() returns FALSE for it (confirmed via the
    // DH-DIAG log: IsF4=false on v1.11.191.0). IsF4-gated checks silently failed,
    // so PickOffset fell back to OG offsets on AE. IsNG() is true for both NG
    // sub-versions (1.10.984 + 1.11.191); the version compare disambiguates.
    // AE-class = any next-gen build at/after 1.11.191 (1.11.191, 1.11.221, future).
    // Offsets resolve via RelocationID (RidOrVR) so they don't depend on the exact
    // version; this only drives PickSingleton's AE-id branch + behavioural checks.
    bool IsAE()    { return REL::Module::IsNG() && REL::Module::get().version() >= kVer_AE; }
    bool IsNG984() { return REL::Module::IsNG() && REL::Module::get().version() == kVer_NG984; }

    std::uintptr_t PickOffset(std::uintptr_t og, std::uintptr_t vr,
                              std::uintptr_t ae, std::uintptr_t ng984)
    {
        if (REL::Module::IsVR()) return vr;
        if (IsAE())              return ae;
        if (IsNG984())           return ng984;
        return og;
    }

    // Address Library (ogID, ngID) per function/singleton. The ngID is stable across
    // all next-gen builds (1.10.984 / 1.11.191 / 1.11.221 / future), so RelocationID
    // resolves the right RVA for whatever runtime is loaded — unlike the hardcoded
    // k*_AE (1.11.191-only) values fed to PickOffset, which break on 1.11.221. VR has
    // no Address Library, so RidOrVR falls back to the raw k*_VR RVA there. ids
    // verified 2026-06-02 vs the 163/984/191/221 bins, and re-verified 2026-09-12 against
    // the 1.11.240 bin (all ids present). See [[project_fo4_1_11_221_support]].
    struct FnId { std::uint64_t og; std::uint64_t ng; };
    constexpr FnId kID_InitiateFavorPackage{ 1020961, 2229824 };
    constexpr FnId kID_GetPickRef          { 1539559, 2233148 };
    constexpr FnId kID_ActivateRef         {  753531, 2201147 };
    constexpr FnId kID_MTMClearData        {  337600, 2227138 };
    constexpr FnId kID_OpenContainerMenu   { 1105206, 2248608 };
    constexpr FnId kID_ProcessGreet        { 1157296, 2231808 };
    constexpr FnId kID_SayTopic            {  500225, 2254291 };
    constexpr FnId kID_GetLock             {  930785, 2202648 };
    constexpr FnId kID_GetLockLevel        {  305507, 2202650 };

    // Resolve a function/singleton RVA: VR uses its raw offset (no Address Library),
    // every other runtime (OG/NG/AE incl. 1.11.221) resolves via the stable id.
    std::uintptr_t RidOrVR(const FnId& f, std::uintptr_t vrRva)
    {
        if (REL::Module::IsVR()) return vrRva;
        return static_cast<std::uintptr_t>(REL::RelocationID(f.og, f.ng).offset());
    }

    // Singletons whose Address Library id is NOT shared between NG 1.10.984 and the
    // AE-class builds (the AE id only exists in 1.11.191+), so RidOrVR can't be used.
    // OG / NG-984 / VR use raw RVAs; AE-class (1.11.191, 1.11.221, 1.11.240, future)
    // resolves the shared AE id via REL::ID. ids/RVAs verified vs the 163/984/191/221/240
    // bins (GameVM 4796420 -> 0x30EB308 and MTM 4796064 -> 0x30E6E50 on 1.11.240).
    std::uintptr_t PickSingleton(std::uintptr_t og, std::uintptr_t vr,
                                 std::uintptr_t ng984, std::uint64_t aeId)
    {
        if (REL::Module::IsVR()) return vr;
        if (IsNG984())           return ng984;
        if (IsAE())              return static_cast<std::uintptr_t>(REL::ID(aeId).offset());
        return og;  // OG 1.10.163
    }

    // Debounce duplicate command dispatches. The listener can emit the same command
    // twice from one utterance (partial + final Vosk results), and a second GiveAll
    // firing AFTER the first has transferred — and the engine has unequipped her
    // gear — sweeps up the now-unequipped armor (the "naked" + double-summary bug).
    // Returns true if <cmd> for <fid> ran within the last <seconds>.
    bool RanRecently(const char* cmd, RE::TESFormID fid, double seconds)
    {
        static std::unordered_map<std::string, std::chrono::steady_clock::time_point> last;
        char key[40];
        std::snprintf(key, sizeof(key), "%s:%08X", cmd, fid);
        const auto now = std::chrono::steady_clock::now();
        auto it = last.find(key);
        if (it != last.end() &&
            std::chrono::duration<double>(now - it->second).count() < seconds) {
            return true;
        }
        last[std::string(key)] = now;
        return false;
    }

    // ── InitiateFavorPackage (kMove / kInspect / kStay / kHeal / kFollow) ──
    using InitiateFavorPackage_t = void(RE::Actor*, RE::TESObjectREFR*, RE::COMMAND_TYPE);
    constexpr std::uintptr_t kInitiateFavorPackage_OG    = 0x00D81F50u;
    constexpr std::uintptr_t kInitiateFavorPackage_VR    = 0x00DD29E0u;
    constexpr std::uintptr_t kInitiateFavorPackage_AE    = 0x00C6B810u;
    constexpr std::uintptr_t kInitiateFavorPackage_NG984 = 0x00BE5D60u;

    // ── "Go there" — current pick/aim target ────────────────────────────────
    // VR primary-wand raycast at PC+0xF8C; flatscreen paired getter at PC+0xB1C
    // (the function-pair pattern mirrors VR's pick pair — used as the crosshair
    // pick despite CommonLibF4 labelling 0xB1C `actorDoingPlayerCommand`).
    using GetPickRef_t = RE::TESObjectREFR*(RE::PlayerCharacter*);
    constexpr std::uintptr_t kGetPickRef_OG    = 0x00EB5CE0u;
    constexpr std::uintptr_t kGetPickRef_VR    = 0x00F23FD0u;
    constexpr std::uintptr_t kGetPickRef_AE    = 0x00D72AE0u;
    constexpr std::uintptr_t kGetPickRef_NG984 = 0x00CECFD0u;

    // Cap on how far the flatscreen crosshair pick may be before we refuse it.
    // The engine's pick has no range limit of its own, so aiming slightly past
    // the intended spot — at a distant building, rock or NPC — used to send the
    // companion across the map and keep them walking. "Go over there" means a
    // spot you can see and point at; 3000 units is ~45 m, comfortably inside the
    // 5000-unit call earshot. Past the cap we ignore the ref and fall through to
    // the marker projection, which is bounded by construction.
    constexpr float kMaxGoTherePickDistance = 3000.0f;

    float RefDistance(RE::TESObjectREFR* a_from, RE::TESObjectREFR* a_to)
    {
        if (!a_from || !a_to) return std::numeric_limits<float>::max();
        const auto& p = a_from->data.location;
        const auto& q = a_to->data.location;
        const float dx = p.x - q.x, dy = p.y - q.y, dz = p.z - q.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }
    // ── VR always-on wand pick via HUDDataModel singleton ──────────────────
    // Found 2026-05-28 via offline RTTI walk on Fallout4VR.exe.unpacked.exe:
    //   HUDDataModel singleton ptr lives at RVA 0x5AC1850 — `mov [0x145ac1850], rax`
    //   inside HUDDataModel ctor (0x140A55280). The instance owns:
    //     +0x18  HUDRolloverModelPrimary  (HUDRolloverModel-derived)
    //     +0x18 + 0x310  BSTValueEventSource<PrimaryPlayerActivatePickRefEvent>
    //   The value source caches the current wand pick (ObjectRefHandle):
    //     +0x328  vtbl
    //     +0x330  optionalValue._value (u32 handle)   ← this is the always-on pick
    //     +0x334  optionalValue._active (bool: true when wand is over a ref)
    // Resolver: 0x140023FA0 (`GetSmartPointer(handle*, NiPointer*)`) — the same
    // function GetPickRef_VR (0xF23FD0) tail-calls after `add rcx, 0xF8C`.
    // This pick updates whenever the wand hovers ANY reference — independent
    // of command mode — which is what the user wanted for voice "go there".
    constexpr std::uintptr_t kHudDataModelSingleton_VR = 0x05AC1850u;
    constexpr std::uintptr_t kHudPrimaryHandleOff      = 0x00000330u;
    constexpr std::uintptr_t kHudPrimaryActiveOff      = 0x00000334u;
    constexpr std::uintptr_t kGetSmartPointer_VR       = 0x00023FA0u;

    // ── VR ViewCaster wand pick (Heisenberg-verified) ──────────────────────
    // CONFIRMED 2026-05-29 from Heisenberg's F4VROffsets.h: VR has two
    // ViewCaster singletons, one per wand. Each one's `QActivatePickRef`
    // method returns the current activate-pick handle for that wand —
    // populated CONTINUOUSLY (not gated on command mode like PC+0xF8C).
    // Both singletons are POINTER HOLDERS: deref to get the ViewCaster.
    // QActivatePickRef signature: u32*(__fastcall)(this, &outHandle).
    // Primary/Secondary swap on bLeftHandedMode; we just try both and use
    // whichever returns a non-self ref.
    constexpr std::uintptr_t kViewCasterPrimary_VR   = 0x05AC72B0u;  // LEFT-hand holder
    constexpr std::uintptr_t kViewCasterSecondary_VR = 0x05AC7F10u;  // RIGHT-hand holder
    constexpr std::uintptr_t kQActivatePickRef_VR    = 0x009D0CE0u;
    using QActivatePickRef_t = std::uint32_t*(__fastcall*)(void* thisPtr, std::uint32_t* outHandle);

    // FUN_1409d0ea0(viewCaster, out): copies the ViewCaster's FULL current pick
    // struct (the exact data the engine's VR command-mode resolver reads). Layout:
    //   out[0]    = ObjectRefHandle of the hovered ref (0 over bare floor)
    //   out[1..3] = world hit position of the wand raycast (floor/wall included)
    //   out[4..]  = surface normal + misc. So this gives "where the wand points"
    // for BOTH a ref and bare floor without any node-axis math.
    using GetViewPick_t = void(*)(void* viewCaster, void* out /*>=11 u32*/);
    constexpr std::uintptr_t kGetViewPick_VR = 0x009D0EA0u;

    // VR PlayerCharacter::commandTarget — the ref/floor-point the wand is pointing
    // at while in command mode (the engine's own wand resolution; pointing at bare
    // floor resolves to a move marker). MOV [rcx+0x1198] in
    // PlayerCharacter::SetCurrentCommandTarget (VR). This is the laser endpoint.
    constexpr std::uintptr_t kCommandTargetOff_VR = 0x1198u;

    // ── VR primary-wand floor projection (hands-free "go there") ───────────
    // The voice command isn't in command mode, so the engine never resolves a
    // wand laser / commandTarget. Instead we read the dominant-hand controller
    // node directly and project its forward ray onto the floor.
    //   F4VR PlayerNodes live at PlayerCharacter + 0x6E0; primaryWandNode is at
    //   +0x6F0 (verified in FRIK / InteractiveActivatorsF4VR). The node's world
    //   transform updates every frame regardless of command mode.
    //   origin  = primaryWandNode->world.translate
    //   forward = row 1 of world.rotate (entry[1][0..2]) — FRIK's "direction of
    //             the bullets"; FO4 stores world.rotate world->local so the
    //             local +Y (forward) axis lives in the matrix's row 1.
    constexpr std::uintptr_t kPrimaryWandNodeOff_VR = 0x6F0u;  // PlayerCharacter + 0x6F0

    // Script::MoveToFunctionBase — the engine routine behind Papyrus
    // ObjectReference.MoveTo(akTarget, dx, dy, dz). Offsets are WORLD-space
    // (the working Papyrus bridge multiplies them by Sin/Cos of the world yaw,
    // which only makes sense if MoveTo treats them as world axes). VR-only use.
    using ScriptMoveTo_t = void(*)(RE::TESObjectREFR* moving, RE::TESObjectREFR* target,
                                   float dx, float dy, float dz);
    constexpr std::uintptr_t kScriptMoveTo_VR = 0x004E6E00u;

    // ── TESObjectREFR::ActivateRef — pressing-A/wand-Activate equivalent ───
    // Same engine path the VR wand-Activate handler ends up in once it
    // resolves the wand pick. Sidesteps the SetDialoguewithPlayer virtual
    // (which returns false on VR). Signature:
    //   bool ActivateRef(this, actionRef, objectToGet, count,
    //                    defaultProcessingOnly, fromScript, looping)
    // Cross-version map (Shared\GhidraAnalysis\CrossVersionMaps\fallout4_bytesig_map.csv).
    using ActivateRef_t = bool(*)(RE::TESObjectREFR*, RE::TESObjectREFR*,
                                  void*, std::int32_t, bool, bool, bool);
    constexpr std::uintptr_t kActivateRef_OG    = 0x0040C750u;
    constexpr std::uintptr_t kActivateRef_VR    = 0x003F4A60u;
    constexpr std::uintptr_t kActivateRef_AE    = 0x00514180u;
    constexpr std::uintptr_t kActivateRef_NG984 = 0x004C0200u;

    // ── MenuTopicManager (let's-talk plumbing kept for ClearData) ──────────
    using MTMClearData_t = void(void*);
    constexpr std::uintptr_t kMTMSingleton_OG    = 0x058CEB30u;
    constexpr std::uintptr_t kMTMSingleton_VR    = 0x05930600u;
    constexpr std::uintptr_t kMTMSingleton_AE    = 0x030DBD50u;
    constexpr std::uintptr_t kMTMSingleton_NG984 = 0x02E649D0u;
    constexpr std::uintptr_t kMTMClearData_OG    = 0x00CA2880u;
    constexpr std::uintptr_t kMTMClearData_VR    = 0x00CE9B80u;
    constexpr std::uintptr_t kMTMClearData_AE    = 0x00BAF0E0u;  // MenuTopicManager::ClearData (verified 1.11.191)
    constexpr std::uintptr_t kMTMClearData_NG984 = 0u;  // TODO

    // ── "Let's trade" — ContainerMenu::OpenContainerMenu(refr, mode, ...) ──
    using OpenContainerMenu_t = void(RE::TESObjectREFR*, std::uintptr_t, void*, bool);
    constexpr std::uintptr_t kOpenContainerMenu_OG    = 0x01264F40u;
    constexpr std::uintptr_t kOpenContainerMenu_VR    = 0x012E5FA0u;
    constexpr std::uintptr_t kOpenContainerMenu_AE    = 0x0103E010u;
    constexpr std::uintptr_t kOpenContainerMenu_NG984 = 0x000FB84E0u;
    constexpr std::uintptr_t kContainerModeTeammate   = 3u;

    // ── ProcessGreet (command voice ack, kCommandDialogue + subtype) ───────
    // NEVER call on Dogmeat / Automatron robots — they lack command-dialogue
    // INFOs and the engine derefs a garbage TopicInfo (VR crash 2026-05-27).
    using ProcessGreet_t = bool(RE::AIProcess*, RE::Actor*, RE::DIALOGUE_TYPE,
                                RE::DIALOGUE_SUBTYPE, RE::TESObjectREFR*,
                                RE::BGSDialogueBranch*, bool, bool, bool, bool);
    constexpr std::uintptr_t kProcessGreet_OG    = 0x00E2AAA0u;
    constexpr std::uintptr_t kProcessGreet_VR    = 0x00E7ED70u;
    constexpr std::uintptr_t kProcessGreet_AE    = 0x00CFF950u;
    constexpr std::uintptr_t kProcessGreet_NG984 = 0x00C79EB0u;

    // ── SayTopic (force a topic INFO line) ──────────────────────────────────
    using SayTopic_t = void(RE::Actor*, RE::TESTopic*, RE::TESTopicInfo*,
                            RE::Actor*, RE::TESObjectREFR*, bool);
    constexpr std::uintptr_t kSayTopic_OG    = 0x00140DFB0u;
    constexpr std::uintptr_t kSayTopic_VR    = 0x001493100u;
    constexpr std::uintptr_t kSayTopic_AE    = 0x001183060u;
    constexpr std::uintptr_t kSayTopic_NG984 = 0x0010FD620u;

    // ── GameVM singleton (Papyrus bridge access) ────────────────────────────
    // Extracted from the working-DLL Ghidra decompile of CallBridge.
    constexpr std::uintptr_t kGameVMSingleton_OG    = 0x058D3308u;
    constexpr std::uintptr_t kGameVMSingleton_VR    = 0x05935428u;
    constexpr std::uintptr_t kGameVMSingleton_AE    = 0x030E0208u;
    constexpr std::uintptr_t kGameVMSingleton_NG984 = 0x02E68DD8u;

    // ── Constants ───────────────────────────────────────────────────────────
    constexpr RE::TESFormID kDogmeatFormID      = 0x0001D162u;
    constexpr RE::TESFormID kTopicCommandNear   = 0x0002AE63u;  // FollowersSayCommandDistanceNear
    constexpr RE::TESFormID kTopicGoHome        = 0x0002AE64u;  // FollowersSayCommandGoHome
    constexpr RE::TESFormID kTopicCommandWait   = 0x0002AE65u;  // FollowersSayCommandWait
    constexpr RE::TESFormID kTopicCommandFollow = 0x0002AE66u;  // FollowersSayCommandFollow
    constexpr RE::TESFormID kTopicCommandTrade  = 0x0002AE5Eu;  // FollowersSayCommandTrade
    constexpr RE::TESFormID kTopicCommandFavor  = 0x0002B798u;  // FollowersSayCommandFavor
    constexpr RE::TESFormID kNickRefLocal       = 0x00002F25u;
    constexpr RE::TESFormID kCaitRefLocal       = 0x00079305u;

    // ── Affinity-reaction topics (CA_Event_*) per companion ─────────────────
    enum class Affinity { Donate, Garbage, Heal, Hack, Pick, Encumbered };
    struct AffinityTopics {
        RE::TESFormID refLocalID, donate, garbage, heal, hack, pick, encumbered;
        const char*   modName;
    };
    // encumbered = CA_(Custom)Event_PlayerEncumbered_<name> — used for GiveAll
    // (companion comments as the player gets weighed down with their inventory).
    constexpr AffinityTopics kAffinityTopics[] = {
        // refLocalID (1st col) MUST be the actor REFERENCE FormID the engine
        // loads (same value as the CompanionCall table) — NOT the NPC base.
        // 7 of these were wrong (NPC-base / scrambled), so SayAffinityLine never
        // matched those companions and stayed silent. Corrected to the real refs.
        { 0x01CA7Du, 0x0BBF26u, 0x0BBF31u, 0x0BBF2Cu, 0x0BBF2Bu, 0x0BBF36u, 0x0BDE2Au, "Fallout4.esm" },  // Codsworth
        { 0x002F1Fu, 0x0BBEC6u, 0x0BBED1u, 0x0BBECCu, 0x0BBECBu, 0x0BBED6u, 0x0BDE24u, "Fallout4.esm" },  // Piper
        { 0x002F25u, 0x0BBE68u, 0x0BBE73u, 0x0BBE6Eu, 0x0BBE6Du, 0x0BBE78u, 0x0BDE25u, "Fallout4.esm" },  // Nick
        { 0x102249u, 0x0BBE0Au, 0x0BBE15u, 0x0BBE10u, 0x0BBE0Fu, 0x0BBE1Au, 0x0BDE29u, "Fallout4.esm" },  // Curie
        { 0x079305u, 0x0792BAu, 0x0A2AD5u, 0x0A2AC5u, 0x0A2AC6u, 0x0A2AC7u, 0x0BDE2Bu, "Fallout4.esm" },  // Cait
        { 0x01A4D7u, 0x0792B8u, 0x0C31C0u, 0x0C31C5u, 0x0C31C6u, 0x0C31BCu, 0x0BDE23u, "Fallout4.esm" },  // Preston
        { 0x02A8A7u, 0x0BBDACu, 0x0BBDB7u, 0x0BBDB2u, 0x0BBDB1u, 0x0BBDBCu, 0x0BDE26u, "Fallout4.esm" },  // MacCready
        { 0x022615u, 0x126082u, 0x126077u, 0x12607Cu, 0x12607Du, 0x126072u, 0x12606Du, "Fallout4.esm" },  // Hancock
        { 0x050976u, 0x0BBDDBu, 0x0BBDE6u, 0x0BBDE1u, 0x0BBDE0u, 0x0BBDEBu, 0x0BDE27u, "Fallout4.esm" },  // Deacon
        { 0x05DE4Du, 0x0BBE97u, 0x0BBEA2u, 0x0BBE9Du, 0x0BBE9Cu, 0x0BBEA7u, 0x0BDE28u, "Fallout4.esm" },  // Danse
        { 0x03F2BBu, 0x0BBE39u, 0x0BBE44u, 0x0BBE3Fu, 0x0BBE3Eu, 0x0BBE49u, 0x0BDE22u, "Fallout4.esm" },  // Strong
        // Vanilla-but-was-missing + DLC companions (verified from their ESMs by
        // editorID CA_Event_<Type>_<suffix>). Per-row modName resolves the topic
        // in the right master. Longfellow (DLCCoast) and Ada (DLCRobot) have NO
        // CA_Event topics, so they can't be wired here (Ada=robot → robot-ack path).
        { 0x0E210Au, 0x0BBEF7u, 0x0BBF02u, 0x0BBEFDu, 0x0BBEFCu, 0x0BBF07u, 0x0BDE21u, "Fallout4.esm" },      // X6-88 (suffix X688)
        { 0x00A5B1u, 0x02B886u, 0x02B886u, 0x02B88Bu, 0x02B88Cu, 0x02B881u, 0x02B87Cu, "DLCNukaWorld.esm" },  // Gage (no DonateItem topic; donate slot = garbage, unused)
        // Custom companion mods (CA_Event topics dumped from each plugin). Resolve
        // only when the mod is loaded (LookupForm by modName) → silent-safe if not.
        // Heather (llamaCompanionHeatherv2.esp) + Molly (CSEPCompanion.esp) have NO
        // CA_Event topics, so they can't be wired. Ellen has no LootGarbage → her
        // garbage slot uses DonateItem. Darlene's internal name is "Vanessa".
        { 0x002864u, 0x000000u, 0x000000u, 0x002813u, 0x002812u, 0x00281Cu, 0x00282Au, "ellen.esp" },     // Ellen (no LootGarbage → silent on give/take, NOT DonateItem; has heal/hack/pick/encumbered)
        { 0x007306u, 0x02702Au, 0x02702Au, 0x006B37u, 0x006B2Fu, 0x026FB4u, 0x00638Bu, "Darlene.esm" },   // Darlene (suffix Vanessa)
    };

    // ─── CallBridge (Papyrus DispatchStaticCall passing one int) ───────────
    // Reconstructed from the Ghidra decompile of CompanionVoiceCommands.dll
    // (FUN_180037630, "bool __cdecl `anonymous-namespace`::CallBridge(const
    // char *,unsigned int)"). The functor has a version-flagged ABI: impl ptr
    // at +0x18 (OG/VR std::function MSVC 14.40-) or +0x38 (NG/AE MSVC 14.44+).
    // We hand-build the functor blob so we don't fight std::function's
    // version-dependent layout. NOTE: full byte-faithful reconstruction is
    // hard; this is best-effort to match the working DLL's behavior — if a
    // call crashes or no-ops, restore from the .working.bak DLLs and we
    // iterate the functor layout from the original Ghidra decompile.

    // Hand-built BSTThreadScrapFunction-compatible functor packing one int.
    // We avoid the templated DispatchStaticCall<lambda> path because
    // BSTThreadScrapFunction = std::function in CommonLibF4, and MSVC's
    // std::function layout differs across versions — the impl ptr is at
    // +0x18 (OG/VR-era MSVC) or +0x38 (NG/AE-era MSVC). Building the blob
    // explicitly lets us match either ABI by writing the impl ptr at the
    // version-correct offset. Vtable slot 2 is _DoCall (the operator()).
    struct BridgeFunctor {
        const void**  vtable;     // +0x00
        std::uint32_t intArg;     // +0x08
        std::uint32_t _pad0C;     // +0x0C
        std::uint64_t _pad10;     // +0x10
        void*         implPtr18;  // +0x18 (OG/VR std::function impl-ptr slot)
        std::uint8_t  _pad20[0x18];  // +0x20..+0x37
        void*         implPtr38;  // +0x38 (NG/AE std::function impl-ptr slot)
        std::uint64_t _pad40;     // +0x40
    };
    static_assert(sizeof(BridgeFunctor) == 0x48);

    // _DoCall packs one int Variable into the args BSScrapArray. From the
    // working DLL decompile of the functor vtable+0x10 (FUN_180034160):
    //   resize args to 1; args[0].varType = kInt; args[0].value.i = self->intArg
    // We use CommonLibF4's header-only resize + Variable::operator=(int32_t)
    // which the compiler inlines — produces the same memory writes the
    // original did (Variable.varType at +0 = kInt=3, value.i at +8 = intArg).
    static void BridgeFunctor_Destructor(BridgeFunctor*) {}
    static void BridgeFunctor_DestructorVec(BridgeFunctor*, unsigned) {}
    static bool BridgeFunctor_DoCall(BridgeFunctor* self,
                                     RE::BSScrapArray<RE::BSScript::Variable>* args)
    {
        if (!self || !args) return false;
        // The engine hands us a fresh, empty array. If that ever stopped being true,
        // resize() would destroy existing Variables, and the kObject/kStruct arms of
        // Variable::reset() reach BSTSmartPointer<Object>::TryDetach -> Object::DecRef,
        // which is bound to a bare OG-only id (541793) that is dead on every next-gen
        // build. Bail instead of relying on that contract.
        if (args->size() != 0) return false;
        // Must happen BEFORE resize: on AE-class builds the lazy heap fetch inside
        // BSScrapArrayAllocator::allocate goes through a dead relocation and faults.
        if (!CompanionCall::SeedScrapAllocator(args)) return false;
        args->resize(1);
        (*args)[0] = static_cast<std::int32_t>(self->intArg);
        return true;
    }

    static const void* g_bridgeFunctorVtable[] = {
        reinterpret_cast<const void*>(&BridgeFunctor_Destructor),     // slot 0
        reinterpret_cast<const void*>(&BridgeFunctor_DestructorVec),  // slot 1
        reinterpret_cast<const void*>(&BridgeFunctor_DoCall),         // slot 2
    };

    inline std::size_t BridgeImplOff() { return REL::Module::IsNG() ? 0x38u : 0x18u; }  // all next-gen (984/191/221) = 0x38

    // IVirtualMachine::DispatchStaticCall (vfunc 0x2C):
    //   virtual bool(const BSFixedString& objName, const BSFixedString& fnName,
    //                const BSTThreadScrapFunction<bool(BSScrapArray<Variable>&)>& args,
    //                const BSTSmartPointer<IStackCallbackFunctor>& cb) = 0;
    // We pass BSFixedString refs (interned via BSStringPool, REL-resolved by
    // CommonLibF4) and our hand-built functor in place of the std::function.
    using DispatchStaticCall_t = bool(void* /*vm*/, const RE::BSFixedString*,
                                       const RE::BSFixedString*, void* /*functor*/,
                                       const void* /*cb*/);

    bool CallBridge(const char* fnName, std::uint32_t intArg)
    {
        if (!fnName) return false;
        const std::uintptr_t gvmOff = PickSingleton(kGameVMSingleton_OG, kGameVMSingleton_VR,
                                                     kGameVMSingleton_NG984, 4796420u);
        if (gvmOff == 0) return false;
        static REL::Relocation<void**> gvmSingleton{ REL::Offset(gvmOff) };
        void* gameVM = *gvmSingleton;
        if (!gameVM) return false;
        void* vm = *reinterpret_cast<void**>(reinterpret_cast<std::uint8_t*>(gameVM) + 0xB0);
        if (!vm) return false;

        // Build the functor with the version-correct impl-ptr offset.
        BridgeFunctor functor{};
        std::memset(&functor, 0, sizeof(functor));
        functor.vtable = g_bridgeFunctorVtable;
        functor.intArg = intArg;
        auto* fbytes = reinterpret_cast<std::uint8_t*>(&functor);
        *reinterpret_cast<void**>(fbytes + BridgeImplOff()) = &functor;

        // Interned class / function names. BSFixedString's ctor goes through
        // BSStringPool::GetEntry — that's REL::ID-resolved by CommonLibF4
        // against the address library (which is loaded for the rest of the
        // engine API). Same interning the original DLL used.
        const RE::BSFixedString className("VoiceCompanionBridge");
        const RE::BSFixedString funcNameFS(fnName);
        // Null BSTSmartPointer<IStackCallbackFunctor> by stack-allocating zeros.
        const std::uint64_t nullCallback[2] = { 0, 0 };

        void** vmVtable = *reinterpret_cast<void***>(vm);
        auto* fn = reinterpret_cast<DispatchStaticCall_t*>(vmVtable[0x160 / 8]);
        const bool ok = fn(vm, &className, &funcNameFS, &functor, &nullCallback);
        logger::info("Bridge {}({:#010x}) dispatched -> {}", fnName, intArg, ok);
        return ok;
    }

    // ── Helpers ─────────────────────────────────────────────────────────────

    RE::Actor* ResolveTargetCompanion()
    {
        const auto fid = CompanionCall::GetLastCommandedFid();
        if (fid == 0) return nullptr;
        return CompanionCall::SafeFormByIDAs<RE::Actor>(fid);
    }

    void IssueFavor(RE::Actor* companion, RE::TESObjectREFR* target, RE::COMMAND_TYPE cmd)
    {
        static REL::Relocation<InitiateFavorPackage_t> InitiateFavorPackage{
            REL::Offset(RidOrVR(kID_InitiateFavorPackage, kInitiateFavorPackage_VR)) };
        InitiateFavorPackage(companion, target, cmd);
    }

    void TransferAllOf(RE::TESObjectREFR* src, RE::TESObjectREFR* dst,
                       RE::TESBoundObject* obj, std::int32_t count,
                       RE::ITEM_REMOVE_REASON reason = RE::ITEM_REMOVE_REASON::kStoreTeammate)
    {
        if (count <= 0 || !src || !dst || !obj) return;
        RE::TESObjectREFR::RemoveItemData data(obj, count);
        // Both GiveAll and TakeJunk pass kStoreContainer (plain-container reason):
        //  - GiveAll (companion->player): the teammate reason makes the engine run
        //    its teammate-equip re-evaluation, which UNEQUIPS her remaining gear.
        //  - TakeJunk (player->companion): the teammate reason makes the engine
        //    emit a per-item "transferred to <companion>" HUD message → the flood
        //    the user complained about. Container transfers are silent; we show a
        //    single "<n> items transferred" summary instead (ShowTransferSummary).
        data.reason           = reason;
        data.a_otherContainer = dst;
        src->RemoveItem(data);
    }

    // SendHUDMessage::ShowHUDMessage(const char* msg, const char* sound, bool throttle,
    // bool warning) — call via an explicit per-version RVA rather than CommonLib's
    // RelocationID(1163005, 2222440): the RelocationID resolves correctly on OG/NG/AE
    // (verified against version-1-10-163/984 and 1-11-191 bins), but it has NO VR
    // slot, so on VR it would resolve to garbage. All four RVAs verified in Ghidra
    // (named SendHUDMessage::ShowHUDMessage, identical body) — image base 0x140000000:
    //   addr-lib id 1163005 (OG) / 2222440 (NG & AE). The id is STABLE across AE
    //   sub-versions (191=0xA36F20, 221=0xA36F60 — RVA shifts, id doesn't), so we
    //   resolve via RelocationID for OG/NG/AE/future patches and only hardcode VR
    //   (which has no Address Library). This keeps it correct on 1.11.221+ without
    //   per-patch RVAs. Still SEH-guarded: a skipped summary is fine, a crash is not.
    using ShowHUDMessage_t = void(const char*, const char*, bool, bool);
    // Resolve outside the __try (a static REL::Relocation needs object unwinding,
    // which __try forbids in the same function → C2712).
    ShowHUDMessage_t* GetShowHUDMessageFn()
    {
        if (REL::Module::IsVR())
            return reinterpret_cast<ShowHUDMessage_t*>(REL::Module::get().base() + 0x0AFBE30u);
        static REL::Relocation<ShowHUDMessage_t> fn{ REL::RelocationID(1163005, 2222440) };
        return reinterpret_cast<ShowHUDMessage_t*>(fn.address());
    }
    void ShowHUDMessageSafe(const char* msg)
    {
        auto* fn = GetShowHUDMessageFn();
        __try {
            fn(msg, nullptr, true, false);
        } __except (1 /* EXCEPTION_EXECUTE_HANDLER */) {
            logger::warn("ShowHUDMessage faulted — summary skipped");
        }
    }

    // One consolidated "<n> items transferred" line, replacing the per-item flood.
    void ShowTransferSummary(std::int32_t count)
    {
        if (count <= 0) return;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%d item%s transferred",
                      count, count == 1 ? "" : "s");
        ShowHUDMessageSafe(buf);
    }

    // RAII guard around PlayerCharacter::ScopedInventoryChangeMessageContext — the
    // engine's own mechanism (used by Papyrus RemoveItem abSilent) for suppressing
    // the per-item "X added/transferred" flood. Those messages are HUDInventoryChange-
    // MessageEvents (a DIFFERENT system from SendHUDMessage::ShowHUDMessage), gated on
    // a per-THREAD refcount the ctor bumps ([TLS]+0x8d4 messages / +0x8d0 audio) and
    // RemoveItem checks. So the ctor + RemoveItem loop + dtor must run on one thread
    // (they do — WhenNearPlayer fires the transfer via F4SE AddTask = main thread).
    // CommonLib's bundled binding uses REL::ID(1512872)/(542100) — those are OG-only
    // ids (absent in NG/AE bins), so we resolve via RelocationID(ogID, ngID) instead.
    // The ngID (ctor 2233292 / dtor 2233293) is STABLE across AE sub-versions (191
    // ctor=0xD7FF10, 221 ctor=0xD800B0 — RVA shifts, id doesn't), so this stays
    // correct on 1.11.221+. VR has no Address Library → hardcode its RVA.
    // struct is 2 bytes { suppressMessages, suppressAudio }.
    struct ScopedInvMsgSuppress
    {
        std::uint8_t guard[2]{ 0, 0 };
        ScopedInvMsgSuppress()
        {
            using ctor_t = void(void*, bool, bool);
            ctor_t* fn;
            if (REL::Module::IsVR()) {
                fn = reinterpret_cast<ctor_t*>(REL::Module::get().base() + 0x0F31040u);
            } else {
                static REL::Relocation<ctor_t> r{ REL::RelocationID(1512872, 2233292) };
                fn = reinterpret_cast<ctor_t*>(r.address());
            }
            fn(guard, true, false);
        }
        ~ScopedInvMsgSuppress()
        {
            using dtor_t = void(void*);
            dtor_t* fn;
            if (REL::Module::IsVR()) {
                fn = reinterpret_cast<dtor_t*>(REL::Module::get().base() + 0x0F31090u);
            } else {
                static REL::Relocation<dtor_t> r{ REL::RelocationID(542100, 2233293) };
                fn = reinterpret_cast<dtor_t*>(r.address());
            }
            fn(guard);
        }
    };

    // Force a Fallout4.esm shared command/affinity topic via SayTopic. Robots
    // are routed through SpeakRobotAck (their DLCRobot topic) so the base
    // game's silent-for-robot lines don't waste the call.
    void SayFalloutTopic(RE::Actor* companion, RE::TESFormID topicLocal)
    {
        if (!companion) return;
        if (CompanionCall::SpeakRobotAck(companion->formID, true)) return;
        const std::uintptr_t off = RidOrVR(kID_SayTopic, kSayTopic_VR);
        if (off == 0) return;
        auto* dh = CompanionCall::SafeDataHandler();
        auto* topic = dh ? CompanionCall::SafeLookupFormAs<RE::TESTopic>(dh, topicLocal, "Fallout4.esm") : nullptr;
        auto* player = CompanionCall::SafePlayer();
        if (!topic) return;
        static REL::Relocation<SayTopic_t> SayTopic{ REL::Offset(off) };
        SayTopic(companion, topic, nullptr, nullptr, player, false);
        logger::info("SayFalloutTopic: spoke topic 0x{:06X}", topicLocal);
    }

    // SEH wrapper for ProcessGreet — confirmed 2026-05-29 to AV inside the
    // engine's TESTopic::InitDialogueItem on Strong's stay-command dialogue
    // chain ([rsi+0x40] with rsi=1, crash @ Fallout4VR.exe+0604D0D). The
    // engine's own dialogue resolver hits a bad pointer for some actor +
    // (type,subtype) combinations (likely voice types with missing topics).
    // We catch the AV so a silent ack-line miss replaces a hard CTD.
    bool ProcessGreetGuarded(RE::AIProcess* proc, RE::PlayerCharacter* player,
                             RE::DIALOGUE_TYPE type, RE::DIALOGUE_SUBTYPE subtype,
                             RE::Actor* companion, ProcessGreet_t* fn)
    {
        __try {
            return fn(proc, player, type, subtype, companion,
                      nullptr, false, false, false, false);
        }
        __except (1 /* EXCEPTION_EXECUTE_HANDLER */) {
            return false;  // engine threw; treat as "couldn't speak"
        }
    }

    // SEH-guarded MenuTopicManager stale-state clear. Both the singleton deref
    // (*singleton) and the ClearData call touch raw, version-specific offsets;
    // a wrong/unverified offset (as on the pre-2026-05-28 AE build that AV'd at
    // CompanionCommands.cpp:800) makes the deref or the call read unmapped
    // memory and CTD. This step is purely optional cleanup — the ActivateRef
    // path in DoLetsTalk is what actually opens dialogue — so we swallow any
    // fault and continue. No C++ objects requiring unwinding live in the __try
    // scope (REL::Relocation is trivially destructible).
    void ClearMTMStateGuarded(std::uintptr_t sgOff, std::uintptr_t cdOff) noexcept
    {
        __try {
            REL::Relocation<void**> singleton{ REL::Offset(sgOff) };
            void* mtm = *singleton;
            if (mtm) {
                REL::Relocation<MTMClearData_t> ClearData{ REL::Offset(cdOff) };
                ClearData(mtm);
            }
        }
        __except (1 /* EXCEPTION_EXECUTE_HANDLER */) {
            logger::warn("CMD LetsTalk: MTM-clear faulted (bad offset for this "
                         "runtime?) — skipped, ActivateRef path unaffected");
        }
    }

    // SEH-guarded Script::MoveToFunctionBase call (raw engine routine — guard
    // against a bad offset on an unexpected runtime). World-space dx/dy/dz.
    bool MoveMarkerToGuarded(std::uintptr_t off, RE::TESObjectREFR* moving,
                             RE::TESObjectREFR* target, float dx, float dy, float dz) noexcept
    {
        __try {
            REL::Relocation<ScriptMoveTo_t> MoveTo{ REL::Offset(off) };
            MoveTo(moving, target, dx, dy, dz);
            return true;
        }
        __except (1 /* EXCEPTION_EXECUTE_HANDLER */) {
            logger::warn("CMD GoThere (VR): Script::MoveTo faulted — marker not moved");
            return false;
        }
    }

    // SEH-guarded ViewCaster pick read (raw engine call). out must hold >=12 u32.
    bool GetViewPickGuarded(std::uintptr_t off, void* viewCaster, void* out) noexcept
    {
        __try {
            REL::Relocation<GetViewPick_t> GetPick{ REL::Offset(off) };
            GetPick(viewCaster, out);
            return true;
        }
        __except (1 /* EXCEPTION_EXECUTE_HANDLER */) {
            logger::warn("CMD GoThere (VR): ViewCaster pick getter faulted");
            return false;
        }
    }

    bool SpeakLine(RE::Actor* companion, RE::DIALOGUE_TYPE type,
                   RE::DIALOGUE_SUBTYPE subtype, bool allowRobots = false)
    {
        if (!companion) return false;
        if ((companion->formID & 0x00FFFFFFu) == 0x0001D162u) return false;       // Dogmeat (no dialogue)
        // By default robots are routed to their DLCRobot ack topic (base-game
        // greeting topics are silent for them). For genuine command-mode lines —
        // e.g. the vanilla "wait/stay" line — pass allowRobots=true so a robot
        // that DOES have the command-dialogue line speaks it via ProcessGreet.
        if (!allowRobots && CompanionCall::SpeakRobotAck(companion->formID, true)) return true;
        const std::uintptr_t off = RidOrVR(kID_ProcessGreet, kProcessGreet_VR);
        if (off == 0) return false;
        auto* player = CompanionCall::SafePlayer();
        if (!player || !player->currentProcess) return false;
        static REL::Relocation<ProcessGreet_t> ProcessGreet{ REL::Offset(off) };
        const bool ok = ProcessGreetGuarded(player->currentProcess, player, type, subtype,
                                            companion, ProcessGreet.get());
        logger::info("SpeakLine: ProcessGreet type={} subtype={} on 0x{:08X} -> {}",
            static_cast<int>(type), static_cast<int>(subtype), companion->formID, ok);
        return ok;
    }

    void SayAffinityLine(RE::Actor* companion, Affinity which, bool force = false)
    {
        if (!companion) return;
        const RE::TESFormID refLocal = companion->formID & 0x00FFFFFFu;
        const AffinityTopics* found = nullptr;
        for (auto& e : kAffinityTopics) {
            if (e.refLocalID == refLocal) { found = &e; break; }
        }
        if (!found) {
            // Companion has no per-companion CA_Event affinity topics (robots like
            // Ada, or anyone not in the table). If it's a robot, play the generic
            // DLCRobot command-ack so robots aren't silent on favor commands;
            // non-robots (no topics) just stay silent. (SpeakRobotAck returns
            // false for non-robot voice types.)
            CompanionCall::SpeakRobotAck(companion->formID, true);
            return;
        }
        RE::TESFormID topicLocal = 0;
        switch (which) {
            case Affinity::Donate:  topicLocal = found->donate;  break;
            case Affinity::Garbage: topicLocal = found->garbage; break;
            case Affinity::Heal:    topicLocal = found->heal;    break;
            case Affinity::Hack:    topicLocal = found->hack;    break;
            case Affinity::Pick:    topicLocal = found->pick;    break;
            case Affinity::Encumbered: topicLocal = found->encumbered; break;
        }
        if (!topicLocal) return;
        const std::uintptr_t off = RidOrVR(kID_SayTopic, kSayTopic_VR);
        if (off == 0) return;
        auto* dh = CompanionCall::SafeDataHandler();
        auto* topic = dh ? CompanionCall::SafeLookupFormAs<RE::TESTopic>(dh, topicLocal, found->modName) : nullptr;
        if (!topic) return;
        // force=true: pass a SPECIFIC TESTopicInfo so the engine plays it
        // directly instead of running the affinity/personality condition
        // selection (which returns no info — silence — when nothing matches).
        // Rotate through the topic's infos so it isn't the identical line every
        // time. force=false keeps the vanilla affinity-gated selection.
        RE::TESTopicInfo* forcedInfo = nullptr;
        if (force && topic->topicInfos && topic->numTopicInfos > 0) {
            static std::uint32_t rot = 0;
            forcedInfo = topic->topicInfos[rot++ % topic->numTopicInfos];
        }
        static REL::Relocation<SayTopic_t> SayTopic{ REL::Offset(off) };
        SayTopic(companion, topic, forcedInfo, nullptr, CompanionCall::SafePlayer(), false);
        logger::info("SayAffinityLine: spoke CA_Event topic 0x{:06X} for 0x{:08X}{}",
            topicLocal, companion->formID, force ? " (forced)" : "");
    }

    bool IsJunkItem(RE::TESBoundObject* obj)
    {
        // "Take my junk" must take ONLY scrappable junk. caps (0xF), bobby pins
        // (0xA), keys, quest items and collectibles are all kMISC too, so a bare
        // kMISC test wrongly swept them up (reported by a VR user). The engine's
        // signal for real junk is a non-empty crafting-component list
        // (TESObjectMISC::componentData); the non-junk MISC above have none.
        // (Books are kBOOK and were never matched here.)
        if (!obj || obj->formType.get() != RE::ENUM_FORM_ID::kMISC) return false;
        auto* misc = static_cast<RE::TESObjectMISC*>(obj);
        if ((misc->formID & 0x00FFFFFFu) == 0x0000000Fu) return false;  // caps, never
        return misc->componentData && misc->componentData->size() != 0;
    }

    // Companion's remaining carry weight (max carry-weight AV minus current
    // inventory weight). Returns a large-negative sentinel when it can't be
    // read, so DoTakeJunk falls back to transferring everything rather than
    // silently dropping items. RE::ActorValue::GetSingleton() and
    // GetWeightInContainer() resolve via CommonLibF4 address-library IDs, which
    // can mis-resolve on 1.11.191 — SEH-guard so a bad id degrades to "no cap"
    // instead of a CTD.
    constexpr float kCarryWeightUnknown = -1.0e9f;
    float CompanionRemainingCarry(RE::Actor* c) noexcept
    {
        if (!c) return kCarryWeightUnknown;
        __try {
            auto* avs = RE::ActorValue::GetSingleton();
            if (!avs || !avs->carryWeight) return kCarryWeightUnknown;
            const float maxW = c->GetActorValue(*avs->carryWeight);
            const float curW = c->GetWeightInContainer();
            return maxW - curW;
        }
        __except (1 /* EXCEPTION_EXECUTE_HANDLER */) {
            logger::warn("CMD TakeJunk: carry-weight query faulted — transferring without cap");
            return kCarryWeightUnknown;
        }
    }

    bool IsCompanion(RE::Actor* a, RE::TESFormID refLocal)
    {
        return a && (a->formID & 0x00FFFFFFu) == refLocal;
    }

    // GetLock / GetLockLevel — used together for IsLocked. From the working
    // DLL decompile of DoFavorInteract: locked iff GetLock(ref) returns
    // non-null AND GetLockLevel(ref) != -1.
    using GetLock_t       = void*(RE::TESObjectREFR*);
    using GetLockLevel_t  = std::int32_t(RE::TESObjectREFR*);
    constexpr std::uintptr_t kGetLock_OG    = 0x0047FEE0u;
    constexpr std::uintptr_t kGetLock_VR    = 0x00469000u;
    constexpr std::uintptr_t kGetLock_AE    = 0x00563170u;
    constexpr std::uintptr_t kGetLock_NG984 = 0x0050F1F0u;
    constexpr std::uintptr_t kGetLockLevel_OG    = 0x0047FFB0u;
    constexpr std::uintptr_t kGetLockLevel_VR    = 0x004690D0u;
    constexpr std::uintptr_t kGetLockLevel_AE    = 0x005632F0u;
    constexpr std::uintptr_t kGetLockLevel_NG984 = 0x0050F370u;

    // Nearest reference of a given base form-type within `range` of the player,
    // iterating the player's parent cell's references array (raw layout from
    // the working DLL: cell+0x70 = TESObjectREFR**[], cell+0x80 = u32 count).
    RE::TESObjectREFR* FindNearestByType(RE::TESObjectREFR* player,
                                         RE::ENUM_FORM_ID baseType, float range)
    {
        if (!player || !player->parentCell) return nullptr;
        auto* cell = reinterpret_cast<std::uint8_t*>(player->parentCell);
        auto* refs = *reinterpret_cast<RE::TESObjectREFR***>(cell + 0x70);
        const std::uint32_t n = *reinterpret_cast<std::uint32_t*>(cell + 0x80);
        if (!refs || n == 0 || n > 0x20000) return nullptr;  // sanity-bound

        const auto& pp = player->data.location;
        RE::TESObjectREFR* nearest = nullptr;
        float nearestSq = range * range;
        for (std::uint32_t i = 0; i < n; ++i) {
            auto* ref = refs[i];
            if (!ref || ref == player) continue;
            auto* base = ref->GetObjectReference();
            if (!base || base->formType.get() != baseType) continue;
            const auto& rp = ref->data.location;
            const float dx = rp.x - pp.x, dy = rp.y - pp.y, dz = rp.z - pp.z;
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < nearestSq) { nearest = ref; nearestSq = d2; }
        }
        return nearest;
    }

    bool IsLocked(RE::TESObjectREFR* ref)
    {
        if (!ref) return false;
        const std::uintptr_t lOff = RidOrVR(kID_GetLock, kGetLock_VR);
        const std::uintptr_t lvOff = RidOrVR(kID_GetLockLevel, kGetLockLevel_VR);
        if (lOff == 0 || lvOff == 0) return false;
        static REL::Relocation<GetLock_t>      GetLock     { REL::Offset(lOff) };
        static REL::Relocation<GetLockLevel_t> GetLockLevel{ REL::Offset(lvOff) };
        if (!GetLock(ref)) return false;
        return GetLockLevel(ref) != -1;
    }

    void DoFavorInteract(const char* label, RE::ENUM_FORM_ID baseType,
                         Affinity affEvent, RE::TESFormID specialistRefLocal,
                         const char* specialistName)
    {
        auto* companion = ResolveTargetCompanion();
        if (!companion) { logger::info("CMD {}: no active companion — ignored", label); return; }
        // Dogmeat is a dog — he physically can't operate doors or terminals.
        // Block the walk-to-and-activate so he doesn't trot over and stand
        // uselessly at the object. (His heard-you bark already fired in Run().)
        if ((companion->formID & 0x00FFFFFFu) == kDogmeatFormID) {
            logger::info("CMD {}: 0x{:08X} is Dogmeat — dogs can't operate doors/terminals, ignored",
                label, companion->formID);
            return;
        }
        auto* player = CompanionCall::SafePlayer();
        if (!player) return;
        constexpr float kSearchRange = 4000.0f;
        auto* target = FindNearestByType(player, baseType, kSearchRange);
        if (!target) {
            logger::info("CMD {}: no matching object within {:.0f} units — ignored",
                label, kSearchRange);
            return;
        }
        const bool locked = IsLocked(target);
        if (locked && !IsCompanion(companion, specialistRefLocal)) {
            logger::info("CMD {}: 0x{:08X} is locked — only {} can do that; 0x{:08X} can't — ignored",
                label, target->formID, specialistName, companion->formID);
            return;
        }
        CompanionCall::WalkToAndActivate(companion->formID, target->formID);
        // Hack→CA_Event_HackComputer, Open→CA_Event_PickLock (per-companion,
        // affinity-gated). Same line whether the target was locked or not.
        SayAffinityLine(companion, affEvent);
        logger::info("CMD {}: 0x{:08X} walking to & activating 0x{:08X} (locked={})",
            label, companion->formID, target->formID, locked);
    }

    void DoTakeJunk()
    {
        auto* companion = ResolveTargetCompanion();
        if (!companion) { logger::info("CMD TakeJunk: no active companion — ignored"); return; }
        if (RanRecently("TakeJunk", companion->formID, 5.0)) {
            logger::info("CMD TakeJunk: duplicate within 5s for 0x{:08X} — ignored", companion->formID);
            return;
        }
        const RE::TESFormID cfid = companion->formID;
        CompanionCall::WhenNearPlayer(cfid, [cfid] {
            auto* c = CompanionCall::SafeFormByIDAs<RE::Actor>(cfid);
            auto* p = CompanionCall::SafePlayer();
            if (!c || !p || !p->inventoryList) {
                logger::info("CMD TakeJunk: companion/player gone or player has no inventoryList");
                return;
            }
            std::unordered_map<RE::TESBoundObject*, std::int32_t> totals;
            p->inventoryList->ForEachStack(
                [&](RE::BGSInventoryItem& item) {
                    if (!IsJunkItem(item.object)) return false;
                    // NEVER transfer quest items, even scrappable ones (e.g. the
                    // Poseidon Radio Transmitter is junk with components but is a
                    // quest object) — moving them off the player can break quests.
                    // IsQuestObject(0) checks the item's primary stack against the
                    // engine's active quest-alias table. The vendored IsQuestObject was
                    // bound to a BARE REL::ID (OG-only, absent on every next-gen build),
                    // which crashed here on 1.11.x; it is now a proper OG/NG pair
                    // RelocationID(823447, 2194076). (The old note here claimed 0x2F5930
                    // was a 1.11.191 offset - it is in fact the 1.10.984 address.)
                    return !item.IsQuestObject(0);
                },
                [&](RE::BGSInventoryItem& item, RE::BGSInventoryItem::Stack& stack) {
                    totals[item.object] += static_cast<std::int32_t>(stack.count);
                    return true;
                });
            // Don't overload the companion: cap the transfer at their remaining
            // carry capacity. budget == sentinel => couldn't read it, so transfer
            // everything (prior behaviour). A real value may be <= 0 if the
            // companion is already full. Junk is all kMISC (IsJunkItem), so the
            // TESObjectMISC cast for GetWeight() is always valid here.
            float budget = CompanionRemainingCarry(c);
            // AE-safe: CompanionRemainingCarry is SEH-guarded (so any renumbered
            // GetWeightInContainer / ActorValue-singleton call degrades to the
            // sentinel rather than crashing), GetActorValue is a virtual call, and
            // GetFormWeight below is an inline member read — so the weight cap is
            // safe on 1.11.191 without gating (works if the calls resolve, else
            // falls back to uncapped).
            const bool enforce = budget > -1.0e8f;  // real value vs. sentinel
            std::int32_t total = 0;
            bool capped = false;
            {
            ScopedInvMsgSuppress _noFlood;   // engine-silent bulk transfer (no per-item flood)
            for (auto& [obj, count] : totals) {
                std::int32_t take = count;
                if (enforce) {
                    const float w = static_cast<RE::TESWeightForm*>(
                                        static_cast<RE::TESObjectMISC*>(obj))->GetFormWeight();
                    if (w > 0.0f) {  // weightless junk transfers freely
                        const float fitf = budget / w;
                        const std::int32_t fit = (fitf <= 0.0f) ? 0 : static_cast<std::int32_t>(fitf);
                        take = (fit < count) ? fit : count;
                        budget -= w * take;
                    }
                }
                if (take < count) capped = true;
                if (take <= 0) continue;
                TransferAllOf(p, c, obj, take, RE::ITEM_REMOVE_REASON::kStoreContainer);
                total += take;
            }
            }   // ScopedInvMsgSuppress dtor restores the message counter
            if (total > 0) SayAffinityLine(c, Affinity::Garbage, /*force=*/true);   // CA_Event_LootGarbage, every time (matches GiveAll)
            ShowTransferSummary(total);   // one line instead of per-item flood
            logger::info("CMD TakeJunk: moved {} junk items ({} types) to 0x{:08X}{}",
                total, totals.size(), c->formID,
                capped ? " — capped at companion carry capacity" : "");
        });   // walks the companion to the player first, then transfers
    }

    void DoGiveAllNow(RE::Actor* companion, RE::PlayerCharacter* player)
    {
        // Snapshot the companion's equipped items (Actor::equippedItems BSTArray @
        // 0x288; data@+0, size@+0x10). Used both to EXCLUDE worn gear from the
        // transfer AND, by comparing before/after, to detect whether the engine
        // unequips anything during the transfer (the "naked"-bug diagnostic).
        const auto snapshotEquipped = [](RE::Actor* a, std::vector<RE::TESForm*>& out) {
            out.clear();
            // equippedItems is a member of MiddleHighProcessData (@ +0x288), reached
            // via Actor::currentProcess (0x300) -> AIProcess::middleHigh (0x08) ->
            // equippedItems (0x288). The OLD code read Actor+0x288 directly, which on
            // every runtime lands inside an unrelated event-sink array → a garbage
            // "wielded" set → worn apparel leaked into the transfer (the naked bug;
            // VR just exposed it). Chain verified via AIProcess::GetEquippedItemArray
            // (returns middleHigh+0x288) on Fallout4VR.exe. CommonLib offsets, no raw math.
            auto* proc = a->currentProcess;
            if (!proc || !proc->middleHigh) return;
            // Read the BSTArray by its real storage pointer + count, NOT range-for.
            // A companion just summoned from across the cell (exactly the GiveAll
            // case — WhenNearPlayer fires the instant they stream in) can have an
            // equippedItems array whose `size` is set while `data` is still NULL;
            // range-for trusted `size` and dereferenced address 0 (VR CTD at
            // CompanionCommands.cpp:918). data()==null ⇒ nothing equipped to read yet.
            const auto& arr = proc->middleHigh->equippedItems;
            const auto* items = arr.data();
            if (!items) return;
            const std::uint32_t n = arr.size();
            for (std::uint32_t i = 0; i < n && i < 256; ++i) {
                if (items[i].item.object)
                    out.push_back(static_cast<RE::TESForm*>(items[i].item.object));
            }
        };

        std::vector<RE::TESForm*> equippedBefore;
        snapshotEquipped(companion, equippedBefore);
        std::unordered_set<RE::TESForm*> wielded(equippedBefore.begin(), equippedBefore.end());
        {
            std::string ids;
            for (auto* f : equippedBefore) { char b[12]; std::snprintf(b, sizeof(b), "%08X ", f ? f->formID : 0u); ids += b; }
            logger::info("CMD GiveAll: 0x{:08X} equipped[{}] = [{}]", companion->formID, equippedBefore.size(), ids);
        }

        std::int32_t skipEquip = 0, skipWielded = 0;
        std::unordered_map<RE::TESBoundObject*, std::int32_t> totals;
        companion->inventoryList->ForEachStack(
            [](RE::BGSInventoryItem&) { return true; },
            [&](RE::BGSInventoryItem& item, RE::BGSInventoryItem::Stack& stack) {
                if (stack.IsEquipped()) { ++skipEquip; return true; }
                if (wielded.find(static_cast<RE::TESForm*>(item.object)) != wielded.end()) { ++skipWielded; return true; }
                totals[item.object] += static_cast<std::int32_t>(stack.count);
                return true;
            });
        logger::info("CMD GiveAll: 0x{:08X} skipEquipped={} skipWielded={} transferTypes={}",
            companion->formID, skipEquip, skipWielded, totals.size());

        // Heisenberg VR's loot-to-hand pipeline grabs container-changed events
        // and turns them into in-hand spawns; tell it to suppress that briefly
        // so a bulk transfer lands in the player's inventory cleanly. No-op
        // if Heisenberg isn't installed.
        {
            constexpr std::uint32_t kMessage_SuppressItemToHand = 0x48535550;  // 'HSUP'
            std::uint32_t windowMs = 1500;
            if (auto* messaging = F4SE::GetMessagingInterface()) {
                messaging->Dispatch(kMessage_SuppressItemToHand, &windowMs,
                                    sizeof(windowMs), "Heisenberg_F4VR");
            }
        }

        std::int32_t total = 0;
        {
            ScopedInvMsgSuppress _noFlood;   // engine-silent bulk transfer (no per-item flood)
            for (auto& [obj, count] : totals) {
                TransferAllOf(companion, player, obj, count, RE::ITEM_REMOVE_REASON::kStoreContainer);
                total += count;
            }
        }   // ScopedInvMsgSuppress dtor restores the message counter
        ShowTransferSummary(total);   // one line instead of per-item flood

        // Did the transfer make the engine unequip her gear? (naked-bug detector)
        std::vector<RE::TESForm*> equippedAfter;
        snapshotEquipped(companion, equippedAfter);
        if (equippedAfter.size() != equippedBefore.size()) {
            std::string ids;
            for (auto* f : equippedAfter) { char b[12]; std::snprintf(b, sizeof(b), "%08X ", f ? f->formID : 0u); ids += b; }
            logger::warn("CMD GiveAll: 0x{:08X} equipped count changed {} -> {} during transfer "
                         "(engine unequipped gear!) now=[{}]",
                companion->formID, equippedBefore.size(), equippedAfter.size(), ids);
        }
        logger::info("CMD GiveAll: moved {} non-equipped items ({} object types) from 0x{:08X} to player",
            total, totals.size(), companion->formID);
    }

    void DoGiveAll()
    {
        auto* companion = ResolveTargetCompanion();
        if (!companion) { logger::info("CMD GiveAll: no active companion — ignored"); return; }
        // Drop a duplicate dispatch (listener partial+final). A 2nd GiveAll after the
        // 1st transfer + the engine's unequip would sweep up the now-naked gear.
        if (RanRecently("GiveAll", companion->formID, 5.0)) {
            logger::info("CMD GiveAll: duplicate within 5s for 0x{:08X} — ignored", companion->formID);
            return;
        }
        // Companion uses the junk/loot reaction line when handing over their
        // inventory (CA_Event_LootGarbage). force=true → plays EVERY time (a
        // specific info is forced past the affinity-condition selection), per
        // user request, rotating through the topic's lines for variety.
        SayAffinityLine(companion, Affinity::Garbage, /*force=*/true);
        if (!companion->inventoryList) {
            logger::info("CMD GiveAll: companion has no inventoryList"); return;
        }
        const RE::TESFormID cfid = companion->formID;
        CompanionCall::WhenNearPlayer(cfid, [cfid] {
            auto* c = CompanionCall::SafeFormByIDAs<RE::Actor>(cfid);
            auto* p = CompanionCall::SafePlayer();
            if (!c || !p || !c->inventoryList) {
                logger::info("CMD GiveAll: companion/player gone or no inventoryList");
                return;
            }
            DoGiveAllNow(c, p);
        });   // walks the companion to the player first, then gives
    }

    void DoWait()
    {
        auto* companion = ResolveTargetCompanion();
        if (!companion) { logger::info("CMD Wait: no active companion — ignored"); return; }
        // Use the full command-install chain (like come-here) so the stay
        // actually takes, with no auto-reset so it persists until the next
        // command. The old bare IssueFavor(kStay) got wiped ~10s later by the
        // call's cleanup reset (companion resumed following).
        CompanionCall::IssueHold(companion->formID);
        // No vanilla voiced line exists for the wait/stay command (the
        // FollowersSayCommandWait topic is an empty stub and no per-companion
        // affinity reaction fits) — stays silent.
        logger::info("CMD Wait: 0x{:08X} hold issued (full chain, no auto-reset)", companion->formID);
    }

    void DoFollow()
    {
        auto* companion = ResolveTargetCompanion();
        if (!companion) { logger::info("CMD Follow: no active companion — ignored"); return; }

        if (CompanionCall::ActorHasQuestPackage(companion->formID)) {
            logger::info("CMD Follow: 0x{:08X} is running a quest package — skipped (quest safety)",
                companion->formID);
            return;
        }

        // RECRUIT GATE. "follow me" may enlist a companion you have not recruited yet,
        // but only one who is actually STANDING NEAR YOU — same presence + earshot rule
        // a name-call uses. Without that, a name misheard from ambient audio (game
        // dialogue through speakers, someone else in the room) could run the full
        // vanilla recruit on a story-locked companion anywhere on the map; that is how
        // Danse turned up as a follower before the Brotherhood questline made him
        // available. An already-recruited companion skips the check — this is then just
        // a follow-resume.
        const bool recruited = CompanionCall::IsRecruitedCompanion(companion->formID);
        if (!recruited && !CompanionCall::IsWithinEarshot(companion->formID)) {
            logger::info("CMD Follow: 0x{:08X} is not recruited and not within earshot — ignoring",
                companion->formID);
            return;
        }

        // Vanilla path: FollowersScript.SetCompanion (the dialogue's "let's travel
        // together"), which UCF hooks for full multi-companion + affinity. For someone
        // already following this re-affirms the follow, which is what resumes them
        // after a wait.
        if (CallBridge("Recruit", companion->formID)) {
            CompanionCall::ForgetFactionAdd(companion->formID);
            SayFalloutTopic(companion, kTopicCommandNear);
            logger::info("CMD Follow: 0x{:08X} {} via Papyrus bridge", companion->formID,
                recruited ? "follow re-affirmed" : "recruited");
            return;
        }
        // Fallbacks. Both acknowledge out loud too — on VR the bridge call is the one
        // that usually fails, and staying silent there made "come with me" feel dead.
        if (CompanionCall::SetTeammate(companion->formID, true)) {
            SayFalloutTopic(companion, kTopicCommandNear);
            logger::info("CMD Follow: 0x{:08X} set as player teammate", companion->formID);
            return;
        }
        auto* player = CompanionCall::SafePlayer();
        if (player) {
            IssueFavor(companion, player, RE::COMMAND_TYPE::kFollow);
            SayFalloutTopic(companion, kTopicCommandNear);
            logger::info("CMD Follow: 0x{:08X} kFollow issued", companion->formID);
        }
    }

    void DoGoHome()
    {
        auto* companion = ResolveTargetCompanion();
        if (!companion) { logger::info("CMD GoHome: no active companion — ignored"); return; }
        if (CallBridge("Dismiss", companion->formID)) {
            SayFalloutTopic(companion, kTopicGoHome);
            logger::info("CMD GoHome: dismissed 0x{:08X} via Papyrus bridge", companion->formID);
            return;
        }
        if (CompanionCall::SetTeammate(companion->formID, false)) {
            SayFalloutTopic(companion, kTopicGoHome);
            logger::info("CMD GoHome: 0x{:08X} cleared player-teammate (fallback)", companion->formID);
        }
    }

    void DoMoveAside()
    {
        auto* companion = ResolveTargetCompanion();
        if (!companion) { logger::info("CMD MoveAside: no active companion — ignored"); return; }
        auto* player = CompanionCall::SafePlayer();
        if (!player) return;
        IssueFavor(companion, player, RE::COMMAND_TYPE::kMove);
        SayFalloutTopic(companion, kTopicCommandNear);   // vanilla "move to location" line
        logger::info("CMD MoveAside: 0x{:08X} nudged off the player's path", companion->formID);
    }

    void DoHackTerminal() { DoFavorInteract("HackTerminal", RE::ENUM_FORM_ID::kTERM, Affinity::Hack, kNickRefLocal, "Nick"); }
    void DoOpenDoor()     { DoFavorInteract("OpenDoor",     RE::ENUM_FORM_ID::kDOOR, Affinity::Pick, kCaitRefLocal, "Cait"); }

    void DoGoThere()
    {
        auto* companion = ResolveTargetCompanion();
        if (!companion) { logger::info("CMD GoThere: no active companion — ignored"); return; }
        auto* player = CompanionCall::SafePlayer();
        if (!player) return;
        // Vanilla "move here" command line.
        SayFalloutTopic(companion, kTopicCommandNear);   // vanilla "move to location" line

        // VR pick-ref resolution via ViewCasterBase::QActivatePickRef. Each
        // wand has its own ViewCaster singleton; calling QActivatePickRef
        // returns the current activate-pick handle, populated continuously
        // (NOT gated on command mode — verified by Heisenberg). We probe
        // both ViewCasters and take whichever resolves to a non-self ref;
        // that covers both right-handed mode (RIGHT wand = Secondary) and
        // left-handed mode (where Primary/Secondary swap roles). If neither
        // yields a target → fall through to bridge marker + forward
        // projection (player body yaw).
        if (REL::Module::IsVR()) {
            // ── Primary path: the engine's own wand pick (what command mode reads).
            // Gives the hovered ref AND the raycast hit position (floor/wall),
            // exactly "where the ray points". Falls through to the legacy
            // QActivatePickRef + node projection only if this yields nothing.
            {
                using Res_t = bool(*)(const std::uint32_t*, RE::NiPointer<RE::TESObjectREFR>*);
                static REL::Relocation<Res_t> Resolve{ REL::Offset(kGetSmartPointer_VR) };
                const RE::NiPoint3 pp = player->GetPosition();
                RE::TESObjectREFR* pickRef = nullptr;
                RE::NiPoint3 pickHit{};
                bool havePickHit = false;
                const auto probe = [&](std::uintptr_t holderOff, const char* label) {
                    void* vc = *reinterpret_cast<void**>(REL::Module::get().base() + holderOff);
                    if (!vc) return;
                    float buf[12] = {};
                    if (!GetViewPickGuarded(kGetViewPick_VR, vc, buf)) return;
                    const std::uint32_t* u = reinterpret_cast<const std::uint32_t*>(buf);
                    logger::info("CMD GoThere (VR pick {}): h={:08X} p=({:.0f},{:.0f},{:.0f}) "
                        "f4_8=({:.2f},{:.2f},{:.2f},{:.1f},{:.1f})", label, u[0],
                        buf[1], buf[2], buf[3], buf[4], buf[5], buf[6], buf[7], buf[8]);
                    if (u[0] != 0 && !pickRef) {
                        std::uint32_t h = u[0];
                        RE::NiPointer<RE::TESObjectREFR> sp;
                        Resolve(&h, &sp);
                        auto* r = sp.get();
                        if (r && r != static_cast<RE::TESObjectREFR*>(companion) &&
                            r != static_cast<RE::TESObjectREFR*>(player)) { pickRef = r; return; }
                    }
                    if (!havePickHit) {
                        const float dx = buf[1] - pp.x, dy = buf[2] - pp.y, dz = buf[3] - pp.z;
                        const float d2 = dx * dx + dy * dy + dz * dz;
                        if (d2 > 4.0f && d2 < 1.0e9f) { pickHit = { buf[1], buf[2], buf[3] }; havePickHit = true; }
                    }
                };
                probe(kViewCasterPrimary_VR, "Primary");
                probe(kViewCasterSecondary_VR, "Secondary");
                if (pickRef) {
                    CompanionCall::IssueGoTo(companion->formID, pickRef->formID);
                    logger::info("CMD GoThere (VR): -> engine pick ref 0x{:08X}", pickRef->formID);
                    return;
                }
                if (havePickHit) {
                    auto* dh = CompanionCall::SafeDataHandler();
                    auto* marker = dh ? CompanionCall::SafeLookupFormAs<RE::TESObjectREFR>(dh, 
                        0x000801u, "CompanionVoiceCommands.esp") : nullptr;
                    if (marker && MoveMarkerToGuarded(kScriptMoveTo_VR, marker, player,
                            pickHit.x - pp.x, pickHit.y - pp.y, pickHit.z - pp.z)) {
                        CompanionCall::IssueGoTo(companion->formID, marker->formID);
                        logger::info("CMD GoThere (VR): -> engine wand hit ({:.0f},{:.0f},{:.0f})",
                            pickHit.x, pickHit.y, pickHit.z);
                        return;
                    }
                }
                logger::info("CMD GoThere (VR): engine pick empty — legacy fallback");
            }
            const auto isValid = [&](RE::TESObjectREFR* t) {
                return t && t != static_cast<RE::TESObjectREFR*>(companion) &&
                       t != static_cast<RE::TESObjectREFR*>(player);
            };
            RE::TESObjectREFR* target = nullptr;
            const char* picker = "";

            using Resolver_t = bool(*)(const std::uint32_t*,
                                       RE::NiPointer<RE::TESObjectREFR>*);
            static REL::Relocation<Resolver_t> Resolve{ REL::Offset(kGetSmartPointer_VR) };
            static REL::Relocation<QActivatePickRef_t> QAPR{ REL::Offset(kQActivatePickRef_VR) };

            const auto tryViewCaster = [&](std::uintptr_t holderOff, const char* label)
                -> RE::TESObjectREFR*
            {
                auto** holder = reinterpret_cast<void**>(REL::Module::get().base() + holderOff);
                void* viewCaster = *holder;
                if (!viewCaster) return nullptr;
                std::uint32_t handle = 0;
                QAPR(viewCaster, &handle);
                if (handle == 0) return nullptr;
                RE::NiPointer<RE::TESObjectREFR> smart;
                Resolve(&handle, &smart);
                auto* refr = smart.get();
                logger::info("CMD GoThere (VR) {}: handle={:08X} ref={:08X}",
                    label, handle, refr ? refr->formID : 0);
                return refr;
            };

            if (auto* t = tryViewCaster(kViewCasterPrimary_VR, "ViewCaster Primary");
                isValid(t)) {
                target = t; picker = "wand (Primary)";
            }
            if (!target) {
                if (auto* t = tryViewCaster(kViewCasterSecondary_VR, "ViewCaster Secondary");
                    isValid(t)) {
                    target = t; picker = "wand (Secondary)";
                }
            }
            if (target) {
                CompanionCall::IssueGoTo(companion->formID, target->formID);
                logger::info("CMD GoThere (VR): 0x{:08X} -> walk to {} 0x{:08X}",
                    companion->formID, picker, target->formID);
                return;
            }

            // No wand-hovered object. The voice command is hands-free, so we're
            // NOT in command mode and the engine never resolved a wand laser /
            // commandTarget. Read the dominant-hand controller node directly and
            // project its forward ray onto the floor at the player's feet — this
            // is "where you point with the primary wand", independent of head/gaze.
            auto* wand = *reinterpret_cast<RE::NiNode**>(
                reinterpret_cast<std::uint8_t*>(player) + kPrimaryWandNodeOff_VR);
            if (wand) {
                const RE::NiPoint3 origin = wand->world.translate;
                // Forward = the controller's local -Z axis expressed in world
                // space (= negated 3rd column of world.rotate). Established by
                // an up/down calibration: -Z yields world +Z when the wand points
                // up and world -Z when it points down. (Row 1 — the FRIK *weapon*
                // convention — pointed the opposite way for the raw wand node,
                // which sent the companion roughly toward the player's gaze.)
                RE::NiPoint3 fwd{ -wand->world.rotate.entry[0][2],
                                  -wand->world.rotate.entry[1][2],
                                  -wand->world.rotate.entry[2][2] };
                const float len = std::sqrt(fwd.x * fwd.x + fwd.y * fwd.y + fwd.z * fwd.z);
                if (len > 1.0e-4f) { fwd.x /= len; fwd.y /= len; fwd.z /= len; }

                const RE::NiPoint3 ppos = player->GetPosition();   // ~feet height
                const float floorZ = ppos.z;
                constexpr float kMaxDist = 6000.0f;   // ~60 m cap for "over there"
                constexpr float kMinDist = 150.0f;
                RE::NiPoint3 hit{ ppos.x, ppos.y, floorZ };
                bool haveHit = false;
                const float hlen = std::sqrt(fwd.x * fwd.x + fwd.y * fwd.y);
                if (hlen > 1.0e-3f) {
                    float dist;
                    if (fwd.z < -0.02f) {
                        // Wand descends — horizontal distance at which the ray
                        // meets the floor plane (z = floorZ).
                        const float t = (floorZ - origin.z) / fwd.z;   // ray param
                        dist = t * hlen;                               // horizontal dist
                    } else {
                        // Level / rising — never meets the floor ahead, so project
                        // a long way along the wand's horizontal heading instead of
                        // a stubby fixed hop (the old 12 m bug).
                        dist = kMaxDist;
                    }
                    if (dist < kMinDist) dist = kMinDist;
                    if (dist > kMaxDist) dist = kMaxDist;
                    const float s = dist / hlen;
                    hit = { origin.x + fwd.x * s, origin.y + fwd.y * s, floorZ };
                    haveHit = true;
                }

                const auto& rot = wand->world.rotate;
                const float hdist = std::sqrt((hit.x - ppos.x) * (hit.x - ppos.x) +
                                              (hit.y - ppos.y) * (hit.y - ppos.y));
                logger::info("CMD GoThere (VR wand): origin=({:.0f},{:.0f},{:.0f}) "
                    "fwd=({:.2f},{:.2f},{:.2f}) hit=({:.0f},{:.0f},{:.0f}) hdist={:.0f}",
                    origin.x, origin.y, origin.z, fwd.x, fwd.y, fwd.z, hit.x, hit.y, hit.z, hdist);
                // Full rotation rows — to verify/recalibrate the forward axis if the
                // heading is ever wrong (r1 is the axis currently used as forward).
                logger::info("CMD GoThere (VR wand) rot: r0=({:.2f},{:.2f},{:.2f}) "
                    "r1=({:.2f},{:.2f},{:.2f}) r2=({:.2f},{:.2f},{:.2f})",
                    rot.entry[0][0], rot.entry[0][1], rot.entry[0][2],
                    rot.entry[1][0], rot.entry[1][1], rot.entry[1][2],
                    rot.entry[2][0], rot.entry[2][1], rot.entry[2][2]);
                // Player facing — absolute anchor for the calibration. Body yaw
                // (data.angle.z): forward heading = (sin(yaw), cos(yaw)) in FO4.
                const float yaw = player->data.angle.z;
                logger::info("CMD GoThere (VR wand) facing: yaw={:.2f} bodyFwd=({:.2f},{:.2f})",
                    yaw, std::sin(yaw), std::cos(yaw));

                if (haveHit) {
                    auto* dh = CompanionCall::SafeDataHandler();
                    auto* marker = dh ? CompanionCall::SafeLookupFormAs<RE::TESObjectREFR>(dh, 
                        0x000801u, "CompanionVoiceCommands.esp") : nullptr;
                    if (marker && MoveMarkerToGuarded(kScriptMoveTo_VR, marker, player,
                            hit.x - ppos.x, hit.y - ppos.y, hit.z - ppos.z)) {
                        CompanionCall::IssueGoTo(companion->formID, marker->formID);
                        logger::info("CMD GoThere (VR wand): 0x{:08X} -> walk to wand floor point",
                            companion->formID);
                        return;
                    }
                    logger::info("CMD GoThere (VR wand): marker missing / MoveTo failed — body fallback");
                }
            } else {
                logger::info("CMD GoThere (VR): primaryWandNode null — body fallback");
            }
        }

        // Flat-only: crosshair pick (paired-getter PC+0xB1C). Skipped on VR
        // because on VR PickOffset would pick kGetPickRef_VR = the PC+0xF8C
        // reader, which is command-mode-only (always 0 outside it) and the
        // VR block above has already exhausted the HUD-source path.
        if (!REL::Module::IsVR()) {
            const std::uintptr_t off = RidOrVR(kID_GetPickRef, kGetPickRef_VR);
            if (off != 0) {
                static REL::Relocation<GetPickRef_t> GetPickRef{ REL::Offset(off) };
                auto* target = GetPickRef(player);
                if (target && target != static_cast<RE::TESObjectREFR*>(companion) &&
                    target != static_cast<RE::TESObjectREFR*>(player)) {
                    const float d = RefDistance(player, target);
                    if (d <= kMaxGoTherePickDistance) {
                        CompanionCall::IssueGoTo(companion->formID, target->formID);
                        logger::info("CMD GoThere (flat crosshair): 0x{:08X} -> walk to 0x{:08X} "
                                     "({:.0f} units)", companion->formID, target->formID, d);
                        return;
                    }
                    logger::info("CMD GoThere (flat crosshair): ref 0x{:08X} is {:.0f} units away "
                                 "(> {:.0f}) — too far to be what you pointed at; falling back to "
                                 "the marker projection", target->formID, d, kMaxGoTherePickDistance);
                }
            }
        }

        // Crosshair on bare terrain — fallback to bridge marker + delayed walk.
        if (!CallBridge("GoThere", companion->formID)) {
            logger::info("CMD GoThere: bridge call failed — ignored");
            return;
        }
        auto* dh = CompanionCall::SafeDataHandler();
        auto* marker = dh ? CompanionCall::SafeLookupFormAs<RE::TESObjectREFR>(dh, 0x000801u, "CompanionVoiceCommands.esp") : nullptr;
        if (!marker) {
            logger::info("CMD GoThere: marker not found — CompanionVoiceCommands.esp not enabled?");
            return;
        }
        const RE::TESFormID cfid = companion->formID;
        const RE::TESFormID mfid = marker->formID;
        std::thread([cfid, mfid] {
            if (!PluginLifetime::SleepOrAbort(std::chrono::milliseconds(500))) return;
            auto* task = F4SE::GetTaskInterface();
            if (!task) return;
            task->AddTask([cfid, mfid] {
                auto* c = CompanionCall::SafeFormByIDAs<RE::Actor>(cfid);
                auto* m = CompanionCall::SafeFormByIDAs<RE::TESObjectREFR>(mfid);
                if (!c || !m) return;
                CompanionCall::IssueGoTo(c->formID, m->formID);
                // Bridge now does the full 3D yaw+pitch projection — marker
                // lands where the crosshair is actually pointing, not just
                // at body height in front of the player.
                logger::info("CMD GoThere: 0x{:08X} -> walk to marker (3D forward of crosshair)", cfid);
            });
        }).detach();
    }

    void DoLetsTalk()
    {
        auto* companion = ResolveTargetCompanion();
        if (!companion) { logger::info("CMD LetsTalk: no active companion — ignored"); return; }

        // Clear any stale MenuTopicManager state from a prior aborted dialogue.
        // (This is what SetDialoguewithPlayer needed to succeed on subsequent
        // tries; even with the new Activate path it can't hurt and helps on
        // flatscreen where MTM may still be holding a previous topic.)
        const std::uintptr_t sgOff = PickSingleton(kMTMSingleton_OG, kMTMSingleton_VR,
                                                    kMTMSingleton_NG984, 4796064u);
        const std::uintptr_t cdOff = RidOrVR(kID_MTMClearData, kMTMClearData_VR);
        if (sgOff != 0 && cdOff != 0) {
            ClearMTMStateGuarded(sgOff, cdOff);
        }

        // Primary path: call TESObjectREFR::ActivateRef directly. This is
        // the engine function the VR wand-Activate handler ends up in
        // (0x140DDAF20 in VR after it resolves the wand pick), and on flat
        // it's what the A-button activation hits. It opens dialogue with
        // a companion the same way pressing A on them does — sidestepping
        // SetDialoguewithPlayer which returns false on VR. fromScript=true
        // tells the engine this isn't a player crosshair-Activate, so it
        // doesn't try to consume the wand pick.
        auto* player = CompanionCall::SafePlayer();
        if (player) {
            const std::uintptr_t arOff = RidOrVR(kID_ActivateRef, kActivateRef_VR);
            if (arOff != 0) {
                static REL::Relocation<ActivateRef_t> ActivateRef{ REL::Offset(arOff) };
                const bool ok = ActivateRef(companion, player, nullptr, 1, false, true, false);
                logger::info("CMD LetsTalk: ActivateRef on 0x{:08X} -> {}",
                    companion->formID, ok);
                if (ok) return;
            }
        }

        // Fallback (flat-only, kept for robustness): the SetDialoguewithPlayer
        // virtual. Returns false on VR.
        if (companion->SetDialoguewithPlayer(true, true, nullptr)) {
            logger::info("CMD LetsTalk: opened via SetDialoguewithPlayer (0x{:08X})",
                companion->formID);
            return;
        }
        logger::info("CMD LetsTalk: 0x{:08X} both ActivateRef + virtual failed",
            companion->formID);
    }

    void DoTrade()
    {
        auto* companion = ResolveTargetCompanion();
        if (!companion) { logger::info("CMD Trade: no active companion — ignored"); return; }
        const std::uintptr_t off = RidOrVR(kID_OpenContainerMenu, kOpenContainerMenu_VR);
        if (off == 0) {
            logger::info("CMD Trade: OpenContainerMenu not mapped on this runtime — ignored");
            return;
        }
        // No vanilla voiced line for the trade command (FollowersSayCommandTrade
        // is an empty stub) — the container menu opens silently.
        const RE::TESFormID cfid = companion->formID;
        CompanionCall::WhenNearPlayer(cfid, [cfid, off] {
            auto* c = CompanionCall::SafeFormByIDAs<RE::Actor>(cfid);
            if (!c) return;
            static REL::Relocation<OpenContainerMenu_t> OpenContainerMenu{ REL::Offset(off) };
            OpenContainerMenu(c, kContainerModeTeammate, nullptr, false);
            logger::info("CMD Trade: opened companion trade menu for 0x{:08X}", c->formID);
        });
    }
}

namespace CompanionCommands
{
    void BarkDogmeat(std::uint32_t fid)
    {
        if (fid == kDogmeatFormID) {
            CallBridge("BarkDogmeat", fid);
            logger::info("Dogmeat 0x{:08X}: bark ack", fid);
        }
    }

    void Run(std::string_view command)
    {
        if (!CompanionCall::RuntimeSupported()) {
            logger::warn("CMD '{}': unsupported runtime — ignoring", command);
            return;
        }
        const auto activeFid = CompanionCall::GetLastCommandedFid();
        if (activeFid != 0 && CompanionCall::IsActorInScene(activeFid)) {
            logger::info("CMD '{}': active companion 0x{:08X} is in a scene — ignored (quest safety)",
                command, activeFid);
            return;
        }
        BarkDogmeat(activeFid);

        if      (command == "TakeJunk")     DoTakeJunk();
        else if (command == "GiveAll")      DoGiveAll();
        else if (command == "Wait")         DoWait();
        else if (command == "Follow")       DoFollow();
        else if (command == "GoHome")       DoGoHome();
        else if (command == "MoveAside")    DoMoveAside();
        else if (command == "HackTerminal") DoHackTerminal();
        else if (command == "OpenDoor")     DoOpenDoor();
        else if (command == "GoThere")      DoGoThere();
        else if (command == "LetsTalk")     DoLetsTalk();
        else if (command == "Trade")        DoTrade();
        else logger::info("CMD '{}': unrecognized command", command);
    }
}
