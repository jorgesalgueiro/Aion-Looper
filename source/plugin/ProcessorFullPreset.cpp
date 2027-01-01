// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/Processor.h"
#include "core/FullPresetCatalog.h"
#include "core/MusicalPresetCatalog.h"
#include <cmath>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <vector>
bool AionProcessor::admitFullPreset(unsigned track,std::string_view name,double bpm,std::uint32_t seed,aion::ArpVoicing voicing){
 // Shared admission for a user command and for a validated host-state intent: same
 // owner receipt, same single-track D1 transaction, same terminal/naming path.
 std::lock_guard guard(midiSettingsMutex);
 if(fullPreset.active||effectsRestore.active||track>=aion::LoopBank::trackCount||!arpOwner.bound()||latest.generation!=engine.generation())return false;
 const auto& observed=latest.tracks[track];
 const aion::FullPresetCompileInput in{bpm,seed,voicing};
 const auto compiled=aion::compileFullPreset(name,in);
 if(compiled.status!=aion::FullPresetStatus::ready||nextRequest==UINT32_MAX)return false;
 aion::ArpOwnedSettings arp;arp.controls=compiled.arp;arp.bpm=in.bpm;arp.seed=in.seed;arp.fresh=false;
 const auto request=nextRequest+1;
 if(!arpOwner.restoreTrack(latest,track,arp,compiled.settings,request))return false;
 fullPreset={true,false,track,request,latest.generation,observed,compiled.settings,arp,std::string(name),nameSerials[track],targetIntentSerials[track]};
 fullPresetStatus="queued";fullPresetLastRequest=request;fullPresetLastAccepted=false;
 nextRequest=request;return true;
}
bool AionProcessor::applyFullPresetTrack(unsigned track,std::string_view name){
 std::lock_guard guard(midiSettingsMutex);
 if(fullPreset.active||track>=aion::LoopBank::trackCount||!arpOwner.bound()||latest.generation!=engine.generation())return false;
 const auto& observed=latest.tracks[track];
 if(!admitFullPreset(track,name,latest.sync.settings.bpm,observed.arp.seed,observed.arp.voicing))return false;
 // A newer user command owns the target: an obsolete restored intent is dropped.
 restoredFullPreset={};
 return true;
}
juce::var AionProcessor::buildFullPresetCatalogArray(const aion::FullPresetAvailabilityEntry* entries,std::size_t count){
 juce::Array<juce::var> full;full.ensureStorageAllocated(static_cast<int>(count));
 for(std::size_t i=0;i<count;++i){
  const auto& entry=entries[i];if(entry.record==nullptr)continue;
  auto* o=new juce::DynamicObject;
  o->setProperty("name",juce::String::fromUTF8(entry.record->name.data(),static_cast<int>(entry.record->name.size())));
  o->setProperty("available",entry.status==aion::FullPresetStatus::ready);
  o->setProperty("status",entry.status==aion::FullPresetStatus::ready?"ready":entry.status==aion::FullPresetStatus::needsDecision?"needsDecision":"invalid");
  o->setProperty("reason",juce::String::fromUTF8(entry.reason.data(),static_cast<int>(entry.reason.size())));
  const auto group=aion::fullPresetGroup(entry.record->name);
  o->setProperty("group",juce::String::fromUTF8(group.data(),static_cast<int>(group.size())));
  const auto order=aion::isMusicalPreset(entry.record->name)
   ?aion::musicalPresetOrder(entry.record->name,aion::MusicalPresetTarget::loop).text()
   :entry.record->chain;
  o->setProperty("order",juce::String::fromUTF8(order.data(),static_cast<int>(order.size())));
  full.add(juce::var(o));
 }
 return juce::var(full);
}
juce::var AionProcessor::fullPresetCatalogArray(){
 // The listing uses only BPM; seed/voicing remain the documented snapshot
 // defaults, exactly as the original inline loop did. Admission never uses this
 // projection: it compiles the requested name with that track's actual
 // BPM/seed/voicing at admission time.
 aion::FullPresetCompileInput input;input.bpm=latest.sync.settings.bpm;
 if(!fullPresetCatalogCache.refresh(input)){
  // Defensive fallback for a future catalog larger than the fixed cache. It
  // compiles on every call just like the old path instead of truncating entries.
  std::vector<aion::FullPresetAvailabilityEntry> entries;
  entries.reserve(aion::fullPresetCount());
  for(std::size_t i=0;i<aion::fullPresetCount();++i){
   const auto& record=aion::fullPresetAt(i);
   const auto compiled=aion::compileFullPreset(record.name,input);
   entries.push_back({&record,compiled.status,compiled.reason});
  }
  return buildFullPresetCatalogArray(entries.data(),entries.size());
 }
 if(fullPresetCatalogJson.isVoid()||fullPresetCatalogJsonRefresh!=fullPresetCatalogCache.refreshCount()){
  fullPresetCatalogJson=buildFullPresetCatalogArray(fullPresetCatalogCache.data(),fullPresetCatalogCache.size());
  fullPresetCatalogJsonRefresh=fullPresetCatalogCache.refreshCount();
 }
 return fullPresetCatalogJson;
}
void AionProcessor::serviceRestoredFullPreset(){
 // Deferred admission of a host-state intent. Waits for the restored banks and
 // their owners to settle, then enters the ordinary admission path so the
 // restored instance produces its OWN request identity, generation and terminal.
 if(!restoredFullPreset.present)return;
 if(targetIntentSerials[restoredFullPreset.track]!=restoredFullPreset.intentSerial){
  // A newer accepted same-target edit/command owns the target now. Drop the
  // validated record instead of replaying a recipe it already superseded; the
  // confirmed bank rows (which carry that edit) stay authoritative.
  restoredFullPreset={};return;
 }
 if(fullPreset.active||effectsRestore.active||eqRestorePending||compressorRestorePending||chainRestorePending||arpRestorePending||driveRestorePending||delayRestorePending||reverbRestorePending||duskRestorePending||zigZRestorePending||grizRestorePending)return;
 if(!meterPrepared()||latest.generation!=engine.generation()||!arpOwner.bound()||arpOwner.restoring())return;
 const auto intent=restoredFullPreset;
 if(!admitFullPreset(intent.track,intent.name,intent.bpm,intent.seed,intent.voicing))return;
 restoredFullPreset={}; // Consumed: the admitted request now owns the intent.
}
static void writeFullPresetIntent(juce::ValueTree& state,unsigned track,const std::string& name,double bpm,std::uint32_t seed,aion::ArpVoicing voicing){
 juce::ValueTree intent("FullPresetIntent");
 intent.setProperty("format",1,nullptr);
 intent.setProperty("track",static_cast<int>(track),nullptr);
 intent.setProperty("name",juce::String::fromUTF8(name.c_str(),static_cast<int>(name.size())),nullptr);
 intent.setProperty("bpm",bpm,nullptr);
 intent.setProperty("seed",static_cast<juce::int64>(seed),nullptr);
 intent.setProperty("voicing",juce::String(voicing==aion::ArpVoicing::loose?"loose":"original"),nullptr);
 state.appendChild(intent,nullptr);
}
void AionProcessor::saveFullPresetIntent(juce::ValueTree& state) const {
 // Exactly ONE intent node. Active accepted work takes precedence over a deferred
 // (validated but not yet admitted) restored record, so a save taken during the
 // restored bank settle still carries the pending preset. A terminal, cancelled,
 // DEL-superseded or obsolete host-load intent is never reintroduced, and the
 // confirmed bank rows stay authoritative.
 // Accepted command order decides eligibility: once a newer same-target FX command
 // is accepted, this recipe is no longer what the target will sound like (the
 // command derives from / supersedes it), so saving it would replay a stale recipe
 // over that newer edit after restore. The target's confirmed banks already carry
 // the newer accepted intent, so nothing is lost by omitting the node.
 const auto validName=[](const std::string& value){return !value.empty()&&value.size()<=128;};
 if(fullPreset.active){
  const auto track=fullPreset.track;
  if(track>=aion::LoopBank::trackCount||!validName(fullPreset.name))return;
  if(targetIntentSerials[track]!=fullPreset.intentSerial)return;
  if(latest.tracks[track].clearEpoch!=fullPreset.admission.clearEpoch)return;
  writeFullPresetIntent(state,track,fullPreset.name,fullPreset.arp.bpm,fullPreset.arp.seed,fullPreset.arp.controls.voicing);
  return;
 }
 if(!restoredFullPreset.present)return;
 if(restoredFullPreset.track>=aion::LoopBank::trackCount||!validName(restoredFullPreset.name))return;
 if(targetIntentSerials[restoredFullPreset.track]!=restoredFullPreset.intentSerial)return;
 writeFullPresetIntent(state,restoredFullPreset.track,restoredFullPreset.name,restoredFullPreset.bpm,restoredFullPreset.seed,restoredFullPreset.voicing);
}
// Strict, full-input numeric parsing: no narrowing before the range check and no
// trailing garbage accepted, so a malformed node can never wrap into a valid one.
static bool parseIntentUnsigned(const juce::String& text,std::uint64_t minimum,std::uint64_t maximum,std::uint64_t& output){
 if(text.isEmpty()||text.length()>20||!text.containsOnly("0123456789"))return false;
 std::uint64_t value=0;
 const auto* begin=text.toRawUTF8();const auto* end=begin+std::strlen(begin);
 const auto parsed=std::from_chars(begin,end,value);
 if(parsed.ec!=std::errc{}||parsed.ptr!=end||value<minimum||value>maximum)return false;
 output=value;return true;
}
static bool parseIntentDouble(const juce::String& text,double& output){
 if(text.isEmpty()||text.length()>32||!text.containsOnly("0123456789.-+eE"))return false;
 const auto* begin=text.toRawUTF8();char* end=nullptr;
 const auto value=std::strtod(begin,&end);
 if(end!=begin+std::strlen(begin)||!std::isfinite(value))return false;
 output=value;return true;
}
bool AionProcessor::parseFullPresetIntent(const juce::ValueTree& state,RestoredFullPreset& output) const {
 // Bounded versioned node, fully validated before any other state is mutated.
 // A legacy state without the node simply has no deferred intent; more than one
 // node is malformed and rejects the whole load.
 unsigned nodes=0;
 for(int child=0;child<state.getNumChildren();++child)if(state.getChild(child).hasType("FullPresetIntent"))++nodes;
 if(nodes==0){output={};return true;}
 if(nodes>1)return false;
 const auto child=state.getChildWithName("FullPresetIntent");
 if(child.getProperty("format").toString()!="1")return false;
 std::uint64_t trackValue=0;
 if(!parseIntentUnsigned(child.getProperty("track").toString(),0,aion::LoopBank::trackCount-1,trackValue))return false;
 const auto name=child.getProperty("name").toString();
 if(name.isEmpty()||name.length()>128)return false;
 double bpm=0;
 if(!parseIntentDouble(child.getProperty("bpm").toString(),bpm))return false;
 if(bpm<30.0||bpm>300.0)return false;
 std::uint64_t seedValue=0;
 if(!parseIntentUnsigned(child.getProperty("seed").toString(),1,UINT32_MAX,seedValue))return false;
 const auto seed=static_cast<std::uint32_t>(seedValue);
 const auto voicingText=child.getProperty("voicing").toString();
 if(voicingText!="original"&&voicingText!="loose")return false;
 const auto voicing=voicingText=="loose"?aion::ArpVoicing::loose:aion::ArpVoicing::original;
 // The record must still compile to a ready factory candidate with these exact
 // inputs; an unknown name or unsupported entry rejects the whole load.
 const aion::FullPresetCompileInput input{bpm,seed,voicing};
 if(aion::compileFullPreset(name.toRawUTF8(),input).status!=aion::FullPresetStatus::ready)return false;
 output={true,static_cast<unsigned>(trackValue),name.toStdString(),bpm,seed,voicing};
 return true;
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
 fullPresetCompletion={};
 fullPresetCompletion.request=fullPreset.request;fullPresetCompletion.generation=fullPreset.generation;
 fullPresetCompletion.track=fullPreset.track;fullPresetCompletion.accepted=accepted;
 fullPresetCompletion.audioReady=audioReady;fullPresetCompletion.callbackSerial=callbackSerial;
 fullPresetCompletion.present=true;fullPresetCompletion.status=std::string(status);
 if(accepted&&audioReady&&status=="ready"){
  // Only an accepted ready completion remembers the exact candidate it adopted.
  // A label can then be derived from an authoritative current-settings match,
  // never by memorizing whatever happened to be current at first observation.
  fullPresetCompletion.adopted=fullPreset.candidate;
  fullPresetCompletion.adoptedArp=fullPreset.arp;
  fullPresetCompletion.settingsRemembered=true;
 }
 fullPreset.active=false;
}
bool AionProcessor::fullPresetSettingsMatchCurrent() const noexcept {
 const auto& completion=fullPresetCompletion;
 if(!completion.settingsRemembered||completion.track>=aion::LoopBank::trackCount)return false;
 const auto track=completion.track;const auto& adopted=completion.adopted;
 const auto& arp=completion.adoptedArp;
 return eqSettings[track]==adopted.eq&&compressorSettings[track]==adopted.compressor
  &&chainSettings[track].text()==adopted.chain.text()&&driveSettings[track]==adopted.drives
  &&delaySettings[track]==adopted.delay&&reverbSettings[track]==adopted.reverb
  &&duskSettings[track]==adopted.dusk&&zigZSettings[track]==adopted.zigZ
  &&grizSettings[track]==adopted.griz&&arpSettings[track].controls==arp.controls
  &&arpSettings[track].bpm==arp.bpm&&arpSettings[track].seed==arp.seed
  &&arpSettings[track].fresh==arp.fresh;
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
 // Newer target intent after the audio commit wins: an accepted-order edit whose
 // audio serial/revision has not caught up yet, an aggregate scalar/Arp edit, or a
 // Delay/Reverb member edit the audio owner accepted on top of the committed
 // preset. Reconcile only the members the exact receipt still proves unchanged;
 // never copy the stale candidate over newer intent, and never rename.
 const bool acceptedNewer=targetIntentSerials[track]!=fullPreset.intentSerial;
 const bool scalarNewer=audio.fxScalarSerial!=receipt.scalarSerials[track]||audio.arpSettingsRevision!=receipt.settingsRevisions[track];
 const bool delayNewer=audio.delaySettingsRevision!=receipt.delaySettingsRevisions[track];
 const bool reverbNewer=audio.reverbSettingsRevision!=receipt.reverbSettingsRevisions[track];
 if(acceptedNewer||scalarNewer||delayNewer||reverbNewer){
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
