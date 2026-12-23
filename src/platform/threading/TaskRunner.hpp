#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace titans::platform {

using TaskId = std::uint64_t;

class TaskRunner {
public:
    using Task = std::function<void()>;
    using Clock = std::chrono::steady_clock;

    explicit TaskRunner(std::string name = "titans-worker");
    ~TaskRunner();

    TaskRunner(const TaskRunner&) = delete;
    TaskRunner& operator=(const TaskRunner&) = delete;

    bool start();
    void stop();
    bool isRunning() const noexcept;

    TaskId post(Task task);
    TaskId postDelayed(std::chrono::milliseconds delay, Task task);
    TaskId schedulePeriodic(std::chrono::milliseconds interval, Task task);
    bool cancel(TaskId id);

    std::size_t pendingCount() const;
    std::uint64_t executedCount() const noexcept;
    const std::string& name() const noexcept { return name_; }

private:
    struct ScheduledTask {
        TaskId id = 0;
        Clock::time_point runAt{};
        std::chrono::milliseconds period{0};
        Task fn;

        bool operator>(const ScheduledTask& other) const noexcept {
            if (runAt != other.runAt) {
                return runAt > other.runAt;
            }
            return id > other.id;
        }
    };

    void workerLoop();
    TaskId enqueueLocked(Clock::time_point runAt, std::chrono::milliseconds period, Task task);

    std::string name_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::priority_queue<ScheduledTask, std::vector<ScheduledTask>, std::greater<ScheduledTask>> queue_;
    std::unordered_set<TaskId> cancelled_;
    std::thread worker_;
    bool running_ = false;
    bool stopping_ = false;
    TaskId nextId_ = 1;
    std::atomic<std::uint64_t> executedCount_{0};
};

} // namespace titans::platform
