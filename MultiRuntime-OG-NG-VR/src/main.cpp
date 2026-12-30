#include "PCH.h"
#include "CompanionCall.h"
#include "CompanionCommands.h"
#include "IpcServer.h"
#include "Launcher.h"
#include "Plugin.h"
#include "PluginLifetime.h"
#include "Settings.h"

#include <Windows.h>
#include <ShlObj.h>
#include <filesystem>

namespace
{
    // Return the directory containing our DLL. Under MO2's USVFS this is the
    // virtualized "<game>\Data\F4SE\Plugins" path, which is what we want — the
    // bundled listener folder lives next to the DLL there too.
    std::filesystem::path PluginDirectory()
    {
        HMODULE hThis = nullptr;
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&PluginDirectory), &hThis);
        wchar_t buf[MAX_PATH] = {};
        GetModuleFileNameW(hThis, buf, MAX_PATH);
        return std::filesystem::path(buf).parent_path();
    }

    // Look for the PyInstaller-frozen listener bundled alongside the plugin.
    // If found, return a ready-to-run command line; otherwise empty string.
    std::string BundledListenerCommand()
    {
        const auto exe = PluginDirectory() / "CompanionVoiceCommands" / "voice_listener.exe";
        std::error_code ec;
        if (!std::filesystem::exists(exe, ec)) return {};
        // CreateProcess wants the executable quoted when the path contains spaces.
        return "\"" + exe.string() + "\"";
    }

    std::string BundledListenerWorkingDir()
    {
        return (PluginDirectory() / "CompanionVoiceCommands").string();
    }

    std::string BundledListenerLogFile()
    {
        // Write to the user's Documents\My Games\Fallout4(VR)\F4SE\ directory
        // so the listener log lives next to the plugin log instead of inside
        // the read-only game install (which USVFS would shadow anyway).
        const auto base = REL::Module::IsVR() ? "Fallout4VR" : "Fallout4";
        wchar_t docs[MAX_PATH] = {};
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_MYDOCUMENTS, nullptr, 0, docs))) {
            return {};
        }
        const auto dir = std::filesystem::path(docs) / "My Games" / base / "F4SE";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return (dir / "CompanionVoiceCommands-listener.log").string();
    }
}

// Fallout 4 Multi-Runtime Plugin Template (OG 1.10.163 / NG 1.10.984+ / VR 1.2.72)
// Based on CommonLibF4-NG (alandtse fork) with REL::Relocate for multi-runtime offsets

using namespace std;
using namespace F4SE::stl;
using namespace REL;

constexpr size_t TRAMPOLINE_SIZE = 1u << 11;

// Exact supported runtime versions. We use raw engine offsets (not the address
// library), so each version must be one we've actually RE'd:
//   OG 1.10.163, VR 1.2.72, NG 1.10.984, NG/"AE" 1.11.191, 1.11.221, 1.11.240.
// This CommonLibF4 fork predates 1.11.191 (no F4SE constant for it), so we
// build those version literals by hand.
constexpr REL::Version RUNTIME_NG_AE{ 1, 11, 191, 0 };  // constexpr: used in constinit F4SEPlugin_Version
constexpr REL::Version RUNTIME_NG_221{ 1, 11, 221, 0 }; // offsets resolve via addr-lib ids
constexpr REL::Version RUNTIME_NG_240{ 1, 11, 240, 0 }; // latest Steam build; offsets resolve via addr-lib ids
constexpr auto         RUNTIME_VERSION_NG_COMPAT = F4SE::RUNTIME_1_10_984;

// True if `ver` is a version we have offsets for on the current runtime.
inline bool IsSupportedVersion(const REL::Version& ver)
{
    if (REL::Module::IsVR()) return ver == F4SE::RUNTIME_VR_1_2_72;
    if (REL::Module::IsNG()) {
        return ver == F4SE::RUNTIME_1_10_984 || ver == RUNTIME_NG_AE ||
               ver == RUNTIME_NG_221 || ver == RUNTIME_NG_240;
    }
    if (REL::Module::IsF4()) return ver == F4SE::RUNTIME_1_10_163;
    return false;
}

// ── Lifecycle hooks ─────────────────────────────────────────────────────────

