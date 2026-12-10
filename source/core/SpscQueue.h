#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <type_traits>
#include <span>
namespace aion {
template<class T, std::uint32_t N> class SpscQueue {
    static_assert(N >= 2 && (N & (N - 1)) == 0);
    static_assert(std::is_trivially_copyable_v<T>);
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
public:
    // Sole consumer snapshot, useful for bounding a drain to entries already
    // published at a transaction boundary. Later producer pushes stay queued.
    std::uint32_t size() const noexcept {
        const auto r=read.load(std::memory_order_relaxed);
        return (write.load(std::memory_order_acquire)-r)&(N-1);
    }
    // Sole producer only. With no competing producer, the consumer can only
    // increase available room after this check. Used for bounded dual publish.
    bool canPush() const noexcept {
        const auto w=write.load(std::memory_order_relaxed);
        return ((w+1)&(N-1))!=read.load(std::memory_order_acquire);
    }
    // Sole-producer atomic batch publication, useful for a complete preset bank.
    // Reject before writing if there is insufficient room; never publish a prefix.
    bool pushBatch(std::span<const T> batch) noexcept {
        const auto w=write.load(std::memory_order_relaxed),r=read.load(std::memory_order_acquire);
        if(batch.size()>static_cast<std::uint32_t>((r-w-1)&(N-1)))return false;
        auto next=w;
        for(const auto& value:batch){values[next]=value;next=(next+1)&(N-1);}
        write.store(next,std::memory_order_release);return true;
    }
    bool push(const T& value) noexcept {
        const auto w = write.load(std::memory_order_relaxed);
        const auto next = (w + 1) & (N - 1);
        if (next == read.load(std::memory_order_acquire)) return false;
        values[w] = value; write.store(next, std::memory_order_release); return true;
    }
    bool pop(T& value) noexcept {
        const auto r = read.load(std::memory_order_relaxed);
        if (r == write.load(std::memory_order_acquire)) return false;
        value = values[r]; read.store((r + 1) & (N - 1), std::memory_order_release); return true;
    }
    // Sole consumer gate, after acquiring the immutable head and before taking
    // ownership. The predicate must not reenter this queue.
    template<class Ready> bool popIf(T& value,Ready&& ready) noexcept {
        const auto r=read.load(std::memory_order_relaxed);
        if(r==write.load(std::memory_order_acquire)||!ready())return false;
        value=values[r];read.store((r+1)&(N-1),std::memory_order_release);return true;
    }
private:
    std::array<T, N> values{};
    alignas(128) std::atomic<std::uint32_t> write{0};
    alignas(128) std::atomic<std::uint32_t> read{0};
};
}
