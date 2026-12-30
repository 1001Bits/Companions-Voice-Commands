#include "PCH.h"
#include "Launcher.h"

#include <Windows.h>

#include <filesystem>
#include <vector>

namespace
{
    HANDLE g_job{ nullptr };
    HANDLE g_process{ nullptr };

    // Quote-aware extraction of the first token of a command line, so we can
    // derive the working directory when the caller didn't specify one.
    std::string FirstToken(const std::string& cmd)
    {
        if (cmd.empty()) return {};
        if (cmd.front() == '"') {
            auto end = cmd.find('"', 1);
            return end == std::string::npos ? cmd.substr(1) : cmd.substr(1, end - 1);
        }
        auto sp = cmd.find(' ');
        return sp == std::string::npos ? cmd : cmd.substr(0, sp);
    }
}

namespace Launcher
{
    bool Spawn(const Config& cfg)
    {
        if (g_process) {
            logger::warn("Launcher::Spawn called while child already running");
            return true;
        }
        if (cfg.command.empty()) {
            logger::error("Launcher::Spawn empty command");
            return false;
        }

        g_job = CreateJobObjectW(nullptr, nullptr);
        if (!g_job) {
            logger::error("Launcher: CreateJobObject failed err={}", GetLastError());
            return false;
        }

        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &info, sizeof(info))) {
            logger::error("Launcher: SetInformationJobObject failed err={}", GetLastError());
            CloseHandle(g_job);
            g_job = nullptr;
            return false;
        }

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        // When ShowWindow=true, DON'T redirect stdout to the log file — let the
        // child keep its own visible console so the user sees live recognition
        // output (DETECTED/COMMAND + heard text). Redirect to the file only when
        // the window is hidden (for support logs).
        HANDLE log_handle = INVALID_HANDLE_VALUE;
        if (!cfg.log_file.empty() && !cfg.show_window) {
            log_handle = CreateFileA(
                cfg.log_file.c_str(),
                FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (log_handle == INVALID_HANDLE_VALUE) {
                logger::warn("Launcher: log file '{}' open failed err={}", cfg.log_file, GetLastError());
            }
        }

        // When STARTF_USESTDHANDLES is set, ALL three std handles must be valid;
        // a null hStdInput causes Python's stdio init to wedge before any imports
        // run (the child appears alive with one thread, no modules, near-zero
        // CPU). Open NUL for stdin so the child has a valid no-op handle.
        HANDLE nul_handle = INVALID_HANDLE_VALUE;
        if (log_handle != INVALID_HANDLE_VALUE) {
            nul_handle = CreateFileA(
                "NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                &sa, OPEN_EXISTING, 0, nullptr);
            if (nul_handle == INVALID_HANDLE_VALUE) {
                logger::warn("Launcher: open NUL for stdin failed err={}", GetLastError());
            }
        }

        STARTUPINFOA si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = cfg.show_window ? SW_SHOWMINNOACTIVE : SW_HIDE;
        if (log_handle != INVALID_HANDLE_VALUE && nul_handle != INVALID_HANDLE_VALUE) {
            si.dwFlags |= STARTF_USESTDHANDLES;
            si.hStdInput  = nul_handle;
            si.hStdOutput = log_handle;
            si.hStdError  = log_handle;
        }

        std::string working_dir = cfg.working_dir;
        if (working_dir.empty()) {
            std::filesystem::path p(FirstToken(cfg.command));
            if (p.has_parent_path()) working_dir = p.parent_path().string();
        }

        // CreateProcess wants a mutable buffer for the command line.
        std::vector<char> cmd_buf(cfg.command.begin(), cfg.command.end());
        cmd_buf.push_back('\0');

        // Windows 8+ supports nested jobs, so we don't need CREATE_BREAKAWAY_FROM_JOB
        // even when the parent (game) was launched under another job (e.g. MO2).
        DWORD flags = CREATE_SUSPENDED;
        if (!cfg.show_window) flags |= CREATE_NO_WINDOW;

        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessA(
            nullptr,
            cmd_buf.data(),
            nullptr, nullptr,
            log_handle != INVALID_HANDLE_VALUE ? TRUE : FALSE,
            flags,
            nullptr,
            working_dir.empty() ? nullptr : working_dir.c_str(),
            &si, &pi);

        if (log_handle != INVALID_HANDLE_VALUE) {
            CloseHandle(log_handle);
        }
        if (nul_handle != INVALID_HANDLE_VALUE) {
            CloseHandle(nul_handle);
        }

        if (!ok) {
            logger::error("Launcher: CreateProcess '{}' failed err={}", cfg.command, GetLastError());
            CloseHandle(g_job);
            g_job = nullptr;
            return false;
        }

        if (!AssignProcessToJobObject(g_job, pi.hProcess)) {
            logger::error("Launcher: AssignProcessToJobObject failed err={}", GetLastError());
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            CloseHandle(g_job);
            g_job = nullptr;
            return false;
        }

        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);

        g_process = pi.hProcess;
        logger::info("Launcher: spawned listener pid={} cwd='{}' cmd='{}'",
            pi.dwProcessId, working_dir, cfg.command);
        return true;
    }

    void Stop()
    {
        if (g_process) {
            CloseHandle(g_process);
            g_process = nullptr;
        }
        if (g_job) {
            // Closing the job handle triggers JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE.
            CloseHandle(g_job);
            g_job = nullptr;
        }
    }
}