// Patch out the animation-event call inside InitiateCommandModeTravelPackage,
// the path used by the companion-name kMove command. The 4-byte
// `CALL qword ptr [R8+0x48]` instruction sends an idle-exit event to the
// actor's behavior graph; for NPCs holding combat weapons, that can play a
// brief weapon-ready transition before the engine's ignore-combat state catches
// up. Replacing the call with a 4-byte NOP preserves package install, path
// clear, and field_0x134 handling. CompanionCall also suppresses the earlier
// StopCurrentIdle call while issuing kMove and replays it after command state is
// fully installed.
//
// Offsets via Ghidra disassembly of FO4 OG 1.10.163 and FO4VR 1.2.72 at the
// call site `CALL qword ptr [R8+0x48]` (encoded as 41 FF 50 48).
inline void PatchSuppressCommandAnimEvent()
{
    // The anim-event call inside Actor::InitiateCommandModeTravelPackage — the
    // function our kMove command path routes through. NOP it so combat-weapon
    // NPCs don't flash a weapon-ready transition on the idle-exit event.
    //   OG    Travel @ 0x140D82300, call @ 0x140D82454 — CALL [R8+0x48]  (41 FF 50 48, 4 bytes)
    //   VR    Travel @ 0x140DD2D90, call @ 0x140DD2EE4 — CALL [R8+0x48]  (41 FF 50 48, 4 bytes)
    //   AE    Travel @ 0x140C6BD00, call @ 0x140C6BE56 — CALL [RAX+0x48] (FF 50 48,    3 bytes)
    //   NG984 Travel @ 0x140BE6250, call @ 0x140BE63A6 — CALL [RAX+0x48] (FF 50 48,    3 bytes)
    //   240   Travel @ 0x140C6C220, call @ 0x140C6C376 — CALL [RAX+0x48] (FF 50 48,    3 bytes)
    // NG builds (AE + 984) use RAX (no REX prefix) → 3 bytes. OG/VR use R8
    // (REX.B) → 4 bytes.
    std::uintptr_t rva;
    bool           threeByte;
    if (REL::Module::IsVR()) {
        rva = 0x00DD2EE4u; threeByte = false;            // VR 1.2.72 — CALL [R8+0x48]
    } else if (REL::Module::IsNG()) {
        // Every next-gen build: the CALL [RAX+0x48] sits at Travel (addr-lib id 2229825)
        // entry + 0x156 (verified 984=0xBE63A6, 191=0xC6BE56, 221=0xC6BFE6, 240=0xC6C376).
        // Resolving via the id keeps this correct on 1.11.221+ with no per-patch RVA.
        // The 3-byte check below self-protects, so a build that moves this call is
        // skipped with a warning rather than mis-patched.
        rva = static_cast<std::uintptr_t>(REL::ID(2229825).offset()) + 0x156u; threeByte = true;
    } else {
        rva = 0x00D82454u; threeByte = false;            // OG 1.10.163 — CALL [R8+0x48]
    }
    const auto  addr    = REL::Module::get().base() + rva;
    const auto* current = reinterpret_cast<const std::uint8_t*>(addr);

    if (threeByte) {
        // Expect: FF 50 48  (CALL qword ptr [RAX+0x48])
        if (current[0] != 0xFF || current[1] != 0x50 || current[2] != 0x48) {
            logger::warn("anim-event patch: unexpected bytes at 0x{:X} ({:02X} {:02X} {:02X}) — skipping",
                         addr, current[0], current[1], current[2]);
            return;
        }
        constexpr std::uint8_t kNop3[3] = { 0x0F, 0x1F, 0x00 };  // 3-byte NOP
        REL::safe_write(addr, kNop3, sizeof(kNop3));
        logger::info("anim-event patch: NOP'd CALL [RAX+0x48] at 0x{:X}", addr);
    } else {
        // Expect: 41 FF 50 48  (CALL qword ptr [R8+0x48])
        if (current[0] != 0x41 || current[1] != 0xFF ||
            current[2] != 0x50 || current[3] != 0x48) {
            logger::warn("anim-event patch: unexpected bytes at 0x{:X} ({:02X} {:02X} {:02X} {:02X}) — skipping",
                         addr, current[0], current[1], current[2], current[3]);
            return;
        }
        constexpr std::uint8_t kNop4[4] = { 0x0F, 0x1F, 0x40, 0x00 };  // 4-byte NOP
        REL::safe_write(addr, kNop4, sizeof(kNop4));
        logger::info("anim-event patch: NOP'd CALL [R8+0x48] at 0x{:X}", addr);
    }
}

