// SPDX-License-Identifier: AGPL-3.0-only
#include "ArpSettingsOwner.h"
namespace aion {
bool ArpSettingsOwner::tempo(double bpm,std::uint32_t request) noexcept {
 if(!bound()||bank.active||!request)return false;
 ArpRenderSettings validated;if(!compileArpSettings(ArpSettings{},bpm,0,validated))return false;
 ArpBankRequest command;command.requestId=request;command.generation=generation;command.tempoOnly=true;Bank candidate;
 for(unsigned id=0;id<records.size();++id){const auto& r=records[id];candidate[id]=r.committed;
  if(candidate[id].controls.enabled)candidate[id].bpm=bpm;
  if(r.pending||r.revision==UINT64_MAX||!compileArpSettings(candidate[id].controls,candidate[id].bpm,candidate[id].seed,command.settings[id]))return false;
  command.clearEpochs[id]=r.clearEpoch;command.settingsRevisions[id]=r.revision;
 }
 if(!engine.enqueueArpBank(command))return false;
 bank={candidate,command.clearEpochs,command.settingsRevisions,generation,request,true,true};bank.mask=allLoopTracks;
 for(auto& r:records)r.pending=true; // Maintenance never replaces a user's exact command acknowledgement.
 return true;
}
bool ArpSettingsOwner::restoreTrack(const EngineView& view,unsigned track,const ArpOwnedSettings& candidate,const LoopFxSettings& settings,std::uint32_t request) noexcept {
 if(!bound()||bank.active||track>=records.size()||!request||records[track].pending||view.generation!=generation||generation!=engine.generation())return false;
 ArpRenderSettings render;if(!compileArpSettings(candidate.controls,candidate.bpm,candidate.seed,render)||render!=settings.arp)return false;
 if(!engine.enqueueLoopFxTransaction(track,settings,request,view))return false;
 bank.candidate[track]=candidate;bank.epochs[track]=view.tracks[track].clearEpoch;bank.revisions[track]=view.tracks[track].arpSettingsRevision;
 bank.generation=generation;bank.request=request;bank.active=true;bank.mask=singleLoopTrack(track);
 records[track].pending=true;records[track].requestId=request;return true;
}
bool ArpSettingsOwner::restore(const Bank& candidate,std::uint32_t request,const LoopBank::EffectsBank* effects) noexcept {
 if(!bound()||bank.active||!request)return false;
 ArpBankRequest command;command.requestId=request;command.generation=generation;
 if(effects){command.effects=*effects;command.restoreEffects=true;}
 for(unsigned id=0;id<records.size();++id){const auto& r=records[id];
  if(candidate[id].fresh&&(candidate[id].controls.enabled||candidate[id].controls.preset||candidate[id].controls.voicing!=ArpVoicing::original))return false;
  if(r.pending||r.revision==UINT64_MAX||!compileArpSettings(candidate[id].controls,candidate[id].bpm,candidate[id].seed,command.settings[id]))return false;
  command.clearEpochs[id]=r.clearEpoch;command.settingsRevisions[id]=r.revision;
 }
 if(!engine.enqueueArpBank(command))return false;
 bank={candidate,command.clearEpochs,command.settingsRevisions,generation,request,true};
 bank.mask=allLoopTracks;for(auto& r:records){r.pending=true;r.requestId=request;}
 return true;
}
void ArpSettingsOwner::serviceBank() noexcept {
 ArpBankResult result;if(!engine.popArpBank(result))return;
 bankReceipt=result;
 if(!bank.active){attached=false;return;}
 const auto fail=[&]{for(unsigned id=0;id<records.size();++id)if(includesLoopTrack(bank.mask,id)){records[id].pending=false;records[id].status=ArpPreparationStatus::failed;}bankStatus=ArpPreparationStatus::failed;bank={};attached=false;};
 if(result.requestId!=bank.request||result.generation!=bank.generation||result.trackMask!=bank.mask){fail();return;}
 bool committed=result.status==ArpPreparationStatus::ready;
 // Validate only the owned members before changing any original value.
 if(committed)for(unsigned id=0;id<records.size();++id)if(includesLoopTrack(bank.mask,id)){
  if(result.clearEpochs[id]!=bank.epochs[id]||result.settingsRevisions[id]!=bank.revisions[id]+1){committed=false;break;}
  if(bank.mask!=allLoopTracks&&(!result.includesDelays||!result.includesReverbs||!result.includesDusks||!result.includesZigZs||!result.includesGrizs||!result.scalarSerials[id]))committed=false;
 }
 if(!committed&&result.status==ArpPreparationStatus::ready)bankStatus=ArpPreparationStatus::failed;else bankStatus=result.status;
 for(unsigned id=0;id<records.size();++id)if(includesLoopTrack(bank.mask,id)){auto& r=records[id];
  const bool cleared=r.clearEpoch>bank.epochs[id];
  if(committed&&!cleared){r.committed=bank.candidate[id];r.clearEpoch=result.clearEpochs[id];r.revision=result.settingsRevisions[id];}
  if(!bank.tempoOnly)r.status=cleared?ArpPreparationStatus::cancelled:bankStatus;
  r.pending=false;pending[id]={};
 }
 bank={};
}
}
