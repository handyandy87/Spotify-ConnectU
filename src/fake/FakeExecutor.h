// An executor with no threads: jobs wait in a queue per row until the test runs them, and each
// remembers the row it was posted to.

#pragma once

#include "Executor.h"

#include <deque>
#include <iterator>
#include <vector>

namespace App {

class FakeExecutor : public Executor {
public:
    bool post(Row row, std::function<void()> job) override
    {
        if (m_stopped)
            return false;
        m_queues[index(row)].push_back(std::move(job));
        m_posted.push_back(row);
        return true;
    }
    void stop() override
    {
        m_stopped = true;
        for (auto& queue : m_queues)
            queue.clear();
    }

    // Runs one row's jobs, including those they post to the same row. How many ran.
    size_t run(Row row)
    {
        size_t ran = 0;
        auto& queue = m_queues[index(row)];
        while (!queue.empty()) {
            auto job = std::move(queue.front());
            queue.pop_front();
            job();
            ++ran;
        }
        return ran;
    }
    size_t runAll()
    {
        size_t ran = 0, round;
        do {
            round = 0;
            for (auto& info : kRows)
                round += run(info.row);
            ran += round;
        } while (round);
        return ran;
    }
    size_t pending(Row row) const { return m_queues[index(row)].size(); }
    // Every row a job was posted to, in order.
    const std::vector<Row>& posted() const { return m_posted; }

private:
    static size_t index(Row row) { return static_cast<size_t>(row); }

    std::deque<std::function<void()>> m_queues[std::size(kRows)];
    std::vector<Row> m_posted;
    bool m_stopped { false };
};

} // namespace App
