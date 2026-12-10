// SPDX-License-Identifier: AGPL-3.0-only
#include "LoopBank.h"
#include "ArpSettings.h"
#include <limits>
namespace aion {
bool LoopBank::validEffectsBank(const EffectsBank& bank,LoopTrackMask mask) noexcept {
 if(!validLoopTrackMask(mask))return false;
 // Registered file-defined letters are valid routing: the bank validator must
 // not treat the built-in catalog as the only possible chain alphabet.
 const auto letters=bank.chainLetters?bank.chainLetters:afxLetterMaskValue();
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
bool LoopBank::requestArpBank(const ArpBank& settings,const ArpEpochs& epochs,const ArpEpochs& revisions,std::uint32_t request,const EffectsBank* effects,LoopTrackMask tracksMask,bool deferCommit) noexcept {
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
 pendingArpBank.deferCommit=deferCommit;
 bankArpResult={request,ArpBankStatus::pending};
 bool allOff=true;for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(tracksMask,id))allOff&=!settings[id].enabled;
 // A deferred project bank commits only at the project install boundary.
 if(allOff&&!deferCommit)pollArps(); // No allocations/worker wait; preserve one-callback inactive state loads.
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
 // The bank owner below performs every coordinated commit. A deferred project
 // bank is left staged until the project install boundary.
 auto completion=arpStorage->poll(frame,pendingArpBank.active);
 if(pendingArpBank.active&&!pendingArpBank.deferCommit){
  const bool delays=coordinatedDelay;
  const bool reverbs=coordinatedReverb;
  const auto a=arpStorage->bankStatus();
  const auto d=delays?delayStorage->bankStatus():DelayStorage::BankStatus::ready;
  const auto v=reverbs?reverbStorage->bankStatus():ReverbStorage::BankStatus::ready;
  // A cancelled staged bank reports none while the joint request is admitted.
  // Treat it as failure so a terminal receipt never waits forever.
  const bool lost=a==ArpDelayStorage::BankStatus::none||(delays&&d==DelayStorage::BankStatus::none)||(reverbs&&v==ReverbStorage::BankStatus::none);
  const bool failed=a==ArpDelayStorage::BankStatus::failed||d==DelayStorage::BankStatus::failed||v==ReverbStorage::BankStatus::failed;
  const bool ready=a==ArpDelayStorage::BankStatus::ready&&d==DelayStorage::BankStatus::ready&&v==ReverbStorage::BankStatus::ready;
  if(lost||failed){
   arpStorage->cancelBank();if(delays)delayStorage->cancelBank();if(reverbs)reverbStorage->cancelBank();
   const auto request=pendingArpBank.request;bankArpResult={request,ArpBankStatus::failed};pendingArpBank={};
   completion.bankFailed=true;
  }else if(ready){
   if(!commitPreparedArpBank(pendingArpBank.request))completion.bankFailed=true;
   else completion.bankInstalled=true;
  }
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
bool LoopBank::projectBankReady(std::uint32_t request) const noexcept {
 if(!pendingArpBank.active||!pendingArpBank.deferCommit||pendingArpBank.request!=request)return false;
 const bool delays=pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreDelays;
 const bool reverbs=pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreReverbs;
 if(arpStorage->bankStatus()!=ArpDelayStorage::BankStatus::ready)return false;
 if(delays&&delayStorage->bankStatus()!=DelayStorage::BankStatus::ready)return false;
 if(reverbs&&reverbStorage->bankStatus()!=ReverbStorage::BankStatus::ready)return false;
 return true;
}
bool LoopBank::commitPreparedArpBank(std::uint32_t request) noexcept {
 if(!pendingArpBank.active||pendingArpBank.request!=request)return false;
 const bool delays=pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreDelays;
 const bool reverbs=pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreReverbs;
 const bool ready=arpStorage->bankStatus()==ArpDelayStorage::BankStatus::ready
  &&(!delays||delayStorage->bankStatus()==DelayStorage::BankStatus::ready)
  &&(!reverbs||reverbStorage->bankStatus()==ReverbStorage::BankStatus::ready);
 if(!ready)return false;
 // Prepare the staged graphs at the exact boundary that adopts them. A failed
 // preparation cancels the staged owners and leaves every audible graph intact.
 if(!pendingArpBank.graphPrepared){
  if(!arpStorage->prepareBankCommit(frame)
     ||(delays&&!delayStorage->prepareBankCommit(sync.settings.bpm))
     ||(reverbs&&!reverbStorage->prepareBankCommit())){
   arpStorage->cancelBank();if(delays)delayStorage->cancelBank();if(reverbs)reverbStorage->cancelBank();
   bankArpResult={request,ArpBankStatus::failed};pendingArpBank={};return false;
  }
  pendingArpBank.graphPrepared=true;
 }
 arpStorage->commitBank();if(delays)delayStorage->commitBank();if(reverbs)reverbStorage->commitBank();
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
  track.presetFadeLength=track.presetFadeRemaining=fadeLength*4;
 };
 for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(pendingArpBank.trackMask,id))startPresetFade(id);
 for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(pendingArpBank.trackMask,id)){
  auto& info=tracks[id].info;info.arp=pendingArpBank.settings[id];info.arpRequest=request;++info.arpSettingsRevision;
 }
 if(pendingArpBank.restoreEffects){
  // Every setting was validated before graph reservation. Membership bounds
  // every commit; these bounded setters allocate no storage. Retire the joint
  // flag first so their cancelEffectsRestore hook cannot cancel this very bank.
  pendingArpBank.restoreEffects=false;
  const auto& effects=pendingArpBank.effects; // Owned by the outstanding bank until the terminal assignment.
  if(effects.restoreDelays)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(pendingArpBank.trackMask,id)){auto& info=tracks[id].info;
   const bool wasEnabled=info.delay.enabled;
   info.delay=effects.delays[id];info.delayRequest=request;++info.delaySettingsRevision;
   if(!wasEnabled&&info.delay.enabled&&hasPlaybackSource(tracks[id]))delayStorage->armFirstEchoFade(id);
  }
  if(effects.restoreReverbs)for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(pendingArpBank.trackMask,id)){auto& info=tracks[id].info;
   info.reverb=effects.reverbs[id];info.reverbRequest=request;++info.reverbSettingsRevision;
  }
  for(unsigned id=0;id<trackCount;++id)if(includesLoopTrack(pendingArpBank.trackMask,id)){
   (void)setEqualizer(id,effects.equalizers[id],eqAllParameters,request,tracks[id].clearEpoch);
   (void)setCompressor(id,effects.compressors[id],compressorAllParameters,request,tracks[id].clearEpoch,true,false);
   (void)setSignalChain(id,effects.chains[id],request,tracks[id].clearEpoch);
   (void)setDrives(id,effects.drives[id],request,tracks[id].clearEpoch);
   if(effects.restoreDusks)(void)setDusk(id,effects.dusks[id],request,tracks[id].clearEpoch);
   if(effects.restoreZigZs)(void)setZigZ(id,effects.zigZs[id],request,tracks[id].clearEpoch,true,false,0xf);
   if(effects.restoreGrizs)(void)setGriz(id,effects.grizs[id],request,tracks[id].clearEpoch,true,false,0x3ff);
  }
 }
 bankArpResult={request,ArpBankStatus::ready};pendingArpBank={};return true;
}
bool LoopBank::prepareDeferredProjectBank(std::uint32_t request) noexcept {
 if(!pendingArpBank.active||!pendingArpBank.deferCommit||pendingArpBank.request!=request)return false;
 if(pendingArpBank.graphPrepared)return true;
 if(!projectBankReady(request))return false;
 const bool delays=pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreDelays;
 const bool reverbs=pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreReverbs;
 if(!arpStorage->prepareBankCommit(frame)
    ||(delays&&!delayStorage->prepareBankCommit(sync.settings.bpm))
    ||(reverbs&&!reverbStorage->prepareBankCommit())){
  arpStorage->cancelBank();if(delays)delayStorage->cancelBank();if(reverbs)reverbStorage->cancelBank();
  bankArpResult={request,ArpBankStatus::failed};pendingArpBank={};return false;
 }
 pendingArpBank.graphPrepared=true;return true;
}
bool LoopBank::commitDeferredProjectBank(std::uint32_t request) noexcept {
 if(!pendingArpBank.active||!pendingArpBank.deferCommit||pendingArpBank.request!=request
    ||!pendingArpBank.graphPrepared)return false;
 return commitPreparedArpBank(request);
}
void LoopBank::cancelDeferredProjectBank() noexcept {
 if(!pendingArpBank.active||!pendingArpBank.deferCommit)return;
 const bool delays=pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreDelays;
 const bool reverbs=pendingArpBank.restoreEffects&&pendingArpBank.effects.restoreReverbs;
 arpStorage->cancelBank();if(delays)delayStorage->cancelBank();if(reverbs)reverbStorage->cancelBank();
 bankArpResult={pendingArpBank.request,ArpBankStatus::cancelled};pendingArpBank={};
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
