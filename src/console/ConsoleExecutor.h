// Executor over Cafe OS threads: one thread per row except Engine, with the core and priority the
// engine's thread table gives that row (so THREAD_CORE_<row> in env.txt moves ours too). The Engine
// row has no thread of its own: its jobs wait for the engine thread to call runEngineJobs().

#pragma once

#include "Executor.h"

#include <coreinit/thread.h>

#include <deque>
#include <iterator>
#include <memory>
#include <mutex>

namespace App {

class ConsoleExecutor : public Executor {
public:
    ConsoleExecutor();
    ~ConsoleExecutor() override;

    // Starts the threads. False when one couldn't be made, with none left running.
    bool start();
    bool post(Row, std::function<void()> job) override;
    void stop() override;
    // Runs what has been posted to Engine, in order. Called once a loop from the engine thread.
    void runEngineJobs();
    // Whether runEngineJobs has something waiting. Any thread.
    bool hasEngineJobs();

private:
    struct Worker;
    static int threadMain(int, const char** argv);

    std::mutex m_lock;
    std::deque<std::function<void()>> m_engineJobs;
    std::unique_ptr<Worker> m_workers[std::size(kRows)];
    bool m_running { false };
};

} // namespace App
