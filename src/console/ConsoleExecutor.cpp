#include "ConsoleExecutor.h"

#include "Log.h"

#include <coreinit/condition.h>
#include <coreinit/mutex.h>
#include <malloc.h>
#include <wiiucompat.h>

namespace App {

namespace {

constexpr uint32_t kStackSize = 256 * 1024;

} // namespace

// A thread, its stack and the jobs waiting for it. The jobs are guarded by the OS mutex so the
// thread can wait on the condition with the same one.
struct ConsoleExecutor::Worker {
    OSThread thread;
    void* stack { nullptr };
    OSMutex mutex;
    OSCondition condition;
    std::deque<std::function<void()>> jobs;
    bool quitting { false };
    bool started { false };
    const RowInfo* info { nullptr };
};

ConsoleExecutor::ConsoleExecutor() = default;

ConsoleExecutor::~ConsoleExecutor()
{
    stop();
}

bool ConsoleExecutor::start()
{
    for (auto& info : kRows) {
        if (info.row == Row::Engine)
            continue;
        auto worker = std::make_unique<Worker>();
        worker->info = &info;
        OSInitMutex(&worker->mutex);
        OSInitCond(&worker->condition);
        worker->stack = memalign(16, kStackSize);
        int core = info.core, priority = info.priority;
        wiiu_thread_place(info.engineRow, &core, &priority);
        if (worker->stack
            && OSCreateThread(&worker->thread, threadMain, 0, reinterpret_cast<char*>(worker.get()),
                static_cast<uint8_t*>(worker->stack) + kStackSize, kStackSize, priority,
                static_cast<OSThreadAttributes>(wiiu_thread_affinity(core)))) {
            OSSetThreadName(&worker->thread, info.name);
            worker->started = true;
            // Resumed once it's in the table, so a failure further on can end it.
            m_workers[static_cast<size_t>(info.row)] = std::move(worker);
            OSResumeThread(&m_workers[static_cast<size_t>(info.row)]->thread);
            logLine(LogLevel::Debug, "thread %s on core %d priority %d", info.name, core, priority);
        } else {
            free(worker->stack);
            logLine(LogLevel::Error, "no thread for %s", info.name);
            stop();
            return false;
        }
    }
    m_running = true;
    return true;
}

bool ConsoleExecutor::post(Row row, std::function<void()> job)
{
    if (row == Row::Engine) {
        std::lock_guard<std::mutex> locker(m_lock);
        m_engineJobs.push_back(std::move(job));
        return true;
    }
    auto& worker = m_workers[static_cast<size_t>(row)];
    if (!worker || !worker->started)
        return false;
    OSLockMutex(&worker->mutex);
    bool accepted = !worker->quitting;
    if (accepted)
        worker->jobs.push_back(std::move(job));
    OSUnlockMutex(&worker->mutex);
    if (accepted)
        OSSignalCond(&worker->condition);
    return accepted;
}

void ConsoleExecutor::runEngineJobs()
{
    std::deque<std::function<void()>> jobs;
    {
        std::lock_guard<std::mutex> locker(m_lock);
        jobs.swap(m_engineJobs);
    }
    for (auto& job : jobs)
        job();
}

bool ConsoleExecutor::hasEngineJobs()
{
    std::lock_guard<std::mutex> locker(m_lock);
    return !m_engineJobs.empty();
}

void ConsoleExecutor::stop()
{
    for (auto& worker : m_workers) {
        if (!worker || !worker->started)
            continue;
        OSLockMutex(&worker->mutex);
        worker->quitting = true;
        worker->jobs.clear();
        OSUnlockMutex(&worker->mutex);
        OSSignalCond(&worker->condition);
        OSJoinThread(&worker->thread, nullptr);
        worker->started = false;
        free(worker->stack);
        worker->stack = nullptr;
    }
    std::lock_guard<std::mutex> locker(m_lock);
    m_engineJobs.clear();
    m_running = false;
}

int ConsoleExecutor::threadMain(int, const char** argv)
{
    // argv is the Worker that start() handed OSCreateThread.
    auto* worker = static_cast<Worker*>(const_cast<void*>(static_cast<const void*>(argv)));
    for (;;) {
        OSLockMutex(&worker->mutex);
        while (!worker->quitting && worker->jobs.empty())
            OSWaitCond(&worker->condition, &worker->mutex);
        if (worker->quitting) {
            OSUnlockMutex(&worker->mutex);
            return 0;
        }
        auto job = std::move(worker->jobs.front());
        worker->jobs.pop_front();
        OSUnlockMutex(&worker->mutex);
        job();
    }
}

} // namespace App
