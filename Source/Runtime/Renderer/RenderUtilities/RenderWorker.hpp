#pragma once

#include <condition_variable>
#include <future>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace engine {
// A single producer hands off one piece of the current frame. The ticket
// also joins during unwinding, before any borrowed frame inputs disappear.
class RenderWorker {
public:
    class Ticket {
    public:
        Ticket() = default;
        explicit Ticket(std::future<void> done) : mDone(std::move(done)) {}
        Ticket(Ticket&&) = default;
        ~Ticket() { if (mDone.valid()) mDone.wait(); }
        void Wait() { if (mDone.valid()) mDone.get(); }
    private:
        std::future<void> mDone;
    };

    ~RenderWorker() {
        if (!mThread.joinable()) return;
        {
            std::lock_guard lock(mMutex);
            mStopping = true;
        }
        mReady.notify_one();
        mThread.join();
    }

    // Thread creation may be restricted by the host. Select the inline
    // rendering path before queuing any work if this happens.
    bool TryStart() {
        if (mThread.joinable()) return true;
        try {
            mThread = std::thread([this] { Run(); });
            return true;
        } catch (const std::system_error&) {
            return false;
        }
    }

    template<class Fn>
    [[nodiscard]] Ticket Dispatch(Fn&& fn) {
        if (!mThread.joinable()) throw std::logic_error("Render worker has not started");
        std::packaged_task<void()> work(std::forward<Fn>(fn));
        auto done = work.get_future();
        {
            std::lock_guard lock(mMutex);
            if (mPending.valid()) throw std::logic_error("Render worker queue is full");
            mPending = std::move(work);
        }
        mReady.notify_one();
        return Ticket(std::move(done));
    }

private:
    void Run() {
        for (;;) {
            std::packaged_task<void()> job;
            {
                std::unique_lock lock(mMutex);
                mReady.wait(lock, [&] { return mStopping || mPending.valid(); });
                if (!mPending.valid()) return;
                job = std::move(mPending);
            }
            job();
        }
    }
    std::mutex mMutex;
    std::condition_variable mReady;
    std::packaged_task<void()> mPending;
    bool mStopping = false;
    std::thread mThread;
};
} // namespace engine
