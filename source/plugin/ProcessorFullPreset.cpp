// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/Processor.h"
#include "core/FullPresetCatalog.h"
#include <cmath>
bool AionProcessor::applyFullPresetTrack(unsigned track,std::string_view name){
 std::lock_guard guard(midiSettingsMutex);
 if(fullPreset.active||effectsRestore.active||track>=aion::LoopBank::trackCount||!arpOwner.bound()||latest.generation!=engine.generation())return false;
 const auto& observed=latest.tracks[track];
 const aion::FullPresetCompileInput in{latest.sync.settings.bpm,observed.arp.seed,observed.arp.voicing};
 const auto compiled=aion::compileFullPreset(name,in);
 if(compiled.status!=aion::FullPresetStatus::ready||nextRequest==UINT32_MAX)return false;
 aion::ArpOwnedSettings arp;arp.controls=compiled.arp;arp.bpm=in.bpm;arp.seed=in.seed;arp.fresh=false;
 const auto request=nextRequest+1;
 if(!arpOwner.restoreTrack(latest,track,arp,compiled.settings,request))return false;
 fullPreset={true,false,track,request,latest.generation,observed,compiled.settings,arp,std::string(name),nameSerials[track]};
 fullPresetStatus="queued";fullPresetLastRequest=request;fullPresetLastAccepted=false;
 nextRequest=request;return true;
}
bool AionProcessor::syncFullPresetMemberBase(){
 // The admitted single-track preset owns one exact audio receipt. Adopt the
 // original Delay/Reverb member values from that receipt before a newer member
 // command is derived from a base or its receipt is consumed, so a member edit
 // is never applied on a stale default/preset base or silently rejected as stale.
 // A member that already owns a genuinely newer accepted value is left alone.
 if(!fullPreset.active)return true;
 if(latest.generation!=engine.generation()||!arpOwner.bound())return false;
 // Fresh published view: a delayed consumer may still hold an older callback.
 {aion::EngineView view{};while(engine.popView(view))latest=view;}
 arpOwner.service(latest); // Sole receipt consumer, message thread.
 latchFullPresetReceipt();
 if(!fullPreset.receiptLatched)return false;
 const auto& receipt=fullPreset.receipt;
 if(receipt.status!=aion::ArpPreparationStatus::ready)return false;
 const auto track=fullPreset.track;
 if(track>=aion::LoopBank::trackCount)return false;
 const auto& fx=fullPreset.candidate;
 const auto epoch=fullPreset.admission.clearEpoch;
 // A mapped member MIDI edit can reach audio before this base is established, so
 // the published member revision may already be ahead of the receipt. The strict
 // member acceptance is tried first; the preset-only adoption then seeds the same
 // exact originals for that ordering, and the owner's bounded member MIDI replay
 // must bridge every remaining revision.
 if(!delayOwner.acceptTrackRestore(latest,track,fx.delay,receipt,epoch,fullPreset.admission.delaySettingsRevision))
  (void)delayOwner.adoptPresetTrack(latest,track,fx.delay,receipt,epoch,fullPreset.admission.delaySettingsRevision);
 if(!reverbOwner.acceptTrackRestore(latest,track,fx.reverb,receipt,epoch,fullPreset.admission.reverbSettingsRevision))
  (void)reverbOwner.adoptPresetTrack(latest,track,fx.reverb,receipt,epoch,fullPreset.admission.reverbSettingsRevision);
 return true;
}
void AionProcessor::completeFullPreset(std::string_view status,bool accepted,bool audioReady,std::uint64_t callbackSerial){
 // One bounded terminal record for every admitted request: original identity,
 // status, presentation acceptance and the exact audio evidence that produced it.
 fullPresetStatus=std::string(status);fullPresetLastRequest=fullPreset.request;fullPresetLastAccepted=accepted;
 fullPresetCompletion={fullPreset.request,fullPreset.generation,fullPreset.track,accepted,audioReady,callbackSerial,true,std::string(status)};
 fullPreset.active=false;
}
bool AionProcessor::latchFullPresetReceipt(){
 // Host BPM automation reaches serviceArpTempo(true) before serviceFullPreset and
 // can take ownership of the same single-track bank receipt. Capture the exact
 // matched completion here (right after the sole Arp consumer published it) so the
 // preset's audio fact survives that maintenance or any newer shared-bank request.
 if(!fullPreset.active||fullPreset.receiptLatched)return fullPreset.receiptLatched;
 const auto& receipt=arpOwner.restoreReceipt();
 if(receipt.requestId!=fullPreset.request||receipt.generation!=fullPreset.generation)return false;
 fullPreset.receipt=receipt;fullPreset.receiptLatched=true;return true;
}
void AionProcessor::serviceFullPreset(){
 if(!fullPreset.active)return;
 // The admitted generation is gone (prepare/restore crossed it). This can only be
 // a bounded terminal: the audio fact, if any, was latched before the crossing.
 if(engine.generation()!=fullPreset.generation){completeFullPreset("stale",false,false,0);return;}
 if(latest.generation!=fullPreset.generation)return; // Published view not refreshed yet.
 // Prefer the latched exact receipt: a later tempo/maintenance or newer shared-bank
 // request may have replaced the owner's reusable receipt, which can never describe
 // this admitted request.
 if(!fullPreset.receiptLatched){
  if(arpOwner.restoring())return;
  const auto& live=arpOwner.restoreReceipt();
  if(live.requestId!=fullPreset.request||live.generation!=fullPreset.generation){completeFullPreset("stale",false,false,0);return;}
  fullPreset.receipt=live;fullPreset.receiptLatched=true;
 }
 const auto& receipt=fullPreset.receipt;
 if(receipt.status!=aion::ArpPreparationStatus::ready){completeFullPreset(receipt.status==aion::ArpPreparationStatus::busy?"busy":receipt.status==aion::ArpPreparationStatus::stale?"stale":receipt.status==aion::ArpPreparationStatus::cancelled?"cancelled":"failed",false,false,0);return;}
 if(latest.callbackClock.generation!=fullPreset.generation||latest.callbackClock.serial<receipt.callbackSerial)return;
 const auto track=fullPreset.track;const auto& audio=latest.tracks[track];
 // Newer target intent after the audio commit wins: an aggregate scalar/Arp
 // edit, or a Delay/Reverb member edit the audio owner accepted on top of the
 // committed preset. Reconcile only the members the exact receipt still proves
 // unchanged; never copy the stale candidate over newer intent, and never rename.
 const bool scalarNewer=audio.fxScalarSerial!=receipt.scalarSerials[track]||audio.arpSettingsRevision!=receipt.settingsRevisions[track];
 const bool delayNewer=audio.delaySettingsRevision!=receipt.delaySettingsRevisions[track];
 const bool reverbNewer=audio.reverbSettingsRevision!=receipt.reverbSettingsRevisions[track];
 if(scalarNewer||delayNewer||reverbNewer){
  // Audio already committed the exact full preset, but newer intent superseded
  // whole-preset presentation adoption; the audio-ready fact is retained.
  const auto& fx=fullPreset.candidate;
  const bool dAccepted=delayOwner.canAcceptTrackRestore(latest,track,fx.delay,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.delaySettingsRevision)
   &&delayOwner.acceptTrackRestore(latest,track,fx.delay,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.delaySettingsRevision);
  const bool bAccepted=reverbOwner.canAcceptTrackRestore(latest,track,fx.reverb,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.reverbSettingsRevision)
   &&reverbOwner.acceptTrackRestore(latest,track,fx.reverb,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.reverbSettingsRevision);
  if(dAccepted)delaySettings[track]=delayOwner.track(track)->committed;
  if(bAccepted)reverbSettings[track]=reverbOwner.track(track)->committed;
  completeFullPreset("superseded",false,true,receipt.callbackSerial);return;
 }
 const auto& fx=fullPreset.candidate;
 if(!delayOwner.canAcceptTrackRestore(latest,track,fx.delay,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.delaySettingsRevision)
  ||!reverbOwner.canAcceptTrackRestore(latest,track,fx.reverb,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.reverbSettingsRevision)){completeFullPreset("adoptionRejected",false,true,receipt.callbackSerial);return;}
 if(!delayOwner.acceptTrackRestore(latest,track,fx.delay,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.delaySettingsRevision)
  ||!reverbOwner.acceptTrackRestore(latest,track,fx.reverb,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.reverbSettingsRevision)){completeFullPreset("adoptionRejected",false,true,receipt.callbackSerial);return;}
 eqSettings[track]=fx.eq;compressorSettings[track]=fx.compressor;chainSettings[track]=fx.chain;driveSettings[track]=fx.drives;
 delaySettings[track]=delayOwner.track(track)->committed;reverbSettings[track]=reverbOwner.track(track)->committed;
 duskSettings[track]=fx.dusk;zigZSettings[track]=fx.zigZ;grizSettings[track]=fx.griz;arpSettings[track]=arpOwner.track(track)->committed;
 if(fullPreset.nameSerial==nameSerials[track]&&aion::shouldReplaceLoopName(trackNames[track].toStdString()))trackNames[track]=juce::String::fromUTF8(fullPreset.name.c_str(),static_cast<int>(fullPreset.name.size()));
 completeFullPreset("ready",true,true,receipt.callbackSerial);
}
