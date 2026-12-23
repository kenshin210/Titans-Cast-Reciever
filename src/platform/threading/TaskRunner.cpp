#include "platform/threading/TaskRunner.hpp"
#include "platform/logging/Logger.hpp"

#include <exception>
#include <utility>

namespace titans::platform {

TaskRunner::TaskRunner(std::string name) : name_(std::move(name)) {}

TaskRunner::~TaskRunner() {
    stop();
}

bool TaskRunner::start() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_) {
        return true;
    }
    stopping_ = false;
    running_ = true;
    worker_ = std::thread(&TaskRunner::workerLoop, this);
    return true;
}

void TaskRunner::stop() {
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_ && !worker_.joinable()) {
            return;
        }
        stopping_ = true;
        running_ = false;
        while (!queue_.empty()) {
            queue_.pop();
        }
        cancelled_.clear();
        toJoin = std::move(worker_);
    }
    cv_.notify_all();
    if (toJoin.joinable()) {
        if (toJoin.get_id() == std::this_thread::get_id()) {
            toJoin.detach();
        } else {
            toJoin.join();
        }
    }
}

bool TaskRunner::isRunning() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return running_;
}

TaskId TaskRunner::post(Task task) {
    return postDelayed(std::chrono::milliseconds{0}, std::move(task));
}

TaskId TaskRunner::postDelayed(std::chrono::milliseconds delay, Task task) {
    if (!task) {
        return 0;
    }
    if (delay < std::chrono::milliseconds{0}) {
        delay = std::chrono::milliseconds{0};
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) {
        return 0;
    }
    const auto id = enqueueLocked(Clock::now() + delay, std::chrono::milliseconds{0}, std::move(task));
    cv_.notify_one();
    return id;
}

TaskId TaskRunner::schedulePeriodic(std::chrono::milliseconds interval, Task task) {
    if (!task || interval <= std::chrono::milliseconds{0}) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) {
        return 0;
    }
    const auto id = enqueueLocked(Clock::now() + interval, interval, std::move(task));
    cv_.notify_one();
    return id;
}

bool TaskRunner::cancel(TaskId id) {
    if (id == 0) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto inserted = cancelled_.insert(id).second;
    cv_.notify_one();
    return inserted;
}

std::size_t TaskRunner::pendingCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.size();
}

std::uint64_t TaskRunner::executedCount() const noexcept {
    return executedCount_.load(std::memory_order_relaxed);
}

TaskId TaskRunner::enqueueLocked(Clock::time_point runAt, std::chrono::milliseconds period, Task task) {
    const TaskId id = nextId_++;
    queue_.push(ScheduledTask{id, runAt, period, std::move(task)});
    return id;
}

void TaskRunner::workerLoop() {
    while (true) {
        ScheduledTask current;
        bool hasTask = false;

        {
            std::unique_lock<std::mutex> lock(mutex_);
            while (!stopping_) {
                if (queue_.empty()) {
                    cv_.wait(lock);
                    continue;
                }
                const auto nextTime = queue_.top().runAt;
                const auto now = Clock::now();
                if (nextTime > now) {
                    cv_.wait_until(lock, nextTime);
                    continue;
                }

                current = std::move(const_cast<ScheduledTask&>(queue_.top()));
                queue_.pop();

                if (auto it = cancelled_.find(current.id); it != cancelled_.end()) {
                    cancelled_.erase(it);
                    continue;
                }

                hasTask = true;
                break;
            }
            if (stopping_ && !hasTask) {
                break;
            }
        }

        if (hasTask && current.fn) {
            try {
                current.fn();
            } catch (const std::exception& ex) {
                Logger::instance().error(
                    "TaskRunner",
                    "Unhandled exception in task",
                    {{"runner", name_}, {"error", ex.what()}}
                );
            } catch (...) {
                Logger::instance().error(
                    "TaskRunner",
                    "Unknown unhandled exception in task",
                    {{"runner", name_}}
                );
            }
            executedCount_.fetch_add(1, std::memory_order_relaxed);

            if (current.period > std::chrono::milliseconds{0}) {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!stopping_ && cancelled_.find(current.id) == cancelled_.end()) {
                    current.runAt = Clock::now() + current.period;
                    queue_.push(std::move(current));
                }
            }
        }
    }
}

} // namespace titans::platform
