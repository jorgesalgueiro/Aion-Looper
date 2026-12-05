// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Test-host evidence only. Message owns admission/publication; audio owns writes.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace aion::test {
class RenderedOutputCapture {
public:
    struct Start {std::uint32_t serial=0,generation=0;std::uint64_t frame=0;std::uint64_t callbackSerial=0;};
    struct Result {Start start{};std::size_t frames=0;bool truncated=false,discontinuous=false;};
    explicit RenderedOutputCapture(std::size_t capacityFrames):samples(capacityFrames*2) {}
    bool requestStart(std::uint32_t serial) noexcept {
        if(!serial||samples.empty())return false;
        auto expected=State::idle;
        if(!state.compare_exchange_strong(expected,State::preparing,std::memory_order_acq_rel))return false;
        pendingSerial=serial;stop.store(false,std::memory_order_relaxed);
        state.store(State::pending,std::memory_order_release);return true;
    }
    void requestStop() noexcept {stop.store(true,std::memory_order_release);}
    // Called after the real processor callback, using its own clock stamp. The
    // optional audio callback serial lets a test map an engine callback receipt to
    // this capture's frame timeline without reading mutable audio state.
    void append(const float* left,const float* right,std::size_t count,
                std::uint64_t frame,std::uint32_t generation,
                std::uint64_t callbackSerial=0) noexcept {
        if(!count)return;
        auto current=state.load(std::memory_order_acquire);
        if(current==State::pending){
            result={{pendingSerial,generation,frame,callbackSerial},0,false,false};
            state.store(State::capturing,std::memory_order_release);current=State::capturing;
        }
        if(current!=State::capturing)return;
        if(result.start.generation!=generation||frame!=result.start.frame+result.frames){
            result.discontinuous=true;state.store(State::complete,std::memory_order_release);return;
        }
        const auto copied=std::min(count,samples.size()/2-result.frames);
        for(std::size_t i=0;i<copied;++i){
            samples[(result.frames+i)*2]=left[i];samples[(result.frames+i)*2+1]=right[i];
        }
        result.frames+=copied;
        const bool stopped=stop.load(std::memory_order_acquire);
        if(copied<count||result.frames==samples.size()/2||stopped){
            result.truncated=copied<count||(!stopped&&result.frames==samples.size()/2);
            state.store(State::complete,std::memory_order_release);
        }
    }
    std::optional<Start> started() const noexcept {
        const auto current=state.load(std::memory_order_acquire);
        if(current==State::capturing||current==State::complete)return result.start;
        return {};
    }
    std::optional<Result> completed() const noexcept {
        if(state.load(std::memory_order_acquire)==State::complete)return result;
        return {};
    }
    std::span<const float> data() const noexcept {
        if(state.load(std::memory_order_acquire)==State::complete)return {samples.data(),result.frames*2};
        return {};
    }
    // Publication/file writing must finish before this releases the buffer.
    bool release() noexcept {
        auto expected=State::complete;
        return state.compare_exchange_strong(expected,State::idle,std::memory_order_acq_rel);
    }
private:
    enum class State:std::uint8_t {idle,preparing,pending,capturing,complete};
    static_assert(std::atomic<State>::is_always_lock_free);
    static_assert(std::atomic<bool>::is_always_lock_free);
    std::vector<float> samples;
    std::atomic<State> state{State::idle};
    std::atomic<bool> stop{false};
    std::uint32_t pendingSerial=0;
    Result result{};
};
}