inline void OnModuleLoad()
{
    // Called immediately after F4SE::Init — install hooks and patches here
    logger::info("OnModuleLoad");

    PatchSuppressCommandAnimEvent();

    IpcServer::Get().Start(
        31415,
        // CALL handler — companion by name. For a custom companion the listener
        // appends resolution fields from custom_companions.json:
        //   "<name>\t<plugin.esp>\t<refID-hex>"  → register, then call by name.
        [](std::string_view raw) {
            std::string s(raw);
            std::string name, plugin, refStr;
            if (const auto t1 = s.find('\t'); t1 != std::string::npos) {
                name = s.substr(0, t1);
                if (const auto t2 = s.find('\t', t1 + 1); t2 != std::string::npos) {
                    plugin = s.substr(t1 + 1, t2 - t1 - 1);
                    refStr = s.substr(t2 + 1);
                }
            } else {
                name = s;
            }
            const std::uint32_t refID = refStr.empty()
                ? 0u
                : static_cast<std::uint32_t>(std::strtoul(refStr.c_str(), nullptr, 16));
            if (auto* task = F4SE::GetTaskInterface()) {
                task->AddTask([name, plugin, refID] {
                    if (!plugin.empty() && refID != 0u) {
                        CompanionCall::RegisterCustom(name, plugin, refID);
                    }
                    CompanionCall::Run(name);
                });
            } else {
                logger::warn("voice CALL {} dropped: TaskInterface unavailable", name);
            }
        },
        // CMD handler — imperative commands acting on the last-called companion.
        [](std::string_view command) {
            std::string captured(command);
            if (auto* task = F4SE::GetTaskInterface()) {
                task->AddTask([captured = std::move(captured)] {
                    CompanionCommands::Run(captured);
                });
            } else {
                logger::warn("voice CMD {} dropped: TaskInterface unavailable", captured);
            }
        });

    // Two paths to spawning the listener:
    //   1. TOML provides an explicit Command — used as-is (dev / advanced users).
    //   2. No Command, but a bundled CompanionVoiceCommands/voice_listener.exe
    //      sits next to the plugin DLL — auto-discover and use it.
    Launcher::Config lc{};
    if (!Settings::VoiceCommand.empty()) {
        lc.command     = Settings::VoiceCommand;
        lc.working_dir = Settings::VoiceWorkingDir;
        lc.log_file    = Settings::VoiceLogFile;
    } else {
        lc.command     = BundledListenerCommand();
        lc.working_dir = BundledListenerWorkingDir();
        lc.log_file    = BundledListenerLogFile();
    }

    if (Settings::VoiceAutoStart && !lc.command.empty()) {
        // In VR, hint the listener to pick the headset microphone instead of
        // whatever the desktop default is. mic_picker looks for VR-headset
        // name substrings and falls back to the system default if no match.
        if (REL::Module::IsVR()) {
            lc.command += " --prefer vr";
        }
        lc.show_window = Settings::VoiceShowWindow;
        logger::info("Spawning voice listener: {}", lc.command);
        Launcher::Spawn(lc);
    } else if (Settings::VoiceAutoStart) {
        logger::warn("VoiceListener.AutoStart=true but neither Command nor a bundled "
                     "CompanionVoiceCommands/voice_listener.exe was found");
    }
}

inline void OnGameDataReady()
{
    // Called when game forms are loaded — safe to access TESForm, etc.
    logger::info("OnGameDataReady");

    // Report whether the data handler resolved on this runtime. CommonLib gets it
    // via RelocationID(711558, 2688883), and that NG id is absent from every
    // AE-class address library (1.11.191 / 221 / 240), so there it returns a wild
    // pointer. CompanionCall::SafeDataHandler validates it, so this is a log line
    // rather than a crash.
    //
    // The 1.11.191 DH-/FORM-DIAG block that used to live here dereferenced that
    // pointer and read two hardcoded 191-only offsets; on 1.11.240 it access-
    // violated in GetFormByID at game-data-ready, before the main menu.
    if (CompanionCall::SafeDataHandler() == nullptr) {
        logger::warn("TESDataHandler unavailable on this runtime — form lookups "
                     "(companions by plugin+FormID, the GoThere marker) will no-op");
    } else {
        logger::info("TESDataHandler resolved OK");
    }
}

inline void OnPostLoadGame()
{
    // Called after a save game is loaded
    logger::info("OnPostLoadGame");
}

// ── F4SE entry points ───────────────────────────────────────────────────────

namespace
{
    void OpenLog()
    {
    #ifndef NDEBUG
        auto sink = make_shared<spdlog::sinks::msvc_sink_mt>();
    #else
        auto path = logger::log_directory();
        if (!path) {
            report_and_fail("Failed to find standard logging directory.");
        }
        const auto gamepath = Module::IsVR() ? "Fallout4VR/F4SE" : "Fallout4/F4SE";
        if (!path.value().generic_string().ends_with(gamepath)) {
            path = path.value().parent_path().append(gamepath);
        }
        *path /= fmt::format("{}.log", Plugin::NAME);
        auto sink = make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
    #endif

        const auto level = spdlog::level::info;   // release default (was trace)
        auto log = make_shared<spdlog::logger>("global log", move(sink));
        log->set_level(level);
        log->flush_on(level);
        spdlog::set_default_logger(move(log));
        spdlog::set_pattern("[%Y-%m-%d %T.%e][%-16s:%-4#][%L]: %v");
    }

