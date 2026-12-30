#pragma once

#include <string>

// Spawns the Python voice listener as a child process tied to the game's
// lifetime via a Win32 Job Object (JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE). When
// the game process exits, the listener is killed automatically — no orphans.
namespace Launcher
{
    struct Config
    {
        std::string command;       // full command line, first token = exe path
        std::string working_dir;   // optional; defaults to parent of first token
        std::string log_file;      // optional; redirect stdout/stderr here
        bool        show_window;   // visible cmd window vs hidden background
    };

    bool Spawn(const Config& cfg);
    void Stop();
}
