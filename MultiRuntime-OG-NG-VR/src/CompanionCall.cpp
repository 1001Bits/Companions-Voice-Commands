#include "PCH.h"

#include "PluginLifetime.h"
#include "RE/Bethesda/MemoryManager.h"
#include "RE/Bethesda/ProcessLists.h"
#include "CompanionCall.h"
#include "FormLookup.h"
#include "CompanionCommands.h"  // BarkDogmeat (Dogmeat has no greeting — bark on call)

#include <Windows.h>

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <cmath>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace
{
    // Companion placed-reference FormIDs (verified by parsing Fallout4.esm and
    // DLC esms — see tool/dump_companion_refs.py). The low 24 bits are stable;
    // the high byte is the load-order index, which is fixed for Fallout4.esm
    // (0x00) but variable for DLC esms, so DLC entries get resolved at runtime
    // via TESDataHandler::LookupForm(rawID, modName).
    struct CompanionEntry
    {
        std::string_view name;
        std::string_view modName;     // ESM the placed ref lives in
        RE::TESFormID    localRefID;  // 24-bit local FormID
    };

    constexpr CompanionEntry kCompanions[] = {
        { "Codsworth",  "Fallout4.esm",     0x01CA7Du },
        { "Dogmeat",    "Fallout4.esm",     0x01D162u },
        { "Piper",      "Fallout4.esm",     0x002F1Fu },
        { "Nick",       "Fallout4.esm",     0x002F25u },
        { "Preston",    "Fallout4.esm",     0x01A4D7u },
        { "Cait",       "Fallout4.esm",     0x079305u },
        { "Curie",      "Fallout4.esm",     0x102249u },
        { "MacCready",  "Fallout4.esm",     0x02A8A7u },
        { "Hancock",    "Fallout4.esm",     0x022615u },
        { "Strong",     "Fallout4.esm",     0x03F2BBu },
        { "Deacon",     "Fallout4.esm",     0x050976u },
        { "Danse",      "Fallout4.esm",     0x05DE4Du },
        { "X6-88",      "Fallout4.esm",     0x0E210Au },
        { "Ada",        "DLCRobot.esm",     0x00FF12u },
        { "Longfellow", "DLCCoast.esm",     0x014602u },
        { "Gage",       "DLCNukaWorld.esm", 0x00A5B1u },
        // ── Custom companion mods (ref FormIDs extracted from each plugin;
        //    LookupForm resolves load order via the mod name). ──────────────
        { "Heather",    "llamaCompanionHeatherv2.esp", 0x00D157u },  // FULL "Heather" (llamaCompanion)
        { "Ellen",      "ellen.esp",                   0x002864u },  // FULL "Ellen" (CompanionEllen)
        { "Molly",      "CSEPCompanion.esp",           0x00173Cu },  // FULL "Molly" (00CMCompanionMolly)
        { "Darlene",    "Darlene.esm",                 0x007306u },  // FULL "Darlene" (VanessaNPC)
        // baked in 2026-06-04 (were in a user's custom_companions.json). refIDs are
        // base-NPC ids → resolve via the loaded-actor walk; LookupForm masks load order.
        { "Ivy",        "CompanionIvy.esm",            0x000803u },
        { "Nora",       "NoraSpouse.esm",              0x000F9Au },
        { "Kate",       "Annie.esp",                   0x000F99u },
        { "Blood Rose", "Companion_BloodRose.esp",     0x000F99u },
        { "Daniel",     "otm06_remnantcompanion.esm",  0x000001u },
        // ── Settlers of the Commonwealth (3DNPC_FO4Settler.esp) — recruitable
        //    unique settlers. Summon + commands work; no affinity lines. ──────
        { "Akira",     "3DNPC_FO4Settler.esp", 0x007DCBu },
        { "Blake",     "3DNPC_FO4Settler.esp", 0x008D9Fu },
        { "Bob",       "3DNPC_FO4Settler.esp", 0x0038EEu },
        { "Bogaerts",  "3DNPC_FO4Settler.esp", 0x00274Du },
        { "Clayton",   "3DNPC_FO4Settler.esp", 0x004714u },
        { "Clover",    "3DNPC_FO4Settler.esp", 0x0010B1u },
        { "Courtney",  "3DNPC_FO4Settler.esp", 0x00780Cu },
        { "Doc",       "3DNPC_FO4Settler.esp", 0x001035u },
        { "Dyson",     "3DNPC_FO4Settler.esp", 0x00CDD4u },
        { "Emmon",     "3DNPC_FO4Settler.esp", 0x011A0Eu },
        { "Evan",      "3DNPC_FO4Settler.esp", 0x0066C6u },
        { "Faye",      "3DNPC_FO4Settler.esp", 0x000860u },
        { "Genevieve", "3DNPC_FO4Settler.esp", 0x00106Eu },
        { "Ginny",     "3DNPC_FO4Settler.esp", 0x004F13u },
        { "Grease",    "3DNPC_FO4Settler.esp", 0x0026E0u },
        { "Hoss",      "3DNPC_FO4Settler.esp", 0x00B10Cu },
        { "Jay",       "3DNPC_FO4Settler.esp", 0x008A94u },  // J-33721 (Jokebot)
        { "Javier",    "3DNPC_FO4Settler.esp", 0x002EEBu },
        { "Kim",       "3DNPC_FO4Settler.esp", 0x00BE92u },
        { "Luke",      "3DNPC_FO4Settler.esp", 0x004F11u },
        { "Morgan",    "3DNPC_FO4Settler.esp", 0x00A936u },
        { "Peter",     "3DNPC_FO4Settler.esp", 0x009D2Eu },
        { "Phineas",   "3DNPC_FO4Settler.esp", 0x00CDD2u },
        { "Pumpkin",   "3DNPC_FO4Settler.esp", 0x00ACABu },
        { "Pyke",      "3DNPC_FO4Settler.esp", 0x00395Eu },
        { "Rose",      "3DNPC_FO4Settler.esp", 0x00CDCAu },
        { "Seven",     "3DNPC_FO4Settler.esp", 0x004590u },
        { "Terrance",  "3DNPC_FO4Settler.esp", 0x001F45u },
        { "Tonya",     "3DNPC_FO4Settler.esp", 0x003623u },  // Tin Can Tonya
        { "Vicky",     "3DNPC_FO4Settler.esp", 0x00106Cu },
        { "Zhane",     "3DNPC_FO4Settler.esp", 0x002020u },
        // ── Tales of the Commonwealth (3DNPC_FO4.esp) companions ────────────
        { "Audrey",    "3DNPC_FO4.esp", 0x001E0Eu },  // FULL "Audrey" (f3DNPC_CompanionAudrey)
        { "R4-04",     "3DNPC_FO4.esp", 0x0138E9u },  // FULL "R4-04" (f3DNPC_CompanionR404)
    };

    // Runtime custom-companion registry — populated from custom_companions.json
    // (the listener sends name + plugin + refID over IPC on a custom call). A
    // std::deque keeps element addresses stable, so each CompanionEntry view's
    // string_views into its node's owned strings stay valid as the deque grows.
    struct CustomEntry
    {
        std::string    nameStr;
        std::string    modStr;
        CompanionEntry view;
    };
    std::deque<CustomEntry> g_custom;

    const CompanionEntry* FindEntry(std::string_view name)
    {
        for (const auto& e : kCompanions) {
            if (e.name == name) return &e;
        }
        for (const auto& c : g_custom) {
            if (c.view.name == name) return &c.view;
        }
        return nullptr;
    }

    // RegisterCustom is defined in the public CompanionCall namespace below
    // (it must match the header's CompanionCall::RegisterCustom); it uses the
    // g_custom registry declared here.

    // True if `p` points at committed, readable memory. Used to sanity-check a
    // singleton pointer before dereferencing it.
    bool IsReadable(const void* p, std::size_t bytes)
    {
        if (!p) return false;
        MEMORY_BASIC_INFORMATION mbi{};
        if (::VirtualQuery(p, &mbi, sizeof(mbi)) == 0) return false;
        if (mbi.State != MEM_COMMIT) return false;
        if (mbi.Protect & PAGE_GUARD) return false;
        constexpr DWORD kReadable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                                    PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if (!(mbi.Protect & kReadable)) return false;
        const auto start     = reinterpret_cast<std::uintptr_t>(p);
        const auto regionEnd = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        return start + bytes <= regionEnd;
    }

    // Same as IsReadable but also requires write access. Used where we write THROUGH
    // the validated pointer (taking the all-forms read lock mutates it; seeding the
    // scrap allocator stores into the array), which a read-only page would fault on.
    bool IsWritable(const void* p, std::size_t bytes)
    {
        if (!p) return false;
        MEMORY_BASIC_INFORMATION mbi{};
        if (::VirtualQuery(p, &mbi, sizeof(mbi)) == 0) return false;
        if (mbi.State != MEM_COMMIT) return false;
        if (mbi.Protect & PAGE_GUARD) return false;
        constexpr DWORD kWritable = PAGE_READWRITE | PAGE_WRITECOPY |
                                    PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if (!(mbi.Protect & kWritable)) return false;
        const auto start     = reinterpret_cast<std::uintptr_t>(p);
        const auto regionEnd = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        return start + bytes <= regionEnd;
    }

    RE::TESDataHandler* GetDataHandler()
    {
        return CompanionCall::SafeDataHandler();
    }

    // Find the currently-loaded Actor whose base NPC is `npc` (so custom_companions
    // entries can give a base NPC_ FormID instead of a placed ACHR reference). Only
    // finds LOADED actors (any process level) — fine for commanding a nearby/follower
    // companion; a far/unloaded companion needs the placed-reference id instead.
    // ProcessLists singleton GLOBAL per runtime. CommonLib's GetSingleton uses
    // RelocationID(1569706, 2688869) — that NG id is ABSENT on 1.11.191/221 (and it
    // has no VR slot), so it returns garbage there. Resolve the singleton ourselves:
    //   OG 1.10.163  : 0x58CEE98 (addr-lib id 1569706)
    //   NG 1.10.984  : 0x2E64C70 (addr-lib id 2688869)
    //   AE 1.11.191/221/240: 0x30DC0C0 / 0x30DC140 / 0x30E71C0 (addr-lib id 4796160 — stable across all)
    //   VR 1.2.72    : 0x5930968 (RE'd from Fallout4VR.exe — no addr-lib)
    std::uintptr_t ProcessListsSingletonRva()
    {
        if (REL::Module::IsVR()) return 0x05930968u;
        // AE-class (1.11.191 / 1.11.221 / later) — IsAE() is defined further down, so
        // inline the check here.
        if (REL::Module::IsNG() && REL::Module::get().version() >= REL::Version{ 1, 11, 191, 0 })
            return static_cast<std::uintptr_t>(REL::ID(4796160).offset());
        return static_cast<std::uintptr_t>(REL::RelocationID(1569706, 2688869).offset());
    }

    // Raw walk of ProcessLists' actor-handle arrays to find the loaded Actor whose
    // base NPC is `npc`. The struct LAYOUT is uniform across OG/NG/AE/VR — the
    // BSTArray<ActorHandle>s sit at high 0x40 / low 0x58 / middleHigh 0x70 /
    // middleLow 0x88 (data @ +0, size @ +0x10), verified in each binary's ctor — so
    // only the singleton pointer differs (above). Own (no-__try) frame so the SEH
    // wrapper can catch any bad read without the NiPointer here tripping C2712.
    RE::Actor* FindLoadedActorByBaseImpl(RE::TESNPC* npc)
    {
        const std::uintptr_t rva = ProcessListsSingletonRva();
        if (rva == 0) return nullptr;
        auto* pl = *reinterpret_cast<std::byte**>(REL::Module::get().base() + rva);
        if (!pl) return nullptr;
        constexpr std::size_t kArrayOffsets[] = { 0x40u, 0x58u, 0x70u, 0x88u };
        for (const std::size_t off : kArrayOffsets) {
            std::byte* arr = pl + off;
            auto* data = *reinterpret_cast<RE::ActorHandle**>(arr);
            const std::uint32_t n = *reinterpret_cast<std::uint32_t*>(arr + 0x10);
            if (!data || n == 0 || n > 8192) continue;   // sanity-clamp a bad read
            for (std::uint32_t i = 0; i < n; ++i) {
                RE::NiPointer<RE::Actor> a = data[i].get();
                if (a && a->GetNPC() == npc) return a.get();
            }
        }
        return nullptr;
    }

    RE::Actor* FindLoadedActorByBase(RE::TESNPC* npc)
    {
        if (!npc) return nullptr;
        // SEH-guard the ProcessLists walk: a base-NPC id that can't be resolved on
        // this runtime (e.g. VR's different ProcessLists layout) degrades to "not
        // found" — use a placed-reference (ACHR) id there — instead of crashing.
        __try {
            return FindLoadedActorByBaseImpl(npc);
        } __except (1 /* EXCEPTION_EXECUTE_HANDLER */) {
            logger::warn("FindLoadedActorByBase: faulted walking ProcessLists (layout differs on this "
                         "runtime, e.g. VR) — base-NPC id unresolved; use a placed-reference id instead");
            return nullptr;
        }
    }

    RE::Actor* LookupByName(std::string_view name)
    {
        const auto* e = FindEntry(name);
        if (!e) return nullptr;
        auto* dh = GetDataHandler();
        if (!dh) return nullptr;
        // The id may be EITHER a placed actor reference (ACHR → resolves straight to
        // an Actor) OR a base NPC_ record (→ find the loaded actor using that base).
        RE::TESForm* form = CompanionCall::SafeLookupForm(dh, e->localRefID, e->modName);
        if (!form) return nullptr;
        if (auto* actor = form->As<RE::Actor>()) return actor;          // placed reference
        if (auto* npc = form->As<RE::TESNPC>()) return FindLoadedActorByBase(npc);  // base NPC
        return nullptr;
    }

    // Function offsets per runtime. VR offsets resolved via Heisenberg's
    // OG↔VR address-library cross-mapping (exact-bytes match, high confidence).
    // NG falls back to OG offsets — leave NG support disabled until the NG
    // offsets are looked up via address-library ID 505377 / 1020961 / 1395257 /
    // 1422281 against version-1-10-984-0.bin.
    struct Offsets {
        std::uintptr_t initiateFavorPackage;  // Actor::InitiateFavorPackage
        std::uintptr_t evaluatePackage;       // Actor::EvaluatePackage
        std::uintptr_t setCommandPackage;     // AIProcess::SetCommandPackage
        std::uintptr_t setDoingCommand;       // AIProcess::SetDoingCommand
        std::uintptr_t setCommandState;       // AIProcess::SetCommandState
        std::uintptr_t setCommandType;        // AIProcess::SetCommandType
        std::uintptr_t checkForNewPackage;    // AIProcess::CheckforNewPackage
        std::uintptr_t changeProcessLevel;    // Actor::ChangeProcessLevel (2-arg)
        std::uintptr_t setEvalTimer;             // AIProcess::SetEvalTimer
        std::uintptr_t setProcedureEvalTimer;    // AIProcess::SetProcedureEvalTimer
        std::uintptr_t forceWeaponDrawnSheathed; // AIProcess::ForceWeaponDrawnSheathed
        std::uintptr_t setFactionRank;           // Actor::SetFactionRank
        std::uintptr_t getFactionRank;           // Actor::GetFactionRank
        std::uintptr_t calculateIgnoreCombat;    // AIProcess::CalculateIgnoreCombatState
        std::uintptr_t stopCurrentIdle;          // AIProcess::StopCurrentIdle
        std::uintptr_t clearCurrentData;         // AIProcess::ClearCurrentDataforProcess
    };

    // Address Library (ogID, ngID) per engine function. The ngID is STABLE across
    // every next-gen build (NG 1.10.984, AE 1.11.191 & 1.11.221, future patches), so
    // REL::RelocationID resolves the correct RVA for whichever runtime is loaded — no
    // per-patch RVAs, no ==1.11.191 gate. ogID feeds OG 1.10.163; VR has no Address
    // Library so it keeps the raw kOffsetsVR table below. ids verified 2026-06-02 vs
    // version-1-10-163 / -984 / -191 / -221 bins. See [[project_fo4_1_11_221_support]].
    struct FnId { std::uint64_t og; std::uint64_t ng; };
    constexpr FnId kRID_initiateFavorPackage { 1020961, 2229824 };
    constexpr FnId kRID_evaluatePackage      { 1395257, 2229805 };
    constexpr FnId kRID_setCommandPackage    {  505377, 2231824 };
    constexpr FnId kRID_setDoingCommand      { 1422281, 2231768 };
    constexpr FnId kRID_setCommandState      {  957860, 2231820 };
    constexpr FnId kRID_setCommandType       { 1555789, 2231826 };
    constexpr FnId kRID_checkForNewPackage   {  609985, 2231539 };
    constexpr FnId kRID_setEvalTimer         {  499227, 2231850 };
    constexpr FnId kRID_setProcedureEvalTimer{ 1283531, 2231853 };
    constexpr FnId kRID_setFactionRank       { 1545897, 2230101 };
    constexpr FnId kRID_getFactionRank       {  761698, 2230100 };
    constexpr FnId kRID_calculateIgnoreCombat{ 1416988, 2231614 };
    constexpr FnId kRID_stopCurrentIdle      {  434460, 2231705 };
    constexpr FnId kRID_clearCurrentData     {  577581, 2232435 };
    // No ID located for these on next-gen: OG has a raw RVA, next-gen stays 0
    // (changeProcessLevel is guarded at its call site; forceWeaponDrawnSheathed unused).
    constexpr std::uintptr_t kChangeProcessLevel_OG       = 0x00D8C470u;
    constexpr std::uintptr_t kForceWeaponDrawnSheathed_OG = 0x00E72A50u;
    constexpr Offsets kOffsetsVR{
        0x00DD29E0,
        0x00DD0440,
        0x00E8F340,
        0x00E8D360,
        0x00E8F230,
        0x00E8F3A0,
        0x00E7D250,
        0x00DDCFF0,
        0x00E90220,
        0x00E902B0,
        0x00EC6DB0,
        0x00DF47B0,
        0x00DF4720,
        0x00E7FC20,
        0x00E89B90,
        0x00ECB8F0,
    };

    // The two NG sub-versions we special-case; both return REL::Module::IsNG().
    inline bool IsNG984()
    {
        return REL::Module::IsNG() &&
               REL::Module::get().version() == F4SE::RUNTIME_1_10_984;
    }
    // AE-class = any next-gen build at/after 1.11.191 (1.11.191, 1.11.221, future).
    // Drives BEHAVIOURAL branches only (skip EvaluatePackage on reset; attempt the
    // travel-idle byte-patch, which self-protects via BytesMatch on a build it doesn't
    // know). Offset selection no longer depends on the exact version — RelocationID
    // resolves every next-gen build, so this can be a forward-open range.
    inline bool IsAE()
    {
        return REL::Module::IsNG() &&
               REL::Module::get().version() >= REL::Version{ 1, 11, 191, 0 };
    }

    // HaveOffsets() gates every engine call so an unrecognised runtime no-ops
    // with a warning rather than running wrong addresses against memory.
    inline bool HaveOffsets()
    {
        return REL::Module::IsVR() || REL::Module::IsF4() || IsNG984() || IsAE();
    }

    // Resolve a function's RVA for the running runtime via the Address Library
    // (RelocationID picks ogID on OG, ngID on every next-gen build incl. 1.11.221).
    inline std::uintptr_t RidRva(const FnId& f)
    {
        return static_cast<std::uintptr_t>(REL::RelocationID(f.og, f.ng).offset());
    }

    inline const Offsets& GetOffsets()
    {
        if (REL::Module::IsVR()) return kOffsetsVR;   // VR: raw table (no Address Library)
        // Built once per session via RelocationID — identical RVAs to the old hardcoded
        // OG/NG-984/AE-191 tables, and correct on 1.11.221+ automatically.
        static const Offsets resolved = [] {
            Offsets o{};
            o.initiateFavorPackage  = RidRva(kRID_initiateFavorPackage);
            o.evaluatePackage       = RidRva(kRID_evaluatePackage);
            o.setCommandPackage     = RidRva(kRID_setCommandPackage);
            o.setDoingCommand       = RidRva(kRID_setDoingCommand);
            o.setCommandState       = RidRva(kRID_setCommandState);
            o.setCommandType        = RidRva(kRID_setCommandType);
            o.checkForNewPackage    = RidRva(kRID_checkForNewPackage);
            o.setEvalTimer          = RidRva(kRID_setEvalTimer);
            o.setProcedureEvalTimer = RidRva(kRID_setProcedureEvalTimer);
            o.setFactionRank        = RidRva(kRID_setFactionRank);
            o.getFactionRank        = RidRva(kRID_getFactionRank);
            o.calculateIgnoreCombat = RidRva(kRID_calculateIgnoreCombat);
            o.stopCurrentIdle       = RidRva(kRID_stopCurrentIdle);
            o.clearCurrentData      = RidRva(kRID_clearCurrentData);
            o.changeProcessLevel       = REL::Module::IsF4() ? kChangeProcessLevel_OG : 0u;
            o.forceWeaponDrawnSheathed = REL::Module::IsF4() ? kForceWeaponDrawnSheathed_OG : 0u;
            return o;
        }();
        return resolved;
    }

    using InitiateFavorPackage_t = void(RE::Actor*, RE::TESObjectREFR*, RE::COMMAND_TYPE);
    using EvaluatePackage_t      = void(RE::Actor*, bool, bool);
    using SetCommandPackage_t    = void(RE::AIProcess*, RE::TESPackage*);
    using SetDoingCommand_t      = void(RE::AIProcess*, bool);
    // AIProcess::SetCommandState(AIProcess*, bool isCommanded, bool, Actor* commander)
    using SetCommandState_t      = void(RE::AIProcess*, bool, bool, RE::Actor*);
    using SetCommandType_t       = void(RE::AIProcess*, RE::COMMAND_TYPE);
    // AIProcess::CheckforNewPackage(AIProcess*, Actor*, bool force) -> bool
    using CheckForNewPackage_t   = bool(RE::AIProcess*, RE::Actor*, bool);
    // Actor::ChangeProcessLevel(Actor*, int level). level=0 is High process —
    // the tier that actively runs packages. 1=MiddleHigh, 2=Low. Promoting a
    // dismissed companion who's nearby but in Low/Middle tier is what lets
    // them actually act on the just-installed travel package.
    using ChangeProcessLevel_t   = void(RE::Actor*, int);
    // AIProcess::SetEvalTimer / SetProcedureEvalTimer set the seconds-until-
    // next-evaluation counters. Setting both to 0 forces the AI to re-evaluate
    // packages on the very next AI tick instead of waiting out the normal
    // ~1-3s evaluation interval. This is how InitiateFavorPackage's kFollow
    // branch makes commanded actors start moving immediately.
    using SetEvalTimer_t         = void(RE::AIProcess*, float);
    // AIProcess::ForceWeaponDrawnSheathed(AIProcess*, Actor*, bool drawn, bool force)
    // Kept declared but unused — left here in case we need to layer on top
    // of the faction-based approach later.
    using ForceWeaponDrawnSheathed_t = void(RE::AIProcess*, RE::Actor*, bool, bool);
    // Actor::SetFactionRank(Actor*, TESFaction*, char rank). rank=0..N adds /
    // updates membership. rank=-1 expels the actor from the faction. Engine-
    // level write that bypasses Papyrus OnEnter/OnLeaveFaction events.
    using SetFactionRank_t        = void(RE::Actor*, RE::TESFaction*, char);
    // Actor::GetFactionRank(Actor*, TESFaction*, bool useExtraOnly) -> int.
    // Returns -1 if not a member; >=0 if a member at that rank. We use this
    // to skip adding to the faction when the actor is already an active
    // follower — otherwise our reset would dismiss them.
    using GetFactionRank_t        = std::int32_t(RE::Actor*, RE::TESFaction*, bool);
    // AIProcess::CalculateIgnoreCombatState(AIProcess*, Actor*, TESPackage* pkgOpt).
    // Decides whether to pause combat / suppress weapon draw based on bit
    // 0x100000 of currentPackage.modifiedPackageFlag. We re-run this after
    // forcing the bit on so the engine actually pauses combat for the call.
    using CalculateIgnoreCombatState_t = void(RE::AIProcess*, RE::Actor*, RE::TESPackage*);
    // AIProcess::StopCurrentIdle(AIProcess*, Actor*, bool, bool).
    // Breaks the actor out of any currently-playing idle animation —
    // sandbox loops, eating, leaning, etc. Required to make non-active
    // companions respond promptly to a kMove command.
    using StopCurrentIdle_t       = void(RE::AIProcess*, RE::Actor*, bool, bool);
    // AIProcess::ClearCurrentDataforProcess(AIProcess*, Actor*).
    // Clears the current package's runtime state so the new (travel) package
    // takes effect immediately instead of waiting for the sandbox to wind down.
    using ClearCurrentData_t      = void(RE::AIProcess*, RE::Actor*);

    constexpr auto kCleanupDelay = std::chrono::seconds(10);

    // CurrentCompanionFaction in Fallout4.esm. Membership is what tells the
    // engine "this actor is the player's active follower right now" — used by
    // CalculateIgnoreCombatState (no combat readiness on command), follow-
    // distance logic, and the dialogue conditions on companion-only lines.
    // Verified via ESM parse: see tool/find_faction.py.
    constexpr RE::TESFormID kCurrentCompanionFactionLocalID = 0x00023C01u;

    RE::TESFaction* GetCurrentCompanionFaction()
    {
        auto* dh = GetDataHandler();
        if (!dh) return nullptr;
        return CompanionCall::SafeLookupFormAs<RE::TESFaction>(dh, kCurrentCompanionFactionLocalID, "Fallout4.esm");
    }

    // Tracks fids we *added* to CurrentCompanionFaction so we only remove
    // ones we put there — if a called companion was already an active
    // follower, we leave them in. Guarded by a mutex because IssueCome and
    // RunFullReset can race across game-thread tasks.
    std::mutex                            g_factionAddedLock;
    std::unordered_set<RE::TESFormID>     g_factionAddedFids;

    bool WeAddedToFaction(RE::TESFormID fid)
    {
        std::lock_guard lk(g_factionAddedLock);
        return g_factionAddedFids.contains(fid);
    }

    void NoteFactionAdded(RE::TESFormID fid)
    {
        std::lock_guard lk(g_factionAddedLock);
        g_factionAddedFids.insert(fid);
    }

    void NoteFactionRemoved(RE::TESFormID fid)
    {
        std::lock_guard lk(g_factionAddedLock);
        g_factionAddedFids.erase(fid);
    }

    void LogPackage(RE::Actor* actor, const char* label)
    {
        if (!actor || !actor->currentProcess) {
            logger::info("CompanionCall pkg[{}]: actor=0x{:08X} no process",
                label, actor ? actor->formID : 0u);
            return;
        }
        auto* proc = actor->currentProcess;
        auto& cp   = proc->currentPackage;
        auto* pkg  = cp.package;
        if (!pkg) {
            logger::info("CompanionCall pkg[{}]: actor=0x{:08X} package=null procIdx={} "
                         "ignoringCombat={} modifiedFlag=0x{:08X} actorPkgFlags=0x{:X}",
                label, actor->formID, cp.currentProcedureIndex,
                proc->ignoringCombat ? 1 : 0,
                cp.modifiedPackageFlag,
                static_cast<unsigned>(cp.actorPackageFlags));
            return;
        }
        logger::info("CompanionCall pkg[{}]: actor=0x{:08X} pkgFormID=0x{:08X} pkgType={} "
                     "staticPackFlags=0x{:08X} modifiedFlag=0x{:08X} "
                     "ignoringCombat={} processLevel={} procIdx={} actorPkgFlags=0x{:X}",
            label, actor->formID, pkg->formID,
            static_cast<int>(pkg->data.packType),
            pkg->data.packFlags,
            cp.modifiedPackageFlag,
            proc->ignoringCombat ? 1 : 0,
            static_cast<int>(proc->processLevel),
            cp.currentProcedureIndex,
            static_cast<unsigned>(cp.actorPackageFlags));
    }

    void RunFullReset(RE::TESFormID fid)
    {
        auto* actor = CompanionCall::SafeFormByIDAs<RE::Actor>(fid);
        if (!actor) return;
        auto* proc = actor->currentProcess;
        if (!proc) return;

        const auto& o = GetOffsets();
        static REL::Relocation<SetCommandPackage_t> SetCommandPackage{ REL::Offset(o.setCommandPackage) };
        static REL::Relocation<SetDoingCommand_t>   SetDoingCommand  { REL::Offset(o.setDoingCommand) };
        static REL::Relocation<EvaluatePackage_t>   EvaluatePackage  { REL::Offset(o.evaluatePackage) };
        static REL::Relocation<SetCommandState_t>   SetCommandState  { REL::Offset(o.setCommandState) };
        static REL::Relocation<SetCommandType_t>    SetCommandType   { REL::Offset(o.setCommandType) };
        static REL::Relocation<SetFactionRank_t>    SetFactionRank   { REL::Offset(o.setFactionRank) };

        LogPackage(actor, "pre-reset");

        // Only remove from CurrentCompanionFaction if WE added the actor. The
        // tracker (g_factionAddedFids) records IDs we enrolled. If the actor
        // was already an active follower at call time, leave them alone —
        // otherwise we'd dismiss them.
        if (WeAddedToFaction(fid)) {
            if (auto* fac = GetCurrentCompanionFaction()) {
                SetFactionRank(actor, fac, static_cast<char>(-1));
                logger::info("CompanionCall reset: removed 0x{:08X} from CurrentCompanionFaction", fid);
            }
            NoteFactionRemoved(fid);
        }

        SetCommandPackage(proc, nullptr);
        SetCommandType(proc, RE::COMMAND_TYPE::kNone);
        SetCommandState(proc, false, false, nullptr);  // un-mark as commanded
        SetDoingCommand(proc, false);
        proc->ignoringCombat = false;  // restore default combat-state evaluation
        // On 1.11.191 (AE) the forced package re-eval crashes deep in the engine
        // (stack overflow in package evaluation) given the just-cleared command
        // state. Clearing the command package/type/flags above is enough — the
        // engine re-evaluates the actor's package on its next AI tick anyway.
        if (!IsAE())
            EvaluatePackage(actor, true, false);

        LogPackage(actor, "post-reset");
        logger::info("CompanionCall reset: 0x{:08X} command cleared, default follow restored", fid);
    }

    // Voice command state.
    //
    //   g_lastCommandedFid — the ACTIVE command target. Set when the player
    //                        calls a companion by name (Run) and used by every
    //                        CMD handler (TakeJunk, GoThere, Wait, …) to resolve
    //                        which companion acts. It PERSISTS INDEFINITELY —
    //                        it is NOT cleared by the cleanup timer (see the note
    //                        in ScheduleReset). The companion keeps receiving
    //                        commands until the player calls a DIFFERENT name,
    //                        which overwrites it. The ~10s cleanup timer only
    //                        resets that command's package (e.g. come-here travel
    //                        reverts to normal follow), never the target.
    //   g_currentCallId    — increments on every CALL. ScheduleReset captures
    //                        this and only fires if it's still current, so a
    //                        same-companion re-call doesn't get its package
    //                        state stomped by the FIRST call's stale timer.
    std::atomic<RE::TESFormID> g_lastCommandedFid{ 0 };
    // Per-FormID call tokens: each come-here for a given fid gets a unique id,
    // stored under that fid. A scheduled reset only fires if its id is still the
    // latest FOR THAT fid — so calling a *different* companion no longer
    // supersedes (strands) an earlier one's cleanup; only re-calling the SAME
    // companion supersedes its own pending reset.
    std::atomic<std::uint64_t>                        g_callSeq{ 0 };
    std::mutex                                        g_callIdLock;
    std::unordered_map<RE::TESFormID, std::uint64_t>  g_callIdByFid;

    std::uint64_t NextCallId(RE::TESFormID fid)
    {
        const std::uint64_t id = g_callSeq.fetch_add(1) + 1;
        std::lock_guard lk(g_callIdLock);
        g_callIdByFid[fid] = id;
        return id;
    }

    void ScheduleReset(RE::TESFormID fid, std::uint64_t callId)
    {
        std::thread([fid, callId] {
            if (!PluginLifetime::SleepOrAbort(
                    std::chrono::duration_cast<std::chrono::milliseconds>(kCleanupDelay))) return;
            if (auto* task = F4SE::GetTaskInterface()) {
                task->AddTask([fid, callId] {
                    std::uint64_t latest = 0;
                    { std::lock_guard lk(g_callIdLock); latest = g_callIdByFid[fid]; }
                    if (latest != callId) {
                        logger::info("CompanionCall reset (fid=0x{:08X} id={}): superseded, skip", fid, callId);
                        return;
                    }
                    RunFullReset(fid);
                    // NOTE: we deliberately do NOT clear g_lastCommandedFid here.
                    // The come-here travel package is reset (companion returns to
                    // normal follow), but the companion stays the "active" command
                    // target so the player can chain commands ("take my stuff",
                    // then "give me your stuff", then "wait", …) without re-saying
                    // the name each time. Saying a different companion's name
                    // switches the target (Run() overwrites it).
                });
            }
        }).detach();
    }

    // Maximum distance at which "come to me" makes sense. Roughly a small
    // settlement (~250m) — matches the user's "eyesight/hearing radius".
    constexpr float kMaxCallDistance = 5000.0f;

    float DistanceTo(const RE::Actor* a, const RE::PlayerCharacter* p)
    {
        const auto& pa = a->data.location;
        const auto& pp = p->data.location;
        const float dx = pa.x - pp.x;
        const float dy = pa.y - pp.y;
        const float dz = pa.z - pp.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    // ── "command my current follower" ───────────────────────────────────────────
    // Some followers can't be addressed by name: robot-workbench AUTOMATONS you
    // build yourself (player-chosen name + a dynamic FF reference id we can't know),
    // and any follower not in our table. The listener maps "robot"/"companion"/
    // "follower"/"automaton" to the sentinel name "Companion"; we resolve that to
    // whoever is actually following you right now — the nearest LOADED actor in
    // CurrentCompanionFaction within earshot. Same presence + 70 m rules as named
    // calls, so it can't reach across the map either.
    bool IsCurrentFollowerSentinel(std::string_view name)
    {
        return name == "Companion" || name == "Follower" || name == "Robot";
    }

    RE::Actor* ResolveCurrentFollowerImpl(RE::PlayerCharacter* player)
    {
        auto* fac = GetCurrentCompanionFaction();
        if (!fac) return nullptr;
        const std::uintptr_t rva = ProcessListsSingletonRva();
        if (rva == 0) return nullptr;
        auto* pl = *reinterpret_cast<std::byte**>(REL::Module::get().base() + rva);
        if (!pl) return nullptr;
        RE::Actor*  best     = nullptr;
        float       bestDist = kMaxCallDistance;   // only followers within earshot
        constexpr std::size_t kArrayOffsets[] = { 0x40u, 0x58u, 0x70u, 0x88u };
        for (const std::size_t off : kArrayOffsets) {
            std::byte* arr = pl + off;
            auto* data = *reinterpret_cast<RE::ActorHandle**>(arr);
            const std::uint32_t n = *reinterpret_cast<std::uint32_t*>(arr + 0x10);
            if (!data || n == 0 || n > 8192) continue;
            for (std::uint32_t i = 0; i < n; ++i) {
                RE::NiPointer<RE::Actor> a = data[i].get();
                if (!a || a.get() == player) continue;
                if (!a->Get3D()) continue;             // present in the loaded world
                if (!a->IsInFaction(fac)) continue;    // an actual active follower
                const float d = DistanceTo(a.get(), player);
                if (d <= bestDist) { bestDist = d; best = a.get(); }
            }
        }
        return best;
    }

    RE::Actor* ResolveCurrentFollower(RE::PlayerCharacter* player)
    {
        if (!player) return nullptr;
        __try {
            return ResolveCurrentFollowerImpl(player);
        } __except (1 /* EXCEPTION_EXECUTE_HANDLER */) {
            logger::warn("ResolveCurrentFollower: faulted walking ProcessLists");
            return nullptr;
        }
    }

    // Vanilla command-response voice line for "move here". The engine's SayTopic
    // native (VR offset known; OG/NG/AE not yet RE'd → 0, skipped) makes the
    // companion speak the shared FollowersSayCommandDistance* topic, voiced
    // per-companion by the dialogue system. We pick Near/Medium/Far by how far
    // the companion is, matching the radial command UI.
    using SayTopic_t = void(RE::Actor*, RE::TESTopic*, RE::TESTopicInfo*,
                            RE::Actor*, RE::TESObjectREFR*, bool);
    // SayTopic (the "say this command topic" engine call). VR is a raw RVA (no
    // Address Library); OG/NG/AE/1.11.221 resolve via the stable addr-lib id
    // (ogID 500225 / ngID 2254291, verified vs the 163/984/191/221 bins).
    constexpr std::uintptr_t kSayTopic_VR = 0x001493100u;
    constexpr FnId           kRID_SayTopic{ 500225, 2254291 };

    constexpr RE::TESFormID kTopicCommandNear   = 0x0002AE63u;
    constexpr RE::TESFormID kTopicCommandMedium = 0x0002AE62u;
    constexpr RE::TESFormID kTopicCommandFar    = 0x0002AE61u;

    std::uintptr_t SayTopicOffset()
    {
        if (REL::Module::IsVR()) return kSayTopic_VR;
        if (REL::Module::IsF4() || REL::Module::IsNG()) return RidRva(kRID_SayTopic);
        return 0u;
    }

    // DLCRobot.esm topic locals — voiced for the Automatron robot-companion voice
    // types (verified: DLC01COMRHellos 23/25 infos, DLC01COMRWaitingForInput 10/12).
    constexpr RE::TESFormID kRobotTopicHello_Local   = 0x000BF2u;  // DLC01COMRHellos (greeting on call)
    constexpr RE::TESFormID kRobotTopicCommand_Local = 0x000BEFu;  // DLC01COMRWaitingForInput (command ack)

    bool RobotAckImpl(std::uint32_t companionFid, bool commandAck)
    {
        const std::uintptr_t off = SayTopicOffset();
        if (off == 0) return false;
        auto* companion = CompanionCall::SafeFormByIDAs<RE::Actor>(companionFid);
        if (!companion) return false;
        auto* npc = companion->GetNPC();
        auto* vt  = npc ? npc->voiceType : nullptr;
        if (!vt) return false;
        auto* dh = CompanionCall::SafeDataHandler();
        if (!dh) return false;
        const RE::TESFormID local = commandAck ? kRobotTopicCommand_Local : kRobotTopicHello_Local;
        auto* topic = CompanionCall::SafeLookupFormAs<RE::TESTopic>(dh, local, "DLCRobot.esm");
        if (!topic) return false;  // Automatron not installed → treat as non-robot
        // Robot iff the voice type comes from the same plugin (DLCRobot.esm) as the
        // topic — robot companion voice types are DLCRobot forms; human ones aren't.
        if ((vt->formID >> 24) != (topic->formID >> 24)) return false;
        auto* player = CompanionCall::SafePlayer();
        static REL::Relocation<SayTopic_t> SayTopic{ REL::Offset(off) };
        SayTopic(companion, topic, nullptr, nullptr, player, false);
        logger::info("SpeakRobotAck: 0x{:08X} spoke DLCRobot topic 0x{:06X} ({})",
            companionFid, local, commandAck ? "command" : "greeting");
        return true;
    }

    void SayComeHereLine(RE::Actor* companion, RE::PlayerCharacter* player, float dist)
    {
        const std::uintptr_t off = SayTopicOffset();
        if (off == 0 || !companion || !player) {
            logger::info("SayComeHereLine: skipped (offset {:#x}, companion {}, player {})",
                         off, fmt::ptr(companion), fmt::ptr(player));
            return;
        }
        // Robots have no audio for the base-game greeting topic — use their own.
        if (RobotAckImpl(companion->formID, false)) {
            logger::info("SayComeHereLine: robot greeting (dist {:.0f})", dist);
            return;
        }
        // Always the "near" acknowledgement: the companion is ON THEIR WAY to the
        // player, so a far/medium "I'm coming from over here" line is wrong — by
        // the time it matters they're next to you. (dist still logged for context.)
        const RE::TESFormID topicID = kTopicCommandNear;
        auto* topic = CompanionCall::SafeFormByIDAs<RE::TESTopic>(topicID);
        if (!topic) {
            logger::info("SayComeHereLine: topic {:#x} not found", topicID);
            return;
        }
        static REL::Relocation<SayTopic_t> SayTopic{ REL::Offset(off) };
        SayTopic(companion, topic, nullptr, nullptr, player, false);
        logger::info("SayComeHereLine: spoke near-greeting topic {:#x} (dist {:.0f})", topicID, dist);
    }

    // Bark Dogmeat's acknowledgement once he REACHES the player — never at call
    // time. The bark is a full-body PlayIdle; firing it the instant we issue his
    // travel package interrupts that package, so he barks in place instead of
    // coming (regression: he came fine before the bark existed). This only polls
    // distance + barks on arrival; it does NOT issue any movement (the come-here
    // kMove already sent him). No-op for any non-Dogmeat fid.
    void BarkDogmeatOnArrival(RE::TESFormID fid)
    {
        if ((fid & 0x00FFFFFFu) != 0x0001D162u) return;  // Dogmeat only
        auto* player = CompanionCall::SafePlayer();
        auto* dog = CompanionCall::SafeFormByIDAs<RE::Actor>(fid);
        if (!player || !dog) return;
        const auto nearSq = 200.0f * 200.0f;  // ~3 m — bark audibly on arrival
        const auto isNear = [nearSq](RE::Actor* d, RE::TESObjectREFR* p) {
            const auto& a = d->data.location; const auto& b = p->data.location;
            const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
            return (dx * dx + dy * dy + dz * dz) < nearSq;
        };
        if (isNear(dog, player)) { CompanionCommands::BarkDogmeat(fid); return; }
        auto done = std::make_shared<std::atomic<bool>>(false);
        std::thread([fid, done, nearSq] {
            for (int i = 0; i < 24 && !done->load(); ++i) {
                if (!PluginLifetime::SleepOrAbort(std::chrono::milliseconds(500))) return;
                auto* task = F4SE::GetTaskInterface();
                if (!task) continue;
                task->AddTask([fid, done, nearSq] {
                    if (done->load()) return;
                    auto* d = CompanionCall::SafeFormByIDAs<RE::Actor>(fid);
                    auto* p = CompanionCall::SafePlayer();
                    if (!d || !p) { done->store(true); return; }
                    const auto& a = d->data.location; const auto& b = p->data.location;
                    const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
                    if ((dx * dx + dy * dy + dz * dz) < nearSq) {
                        CompanionCommands::BarkDogmeat(fid);
                        done->store(true);
                    }
                });
            }
        }).detach();
    }

    // The `CALL StopCurrentIdle` instruction inside InitiateCommandModeTravel-
    // Package that fires BEFORE the command package is fully marked as a player
    // command. We temporarily NOP it (then run StopCurrentIdle ourselves after
    // command state is installed) to avoid the weapon draw/sheath blip. Each is
    // an E8 rel32 call; the expected bytes are the exact encoding so we never
    // patch blindly. NG/AE call sites RE'd from ICMTravelPackage (0xBE6250 /
    // 0xC6BD00).
    constexpr std::uintptr_t kTravelStopIdleCallOG    = 0x00D8240Bu;
    constexpr std::uintptr_t kTravelStopIdleCallVR    = 0x00DD2E9Bu;
    constexpr std::uintptr_t kTravelStopIdleCallAE    = 0x00C6BE0Du;  // NG 1.11.191
    constexpr std::uintptr_t kTravelStopIdleCallNG984 = 0x00BE635Du;  // NG 1.10.984

    constexpr std::array<std::uint8_t, 5> kTravelStopIdleBytesOG{ 0xE8, 0xB0, 0x34, 0x0B, 0x00 };
    constexpr std::array<std::uint8_t, 5> kTravelStopIdleBytesVR{ 0xE8, 0xF0, 0x6C, 0x0B, 0x00 };
    constexpr std::array<std::uint8_t, 5> kTravelStopIdleBytesAE{ 0xE8, 0x3E, 0xF1, 0x08, 0x00 };
    constexpr std::array<std::uint8_t, 5> kTravelStopIdleBytesNG984{ 0xE8, 0x4E, 0xF1, 0x08, 0x00 };
    constexpr std::array<std::uint8_t, 5> kNop5{ 0x0F, 0x1F, 0x44, 0x00, 0x00 };

    bool BytesMatch(const std::uint8_t* current, const std::array<std::uint8_t, 5>& expected)
    {
        for (std::size_t i = 0; i < expected.size(); ++i) {
            if (current[i] != expected[i]) return false;
        }
        return true;
    }

    class ScopedTravelStopIdlePatch
    {
    public:
        ScopedTravelStopIdlePatch()
        {
            // The CALL to StopCurrentIdle sits at Travel (addr-lib id 2229825) entry +
            // 0x10D on every next-gen build (984=0xBE635D, 191=0xC6BE0D, 221=0xC6BF9D,
            // 240=0xC6C32D), so resolving via the id keeps it correct on 1.11.221+ with
            // no per-patch RVA. Cross-checked by decoding the E8 rel32 at that site in
            // each version's addr-lib bin: the target equals StopCurrentIdle (id 2231705)
            // on 984/191/221/240 (240 encodes E8 3E F1 08 00, same rel32 as 191/221). OG/VR have no shared id here → raw RVAs. The original 5 bytes (E8 +
            // a build-specific rel32) are captured at runtime for the dtor restore.
            std::uintptr_t rva;
            if (REL::Module::IsVR())      rva = kTravelStopIdleCallVR;
            else if (REL::Module::IsNG()) rva = static_cast<std::uintptr_t>(REL::ID(2229825).offset()) + 0x10Du;
            else                          rva = kTravelStopIdleCallOG;
            addr_ = REL::Module::get().base() + rva;

            const auto* current = reinterpret_cast<const std::uint8_t*>(addr_);
            if (BytesMatch(current, kNop5)) {
                logger::debug("travel StopCurrentIdle patch: call at 0x{:X} already suppressed", addr_);
                return;
            }
            if (current[0] != 0xE8) {   // not the expected CALL rel32 → leave intact
                logger::warn("travel StopCurrentIdle patch: unexpected byte 0x{:02X} at 0x{:X} "
                             "(expected E8 CALL) - leaving engine call intact", current[0], addr_);
                return;
            }
            for (std::size_t i = 0; i < expected_.size(); ++i) expected_[i] = current[i];  // capture for restore
            REL::safe_write(addr_, kNop5.data(), kNop5.size());
            applied_ = true;
            logger::debug("travel StopCurrentIdle patch: temporarily suppressed call at 0x{:X}", addr_);
        }

        ScopedTravelStopIdlePatch(const ScopedTravelStopIdlePatch&) = delete;
        ScopedTravelStopIdlePatch& operator=(const ScopedTravelStopIdlePatch&) = delete;

        ~ScopedTravelStopIdlePatch()
        {
            if (!applied_) return;
            REL::safe_write(addr_, expected_.data(), expected_.size());
            logger::debug("travel StopCurrentIdle patch: restored call at 0x{:X}", addr_);
        }

    private:
        std::uintptr_t addr_{ 0 };
        std::array<std::uint8_t, 5> expected_{};
        bool applied_{ false };
    };

    // g_lastCommandedFid is defined above (next to ScheduleReset).

    // Keep a commanded companion IGNORING COMBAT while they run to the player on a
    // come-here. The one-time ignoringCombat set at issue is wiped when the actor
    // is hit en route (the engine re-engages combat), so re-assert it + StopCombat
    // every ~300ms until they reach the player (~within 256u → normal AI resumes)
    // or a ~9s cap, or until a newer command for this fid supersedes (callId).
    // StopCombat() is a virtual (vtable) call → no address-library id, safe on
    // every runtime. Lets the player pull a companion out of a fight to leave.
    void StartTravelCombatIgnore(RE::TESFormID fid, std::uint64_t callId)
    {
        std::thread([fid, callId] {
            for (int i = 0; i < 30; ++i) {  // ~9s @ 300ms
                if (!PluginLifetime::SleepOrAbort(std::chrono::milliseconds(300))) return;
                { std::lock_guard<std::mutex> lk(g_callIdLock);
                  if (g_callIdByFid[fid] != callId) return; }  // superseded by a newer command
                auto* task = F4SE::GetTaskInterface();
                if (!task) return;
                task->AddTask([fid] {
                    auto* c = CompanionCall::SafeFormByIDAs<RE::Actor>(fid);
                    auto* p = CompanionCall::SafePlayer();
                    if (!c || !p || DistanceTo(c, p) < 256.0f) return;  // arrived/gone → stop suppressing
                    if (auto* proc = c->currentProcess) {
                        proc->ignoringCombat = true;
                        proc->currentPackage.modifiedPackageFlag |= 0x00100000u;
                    }
                    c->StopCombat();  // virtual — pull her back out of combat each tick
                });
            }
        }).detach();
    }

    // Core command issuer. `commandTarget` is what the companion is directed at
    // (the player for come-here/kMove, an object for kInspect favors) and `cmd`
    // is the command type. The player is always the commander. Reuses the full
    // come-here setup (faction, command state, eval timers, run speed) so the
    // companion reliably PATHS to the target rather than acting in place.
    void IssueCommandCore(RE::Actor* companion, RE::PlayerCharacter* player,
                          RE::TESObjectREFR* commandTarget, RE::COMMAND_TYPE cmd,
                          bool scheduleReset = true)
    {
        const auto& o = GetOffsets();
        static REL::Relocation<InitiateFavorPackage_t> InitiateFavorPackage{ REL::Offset(o.initiateFavorPackage) };
        static REL::Relocation<SetCommandState_t>      SetCommandState{ REL::Offset(o.setCommandState) };
        static REL::Relocation<CheckForNewPackage_t>   CheckForNewPackage{ REL::Offset(o.checkForNewPackage) };
        static REL::Relocation<ChangeProcessLevel_t>   ChangeProcessLevel{ REL::Offset(o.changeProcessLevel) };
        static REL::Relocation<SetEvalTimer_t>         SetEvalTimer{ REL::Offset(o.setEvalTimer) };
        static REL::Relocation<SetEvalTimer_t>         SetProcedureEvalTimer{ REL::Offset(o.setProcedureEvalTimer) };
        static REL::Relocation<CalculateIgnoreCombatState_t>
                                                       CalculateIgnoreCombatState{ REL::Offset(o.calculateIgnoreCombat) };
        static REL::Relocation<StopCurrentIdle_t>      StopCurrentIdle{ REL::Offset(o.stopCurrentIdle) };
        static REL::Relocation<ClearCurrentData_t>     ClearCurrentData{ REL::Offset(o.clearCurrentData) };

        // A new call invalidates any pending reset for the previous (or same)
        // fid via the call-id token. We don't clear the previous companion
        // synchronously — the user told us not to implement a 10s cross-
        // companion lockout, and the previous one's scheduled reset will
        // either fire normally (if id unchanged) or no-op (if superseded).
        const RE::TESFormID prevFid = g_lastCommandedFid.exchange(companion->formID);
        const std::uint64_t myCallId = NextCallId(companion->formID);
        if (prevFid != 0 && prevFid != companion->formID) {
            logger::info("CompanionCall: replacing active companion 0x{:08X} with 0x{:08X} (callId={})",
                         prevFid, companion->formID, myCallId);
            // Clear previous companion's command state so they stop walking
            // toward the player. The previous fid's scheduled reset is
            // superseded by the new callId and will no-op when it fires.
            RunFullReset(prevFid);
        }

        static REL::Relocation<SetFactionRank_t>       SetFactionRank{ REL::Offset(o.setFactionRank) };

        LogPackage(companion, "pre-call");

        // Promote the actor to the high AI tier first. If they were sitting
        // in Low or MiddleHigh (common for dismissed companions slightly out
        // of range), their AIProcess wasn't actively running packages, so any
        // package install we did just sat there inert. (Offset unmapped on
        // NG/AE — skipped there; loaded companions are already high-tier.)
        if (o.changeProcessLevel) {
            ChangeProcessLevel(companion, 0);
        }

        // Temporarily add to CurrentCompanionFaction so the engine treats the
        // actor as an active follower for the duration of the command. This
        // is what makes CalculateIgnoreCombatState skip combat readiness on
        // the kMove package — eliminates the unsheathe-then-resheathe blip
        // that dismissed companions show.
        //
        // CRITICAL: if the companion is already an active follower, skip the
        // add so our reset doesn't dismiss them. We only flip rank for actors
        // we ourselves enrolled.
        static REL::Relocation<GetFactionRank_t>       GetFactionRank{ REL::Offset(o.getFactionRank) };
        if (auto* fac = GetCurrentCompanionFaction()) {
            const auto existingRank = GetFactionRank(companion, fac, false);
            if (existingRank < 0) {
                SetFactionRank(companion, fac, 0);
                NoteFactionAdded(companion->formID);
                logger::info("CompanionCall: added 0x{:08X} to CurrentCompanionFaction (was non-member)",
                             companion->formID);
            } else {
                logger::info("CompanionCall: 0x{:08X} already in CurrentCompanionFaction at rank {} "
                             "(active follower) — skipping faction add",
                             companion->formID, existingRank);
            }
        } else {
            logger::warn("CompanionCall: CurrentCompanionFaction (Fallout4.esm:0x00023C01) "
                         "did not resolve — actor will be treated as non-follower by engine");
        }

        // Pre-mark combat suppression before entering the vanilla command path.
        // Ghidra shows InitiateCommandModeTravelPackage still calls
        // StopCurrentIdle before the command package is fully marked as a
        // player command, so we suppress that one engine call below and run it
        // ourselves after the command state is installed.
        if (auto* proc = companion->currentProcess) {
            proc->ignoringCombat = true;
            proc->currentPackage.modifiedPackageFlag |= 0x00100000u;
            LogPackage(companion, "after pre-set");
        }

        // InitiateFavorPackage installs the travel-to-player package and sets
        // the "doing-command" flag. On its own this is enough for the actively-
        // following companion. For dismissed companions we also need the
        // commanded-by-player flag set + a forced package evaluation.
        {
            ScopedTravelStopIdlePatch suppressTravelStopIdle;
            InitiateFavorPackage(companion, commandTarget, cmd);
        }

        LogPackage(companion, "after InitiateFavorPackage");

        if (auto* proc = companion->currentProcess) {
            SetCommandState(proc, true, false, player);
            LogPackage(companion, "after SetCommandState");

            // Re-assert combat-state suppression on the newly-installed
            // travel package. InitiateFavorPackage's tail call to
            // CalculateIgnoreCombatState may have overwritten the
            // ignoringCombat flag we set earlier if the engine cleared
            // modifiedPackageFlag during package install.
            proc->ignoringCombat = true;
            proc->currentPackage.modifiedPackageFlag |= 0x00100000u;
            CalculateIgnoreCombatState(proc, companion, nullptr);
            proc->ignoringCombat = true;
            LogPackage(companion, "after re-poke");

            // Make them RUN, not walk. preferredSpeed at offset 0x2B in
            // ActorPackage overrides the package's static maxSpeed. Value 4
            // = sprint (highest); 3 = run; 2 = jog; 1 = walk; 0 = default.
            // Active followers responding to "Move here" use the highest
            // tier — match that.
            proc->currentPackage.preferredSpeed = 4;

            StopCurrentIdle(proc, companion, false, true);
            ClearCurrentData(proc, companion);
            LogPackage(companion, "after idle break");

            CheckForNewPackage(proc, companion, true);
            // Zero both evaluation timers so the AI doesn't wait out its
            // normal ~1-3 second package re-evaluation interval before
            // starting to act on the travel package.
            SetEvalTimer(proc, 0.0f);
            SetProcedureEvalTimer(proc, 0.0f);
        }

        LogPackage(companion, "post-call");

        // Come-here (kMove toward the player): keep her ignoring combat while she
        // runs to you, so getting hit en route doesn't make her break off and
        // fight — lets the player pull a companion out of a fight to leave. Only
        // for travel-to-player (not go-there/holds, whose target isn't the player).
        if (cmd == RE::COMMAND_TYPE::kMove &&
            commandTarget == static_cast<RE::TESObjectREFR*>(player)) {
            StartTravelCombatIgnore(companion->formID, myCallId);
        }

        // Persistent commands (Wait) skip the 10s timer reset so the hold
        // sticks until the next command. NextCallId above already superseded
        // any prior pending reset for this fid; calling the companion again
        // re-enters this path with scheduleReset=true and overrides the hold —
        // the intended "reset only when you call the companion".
        if (scheduleReset)
            ScheduleReset(companion->formID, myCallId);
    }
}

namespace CompanionCall
{
    void RegisterCustom(std::string_view name, std::string_view modName, std::uint32_t localRefID)
    {
        const RE::TESFormID local = localRefID & 0x00FFFFFFu;
        for (auto& c : g_custom) {
            if (c.nameStr == name) {                 // update in place
                c.modStr = std::string(modName);
                c.view   = CompanionEntry{ c.nameStr, c.modStr, local };
                return;
            }
        }
        auto& c   = g_custom.emplace_back();
        c.nameStr = std::string(name);
        c.modStr  = std::string(modName);
        c.view    = CompanionEntry{ c.nameStr, c.modStr, local };
        logger::info("RegisterCustom: '{}' -> {}:0x{:06X}", c.nameStr, c.modStr, local);
    }

    void Run(std::string_view requestedName)
    {
        if (!HaveOffsets()) {
            logger::warn("CompanionCall '{}': running on an unsupported runtime "
                         "(NG/AE offsets not yet mapped) — ignoring to avoid a crash",
                         requestedName);
            return;
        }

        auto* player = CompanionCall::SafePlayer();
        if (!player) {
            logger::warn("CompanionCall '{}': no PlayerCharacter singleton", requestedName);
            return;
        }

        RE::Actor* companion = nullptr;
        if (IsCurrentFollowerSentinel(requestedName)) {
            // "robot/companion/follower, …" → command whoever is following you now.
            companion = ResolveCurrentFollower(player);
            if (!companion) {
                logger::info("CompanionCall '{}': no active follower loaded nearby to command", requestedName);
                return;
            }
            logger::info("CompanionCall '{}': resolved to current follower 0x{:08X}", requestedName, companion->formID);
        } else {
            companion = LookupByName(requestedName);
            if (!companion) {
                const auto* e = FindEntry(requestedName);
                if (!e) {
                    logger::info("CompanionCall '{}': no entry in companion table", requestedName);
                } else {
                    logger::info("CompanionCall '{}': {}:0x{:06X} did not resolve to a loaded Actor "
                                 "(esm not loaded, actor not in current cell, or wrong local FormID)",
                                 requestedName, e->modName, e->localRefID);
                }
                return;
            }
        }

        // PRESENCE GATE — you can only command a companion who is actually loaded in
        // the world near you. A companion you've never met (or one left across the
        // map) has no loaded 3D, so it is ignored ENTIRELY here: not selected, not
        // summoned. This is also what makes the 70 m limit reliable — an UNLOADED
        // actor's data.location is a stale/editor position that can read as "near",
        // which previously let a far/unmet companion slip past the distance check and
        // get teleported in. Get3D() is a virtual call → correct on every runtime
        // (incl. VR); DistanceTo is only trustworthy once we know 3D is loaded.
        if (!companion->Get3D()) {
            logger::info("CompanionCall '{}': 0x{:08X} not present (3D not loaded) — you haven't met "
                         "them or they're not nearby; ignoring", requestedName, companion->formID);
            return;
        }

        const float dist = DistanceTo(companion, player);
        if (dist > kMaxCallDistance) {
            // Out of earshot: don't summon, but still SELECT this companion as
            // the command target so subsequent commands re-point to them. Safe
            // here because we return immediately. Do NOT pre-store on the normal
            // path below — IssueCommandCore needs the TRUE previous fid (via its
            // own exchange) to reset a companion you're switching away from;
            // pre-storing made prevFid==current and broke that switch handling.
            g_lastCommandedFid.store(companion->formID);
            logger::info("CompanionCall '{}': 0x{:08X} is {:.0f} units away (>{:.0f}) — out of "
                         "earshot, selected but not summoning",
                         requestedName, companion->formID, dist, kMaxCallDistance);
            return;
        }
        if (!companion->parentCell) {
            logger::info("CompanionCall '{}': 0x{:08X} has no parentCell — not loaded in world",
                         requestedName, companion->formID);
            return;
        }

        IssueCommandCore(companion, player, player, RE::COMMAND_TYPE::kMove);
        SayComeHereLine(companion, player, dist);    // human greeting (no-op audio for Dogmeat)
        // Dogmeat barks on ARRIVAL (not now — barking here interrupts his travel
        // package and he'd bark in place instead of coming to you).
        BarkDogmeatOnArrival(companion->formID);

        const RE::NiPoint3 pos = player->data.location;
        logger::info("CompanionCall '{}': formID=0x{:08X} travel-to-player issued "
                     "(player at {:.0f}, {:.0f}, {:.0f}; companion {:.0f} units away)",
            requestedName, companion->formID, pos.x, pos.y, pos.z, dist);
    }

    FormID GetLastCommandedFid()
    {
        return g_lastCommandedFid.load();
    }

    void IssueHold(FormID fid)
    {
        auto* companion = CompanionCall::SafeFormByIDAs<RE::Actor>(fid);
        if (!companion) return;
        auto* player = CompanionCall::SafePlayer();
        if (!player) return;
        // Full command-install chain for kStay (same path that makes come-here
        // reliably take), but with NO scheduled reset — the companion holds
        // position until the next command. A new name-call re-installs come-here
        // and overrides the hold. Anchor the stay on the companion's OWN ref so
        // they hold where they are rather than pathing to the player first.
        IssueCommandCore(companion, player, companion, RE::COMMAND_TYPE::kStay, /*scheduleReset=*/false);
        logger::info("CompanionCall: 0x{:08X} hold (kStay, full chain, no auto-reset)", fid);
    }

    void IssueGoTo(FormID companionFid, FormID targetFid)
    {
        auto* companion = CompanionCall::SafeFormByIDAs<RE::Actor>(companionFid);
        auto* target    = CompanionCall::SafeFormByIDAs<RE::TESObjectREFR>(targetFid);
        if (!companion || !target) return;
        auto* player = CompanionCall::SafePlayer();
        if (!player) return;
        // Full command-install chain (kMove to the target ref) — same path that
        // makes come-here reliably take — so the companion actually PATHS to the
        // spot. The bare favor used before didn't drive the AI (same bug as
        // Wait). No scheduled reset: they walk there and hold until the next
        // command.
        IssueCommandCore(companion, player, target, RE::COMMAND_TYPE::kMove, /*scheduleReset=*/false);
        logger::info("CompanionCall: 0x{:08X} go-to 0x{:08X} (kMove, full chain, no auto-reset)",
                     companionFid, targetFid);
    }

    bool RuntimeSupported()
    {
        return HaveOffsets();
    }

    // CommonLib resolves TESDataHandler through RelocationID(711558, 2688883).
    // That NG id exists on 1.10.984 but is ABSENT from every AE-class address
    // library (1.11.191, 1.11.221, 1.11.240), so on those builds GetSingleton()
    // returns a wild pointer rather than failing — 0x700000008 on 1.11.240, which
    // access-violated the moment anything dereferenced it. Validate before use so
    // form lookups no-op with a warning instead of taking the game down.
    //
    // Same class of problem as the ProcessLists singleton (see
    // ProcessListsSingletonRva), and fixed the same way: a bare AE-class id.
    // Address-library id for the TESDataHandler singleton on AE-class builds.
    //   191 -> 0x30DC000, 221 -> 0x30DC080, 240 -> 0x30E7100
    // Identified by bridging through 1.10.984, where CommonLib's id still works:
    // take the nine 984 functions that read the handler (TESForm::SetFormID,
    // TES::GetGridCellCell, ChangeProcessLevel, TESModel::QueueAddons, ...), map
    // each through its own addr-lib id onto 1.11.240, and intersect the data
    // addresses they reference there — exactly one address is common to all nine,
    // and it is this one. (Verified in Ghidra against Fallout4_1_11_240.exe; the
    // 191 value also matches the hardcoded guess the old DH-DIAG was testing.)
    constexpr std::uint64_t kID_DataHandlerSingleton_AE = 4796135;

    // All-forms map + its lock on AE-class builds. CommonLib's ids for these
    // (2689178 / 2689189) are absent from 1.11.191+, same as the data handler's.
    //   map  id 4796465 -> 191 0x30E0DC8 / 221 0x30E0E48 / 240 0x30EBEC8
    //   lock id 4796476 -> 191 0x30E0E18 / 221 0x30E0E98 / 240 0x30EBF18
    // Found the same way as the data handler: TESForm::GetFormByNumericID and five
    // other 1.10.984 functions that touch the map, mapped onto 1.11.240 by their
    // addr-lib ids, then their data references intersected. GetFormByNumericID
    // touches exactly these two addresses there, and the lock sits at map+0x50 on
    // both 984 and 240. (The 191 map value also matches the address the old
    // FORM-DIAG block was probing.)
    constexpr std::uint64_t kID_AllFormsMap_AE  = 4796465;
    constexpr std::uint64_t kID_AllFormsLock_AE = 4796476;

    // PlayerCharacter singleton on AE-class builds.
    //   id 4798212 -> 191 0x31E2D50 / 221 0x31E2DD0 / 240 0x31EDE50
    // Located the same way as the others: eight 1.10.984 functions that read the
    // player singleton (QueueReference, TESObjectCELL::AddReference,
    // TESObjectREFR::AddInventoryItem, StartSavedSound, ...) mapped onto 1.11.240
    // by their addr-lib ids, then their data references intersected — two of those
    // functions reference exactly one global each, and it is this one.
    // The global is an NiPointer<PlayerCharacter>, so .get() yields the raw pointer.
    constexpr std::uint64_t kID_PlayerSingleton_AE = 4798212;

    RE::MemoryManager* SafeMemoryManager()
    {
        // The vendored MemoryManager.h now performs the AE-id branch itself, so this is
        // just a validated call - the id lives in exactly one place (that header).
        auto* mm = &RE::MemoryManager::GetSingleton();
        return IsReadable(mm, sizeof(void*) * 4) ? mm : nullptr;
    }

    bool SeedScrapAllocator(void* a_scrapArray)
    {
        static std::atomic<bool> warned{ false };
        if (!a_scrapArray) return false;

        // BSTArray member 0 is the allocator; BSScrapArrayAllocator member 0 is ScrapHeap*.
        auto** slot = reinterpret_cast<RE::ScrapHeap**>(a_scrapArray);
        if (!IsWritable(slot, sizeof(void*))) return false;
        if (*slot) return true;   // engine already seeded it - nothing to do

        auto* mm = SafeMemoryManager();
        if (mm) {
            auto* heap = mm->GetThreadScrapHeap();   // this relocation IS alive on 240
            if (IsReadable(heap, sizeof(void*))) {
                *slot = heap;
                return true;
            }
        }
        if (!warned.exchange(true)) {
            logger::warn("could not obtain a thread scrap heap on v{} — Papyrus bridge calls "
                         "will be skipped rather than crash",
                         REL::Module::get().version().string());
        }
        return false;
    }

    RE::PlayerCharacter* SafePlayer()
    {
        static std::atomic<bool> warned{ false };

        if (!(REL::Module::IsNG() && REL::Module::get().version() >= REL::Version{ 1, 11, 191, 0 })) {
            return RE::PlayerCharacter::GetSingleton();
        }

        const auto rva = static_cast<std::uintptr_t>(REL::ID(kID_PlayerSingleton_AE).offset());
        auto* slot = reinterpret_cast<RE::NiPointer<RE::PlayerCharacter>*>(REL::Module::get().base() + rva);
        if (rva != 0 && IsReadable(slot, sizeof(void*))) {
            auto* pc = slot->get();
            if (IsReadable(pc, sizeof(void*) * 8)) return pc;
        }
        if (!warned.exchange(true)) {
            logger::warn("PlayerCharacter singleton unresolved on v{} — commands will no-op",
                         REL::Module::get().version().string());
        }
        return nullptr;
    }

    RE::TESForm* SafeLookupForm(RE::TESDataHandler* a_dh, std::uint32_t a_rawFormID,
                                std::string_view a_modName)
    {
        if (!a_dh) return nullptr;
        const auto file = a_dh->LookupLoadedFile(a_modName);   // plain member walk, safe
        if (!file.first) return nullptr;

        std::uint32_t formID = 0;
        if (file.second) {
            formID = file.first->compileIndex << 24;
            formID += (a_rawFormID & 0x00FFFFFF);
        } else {
            formID = 0xFE000000;
            formID += file.first->smallFileCompileIndex << 12;
            formID += (a_rawFormID & 0x00000FFF);
        }
        return SafeFormByID(formID);
    }

    RE::TESForm* SafeFormByID(std::uint32_t a_formID)
    {
        if (!(REL::Module::IsNG() && REL::Module::get().version() >= REL::Version{ 1, 11, 191, 0 })) {
            return RE::TESForm::GetFormByID(a_formID);   // OG / VR / NG-984: CommonLib is fine
        }

        static std::atomic<bool> warned{ false };
        const auto base = REL::Module::get().base();
        auto* mapSlot = reinterpret_cast<RE::BSTHashMap<std::uint32_t, RE::TESForm*>**>(
            base + static_cast<std::uintptr_t>(REL::ID(kID_AllFormsMap_AE).offset()));
        auto* lock = reinterpret_cast<RE::BSReadWriteLock*>(
            base + static_cast<std::uintptr_t>(REL::ID(kID_AllFormsLock_AE).offset()));

        if (!IsReadable(mapSlot, sizeof(void*)) || !IsWritable(lock, sizeof(void*))) {
            if (!warned.exchange(true)) {
                logger::warn("all-forms map/lock not readable on v{} — form lookups will no-op",
                             REL::Module::get().version().string());
            }
            return nullptr;
        }
        auto* map = *mapSlot;
        if (!IsReadable(map, sizeof(void*) * 4)) {
            if (!warned.exchange(true)) {
                logger::warn("all-forms map pointer ({}) is not readable on v{} — form lookups will no-op",
                             reinterpret_cast<const void*>(map),
                             REL::Module::get().version().string());
            }
            return nullptr;
        }

        RE::BSAutoReadLock l{ *lock };
        const auto it = map->find(a_formID);
        return it != map->end() ? it->second : nullptr;
    }

    RE::TESDataHandler* SafeDataHandler()
    {
        static std::atomic<bool> warned{ false };

        RE::TESDataHandler* dh = nullptr;
        if (REL::Module::IsNG() && REL::Module::get().version() >= REL::Version{ 1, 11, 191, 0 }) {
            // AE-class: CommonLib's RelocationID(711558, 2688883) is dead here (the NG
            // id is absent from these address libraries), so resolve it ourselves.
            const auto rva = static_cast<std::uintptr_t>(REL::ID(kID_DataHandlerSingleton_AE).offset());
            auto* slot = reinterpret_cast<RE::TESDataHandler**>(REL::Module::get().base() + rva);
            if (rva != 0 && IsReadable(slot, sizeof(void*))) {
                dh = *slot;
            }
        } else {
            dh = RE::TESDataHandler::GetSingleton();
        }

        if (IsReadable(dh, sizeof(void*) * 8)) return dh;
        if (!warned.exchange(true)) {
            logger::warn("TESDataHandler singleton is not a readable pointer ({}) on v{} — "
                         "CommonLib's addr-lib id 2688883 is absent on AE-class builds. "
                         "Form lookups will no-op.",
                         reinterpret_cast<const void*>(dh),
                         REL::Module::get().version().string());
        }
        return nullptr;
    }

    void ForgetFactionAdd(FormID fid)
    {
        NoteFactionRemoved(fid);
    }

    // Same presence + distance rule a name-call uses: 3D must be loaded (so an
    // unmet or unloaded companion has no stale editor position to slip through)
    // and they must be inside kMaxCallDistance.
    bool IsWithinEarshot(FormID fid)
    {
        if (!HaveOffsets()) return false;
        auto* actor = SafeFormByIDAs<RE::Actor>(fid);
        auto* player = SafePlayer();
        if (!actor || !player) return false;
        if (!actor->Get3D()) return false;
        if (!actor->parentCell) return false;
        return DistanceTo(actor, player) <= kMaxCallDistance;
    }

    bool IsRecruitedCompanion(FormID fid)
    {
        if (fid == 0 || !HaveOffsets()) return false;
        auto* actor = CompanionCall::SafeFormByIDAs<RE::Actor>(fid);
        if (!actor) return false;
        auto* fac = GetCurrentCompanionFaction();
        if (!fac) return false;
        const auto& o = GetOffsets();
        static REL::Relocation<GetFactionRank_t> GetFactionRank{ REL::Offset(o.getFactionRank) };
        const auto rank = GetFactionRank(actor, fac, false);
        if (rank < 0) return false;
        // In the faction — but if WE put them there for a come-here command,
        // they're not a real recruited companion.
        return !WeAddedToFaction(fid);
    }

    bool IsActorInScene(FormID fid)
    {
        auto* actor = CompanionCall::SafeFormByIDAs<RE::Actor>(fid);
        return actor && actor->GetCurrentScene() != nullptr;
    }

    bool ActorHasQuestPackage(FormID fid)
    {
        auto* actor = CompanionCall::SafeFormByIDAs<RE::Actor>(fid);
        if (!actor || !actor->currentProcess) return false;
        auto* pkg = actor->currentProcess->currentPackage.package;
        return pkg && pkg->ownerQuest != nullptr;
    }

    // Actor::SetPlayerTeammate(bool teammate, bool canDoFavors, bool moveToHighProcess).
    // Sets the engine "player teammate" flag — the lightweight-follower mechanism:
    // the actor follows the player, is command-able, and shares inventory, WITHOUT
    // the full companion-quest alias. Pure C++ (no Papyrus VM). VR offset only.
    using SetPlayerTeammate_t = void(RE::Actor*, bool, bool, bool);
    constexpr std::uintptr_t kSetPlayerTeammate_VR = 0x00DF7E60u;

    bool SetTeammate(FormID fid, bool on)
    {
        if (!REL::Module::IsVR() || !HaveOffsets()) return false;  // VR-mapped only
        auto* actor = CompanionCall::SafeFormByIDAs<RE::Actor>(fid);
        if (!actor) return false;

        static REL::Relocation<SetPlayerTeammate_t> SetPlayerTeammate{ REL::Offset(kSetPlayerTeammate_VR) };
        SetPlayerTeammate(actor, on, /*canDoFavors*/ true, /*moveToHighProcess*/ true);

        // Mirror the membership in CurrentCompanionFaction so the engine treats
        // them as an active follower (and our come-here logic sees them as a real
        // companion). We now own this membership explicitly — drop the
        // "temporarily-added" flag so the scheduled reset never strips it.
        if (auto* fac = GetCurrentCompanionFaction()) {
            const auto& o = GetOffsets();
            static REL::Relocation<SetFactionRank_t> SetFactionRank{ REL::Offset(o.setFactionRank) };
            SetFactionRank(actor, fac, on ? static_cast<char>(0) : static_cast<char>(-1));
        }
        NoteFactionRemoved(fid);
        logger::info("CompanionCall: SetTeammate 0x{:08X} -> {} (player teammate)", fid, on);
        return true;
    }

    bool SpeakRobotAck(FormID companionFid, bool commandAck)
    {
        return RobotAckImpl(companionFid, commandAck);
    }

    void WalkToAndActivate(FormID companionFid, FormID targetFid)
    {
        if (!HaveOffsets()) return;
        auto* player = CompanionCall::SafePlayer();
        auto* companion = CompanionCall::SafeFormByIDAs<RE::Actor>(companionFid);
        auto* target = CompanionCall::SafeFormByIDAs<RE::TESObjectREFR>(targetFid);
        if (!player || !companion || !target) return;

        // Anti-toggle guard: a door/terminal activate TOGGLES the object, so a
        // repeated "open the door" (Vosk emits the command several times across
        // one drawn-out utterance, or the player repeats it because the walk
        // takes a few seconds) would slam shut the door we just opened. We block
        // re-issue for a target while a walk is already IN FLIGHT (the whole
        // walk, however long it takes) and for 2 s AFTER it's actually opened.
        // Re-issuing later still works (intentional open→close on the same
        // phrase). State is keyed by target; the poll thread updates it.
        struct ActivateGuard {
            bool inFlight = false;
            std::chrono::steady_clock::time_point activatedAt{};
        };
        static std::mutex s_actMtx;
        static std::unordered_map<FormID, std::shared_ptr<ActivateGuard>> s_guards;
        constexpr auto kPostOpenGuard = std::chrono::seconds(2);

        std::shared_ptr<ActivateGuard> guard;
        {
            std::lock_guard<std::mutex> lk(s_actMtx);
            auto& g = s_guards[targetFid];
            if (!g) g = std::make_shared<ActivateGuard>();
            guard = g;
            const auto now = std::chrono::steady_clock::now();
            if (guard->inFlight) {
                logger::info("WalkToAndActivate: 0x{:08X} re-issued for 0x{:08X} — already walking, ignored",
                    companionFid, targetFid);
                return;
            }
            if (guard->activatedAt != std::chrono::steady_clock::time_point{} &&
                (now - guard->activatedAt) < kPostOpenGuard) {
                logger::info("WalkToAndActivate: 0x{:08X} re-issued for 0x{:08X} within 2s of opening — ignored (anti-toggle)",
                    companionFid, targetFid);
                return;
            }
            guard->inFlight = true;
        }

        // Phase 1: walk to the object (kMove, reliable via the come-here setup).
        IssueCommandCore(companion, player, target, RE::COMMAND_TYPE::kMove);

        // Phase 2: poll for arrival on a detached thread; when the companion is
        // physically close, marshal to the game thread and issue kInspect to
        // activate (open the door / use the terminal) — so it only happens on
        // arrival, never from a distance. Bounded to ~9 s (before the come-here
        // reset fires) so we never act on a stale command.
        auto done = std::make_shared<std::atomic<bool>>(false);
        std::thread([companionFid, targetFid, done, guard] {
            for (int i = 0; i < 18 && !done->load(); ++i) {
                if (!PluginLifetime::SleepOrAbort(std::chrono::milliseconds(500))) return;
                auto* task = F4SE::GetTaskInterface();
                if (!task) continue;
                task->AddTask([companionFid, targetFid, done, guard] {
                    if (done->load()) return;
                    auto* c = CompanionCall::SafeFormByIDAs<RE::Actor>(companionFid);
                    auto* t = CompanionCall::SafeFormByIDAs<RE::TESObjectREFR>(targetFid);
                    if (!c || !t) {
                        done->store(true);
                        std::lock_guard<std::mutex> lk(s_actMtx);
                        guard->inFlight = false;
                        return;
                    }
                    const auto& a = c->data.location;
                    const auto& b = t->data.location;
                    const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
                    if ((dx * dx + dy * dy + dz * dz) < (105.0f * 105.0f)) {  // ~1.5 m (105 units)
                        const auto& o = GetOffsets();
                        static REL::Relocation<InitiateFavorPackage_t> IFP{ REL::Offset(o.initiateFavorPackage) };
                        IFP(c, t, RE::COMMAND_TYPE::kInspect);
                        done->store(true);
                        // Start the 2 s post-open guard from the moment it opens.
                        std::lock_guard<std::mutex> lk(s_actMtx);
                        guard->activatedAt = std::chrono::steady_clock::now();
                        guard->inFlight = false;
                        logger::info("WalkToAndActivate: 0x{:08X} reached & activated 0x{:08X}",
                            companionFid, targetFid);

                        // Push the companion away from the door so they don't
                        // re-activate it while the engine's NPC-pathing-through-
                        // self-closing-door dance plays out. We re-command them
                        // to walk to the player (kMove), which both clears the
                        // "inspect-this-door" command state and gives them a
                        // destination that's NOT the door — so their AI won't
                        // touch it again. Scheduled ~800 ms later so the
                        // activation has finished its trigger frame first.
                        std::thread([companionFid] {
                            if (!PluginLifetime::SleepOrAbort(std::chrono::milliseconds(800))) return;
                            auto* task2 = F4SE::GetTaskInterface();
                            if (!task2) return;
                            task2->AddTask([companionFid] {
                                auto* c2 = CompanionCall::SafeFormByIDAs<RE::Actor>(companionFid);
                                auto* p2 = CompanionCall::SafePlayer();
                                if (!c2 || !p2) return;
                                const auto& o2 = GetOffsets();
                                if (o2.initiateFavorPackage == 0) return;
                                static REL::Relocation<InitiateFavorPackage_t> IFP2{
                                    REL::Offset(o2.initiateFavorPackage) };
                                IFP2(c2, p2, RE::COMMAND_TYPE::kMove);
                                logger::info("WalkToAndActivate: 0x{:08X} clear-door follow-up to player",
                                    companionFid);
                            });
                        }).detach();
                    }
                });
            }
            // Walk timed out without reaching the target — release the in-flight
            // lock so a later command can retry (no activation happened).
            if (!done->load()) {
                std::lock_guard<std::mutex> lk(s_actMtx);
                guard->inFlight = false;
                logger::info("WalkToAndActivate: 0x{:08X} didn't reach 0x{:08X} in time — guard released",
                    companionFid, targetFid);
            }
        }).detach();
    }

    void WhenNearPlayer(FormID companionFid, std::function<void()> onArrival, bool walkIfFar)
    {
        if (!HaveOffsets()) return;
        auto* player = CompanionCall::SafePlayer();
        auto* companion = CompanionCall::SafeFormByIDAs<RE::Actor>(companionFid);
        if (!player || !companion) return;

        constexpr float kNearSq = 150.0f * 150.0f;  // ~2.1 m — adjacent for trade
        const auto isNear = [](RE::Actor* c, RE::TESObjectREFR* p) {
            const auto& a = c->data.location;
            const auto& b = p->data.location;
            const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
            return (dx * dx + dy * dy + dz * dz) < kNearSq;
        };

        // Already next to the player → act now.
        if (isNear(companion, player)) {
            onArrival();
            return;
        }

        // Not adjacent. Commands that require the companion to be standing next
        // to the player (take/give) pass walkIfFar=false and are simply skipped
        // so junk can't be dumped on a distant/wrong companion.
        if (!walkIfFar) {
            logger::info("WhenNearPlayer: 0x{:08X} not next to the player — action skipped "
                         "(must be adjacent)", companionFid);
            return;
        }

        // Otherwise send them to the player (same come-here as a name call) and
        // fire once they arrive. Bounded to ~10 s so we never act on a stale
        // command (matches the come-here reset window).
        IssueCommandCore(companion, player, player, RE::COMMAND_TYPE::kMove);

        auto done = std::make_shared<std::atomic<bool>>(false);
        auto cb = std::make_shared<std::function<void()>>(std::move(onArrival));
        std::thread([companionFid, done, cb] {
            for (int i = 0; i < 20 && !done->load(); ++i) {
                if (!PluginLifetime::SleepOrAbort(std::chrono::milliseconds(500))) return;
                auto* task = F4SE::GetTaskInterface();
                if (!task) continue;
                task->AddTask([companionFid, done, cb] {
                    if (done->load()) return;
                    auto* c = CompanionCall::SafeFormByIDAs<RE::Actor>(companionFid);
                    auto* p = CompanionCall::SafePlayer();
                    if (!c || !p) { done->store(true); return; }
                    const auto& a = c->data.location;
                    const auto& b = p->data.location;
                    const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
                    if ((dx * dx + dy * dy + dz * dz) < (150.0f * 150.0f)) {
                        (*cb)();
                        done->store(true);
                        logger::info("WhenNearPlayer: 0x{:08X} arrived — action fired", companionFid);
                    }
                });
            }
            if (!done->load())
                logger::info("WhenNearPlayer: 0x{:08X} didn't reach the player in time — action skipped",
                             companionFid);
        }).detach();
    }
}
