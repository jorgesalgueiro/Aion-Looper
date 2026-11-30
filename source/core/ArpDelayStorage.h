// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "ArpDelayGraph.h"
#include "ArpRenderSettings.h"
#include "LoopTrackMask.h"
#include <atomic>
#include <memory>
#include <optional>

namespace aion {
// One audio owner and the EXISTING LoopBank worker. No extra thread or message
// owner may call these methods. Graph pointers are audio-local, borrowed only
// until the next poll/clear/prepare; never put them in UI/state snapshots.
class ArpDelayStorage {
public:
 static constexpr unsigned trackCount=20,capacity=trackCount*2;
 static_assert(trackCount==loopTrackMaskCount);
 struct View {bool active=false,pending=false,failed=false;std::uint64_t installation=0;};
 using Bank=std::array<ArpRenderSettings,trackCount>;
 struct Completion {std::uint32_t installed=0,failed=0;bool bankInstalled=false,bankFailed=false;};
 ArpDelayStorage();
 ArpDelayStorage(const ArpDelayStorage&)=delete;
 ArpDelayStorage& operator=(const ArpDelayStorage&)=delete;
 // STOPPED owner only: both audio and worker must be quiescent. Invalid rates
 // preserve the entire previous bank. Destruction/reprepare never run on audio.
 bool prepareStopped(double sampleRate) noexcept;
 void releaseStopped() noexcept;
 // Audio only. At most one pending request per track. Rejection is atomic;
 // callers must cancel explicitly before replacing a pending request.
 bool request(unsigned track,const ArpModValues&,std::uint32_t seed,ArpVoicing=ArpVoicing::original) noexcept;
 // One all-or-nothing selected set. Nonmember individual work is independent.
 // Admission reserves all selected slots before publishing any worker work;
 // omitted mask retains the legacy full-bank behavior.
 bool requestBank(const Bank&,LoopTrackMask tracks=allLoopTracks) noexcept;
 bool readyForTrack(unsigned track) const noexcept;
 enum class BankStatus {none,pending,ready,failed};
 BankStatus bankStatus() const noexcept;
 bool prepareBankCommit(std::uint64_t firstFrame) noexcept;
 void commitBank() noexcept; // Same audio owner, immediately after successful prepare.
 void cancelBank() noexcept;
 void cancel(unsigned track) noexcept; // preserve active PCM/tails/automation
 void clear(unsigned track) noexcept; // cancel + retire, no destruction
 void clearAll() noexcept;
 Completion poll(std::uint64_t firstFrame,bool deferBank=false) noexcept;
 ArpDelayGraph* graph(unsigned track) noexcept;
 View view(unsigned track) const noexcept;
 // Sole worker only: reclaim retired owners, then prepare at most one request.
 // The fixed slot bound also bounds retirement; no dropped/leaked overflow.
 void serviceWorker() noexcept;
private:
 enum class Phase : unsigned {free,queued,preparing,ready,failed,active,retired};
 static_assert(std::atomic<Phase>::is_always_lock_free);
 static_assert(std::atomic<bool>::is_always_lock_free);
 struct Slot {
  std::atomic<Phase> phase{Phase::free};
  std::atomic<bool> cancelled{false};
  unsigned track=0;
  bool bankMember=false; // immutable between queued publication and retirement
  std::uint32_t seed=0;
  ArpVoicing voicing=ArpVoicing::original;
  ArpModValues values{};
  std::optional<ArpDelayGraph> graph; // constructed/destroyed ONLY off audio
 };
 std::unique_ptr<std::array<Slot,capacity>> slots;
 std::array<Slot*,trackCount> active{},pending{}; // audio owner only
 std::array<Slot*,trackCount> bankSlots{};
 bool bankActive=false;
 LoopTrackMask bankTracks=0;
 bool bankPrepared=false;
 void pollBank(std::uint64_t firstFrame,Completion&) noexcept;
 std::array<bool,trackCount> failed{};
 std::array<std::uint64_t,trackCount> installations{}; // audio-only actual-adoption serial
 unsigned outstanding=0,workerCursor=0;
 double rate=0; // immutable while worker/audio run
};
}
