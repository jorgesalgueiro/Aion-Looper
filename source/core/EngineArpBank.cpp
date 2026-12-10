// SPDX-License-Identifier: AGPL-3.0-only
#include "Engine.h"
namespace aion {
bool Engine::enqueueLoopFxTransaction(unsigned track,const LoopFxSettings& settings,std::uint32_t request,const EngineView& observed) noexcept {
 if(track>=LoopBank::trackCount||!request||!observed.generation||observed.generation!=generation()||!includesLoopTrack(loopFxReadyMask.load(std::memory_order_acquire),track))return false;
 if(!validEqSettings(settings.eq)||!validCompressorSettings(settings.compressor)||!validSignalChain(settings.chain,admittedAfxLetterMask.load(std::memory_order_acquire))||!validDriveBank(settings.drives)||
    !validDelaySettings(settings.delay)||!validReverbSettings(settings.reverb)||!validDuskSettings(settings.dusk)||!validZigZSettings(settings.zigZ)||!validGrizSettings(settings.griz)||!validArpRenderSettings(settings.arp))return false;
 const auto& view=observed.tracks[track];if(request==UINT32_MAX)return false;
 ArpBankRequest r;r.requestId=request;r.generation=observed.generation;r.trackMask=singleLoopTrack(track);r.restoreEffects=true;
 r.settings[track]=settings.arp;r.clearEpochs[track]=view.clearEpoch;r.settingsRevisions[track]=view.arpSettingsRevision;
 auto& fx=r.effects;fx.equalizers[track]=settings.eq;fx.compressors[track]=settings.compressor;fx.chains[track]=settings.chain;fx.drives[track]=settings.drives;
 fx.delays[track]=settings.delay;fx.delayRevisions[track]=view.delaySettingsRevision;fx.restoreDelays=true;
 fx.reverbs[track]=settings.reverb;fx.reverbRevisions[track]=view.reverbSettingsRevision;fx.restoreReverbs=true;
 fx.dusks[track]=settings.dusk;fx.duskRevisions[track]=view.duskSettingsRevision;fx.restoreDusks=true;
 fx.zigZs[track]=settings.zigZ;fx.zigZRevisions[track]=view.zigZSettingsRevision;fx.restoreZigZs=true;
 fx.grizs[track]=settings.griz;fx.grizRevisions[track]=view.grizSettingsRevision;fx.restoreGrizs=true;
 fx.restoreMask=r.trackMask;fx.scalarFence=true;fx.scalarSerials[track]=view.fxScalarSerial;
 if(!enqueueArpBank(r))return false;
 // Retire only shape gestures observed BEFORE this accepted preset, retaining
 // newer queued MIDI even when it races with message-side publication.
 const auto prior=reverbPresetFences[track].load(std::memory_order_relaxed);
 reverbPresetFences[track].store(std::max(prior,view.fxScalarSerial),std::memory_order_release);
 return true;
}
bool Engine::enqueueArpBank(ArpBankRequest request) noexcept {
 if(outstandingArpBank||!request.requestId||!request.generation||request.generation!=generation()||!validLoopTrackMask(request.trackMask))return false;
 if(request.tempoOnly&&request.trackMask!=allLoopTracks)return false;
 if((request.tempoOnly&&request.restoreEffects)||(request.restoreEffects&&!loops.validEffectsBank(request.effects,request.trackMask)))return false;
 const bool delays=request.restoreEffects&&request.effects.restoreDelays;
 if(delays){if(outstandingDelayBank)return false;for(unsigned id=0;id<LoopBank::trackCount;++id)if(includesLoopTrack(request.trackMask,id)&&outstandingDelay[id])return false;}
 const bool reverbs=request.restoreEffects&&request.effects.restoreReverbs;
 if(reverbs){if(outstandingReverbBank)return false;for(unsigned id=0;id<LoopBank::trackCount;++id)if(includesLoopTrack(request.trackMask,id)&&outstandingReverb[id])return false;}
 for(unsigned id=0;id<LoopBank::trackCount;++id)if(includesLoopTrack(request.trackMask,id)&&(outstandingArp[id]||!validArpRenderSettings(request.settings[id])))return false;
 request.cancellation=arpBankCancellation.load(std::memory_order_acquire);
 coordinatedTransactionMask.store(request.trackMask|(request.restoreEffects&&request.effects.scalarFence?loopFxTransactionFlag:0),std::memory_order_release);
 coordinatedDelayBank.store(delays,std::memory_order_release);
 coordinatedReverbBank.store(reverbs,std::memory_order_release);
 coordinatedDuskBank.store(request.restoreEffects&&request.effects.restoreDusks,std::memory_order_release);
 coordinatedZigZBank.store(request.restoreEffects&&request.effects.restoreZigZs,std::memory_order_release);
 coordinatedGrizBank.store(request.restoreEffects&&request.effects.restoreGrizs,std::memory_order_release);
 if(!arpBankRequests->push(request)){coordinatedTransactionMask.store(0,std::memory_order_release);coordinatedGrizBank.store(false,std::memory_order_release);coordinatedZigZBank.store(false,std::memory_order_release);coordinatedDuskBank.store(false,std::memory_order_release);coordinatedDelayBank.store(false,std::memory_order_release);coordinatedReverbBank.store(false,std::memory_order_release);return false;}
 outstandingArpBank=true;return true;
}
bool Engine::popProjectArpBank(ArpBankResult& result) noexcept {
 if(!projectArpBankResults->pop(result))return false;
 outstandingArpBank=false;projectBankPreparedFlag.store(false,std::memory_order_release);coordinatedTransactionMask.store(0,std::memory_order_release);coordinatedGrizBank.store(false,std::memory_order_release);coordinatedZigZBank.store(false,std::memory_order_release);coordinatedDuskBank.store(false,std::memory_order_release);coordinatedDelayBank.store(false,std::memory_order_release);coordinatedReverbBank.store(false,std::memory_order_release);return true;
}
bool Engine::popArpBank(ArpBankResult& result) noexcept {
 if(!arpBankResults->pop(result))return false;
 outstandingArpBank=false;projectBankPreparedFlag.store(false,std::memory_order_release);coordinatedTransactionMask.store(0,std::memory_order_release);coordinatedGrizBank.store(false,std::memory_order_release);coordinatedZigZBank.store(false,std::memory_order_release);coordinatedDuskBank.store(false,std::memory_order_release);coordinatedDelayBank.store(false,std::memory_order_release);coordinatedReverbBank.store(false,std::memory_order_release);return true;
}
void Engine::cancelArpBank(unsigned track) noexcept {if(track==LoopBank::trackCount||transactionOwnsTrack(track))arpBankCancellation.fetch_add(1,std::memory_order_release);}
void Engine::supersedeLoopFxEdit(unsigned track) noexcept {
 const auto state=coordinatedTransactionMask.load(std::memory_order_acquire);
 if(includesLoopTrack(state,track)&&(state&loopFxTransactionFlag))cancelArpBank(track);
}
void Engine::finishArpBank(ArpPreparationStatus status) noexcept {
 // Exactly one admitted transaction owns the sole result slot until read.
 // No new bank or per-track preparation can be admitted in that interval.
 // Retain the terminal result if that invariant is ever violated; never spin.
 if(!pendingArpBank.finished){
  const auto& r=pendingArpBank.request;
  auto& completion=pendingArpBank.completion;completion.requestId=r.requestId;completion.generation=r.generation;completion.status=status;
  completion.callbackSerial=activeCallbackSerial;
  completion.includesDelays=r.restoreEffects&&r.effects.restoreDelays;
  completion.includesReverbs=r.restoreEffects&&r.effects.restoreReverbs;
  completion.includesDusks=r.restoreEffects&&r.effects.restoreDusks;
  completion.includesZigZs=r.restoreEffects&&r.effects.restoreZigZs;
  completion.includesGrizs=r.restoreEffects&&r.effects.restoreGrizs;
  completion.trackMask=r.trackMask;for(unsigned id=0;id<LoopBank::trackCount;++id)if(includesLoopTrack(r.trackMask,id))completion.scalarSerials[id]=loops.fxSerial(id);
  for(unsigned id=0;id<LoopBank::trackCount;++id)completion.duskSettingsRevisions[id]=loops.trackView(id).duskSettingsRevision;
  for(unsigned id=0;id<LoopBank::trackCount;++id)completion.zigZSettingsRevisions[id]=loops.trackView(id).zigZSettingsRevision;
  for(unsigned id=0;id<LoopBank::trackCount;++id)completion.grizSettingsRevisions[id]=loops.trackView(id).grizSettingsRevision;
  for(unsigned id=0;id<LoopBank::trackCount;++id){const auto view=loops.trackView(id);completion.clearEpochs[id]=view.clearEpoch;completion.settingsRevisions[id]=view.arpSettingsRevision;completion.delaySettingsRevisions[id]=view.delaySettingsRevision;completion.reverbSettingsRevisions[id]=view.reverbSettingsRevision;}
  pendingArpBank.finished=true;pendingArpBank.status=status;
 }
 const bool project=pendingArpBank.request.deferCommit;
 const bool pushed=project?projectArpBankResults->push(pendingArpBank.completion)
                          :arpBankResults->push(pendingArpBank.completion);
 if(pushed)pendingArpBank={};
}
void Engine::cancelStaleArpBank() noexcept {
 if(!pendingArpBank.active)return;
 if(pendingArpBank.finished){finishArpBank(pendingArpBank.status);return;}
 const auto& r=pendingArpBank.request;
 bool stale=r.generation!=generation()||r.cancellation!=arpBankCancellation.load(std::memory_order_acquire);
 for(unsigned id=0;id<LoopBank::trackCount;++id)if(includesLoopTrack(r.trackMask,id)){const auto info=loops.trackView(id);stale|=r.clearEpochs[id]!=info.clearEpoch||r.settingsRevisions[id]!=info.arpSettingsRevision;}
 if(r.restoreEffects&&r.effects.restoreDelays)for(unsigned id=0;id<LoopBank::trackCount;++id)if(includesLoopTrack(r.trackMask,id))stale|=r.effects.delayRevisions[id]!=loops.trackView(id).delaySettingsRevision;
 if(r.restoreEffects&&r.effects.restoreReverbs)for(unsigned id=0;id<LoopBank::trackCount;++id)if(includesLoopTrack(r.trackMask,id))stale|=r.effects.reverbRevisions[id]!=loops.trackView(id).reverbSettingsRevision;
 if(r.restoreEffects&&r.effects.restoreDusks)for(unsigned id=0;id<LoopBank::trackCount;++id)if(includesLoopTrack(r.trackMask,id))stale|=r.effects.duskRevisions[id]!=loops.trackView(id).duskSettingsRevision;
 if(r.restoreEffects&&r.effects.restoreZigZs)for(unsigned id=0;id<LoopBank::trackCount;++id)if(includesLoopTrack(r.trackMask,id))stale|=r.effects.zigZRevisions[id]!=loops.trackView(id).zigZSettingsRevision;
 if(r.restoreEffects&&r.effects.restoreGrizs)for(unsigned id=0;id<LoopBank::trackCount;++id)if(includesLoopTrack(r.trackMask,id))stale|=r.effects.grizRevisions[id]!=loops.trackView(id).grizSettingsRevision;
 if(r.restoreEffects&&r.effects.scalarFence)for(unsigned id=0;id<LoopBank::trackCount;++id)if(includesLoopTrack(r.trackMask,id))stale|=r.effects.scalarSerials[id]!=loops.fxSerial(id);
 if(stale){loops.cancelArpBank();finishArpBank(ArpPreparationStatus::cancelled);}
}
void Engine::serviceArpBank() noexcept {
 // Publish exact audio-owned readiness for the one deferred project bank. This
 // is diagnostics/sequencing only; the install boundary revalidates the request.
 projectBankPreparedFlag.store(pendingArpBank.active&&pendingArpBank.request.deferCommit
     &&loops.projectBankReady(pendingArpBank.request.requestId),std::memory_order_release);
 if(pendingArpBank.active&&!pendingArpBank.finished&&pendingArpBank.started){
  const auto result=loops.arpBankResult();
  if(result.request==pendingArpBank.request.requestId&&result.status!=LoopBank::ArpBankStatus::pending){
   finishArpBank(result.status==LoopBank::ArpBankStatus::ready?ArpPreparationStatus::ready:
                 result.status==LoopBank::ArpBankStatus::failed?ArpPreparationStatus::failed:ArpPreparationStatus::cancelled);
  }
 }
 ArpBankRequest r;
 if(!arpBankRequests->pop(r))return;
 pendingArpBank={r,true,false};
 if(r.generation!=generation()||r.cancellation!=arpBankCancellation.load(std::memory_order_acquire)){finishArpBank(ArpPreparationStatus::cancelled);return;}
 for(unsigned id=0;id<LoopBank::trackCount;++id)if(includesLoopTrack(r.trackMask,id)){const auto info=loops.trackView(id);
  if(r.clearEpochs[id]!=info.clearEpoch||r.settingsRevisions[id]!=info.arpSettingsRevision||r.settingsRevisions[id]==UINT64_MAX){finishArpBank(ArpPreparationStatus::stale);return;}
  if(r.restoreEffects&&r.effects.restoreDelays&&r.effects.delayRevisions[id]!=info.delaySettingsRevision){finishArpBank(ArpPreparationStatus::stale);return;}
  if(r.restoreEffects&&r.effects.restoreReverbs&&r.effects.reverbRevisions[id]!=info.reverbSettingsRevision){finishArpBank(ArpPreparationStatus::stale);return;}
  if(r.restoreEffects&&r.effects.restoreDusks&&r.effects.duskRevisions[id]!=info.duskSettingsRevision){finishArpBank(ArpPreparationStatus::stale);return;}
  if(r.restoreEffects&&r.effects.restoreZigZs&&r.effects.zigZRevisions[id]!=info.zigZSettingsRevision){finishArpBank(ArpPreparationStatus::stale);return;}
  if(r.restoreEffects&&r.effects.restoreGrizs&&r.effects.grizRevisions[id]!=info.grizSettingsRevision){finishArpBank(ArpPreparationStatus::stale);return;}
  if(r.restoreEffects&&r.effects.scalarFence&&r.effects.scalarSerials[id]!=loops.fxSerial(id)){finishArpBank(ArpPreparationStatus::stale);return;}
 }
 if(r.tempoOnly){finishArpBank(loops.applyArpTempoBank(r.settings,r.clearEpochs,r.settingsRevisions,r.requestId)?ArpPreparationStatus::ready:ArpPreparationStatus::stale);return;}
 if(!loops.requestArpBank(r.settings,r.clearEpochs,r.settingsRevisions,r.requestId,r.restoreEffects?&r.effects:nullptr,r.trackMask,r.deferCommit)){finishArpBank(ArpPreparationStatus::busy);return;}
 pendingArpBank.started=true;
 // An all-off non-deferred bank requires no worker allocation and may already
 // have adopted inside requestArpBank. A deferred bank stays pending until the
 // project install boundary commits it.
 const auto completed=loops.arpBankResult();
 if(completed.request==r.requestId&&completed.status==LoopBank::ArpBankStatus::ready)finishArpBank(ArpPreparationStatus::ready);
}
void Engine::cancelQueuedArpBank() noexcept {
 ArpBankRequest request;
 if(arpBankRequests->pop(request)){pendingArpBank={request,true,false};finishArpBank(ArpPreparationStatus::cancelled);}
}
}