    void F4SEAPI MessageHandler(F4SE::MessagingInterface::Message* a_message)
    {
        if (!a_message) return;

        switch (a_message->type) {
        case F4SE::MessagingInterface::kGameDataReady:
            OnGameDataReady();
            break;
        case F4SE::MessagingInterface::kPostLoadGame:
            OnPostLoadGame();
            break;
        }
    }
}

// Flags the plugin as shutting down so the detached worker threads stop sleeping
// and bail out instead of waking into a torn-down engine. Only stores an atomic,
// which is one of the few things safe to do under the loader lock.
BOOL APIENTRY DllMain(HMODULE, DWORD a_reason, LPVOID)
{
    if (a_reason == DLL_PROCESS_DETACH) {
        PluginLifetime::BeginShutdown();
    }
    return TRUE;
}

extern "C" DLLEXPORT bool F4SEAPI F4SEPlugin_Query(const F4SE::QueryInterface* a_f4se, F4SE::PluginInfo* a_info)
{
    if (!a_f4se || !a_info) return false;

    OpenLog();

    a_info->infoVersion = F4SE::PluginInfo::kVersion;
    a_info->name = Plugin::NAME.data();
    a_info->version = Plugin::VERSION[0];

    if (a_f4se->IsEditor()) {
        logger::critical("Loading into editor, aborting.");
        return false;
    }

    return true;
}

extern "C" DLLEXPORT bool F4SEAPI F4SEPlugin_Load(const F4SE::LoadInterface* a_f4se)
{
    if (!a_f4se) return false;

    F4SE::Init(a_f4se);

    logger::info("{} v{}.{}.{} [{} {}] is loading",
        Plugin::NAME, Plugin::VERSION[0], Plugin::VERSION[1], Plugin::VERSION[2],
        __DATE__, __TIME__);

    const auto ver = Module::get().version();
    const char* tag = Module::IsVR() ? " VR" : (Module::IsNG() ? " NG/AE" : "");
    logger::info("Detected runtime: Fallout 4{} (v{}).", tag, ver.string());

    if (!IsSupportedVersion(ver)) {
        logger::critical("Runtime version v{} is not supported (need OG 1.10.163, VR 1.2.72, "
                         "or NG 1.10.984 / 1.11.191 / 1.11.221 / 1.11.240), aborting.", ver.string());
        return false;
    }

    const auto messaging = F4SE::GetMessagingInterface();
    if (!messaging || !messaging->RegisterListener(MessageHandler)) {
        logger::critical("Failed to get message interface, aborting.");
        return false;
    }

    Settings::Load();
    F4SE::AllocTrampoline(TRAMPOLINE_SIZE);
    OnModuleLoad();

    return true;
}

// ── NG version declaration ──────────────────────────────────────────────────
// MUST be constinit: F4SE 0.7.x reads F4SEPlugin_Version by mapping the DLL as a
// data file BEFORE running its initializers, so a runtime-initialized global
// reads as all-zero -> "bad version data". constinit forces compile-time init
// into .rdata so the struct is valid when read cold. (OG/VR's older F4SE uses
// the legacy F4SEPlugin_Query path, so this never bit us there.)
F4SE_EXPORT constinit auto F4SEPlugin_Version = []() noexcept {
    F4SE::PluginVersionData data{};
    data.PluginName(Plugin::NAME);
    data.PluginVersion(Plugin::VERSION);
    data.AuthorName("YourName");
    data.UsesAddressLibrary(true);
    data.UsesSigScanning(false);
    data.IsLayoutDependent(true);
    data.HasNoStructUse(false);
    // Declare every next-gen runtime we support so F4SE 0.7.x won't disable us as
    // "incompatible". 1.10.984 + 1.11.191 + 1.11.221 + 1.11.240. NOTE: this list is the
    // F4SE load gate — even though offsets now resolve via addr-lib ids, each new Steam
    // build must be added here (+ rebuild) until/unless we declare layout-independence.
    data.CompatibleVersions({ RUNTIME_VERSION_NG_COMPAT, RUNTIME_NG_AE, RUNTIME_NG_221, RUNTIME_NG_240 });
    return data;
}();
