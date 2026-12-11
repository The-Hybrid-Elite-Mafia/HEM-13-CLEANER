#pragma once

#include <atomic>
#include <memory>
#include <vector>

namespace hem {

// Lock-free "latest immutable value" cell: one writer thread publishes
// whole new values, any reader thread pins the current one for as long as
// it needs (one audio block).
//
// Reader side (pin / Pin destructor): no heap allocation, no deallocation,
// no mutex. It is a hazard-pointer claim over kMaxReaders atomic slots.
// Writer side (publish): owns every allocation and every delete, so a
// retired value is never freed on a reader thread.
//
// Writers must be serialized by the caller (in this app: the UI thread).
template <class T>
class SnapshotCell {
public:
    // Concurrent pins allowed at once. The app uses at most three: the
    // live audio callback, an offline bounce, and a UI-thread read.
    static constexpr int kMaxReaders = 8;

    class Pin {
    public:
        Pin() = default;
        Pin(const Pin&)            = delete;
        Pin& operator=(const Pin&) = delete;
        Pin(Pin&& o) noexcept : slot_(o.slot_), ptr_(o.ptr_) {
            o.slot_ = nullptr;
            o.ptr_  = nullptr;
        }
        Pin& operator=(Pin&& o) noexcept {
            if (this != &o) {
                release();
                slot_   = o.slot_;
                ptr_    = o.ptr_;
                o.slot_ = nullptr;
                o.ptr_  = nullptr;
            }
            return *this;
        }
        ~Pin() { release(); }

        const T* get()        const noexcept { return ptr_; }
        const T& operator*()  const noexcept { return *ptr_; }
        const T* operator->() const noexcept { return ptr_; }

    private:
        friend class SnapshotCell;
        Pin(std::atomic<const T*>* slot, const T* p) noexcept
            : slot_(slot), ptr_(p) {}
        void release() noexcept {
            if (slot_) slot_->store(nullptr, std::memory_order_release);
            slot_ = nullptr;
            ptr_  = nullptr;
        }
        std::atomic<const T*>* slot_ = nullptr;
        const T*               ptr_  = nullptr;
    };

    SnapshotCell() : current_(new T()) {
        for (auto& h : hazard_) h.store(nullptr, std::memory_order_relaxed);
    }
    ~SnapshotCell() {
        delete current_.load(std::memory_order_relaxed);
        for (const T* r : retired_) delete r;
    }
    SnapshotCell(const SnapshotCell&)            = delete;
    SnapshotCell& operator=(const SnapshotCell&) = delete;

    // Reader: claim a hazard slot for the current value. The value stays
    // alive and unchanged until the returned Pin is destroyed.
    Pin pin() const noexcept {
        for (;;) {
            const T* p = current_.load(std::memory_order_seq_cst);
            for (auto& h : hazard_) {
                const T* expected = nullptr;
                if (!h.compare_exchange_strong(expected, p,
                                               std::memory_order_seq_cst))
                    continue;
                // Re-validate: if the writer swapped between our load and
                // our claim, the claim may point at a value already freed.
                if (current_.load(std::memory_order_seq_cst) == p)
                    return Pin(&h, p);
                h.store(nullptr, std::memory_order_release);
                break;
            }
        }
    }

    // Writer: make `next` the current value. The previous value is freed
    // here, on the writer thread, once no reader has it pinned.
    void publish(std::unique_ptr<const T> next) {
        const T* old = current_.exchange(next.release(),
                                         std::memory_order_seq_cst);
        retired_.push_back(old);
        reclaim();
    }

    // Writer: free every retired value no reader has pinned any more, without
    // publishing anything new.
    void collect() { reclaim(); }

    // Writer: number of retired values still waiting for a reader to let go.
    std::size_t retiredCount() const noexcept { return retired_.size(); }

    static constexpr bool kReaderIsLockFree =
        std::atomic<const T*>::is_always_lock_free;

private:
    bool pinned(const T* p) const noexcept {
        for (const auto& h : hazard_)
            if (h.load(std::memory_order_seq_cst) == p) return true;
        return false;
    }
    void reclaim() {
        std::size_t keep = 0;
        for (std::size_t i = 0; i < retired_.size(); ++i) {
            if (pinned(retired_[i])) retired_[keep++] = retired_[i];
            else                     delete retired_[i];
        }
        retired_.resize(keep);
    }

    std::atomic<const T*>         current_;
    mutable std::atomic<const T*> hazard_[kMaxReaders];
    std::vector<const T*>         retired_;   // writer thread only
};

} // namespace hem
