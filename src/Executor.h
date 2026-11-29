// The app's thread table: which core each kind of job runs on. A job posted to a row runs on that
// row's thread, in order. The rows follow the engine's thread table: the engine is on core 1 and
// network work stays off it, decode is on core 2, and so is whatever waits long in a file call.

#pragma once

#include <functional>

namespace App {

enum class Row { Engine, Network, Decode, Audio, Storage, ApSignIn, Catalog };

struct RowInfo {
    Row row;
    const char* name;
    int core;
    int priority;
    // The engine's row this one matches, in deps/compat/threads.c.
    const char* engineRow;
};

constexpr RowInfo kRows[] = {
    { Row::Engine, "engine", 1, 17, "ENGINE" },
    { Row::Network, "network", 0, 16, "NETWORK" },
    { Row::Decode, "decode", 2, 15, "DECODE" },
    { Row::Audio, "audio feed", 0, 14, "AUDIO" },
    { Row::Storage, "storage", 2, 20, "SD_WRITER" },
    // After Network, so stop() ends the network thread, which waits for an attempt, before this one.
    { Row::ApSignIn, "ap sign-in", 0, 17, "CONNECT_AP" },
    // The page's catalog calls, one at a time, so a slow Search leaves the network thread's pause and next alone.
    { Row::Catalog, "catalog", 0, 15, "CONNECT_CATALOG" },
};

constexpr const RowInfo& rowInfo(Row row)
{
    for (auto& info : kRows) {
        if (info.row == row)
            return info;
    }
    return kRows[0];
}

class Executor {
public:
    virtual ~Executor() = default;
    // Runs the job on the row's thread. Callable from any thread. False after stop().
    virtual bool post(Row, std::function<void()> job) = 0;
    // Finishes the job each row is in and drops the rest, then ends the threads.
    virtual void stop() = 0;
};

} // namespace App
