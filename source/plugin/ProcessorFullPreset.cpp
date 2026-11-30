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
void AionProcessor::serviceFullPreset(){
 if(!fullPreset.active||arpOwner.restoring())return;
 const auto receipt=arpOwner.restoreReceipt();
 if(receipt.requestId!=fullPreset.request||receipt.generation!=fullPreset.generation){fullPresetStatus="stale";fullPresetLastRequest=fullPreset.request;fullPreset.active=false;return;}
 if(receipt.status!=aion::ArpPreparationStatus::ready){fullPresetStatus=receipt.status==aion::ArpPreparationStatus::busy?"busy":receipt.status==aion::ArpPreparationStatus::stale?"stale":receipt.status==aion::ArpPreparationStatus::cancelled?"cancelled":"failed";fullPresetLastRequest=fullPreset.request;fullPresetLastAccepted=false;fullPreset.active=false;return;}
 if(latest.generation!=fullPreset.generation||latest.callbackClock.generation!=fullPreset.generation||latest.callbackClock.serial<receipt.callbackSerial)return;
 const auto track=fullPreset.track;const auto& audio=latest.tracks[track];
 // A newer scalar edit after audio adoption wins. Do not overwrite caches or
 // owners with the older candidate; normal services reconcile the actual view.
 if(audio.fxScalarSerial!=receipt.scalarSerials[track]||audio.arpSettingsRevision!=receipt.settingsRevisions[track]){
  // Audio already committed the exact full preset, but a newer scalar/Arp edit
  // superseded presentation adoption. Reconcile unchanged prepared members from
  // the matched receipt; never copy the stale chain/EQ/Arp candidate over newer
  // intent, and never rename.
  const auto& fx=fullPreset.candidate;
  const bool dAccepted=delayOwner.canAcceptTrackRestore(latest,track,fx.delay,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.delaySettingsRevision)
   &&delayOwner.acceptTrackRestore(latest,track,fx.delay,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.delaySettingsRevision);
  const bool bAccepted=reverbOwner.canAcceptTrackRestore(latest,track,fx.reverb,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.reverbSettingsRevision)
   &&reverbOwner.acceptTrackRestore(latest,track,fx.reverb,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.reverbSettingsRevision);
  if(dAccepted)delaySettings[track]=delayOwner.track(track)->committed;
  if(bAccepted)reverbSettings[track]=reverbOwner.track(track)->committed;
  fullPresetStatus="superseded";fullPresetLastRequest=fullPreset.request;fullPresetLastAccepted=false;fullPreset.active=false;return;
 }
 const auto& fx=fullPreset.candidate;
 if(!delayOwner.canAcceptTrackRestore(latest,track,fx.delay,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.delaySettingsRevision)
  ||!reverbOwner.canAcceptTrackRestore(latest,track,fx.reverb,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.reverbSettingsRevision)){fullPresetStatus="adoptionRejected";fullPresetLastRequest=fullPreset.request;fullPresetLastAccepted=false;fullPreset.active=false;return;}
 if(!delayOwner.acceptTrackRestore(latest,track,fx.delay,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.delaySettingsRevision)
  ||!reverbOwner.acceptTrackRestore(latest,track,fx.reverb,receipt,fullPreset.admission.clearEpoch,fullPreset.admission.reverbSettingsRevision)){fullPresetStatus="adoptionRejected";fullPresetLastRequest=fullPreset.request;fullPresetLastAccepted=false;fullPreset.active=false;return;}
 eqSettings[track]=fx.eq;compressorSettings[track]=fx.compressor;chainSettings[track]=fx.chain;driveSettings[track]=fx.drives;
 delaySettings[track]=delayOwner.track(track)->committed;reverbSettings[track]=reverbOwner.track(track)->committed;
 duskSettings[track]=fx.dusk;zigZSettings[track]=fx.zigZ;grizSettings[track]=fx.griz;arpSettings[track]=arpOwner.track(track)->committed;
 if(fullPreset.nameSerial==nameSerials[track]&&aion::shouldReplaceLoopName(trackNames[track].toStdString()))trackNames[track]=juce::String::fromUTF8(fullPreset.name.c_str(),static_cast<int>(fullPreset.name.size()));
 fullPresetLastAccepted=true;fullPresetStatus="ready";fullPreset.active=false;
}
