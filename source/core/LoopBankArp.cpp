// SPDX-License-Identifier: AGPL-3.0-only
#include "LoopBank.h"
#include "ArpSettings.h"
#include <limits>
namespace aion {
bool LoopBank::validEffectsBank(const EffectsBank& bank,LoopTrackMask mask) noexcept {
 if(!validLoopTrackMask(mask))return false;
 // Registered file-defined letters are valid routing: the bank validator must
 // not treat the built-in catalog as the only possible chain alphabet.
 const auto letters=afxLetterMaskValue();
 for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(mask,id)&&(!validEqSettings(bank.equalizers[id])||!validCompressorSettings(bank.compressors[id])||!validSignalChain(bank.chains[id],letters)||!validDriveBank(bank.drives[id])))return false;
 if(bank.restoreDelays)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(mask,id)&&(!validDelaySettings(bank.delays[id])||bank.delayRevisions[id]==UINT64_MAX))return false;
 if(bank.restoreReverbs)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(mask,id)&&(!validReverbSettings(bank.reverbs[id])||bank.reverbRevisions[id]==UINT64_MAX))return false;
 if(bank.restoreDusks)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(mask,id)&&(!validDuskSettings(bank.dusks[id])||bank.duskRevisions[id]==UINT64_MAX))return false;
 if(bank.restoreZigZs)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(mask,id)&&(!validZigZSettings(bank.zigZs[id])||bank.zigZRevisions[id]==UINT64_MAX))return false;
 if(bank.restoreGrizs)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(mask,id)&&(!validGrizSettings(bank.grizs[id])||bank.grizRevisions[id]==UINT64_MAX))return false;
 return true;
}
bool LoopBank::applyArpTempoBank(const ArpBank& settings,const ArpEpochs& epochs,const ArpEpochs& revisions,std::uint32_t request) noexcept {
 if(!request||pendingArpBank.active)return false;
 for(unsigned id=0;id<trackCount;++id){const auto& old=tracks[id].info;const auto& next=settings[id];
  if(pendingArpSettings[id].active||epochs[id]!=tracks[id].clearEpoch||revisions[id]!=old.arpSettingsRevision||revisions[id]==UINT64_MAX||!validArpRenderSettings(next))return false;
  if(next.enabled!=old.arp.enabled||next.seed!=old.arp.seed||next.voicing!=old.arp.voicing)return false;
  for(unsigned p=0;p<12;++p)if((p!=6||!old.arp.enabled)&&next.values[p]!=old.arp.values[p])return false;
  if(old.arp.enabled){auto* graph=arpStorage->graph(id);if(!graph||graph->position()==UINT64_MAX)return false;}
 }
 // All graphs/lanes are validated before the first write. These fixed twenty
 // setters cannot fail now; keep STAY, tails, oscillator and storage ownership.
 for(unsigned id=0;id<trackCount;++id){auto& info=tracks[id].info;
  if(info.arp.enabled)(void)arpStorage->graph(id)->setBpmImmediate(settings[id].values[6]);
  info.arp=settings[id];info.arpRequest=request;++info.arpSettingsRevision;
 }
 return true;
}
bool LoopBank::requestArpBank(const ArpBank& settings,const ArpEpochs& epochs,const ArpEpochs& revisions,std::uint32_t request,const EffectsBank* effects,LoopTrackMask tracksMask) noexcept {
 if(!request||pendingArpBank.active||!validLoopTrackMask(tracksMask))return false;
 if(effects&&!validEffectsBank(*effects,tracksMask))return false;
 for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(tracksMask,id)&&(pendingArpSettings[id].active||epochs[id]!=tracks[id].clearEpoch||
    revisions[id]!=tracks[id].info.arpSettingsRevision||revisions[id]==UINT64_MAX))return false;
 const bool delays=effects&&effects->restoreDelays;
 const bool reverbs=effects&&effects->restoreReverbs;
 if(effects&&effects->restoreDusks)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(tracksMask,id))
  if(effects->duskRevisions[id]!=tracks[id].info.duskSettingsRevision||(*dusks)[id].sampleRate()!=rate)return false;
 if(effects&&effects->restoreZigZs)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(tracksMask,id))
  if(effects->zigZRevisions[id]!=tracks[id].info.zigZSettingsRevision||(*zigzs)[id].sampleRate()!=rate)return false;
 if(effects&&effects->restoreGrizs)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(tracksMask,id))
  if(effects->grizRevisions[id]!=tracks[id].info.grizSettingsRevision||(*grizs)[id].sampleRate()!=rate)return false;
 if(effects&&effects->scalarFence)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(tracksMask,id)&&effects->scalarSerials[id]!=fxSerials[id])return false;
 if(delays){
  if(pendingDelayBank->active)return false;
  for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(tracksMask,id)&&(pendingDelays[id].active||effects->delayRevisions[id]!=tracks[id].info.delaySettingsRevision))return false;
  if(!delayStorage->canRequestBank(effects->delays,sync.settings.bpm,tracksMask))return false;
 }
 if(reverbs){
  if(pendingReverbBank->active)return false;
  for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(tracksMask,id)&&(pendingReverbs[id].active||effects->reverbRevisions[id]!=tracks[id].info.reverbSettingsRevision))return false;
  if(!reverbStorage->canRequestBank(effects->reverbs,tracksMask))return false;
 }
 if(!arpStorage->requestBank(settings,tracksMask))return false;
 if(delays&&!delayStorage->requestBank(effects->delays,sync.settings.bpm,tracksMask)){arpStorage->cancelBank();return false;}
 if(reverbs&&!reverbStorage->requestBank(effects->reverbs,tracksMask)){arpStorage->cancelBank();if(delays)delayStorage->cancelBank();return false;}
 pendingArpBank={settings,epochs,revisions,request,true};pendingArpBank.trackMask=tracksMask;
 if(effects){pendingArpBank.effects=*effects;pendingArpBank.restoreEffects=true;}
 bankArpResult={request,ArpBankStatus::pending};
 bool allOff=true;for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(tracksMask,id))allOff&=!settings[id].enabled;
 if(allOff)pollArps(); // No allocations/worker wait; preserve one-callback inactive state loads.
 return true;
}
void LoopBank::cancelArpBank(unsigned track) noexcept {
 if(!pendingArpBank.active||(track!=trackCount&&!includesLoopTrack(pendingArpBank.trackMask,track)))return;
 if(pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreDelays)delayStorage->cancelBank();
 if(pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreReverbs)reverbStorage->cancelBank();
 arpStorage->cancelBank();bankArpResult={pendingArpBank.request,ArpBankStatus::cancelled};pendingArpBank={};
}
bool LoopBank::requestArpStorage(unsigned id,const ArpModValues& values,std::uint32_t seed,std::uint64_t epoch,
                                bool activate,std::uint64_t revision,std::uint32_t request,ArpVoicing voicing) noexcept {
 if(id>=trackCount||epoch!=tracks[id].clearEpoch)return false;
 const auto& info=tracks[id].info;
 if(activate){
  if(!request||revision!=info.arpSettingsRevision||revision==UINT64_MAX)return false;
 }else if(info.arp.enabled)return false; // Raw diagnostics cannot replace a live owner.
 if(!arpStorage->request(id,values,seed,voicing))return false;
 pendingArpSettings[id]=activate?PendingArpSettings{{values,seed,true,voicing},revision,epoch,request,true}:PendingArpSettings{};
 return true;
}
void LoopBank::pollArps() noexcept {
 // Invalidate before storage can retire the old graph. This also protects direct
 // LoopBank clients; Engine cancellation adds its independent message revision.
 for(unsigned id=0;id<trackCount;++id){
  if(pendingArpBank.active&&includesLoopTrack(pendingArpBank.trackMask,id)&&(pendingArpBank.epochs[id]!=tracks[id].clearEpoch||pendingArpBank.revisions[id]!=tracks[id].info.arpSettingsRevision))cancelArpBank();
  if(pendingArpBank.active&&includesLoopTrack(pendingArpBank.trackMask,id)&&pendingArpBank.restoreEffects&&pendingArpBank.effects.scalarFence&&pendingArpBank.effects.scalarSerials[id]!=fxSerials[id])cancelArpBank();
  if(pendingArpBank.active&&includesLoopTrack(pendingArpBank.trackMask,id)&&pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreDelays&&pendingArpBank.effects.delayRevisions[id]!=tracks[id].info.delaySettingsRevision)cancelArpBank();
  if(pendingArpBank.active&&includesLoopTrack(pendingArpBank.trackMask,id)&&pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreReverbs&&pendingArpBank.effects.reverbRevisions[id]!=tracks[id].info.reverbSettingsRevision)cancelArpBank();
  if(pendingArpBank.active&&includesLoopTrack(pendingArpBank.trackMask,id)&&pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreDusks&&pendingArpBank.effects.duskRevisions[id]!=tracks[id].info.duskSettingsRevision)cancelArpBank();
  if(pendingArpBank.active&&includesLoopTrack(pendingArpBank.trackMask,id)&&pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreZigZs&&pendingArpBank.effects.zigZRevisions[id]!=tracks[id].info.zigZSettingsRevision)cancelArpBank();
  if(pendingArpBank.active&&includesLoopTrack(pendingArpBank.trackMask,id)&&pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreGrizs&&pendingArpBank.effects.grizRevisions[id]!=tracks[id].info.grizSettingsRevision)cancelArpBank();
  const auto& p=pendingArpSettings[id];
  if(p.active&&(p.clearEpoch!=tracks[id].clearEpoch||p.revision!=tracks[id].info.arpSettingsRevision))cancelArpStorage(id);
 }
 const bool coordinatedDelay=pendingArpBank.active&&pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreDelays;
 const bool coordinatedReverb=pendingArpBank.active&&pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreReverbs;
 const bool coordinated=coordinatedDelay||coordinatedReverb;
 auto completion=arpStorage->poll(frame,coordinated);
 if(coordinated){
  const auto a=arpStorage->bankStatus();
  const auto d=coordinatedDelay?delayStorage->bankStatus():DelayStorage::BankStatus::ready;
  const auto v=coordinatedReverb?reverbStorage->bankStatus():ReverbStorage::BankStatus::ready;
  // A cancelled staged bank reports none while the joint request is admitted.
  // Treat it as failure so the terminal receipt never waits forever.
  const bool lost=a==ArpDelayStorage::BankStatus::none||(coordinatedDelay&&d==DelayStorage::BankStatus::none)||(coordinatedReverb&&v==ReverbStorage::BankStatus::none);
  const bool failed=a==ArpDelayStorage::BankStatus::failed||d==DelayStorage::BankStatus::failed||v==ReverbStorage::BankStatus::failed;
  const bool ready=a==ArpDelayStorage::BankStatus::ready&&d==DelayStorage::BankStatus::ready&&v==ReverbStorage::BankStatus::ready;
  if(lost||failed||(ready&&(!arpStorage->prepareBankCommit(frame)||(coordinatedDelay&&!delayStorage->prepareBankCommit(sync.settings.bpm))||(coordinatedReverb&&!reverbStorage->prepareBankCommit())))){
   arpStorage->cancelBank();if(coordinatedDelay)delayStorage->cancelBank();if(coordinatedReverb)reverbStorage->cancelBank();completion.bankFailed=true;
  }else if(ready){arpStorage->commitBank();if(coordinatedDelay)delayStorage->commitBank();if(coordinatedReverb)reverbStorage->commitBank();completion.bankInstalled=true;}
 }
 if(pendingArpBank.active&&(completion.bankInstalled||completion.bankFailed)){
  if(completion.bankInstalled){
   // A live effects/Arp bank swap changes the whole chain at one sample. Start a
   // bounded audio-owned crossfade from the last audible output before applying
   // any new setting, so the switch cannot step/click. Stopped installs skip it,
   // preserving the exact stopped-adoption gates.
   const auto startPresetFade=[&](unsigned id){
    auto& track=tracks[id];
    const auto state=track.info.state;
    const bool audible=track.clip&&(state==LoopState::playing||state==LoopState::stopping
     ||state==LoopState::overdubbing||state==LoopState::substituting||state==LoopState::multiplying
     ||(state==LoopState::finalizing&&track.playWhileFinalizing));
    if(!audible||!fadeLength)return;
    track.presetFadeFrom=track.lastOutput;
    // A live effects/Arp/full-preset bank swap reaches audio as several bounded
    // stage updates; a 5 ms fade could finish before the last stage and let a
    // high-gain preset (for example Style: Dub's 2.5x compressor makeup) step
    // after it. Cover the staged application with a 20 ms bounded ramp; stopped
    // installs still skip it entirely. fadeLength itself is capped at 1920
    // samples, so this is at most 7680 samples and remains 20 ms at every
    // supported rate (8k..384k).
    track.presetFadeLength=track.presetFadeRemaining=fadeLength*4;
   };
   for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(pendingArpBank.trackMask,id))startPresetFade(id);
  }
  if(completion.bankInstalled)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(pendingArpBank.trackMask,id)){
   auto& info=tracks[id].info;info.arp=pendingArpBank.settings[id];info.arpRequest=pendingArpBank.request;++info.arpSettingsRevision;
  }
  if(completion.bankInstalled&&pendingArpBank.restoreEffects){
   // Every setting was validated before graph reservation. Membership bounds
   // every commit; these bounded setters allocate no storage.
   pendingArpBank.restoreEffects=false;
   if(pendingArpBank.effects.restoreDelays)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(pendingArpBank.trackMask,id)){auto& info=tracks[id].info;
    const bool wasEnabled=info.delay.enabled;
    info.delay=pendingArpBank.effects.delays[id];info.delayRequest=pendingArpBank.request;++info.delaySettingsRevision;
    // A live disabled -> enabled bank swap starts with an empty delay history;
    // fade the first echo in rather than stepping from zero at its onset.
    if(!wasEnabled&&info.delay.enabled&&hasPlaybackSource(tracks[id]))delayStorage->armFirstEchoFade(id);
   }
   if(pendingArpBank.effects.restoreReverbs)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(pendingArpBank.trackMask,id)){auto& info=tracks[id].info;
    info.reverb=pendingArpBank.effects.reverbs[id];info.reverbRequest=pendingArpBank.request;++info.reverbSettingsRevision;
   }
   for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(pendingArpBank.trackMask,id)){const auto& fx=pendingArpBank.effects;
    (void)setEqualizer(id,fx.equalizers[id],eqAllParameters,pendingArpBank.request,tracks[id].clearEpoch);
    (void)setCompressor(id,fx.compressors[id],compressorAllParameters,pendingArpBank.request,tracks[id].clearEpoch,true,false);
    (void)setSignalChain(id,fx.chains[id],pendingArpBank.request,tracks[id].clearEpoch);
    (void)setDrives(id,fx.drives[id],pendingArpBank.request,tracks[id].clearEpoch);
    if(fx.restoreDusks)(void)setDusk(id,fx.dusks[id],pendingArpBank.request,tracks[id].clearEpoch);
    if(fx.restoreZigZs)(void)setZigZ(id,fx.zigZs[id],pendingArpBank.request,tracks[id].clearEpoch,true,false,0xf);
    if(fx.restoreGrizs)(void)setGriz(id,fx.grizs[id],pendingArpBank.request,tracks[id].clearEpoch,true,false,0x3ff);
   }
  }
  bankArpResult={pendingArpBank.request,completion.bankInstalled?ArpBankStatus::ready:ArpBankStatus::failed};pendingArpBank={};
 }
 for(unsigned id=0;id<trackCount;++id){
  auto& p=pendingArpSettings[id];
  if((completion.installed&(1u<<id))&&p.active){
   // The validated immutable descriptor belongs to this exact pending slot.
   // No later settings command is needed: commit before render or snapshots.
   auto& info=tracks[id].info;info.arp=p.settings;info.arpRequest=p.request;++info.arpSettingsRevision;
  }
  if((completion.installed|completion.failed)&(1u<<id))p={};
 }
}
bool LoopBank::setArp(unsigned id,const ArpRenderSettings& settings,std::uint32_t mask,std::uint32_t request,
                      std::uint64_t epoch,std::uint64_t revision,bool preset) noexcept {
 if(id>=trackCount||!validArpRenderSettings(settings)||(mask&~arpAllParameters)||epoch!=tracks[id].clearEpoch)return false;
 auto& info=tracks[id].info;
 if(preset&&(mask!=arpAllParameters||settings.enabled!=info.arp.enabled))return false;
 if(revision!=info.arpSettingsRevision||revision==UINT64_MAX||settings.seed!=info.arp.seed)return false;
 for(unsigned p=0;p<12;++p)if(!(mask&(1u<<p))&&settings.values[p]!=info.arp.values[p])return false;
 // An enable is asynchronous and MUST use a matching prepared transaction.
 if(settings.enabled&&!info.arp.enabled)return false;
 if(settings.enabled){
  auto* graph=arpStorage->graph(id);if(!graph)return false;
  // Validate before touching any lane. Each selected bit remains a gesture,
  // including an equal-value retarget; never restart unselected automation.
  if(graph->position()==UINT64_MAX)return false;
  if(!graph->setVoicing(settings.voicing))return false;
  if(preset){for(const auto& write:arpPresetWrites(settings))(void)graph->setTarget(write.parameter,write.value);}
  else for(unsigned p=0;p<12;++p)if(mask&(1u<<p))(void)graph->setTarget(p,settings.values[p]);
 }else{
  cancelArpBank(id);arpStorage->clear(id);pendingArpSettings[id]={}; // Worker reclaims; never delete here.
 }
 info.arp=settings;info.arpRequest=request;++info.arpSettingsRevision;return true;
}
Stereo LoopBank::tickArp(unsigned id,Stereo input,bool sourceActive) noexcept {
 if(!tracks[id].info.arp.enabled)return input;
 auto* graph=arpStorage->graph(id);
 if(!graph||!graph->process(&input.left,&input.right,2,&input.left,&input.right,1))return {};
 // Persistent delay/STAY/LFO run through zero input after STOP. The existing
 // source ownership gate still bounds audible tails and prevents revival.
 return sourceActive?input:Stereo{};
}
void LoopBank::resetArps(std::uint64_t firstFrame) noexcept {
 cancelArpBank();
 for(unsigned id=0;id<trackCount;++id){
  const auto& settings=tracks[id].info.arp;
  if(settings.enabled){
   cancelArpStorage(id);
   if(auto* graph=arpStorage->graph(id))(void)graph->reset(settings.seed,firstFrame);
  }else {arpStorage->clear(id);pendingArpSettings[id]={};}
 }
}
}
