// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Engine.h"
namespace aion {
struct ArpOwnedSettings {
 ArpSettings controls{};
 double bpm=120;
 std::uint32_t seed=123456789; // Explicit known-session identity, not a product random policy.
 bool fresh=false; // Product-only first-enable policy; legacy/core fixtures stay explicit.
 bool operator==(const ArpOwnedSettings&) const noexcept=default;
};
struct ArpOwnedTrack {
 // Last confirmed original values. Check owner.bound() before treating this as
 // current audio after a generation change or an unexplained external edit.
 ArpOwnedSettings committed{};
 std::uint64_t clearEpoch=0,revision=0;
 std::uint32_t requestId=0;
 ArpPreparationStatus status=ArpPreparationStatus::ready;
 bool pending=false;
};
// Internal sole message-owner adapter, not a new audio engine or state importer.
// Own all Arp request/result traffic for this Engine; do not mix other receipt
// consumers. Host restore must use the external non-audio owner lock/intent path.
// No methods may run on audio. Product GUI/CLI/state binding remains separate.
class ArpSettingsOwner {
public:
 using Bank=std::array<ArpOwnedSettings,LoopBank::trackCount>;
 explicit ArpSettingsOwner(Engine& backend,bool looseNewInstances=false) noexcept:engine(backend),organicNewInstances(looseNewInstances){for(auto& r:records)r.committed.fresh=looseNewInstances;}
 // Bind ONLY known original values, never infer doubles/preset names from raw
 // Float32 render targets. Reject the complete bind on mismatch or pending work.
 bool bind(const EngineView&,const Bank& known=Bank{}) noexcept;
 void service(const EngineView&) noexcept;
 bool set(unsigned track,unsigned parameter,double value,double bpm,std::uint32_t request,std::uint64_t frame=0) noexcept;
 bool preset(unsigned track,unsigned preset,double bpm,std::uint32_t request,std::uint64_t frame=0) noexcept;
 bool enable(unsigned track,bool enabled,double bpm,std::uint32_t request,std::uint64_t frame=0) noexcept;
 bool voice(unsigned track,ArpVoicing,std::uint32_t request,std::uint64_t frame=0) noexcept;
 const ArpOwnedSettings* intent(unsigned id) const noexcept {if(id>=records.size())return nullptr;if(bank.active&&includesLoopTrack(bank.mask,id))return &bank.candidate[id];return records[id].pending?&pending[id].candidate:&records[id].committed;}
 // Internal restore: prepare all Arp graphs, optionally stage Q/C/user chains,
 // commit original Arp settings on the exact receipt. Product state binding and
 // the legacy importer are separate; this method never parses session files.
 bool restore(const Bank&,std::uint32_t request,const LoopBank::EffectsBank* effects=nullptr) noexcept;
 // D2b31-1: adopt controls already installed by the one project audio boundary.
 // Compiles each known original and rejects the whole call before mutation if
 // any row is invalid; no request or resource is created.
 bool adoptCommitted(const Bank&,const LoopBank::ArpEpochs& clearEpochs,
                     const LoopBank::ArpEpochs& revisions) noexcept;
 // One selected member through the audited Engine full-FX transaction. The
 // published view and original candidate are required; never reconstruct from
 // render floats. All nonmembers retain their pending/committed ownership.
 bool restoreTrack(const EngineView&,unsigned track,const ArpOwnedSettings&,const LoopFxSettings&,std::uint32_t request) noexcept;
 bool tempo(double bpm,std::uint32_t request) noexcept; // Immediate BPM on enabled graphs only; preserves originals/presets.
 bool restoring() const noexcept{return bank.active;}
 bool tempoPending() const noexcept{return bank.active&&bank.tempoOnly;}
 ArpPreparationStatus restoreStatus() const noexcept{return bankStatus;}
 const ArpBankResult& restoreReceipt() const noexcept{return bankReceipt;}
 void cancel(unsigned track=LoopBank::trackCount) noexcept;
 bool bound() const noexcept{return attached&&generation==engine.generation();}
 const ArpOwnedTrack* track(unsigned id) const noexcept{return id<records.size()?&records[id]:nullptr;}
private:
 struct Pending {ArpOwnedSettings candidate{};std::uint64_t transaction=0,epoch=0,revision=0;std::uint32_t generation=0,request=0;bool invalidated=false;};
 bool submit(unsigned,const ArpOwnedSettings&,std::uint32_t mask,bool preset,bool prepare,std::uint32_t request,std::uint64_t frame) noexcept;
 void serviceBank() noexcept;
 Engine& engine;
 std::array<ArpOwnedTrack,LoopBank::trackCount> records{};
 std::array<Pending,LoopBank::trackCount> pending{};
 struct PendingBank {
  Bank candidate{};
  LoopBank::ArpEpochs epochs{},revisions{};
  std::uint32_t generation=0,request=0;
  bool active=false,tempoOnly=false;LoopTrackMask mask=allLoopTracks;
 } bank{};
 ArpPreparationStatus bankStatus=ArpPreparationStatus::ready;
 ArpBankResult bankReceipt{}; // Immutable terminal evidence for the enclosing FX owner.
 std::uint32_t generation=0;
 bool attached=false;
 bool organicNewInstances=false;
};
}
