#include "PCH.h"

#include "PluginLifetime.h"

#include <atomic>
#include <thread>

namespace PluginLifetime
{
    namespace
    {
        std::atomic<bool> g_active{ true };

        // Short enough that a worker notices shutdown promptly, long enough that
        // a multi-second wait costs only a handful of wakeups.
        constexpr auto kSlice = std::chrono::milliseconds(50);
    }

    bool Active()
    {
        return g_active.load(std::memory_order_acquire);
    }

    void BeginShutdown()
    {
        g_active.store(false, std::memory_order_release);
    }

    bool SleepOrAbort(std::chrono::milliseconds total)
    {
        auto remaining = total;
        while (remaining > std::chrono::milliseconds::zero()) {
            if (!Active()) return false;
            const auto step = remaining < kSlice ? remaining : kSlice;
            std::this_thread::sleep_for(step);
            remaining -= step;
        }
        return Active();
    }
}
