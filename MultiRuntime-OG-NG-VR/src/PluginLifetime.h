#pragma once

#include <chrono>

// Shutdown-aware sleeping for the plugin's detached worker threads.
//
// Several command paths spawn a detached std::thread that sleeps, wakes, and
// posts work back through the F4SE task interface. A plain sleep_for() cannot
// be interrupted, so a worker could wake during teardown and touch engine state
// that is going away. These helpers give those workers an interruptible sleep
// and a flag to check before doing anything.
//
// NOTE: F4SE broadcasts no "game is shutting down" message, so BeginShutdown()
// is driven from DllMain(DLL_PROCESS_DETACH). That covers module unload and
// narrows the window considerably, but it does not eliminate every teardown
// race — workers must still null-check whatever they touch.
namespace PluginLifetime
{
    // False once shutdown has begun. Check before posting or running any task.
    bool Active();

    // Marks the plugin as shutting down. Safe to call from DllMain: it only
    // stores an atomic (no allocation, no loader-lock-requiring calls).
    void BeginShutdown();

    // Sleeps up to `total`, in short slices, returning early with false as soon
    // as shutdown begins. Returns true only if the full sleep elapsed and the
    // plugin is still active — so `if (!SleepOrAbort(x)) return;` is the whole
    // idiom a worker needs.
    bool SleepOrAbort(std::chrono::milliseconds total);
}
