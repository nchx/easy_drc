// ============================================================================
// easydrc/db/access.hpp — 读写令牌与关闭生命周期（技术方案 §4）
//
// 共享读取与独占写入。关闭文档时等待现有读写作用域结束。
// ============================================================================
#ifndef EASYDRC_DB_ACCESS_HPP
#define EASYDRC_DB_ACCESS_HPP
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace easydrc::db {

class DocumentAccess : public std::enable_shared_from_this<DocumentAccess> {
  public:
    enum class State {
        Open,
        Closing,
        Closed
    };
    struct Read {
        std::shared_ptr<DocumentAccess> owner;
        std::thread::id origin;
        ~Read() {
            if (!owner)
                return;
            {
                std::lock_guard<std::mutex> lock(owner->mutex_);
                if (--owner->reader_threads_[origin] == 0)
                    owner->reader_threads_.erase(origin);
                --owner->readers_;
                owner->changed_.notify_all();
            }
            owner->finish_close();
        }
    };
    using ReadToken = std::shared_ptr<Read>;
    struct Write {
        std::shared_ptr<DocumentAccess> owner;
        ~Write() {
            if (!owner)
                return;
            {
                std::lock_guard<std::mutex> lock(owner->mutex_);
                if (--owner->write_depth_ == 0) {
                    owner->writer_ = {};
                    owner->changed_.notify_all();
                }
            }
            owner->finish_close();
        }
    };
    using WriteToken = std::shared_ptr<Write>;

    ReadToken read() {
        auto token = std::make_shared<Read>();
        std::unique_lock<std::mutex> lock(mutex_);
        const auto thread = std::this_thread::get_id();
        check_open();
        if (write_depth_ && writer_ == thread)
            throw std::logic_error("cannot acquire a public read view while writing");
        changed_.wait(lock, [&] {
            return state_ != State::Open ||
                   (!write_depth_ && (!waiting_writers_ || reader_threads_.count(thread)));
        });
        check_open();
        ++reader_threads_[thread];
        ++readers_;
        token->origin = thread;
        token->owner = shared_from_this();
        return token;
    }
    WriteToken write() {
        auto token = std::make_shared<Write>();
        std::unique_lock<std::mutex> lock(mutex_);
        const auto thread = std::this_thread::get_id();
        check_open();
        if (reader_threads_.count(thread))
            throw std::logic_error("release the read view before writing");
        ++waiting_writers_;
        changed_.wait(lock, [&] {
            return state_ != State::Open || writer_ == thread || (!write_depth_ && !readers_);
        });
        --waiting_writers_;
        check_open();
        writer_ = thread;
        ++write_depth_;
        token->owner = shared_from_this();
        return token;
    }
    State state() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return state_;
    }
    bool writing() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return write_depth_ != 0;
    }
    void close(const std::function<void()>& clear) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (state_ != State::Open)
                return;
            closing_ = clear;
            state_ = State::Closing;
            changed_.notify_all();
        }
        finish_close();
    }

  private:
    void finish_close() {
        std::function<void()> clear;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (state_ != State::Closing || readers_ || write_depth_ || !closing_)
                return;
            clear.swap(closing_);
        }
        clear();
        std::lock_guard<std::mutex> lock(mutex_);
        state_ = State::Closed;
        changed_.notify_all();
    }
    void check_open() const {
        if (state_ != State::Open)
            throw std::runtime_error("ProjectClosedError: document session is closed");
    }
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    State state_ = State::Open;
    size_t readers_ = 0, write_depth_ = 0, waiting_writers_ = 0;
    std::map<std::thread::id, size_t> reader_threads_;
    std::thread::id writer_;
    std::function<void()> closing_;
};

} // namespace easydrc::db

#endif // EASYDRC_DB_ACCESS_HPP
