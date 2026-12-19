// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/Processor.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <cstdlib>
#include <iostream>
#include <string_view>
static void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
// Existing test friendship isolates the message handler from receipt servicing.
// The edit still uses the production chain handler, FIFO and audio dispatch.
struct AionJointEffectsProcessorTestAccess {
 static void drainViews(AionProcessor& p){while(p.engine.popView(p.latest)){} }
 static bool storageOwnersMatchAudio(AionProcessor& p,unsigned target){
  const auto audio=p.inspectAudioThread(target).track;
  const auto* delay=p.delayOwner.track(target);const auto* reverb=p.reverbOwner.track(target);
  std::cerr<<"AUDIT superseded storage owners: D bound="<<p.delayOwner.bound()
           <<" revision="<<delay->revision<<" audio="<<audio.delaySettingsRevision
           <<" B bound="<<p.reverbOwner.bound()<<" revision="<<reverb->revision
           <<" audio="<<audio.reverbSettingsRevision<<'\n';
  return p.delayOwner.bound()&&p.reverbOwner.bound()
      &&delay->revision==audio.delaySettingsRevision&&delay->committed==audio.delay
      &&reverb->revision==audio.reverbSettingsRevision&&reverb->committed==audio.reverb
      &&p.delaySettings[target]==audio.delay&&p.reverbSettings[target]==audio.reverb;
 }
 static bool newerChain(AionProcessor& p,int generation,unsigned target){
  auto edit=juce::JSON::parse(R"({"action":"set","track":0,"order":"Q"})");
  edit.getDynamicObject()->setProperty("track",static_cast<int>(target));
  edit.getDynamicObject()->setProperty("generation",generation);
  edit.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
  juce::DynamicObject result;return p.chainRequest(edit,result);
 }
 static const aion::LoopFxSettings& admittedCandidate(AionProcessor& p){return p.fullPreset.candidate;}
 static const aion::ArpOwnedSettings& admittedArp(AionProcessor& p){return p.fullPreset.arp;}
 static const aion::ArpOwnedSettings& arpCache(AionProcessor& p,unsigned track){return p.arpSettings[track];}
 static std::uint64_t catalogCompileCount(AionProcessor& p){return p.fullPresetCatalogCache.compileCount();}
 static std::uint64_t catalogRefreshCount(AionProcessor& p){return p.fullPresetCatalogCache.refreshCount();}
 // Deferred host-state intent plumbing, read-only.
 static juce::ValueTree savedTree(const void* data,int size){
  auto xml=AionProcessor::getXmlFromBinary(data,size);
  return xml!=nullptr?juce::ValueTree::fromXml(*xml):juce::ValueTree{};
 }
 static bool parseIntentNode(AionProcessor& p,const juce::ValueTree& tree,AionProcessor::RestoredFullPreset& out){
  return p.parseFullPresetIntent(tree,out);
 }
 static const AionProcessor::RestoredFullPreset& restoredIntent(AionProcessor& p){return p.restoredFullPreset;}
 static bool hasRestoredIntent(AionProcessor& p){return p.restoredFullPreset.present;}
 // Mirrors setStateInformation's deferred-record assignment so a fixture can hold a
// host-state record while a newer accepted edit is exercised through the production
// service/save gates.
using RestoredIntent=AionProcessor::RestoredFullPreset;
static void installDeferredIntent(AionProcessor& p,const RestoredIntent& intent){
 p.restoredFullPreset=intent;p.restoredFullPreset.intentSerial=p.targetIntentSerials[intent.track];
}
static void serviceRestoredIntent(AionProcessor& p){p.serviceRestoredFullPreset();}
// Complete non-audio state capture, used to prove a rejected load mutates nothing.
 using EqBankCapture=std::remove_reference_t<decltype(std::declval<AionProcessor&>().eqSettings)>;
 using CompBankCapture=std::remove_reference_t<decltype(std::declval<AionProcessor&>().compressorSettings)>;
 using ChainBankCapture=std::remove_reference_t<decltype(std::declval<AionProcessor&>().chainSettings)>;
 using DriveBankCapture=std::remove_reference_t<decltype(std::declval<AionProcessor&>().driveSettings)>;
 using DuskBankCapture=std::remove_reference_t<decltype(std::declval<AionProcessor&>().duskSettings)>;
 using ZigZBankCapture=std::remove_reference_t<decltype(std::declval<AionProcessor&>().zigZSettings)>;
 using GrizBankCapture=std::remove_reference_t<decltype(std::declval<AionProcessor&>().grizSettings)>;
 using ArpBankCapture=std::remove_reference_t<decltype(std::declval<AionProcessor&>().arpSettings)>;
 using DelayBankCapture=std::remove_reference_t<decltype(std::declval<AionProcessor&>().delaySettings)>;
 using ReverbBankCapture=std::remove_reference_t<decltype(std::declval<AionProcessor&>().reverbSettings)>;
 struct DonorState {
  juce::MemoryBlock apvts;
  std::uint32_t midiRevision=0;bool midiEnabled=false;unsigned eqTrack=0;
  std::array<std::uint16_t,aion::MidiSettings::bindingCount> bindings{};
  EqBankCapture eq{};CompBankCapture comp{};ChainBankCapture chain{};DriveBankCapture drives{};
  DuskBankCapture dusk{};ZigZBankCapture zigZ{};GrizBankCapture griz{};
  ArpBankCapture arp{};DelayBankCapture delay{};ReverbBankCapture reverb{};
  bool active=false;unsigned fullTrack=0;std::uint32_t fullRequest=0,fullGeneration=0;bool fullAccepted=false;
  bool intentPresent=false;unsigned intentTrack=0;std::string intentName;double intentBpm=0;std::uint32_t intentSeed=0;int intentVoicing=0;
 };
 static DonorState captureDonor(AionProcessor& p){
  DonorState s;
  if(auto xml=p.parameters.copyState().createXml())AionProcessor::copyXmlToBinary(*xml,s.apvts);
  s.midiRevision=p.midiSettings.revision;s.midiEnabled=p.midiSettings.enabled;s.eqTrack=p.midiSettings.eqTrack;
  s.bindings=p.midiSettings.bindings;
  s.eq=p.eqSettings;s.comp=p.compressorSettings;s.chain=p.chainSettings;s.drives=p.driveSettings;
  s.dusk=p.duskSettings;s.zigZ=p.zigZSettings;s.griz=p.grizSettings;s.arp=p.arpSettings;
  s.delay=p.delaySettings;s.reverb=p.reverbSettings;
  s.active=p.fullPreset.active;s.fullTrack=p.fullPreset.track;s.fullRequest=p.fullPreset.request;
  s.fullGeneration=p.fullPreset.generation;s.fullAccepted=p.fullPreset.accepted;
  s.intentPresent=p.restoredFullPreset.present;s.intentTrack=p.restoredFullPreset.track;
  s.intentName=p.restoredFullPreset.name;s.intentBpm=p.restoredFullPreset.bpm;s.intentSeed=p.restoredFullPreset.seed;
  s.intentVoicing=p.restoredFullPreset.voicing==aion::ArpVoicing::loose?1:0;
  return s;
 }
 static bool donorMatches(AionProcessor& p,const DonorState& s){
  juce::MemoryBlock apvts;if(auto xml=p.parameters.copyState().createXml())AionProcessor::copyXmlToBinary(*xml,apvts);
  if(apvts!=s.apvts)return false;
  if(p.midiSettings.revision!=s.midiRevision||p.midiSettings.enabled!=s.midiEnabled
     ||p.midiSettings.eqTrack!=s.eqTrack||p.midiSettings.bindings!=s.bindings)return false;
  if(p.eqSettings!=s.eq||p.compressorSettings!=s.comp||p.driveSettings!=s.drives||p.duskSettings!=s.dusk
     ||p.zigZSettings!=s.zigZ||p.grizSettings!=s.griz||p.delaySettings!=s.delay||p.reverbSettings!=s.reverb)return false;
  for(unsigned t=0;t<aion::LoopBank::trackCount;++t){
   if(p.chainSettings[t].text()!=s.chain[t].text())return false;
   if(p.arpSettings[t].bpm!=s.arp[t].bpm||p.arpSettings[t].seed!=s.arp[t].seed
      ||p.arpSettings[t].fresh!=s.arp[t].fresh||p.arpSettings[t].controls!=s.arp[t].controls)return false;
  }
  if(p.fullPreset.active!=s.active||p.fullPreset.track!=s.fullTrack||p.fullPreset.request!=s.fullRequest
     ||p.fullPreset.generation!=s.fullGeneration||p.fullPreset.accepted!=s.fullAccepted)return false;
  return p.restoredFullPreset.present==s.intentPresent&&p.restoredFullPreset.track==s.intentTrack
   &&p.restoredFullPreset.name==s.intentName&&p.restoredFullPreset.bpm==s.intentBpm
   &&p.restoredFullPreset.seed==s.intentSeed
   &&(p.restoredFullPreset.voicing==aion::ArpVoicing::loose)==(s.intentVoicing==1);
 }
 // Bounded projection of the private intent record for free test functions.
 struct SavedIntent {bool present=false;unsigned track=0;std::string name;double bpm=0;std::uint32_t seed=0;int voicing=0;};
 static SavedIntent savedIntent(AionProcessor& p,const void* data,int size){
  AionProcessor::RestoredFullPreset intent;SavedIntent out;
  if(!p.parseFullPresetIntent(savedTree(data,size),intent))return out;
  out.present=intent.present;out.track=intent.track;out.name=intent.name;out.bpm=intent.bpm;out.seed=intent.seed;
  out.voicing=intent.voicing==aion::ArpVoicing::loose?1:0;
  return out;
 }
 // Complete per-track settings comparison (all banks, original precision).
 static bool tracksEqual(const aion::LoopView& a,const aion::LoopView& b){
  return a.equalizer==b.equalizer&&a.compressor==b.compressor&&a.signalChain.text()==b.signalChain.text()
   &&a.drives==b.drives&&a.delay==b.delay&&a.reverb==b.reverb&&a.dusk==b.dusk&&a.zigZ==b.zigZ
   &&a.griz==b.griz&&a.arp==b.arp;
 }
 static const aion::DelaySettings& delayCache(AionProcessor& p,unsigned track){return p.delaySettings[track];}
 static const aion::ReverbSettings& reverbCache(AionProcessor& p,unsigned track){return p.reverbSettings[track];}
 static const aion::DelayOwnedTrack& delayOwned(AionProcessor& p,unsigned track){return *p.delayOwner.track(track);}
 static const aion::ReverbOwnedTrack& reverbOwned(AionProcessor& p,unsigned track){return *p.reverbOwner.track(track);}
 static bool reverbOwnedPending(AionProcessor& p,unsigned track){return p.reverbOwner.track(track)->pending;}
 static bool shapeIntentPending(AionProcessor& p,unsigned track,unsigned slot){return p.pendingReverbShapes[track][slot].active;}
 static bool reverbOwnedBound(AionProcessor& p){return p.reverbOwner.bound();}
 static const aion::ArpBankResult& presetReceipt(AionProcessor& p){return p.arpOwner.restoreReceipt();}
 static const aion::LoopView& admissionView(AionProcessor& p){return p.fullPreset.admission;}
 static const aion::EngineView& latestView(AionProcessor& p){return p.latest;}
 static std::uint32_t nextRequestOf(AionProcessor& p){return p.nextRequest;}
 // Read-only audio-published admission readiness: the same mask the production
 // admission path consults, refreshed by the audio owner every callback.
 static bool targetReady(AionProcessor& p,unsigned track){return p.engine.loopFxReady(track);}
 // Production readers used to decode saved bytes back into the complete bank.
 static bool readSavedReverbs(const void* data,int size,aion::ReverbSettingsOwner::Bank& bank){
  auto xml=AionProcessor::getXmlFromBinary(data,size);
  if(xml==nullptr)return false;
  auto state=juce::ValueTree::fromXml(*xml);
  if(!state.isValid())return false;
  return AionProcessor::readReverbs(state,bank);
 }
 static bool readSavedDelays(const void* data,int size,aion::DelaySettingsOwner::Bank& bank){
  auto xml=AionProcessor::getXmlFromBinary(data,size);
  if(xml==nullptr)return false;
  auto state=juce::ValueTree::fromXml(*xml);
  if(!state.isValid())return false;
  return AionProcessor::readDelays(state,bank);
 }
 static bool delayOwnerSet(AionProcessor& p,unsigned track,unsigned parameter,double value,std::uint32_t request){
  return p.delayOwner.set(track,parameter,value,request);
 }
 static bool adoptPresetDelay(AionProcessor& p,const aion::EngineView& view,unsigned track,const aion::DelaySettings& original,
                              const aion::ArpBankResult& receipt,std::uint64_t epoch,std::uint64_t revision){
  return p.delayOwner.adoptPresetTrack(view,track,original,receipt,epoch,revision);
 }
 static bool adoptPresetReverb(AionProcessor& p,const aion::EngineView& view,unsigned track,const aion::ReverbSettings& original,
                               const aion::ArpBankResult& receipt,std::uint64_t epoch,std::uint64_t revision){
  return p.reverbOwner.adoptPresetTrack(view,track,original,receipt,epoch,revision);
 }
 // Unrelated target controls must keep matching the audio the preset committed;
 // the newer member edit may not leave a stale scalar cache behind.
 static bool scalarCachesMatchAudio(AionProcessor& p,unsigned track){
  const auto audio=p.inspectAudioThread(track).track;
  return p.eqSettings[track]==audio.equalizer&&p.compressorSettings[track]==audio.compressor
   &&p.chainSettings[track].text()==audio.signalChain.text()&&p.driveSettings[track]==audio.drives
   &&p.duskSettings[track]==audio.dusk&&p.zigZSettings[track]==audio.zigZ&&p.grizSettings[track]==audio.griz;
 }
 static bool newerDelay(AionProcessor& p,int generation,unsigned target,const char* parameter,double value){
  auto edit=juce::JSON::parse(R"({"action":"set"})");auto* object=edit.getDynamicObject();
  object->setProperty("track",static_cast<int>(target));object->setProperty("parameter",juce::String(parameter));
  object->setProperty("value",value);object->setProperty("generation",generation);
  object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
  juce::DynamicObject result;const bool ok=p.delayRequest(edit,result);
  std::cerr<<"AUDIT newer Delay edit: ok="<<ok<<" queued="<<static_cast<bool>(result.getProperty("queued"))
           <<" request="<<static_cast<juce::int64>(result.getProperty("requestId"))
           <<" error="<<result.getProperty("error").toString()<<'\n';
  return ok;
 }
 static bool newerReverb(AionProcessor& p,int generation,unsigned target,const char* parameter,double value){
  auto edit=juce::JSON::parse(R"({"action":"set"})");auto* object=edit.getDynamicObject();
  object->setProperty("track",static_cast<int>(target));object->setProperty("parameter",juce::String(parameter));
  object->setProperty("value",value);object->setProperty("generation",generation);
  object->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
  juce::DynamicObject result;const bool ok=p.reverbRequest(edit,result);
  std::cerr<<"AUDIT newer Reverb edit: ok="<<ok<<" queued="<<static_cast<bool>(result.getProperty("queued"))
           <<" request="<<static_cast<juce::int64>(result.getProperty("requestId"))
           <<" error="<<result.getProperty("error").toString()<<'\n';
  return ok;
 }
};
static void auditUnreadReadySuperseded(int block,unsigned target){
 auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
 juce::AudioBuffer<float> audio(2,block);audio.clear();juce::MidiBuffer midi;
 p->processBlock(audio,midi);p->serviceOwnersForTest();
 auto snapshot=p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
 const int generation=static_cast<int>(snapshot["generation"]);
 auto apply=juce::JSON::parse(R"json({"operation":"fullPreset","action":"apply","track":0,"name":"Voice (Lead)"})json");
 apply.getDynamicObject()->setProperty("track",static_cast<int>(target));
 apply.getDynamicObject()->setProperty("generation",generation);
 const auto reply=p->request({apply});check(static_cast<bool>(reply["ok"]),"audit full preset admitted");
 const auto request=static_cast<std::uint32_t>(static_cast<juce::int64>(reply["requestId"]));
 bool adopted=false;
 // Delay message receipt consumption until the real audio owner has committed.
 for(unsigned n=0;n<40000&&!adopted;++n){audio.clear();p->processBlock(audio,midi);AionJointEffectsProcessorTestAccess::drainViews(*p);const auto t=p->inspectAudioThread(target).track;adopted=t.eqRequest==request&&t.arpRequest==request;}
 check(adopted,"audit exact full preset identity adopted on audio");
 check(p->fullPresetPending(),"audit receipt is still unread by message owner");
 check(AionJointEffectsProcessorTestAccess::newerChain(*p,generation,target),"audit newer production chain handler admitted");
 audio.clear();p->processBlock(audio,midi);
 check(p->inspectAudioThread(target).track.signalChain.text()=="Q","audit newer chain reached audio");
 snapshot=p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
 check(p->fullPresetReceiptRequest()==request&&p->fullPresetOwnerStatus()==aion::ArpPreparationStatus::ready,
       "audit exact ready receipt retained by the sole owner");
 check(static_cast<juce::int64>(snapshot["fullPresetRequest"])==request,"audit snapshot retains admitted request identity");
 check(static_cast<unsigned>(static_cast<int>(snapshot["fullPresetTarget"]))==target&&static_cast<int>(snapshot["fullPresetGeneration"])==generation,"audit snapshot retains admitted target/generation");
 std::cerr<<"AUDIT unread ready then newer chain: request="<<request
          <<" retained="<<static_cast<juce::int64>(snapshot["fullPresetRequest"])
          <<" pending="<<static_cast<bool>(snapshot["fullPresetPending"])
          <<" status="<<snapshot["fullPresetStatus"].toString()
          <<" accepted="<<static_cast<bool>(snapshot["fullPresetAccepted"])<<'\n';
 check(p->inspectAudioThread(target).track.signalChain.text()=="Q","audit newer chain survives owner service");
 auto* adoptedTracks=snapshot["tracks"].getArray();check(adoptedTracks&&adoptedTracks->getReference(target).getProperty("name",juce::var()).toString().isEmpty(),"superseded request must not partially rename");
 check(!static_cast<bool>(snapshot["fullPresetPending"])&&snapshot["fullPresetStatus"].toString()=="superseded",
       "completed/superseded request must have an explicit superseded terminal status");
 check(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*p,target),
       "superseded chain edit must retain coherent Delay/Reverb owners and caches");
 // Saved-state round trip: the reconciled original Delay/Reverb values and the
 // newer chain Q must survive serialization/restoration, including original metadata.
 const auto expectedAudio=p->inspectAudioThread(target).track;
 juce::MemoryBlock state; p->getStateInformation(state);
 auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
 restored.setStateInformation(state.getData(),static_cast<int>(state.getSize()));
 juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;
 for(unsigned n=0;n<12000;++n){restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);restored.serviceOwnersForTest();const auto t=restored.inspectAudioThread(target).track;if(t.signalChain.text()=="Q"&&t.delay==expectedAudio.delay&&t.reverb==expectedAudio.reverb)break;}
 const auto restoredTrack=restored.inspectAudioThread(target).track;
 check(restoredTrack.signalChain.text()=="Q"&&restoredTrack.delay==expectedAudio.delay&&restoredTrack.reverb==expectedAudio.reverb,"saved-state round trip retains reconciled D/B and newer chain");
}
// Controlled seam for the newer-member ordering case. Audio commits the exact
// full preset first; message-side adoption is then held (only real callbacks run
// and their published views are drained, so the sole owner never reads the
// receipt). The newer Delay/Reverb command goes through the production handler
// directly, exactly as the retained chain case does, because an ordinary
// request() services the receipt before dispatching. Real handler, command FIFO,
// owners and audio dispatch are used; nothing is fabricated.
static void auditNewerMemberEdit(int block,unsigned target,bool reverbCase,bool customName){
 const juce::String label=juce::String("AUDIT member ")+(reverbCase?"reverb":"delay")+" target "+juce::String(static_cast<int>(target))+(customName?" custom-name":" auto-name");
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 const juce::String name=customName?juce::String::fromUTF8("Caf\xC3\xA9 Lead"):juce::String();
 const auto snapshotRequest=juce::JSON::parse(R"({"operation":"snapshot"})");
 auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
 juce::AudioBuffer<float> audio(2,block);audio.clear();juce::MidiBuffer midi;
 p->processBlock(audio,midi);p->serviceOwnersForTest();
 auto snapshot=p->request({snapshotRequest});
 const int generation=static_cast<int>(snapshot["generation"]);
 const unsigned other=target==0?1u:0u;
 const auto otherBefore=p->inspectAudioThread(other).track;
 if(customName){
  auto rename=juce::JSON::parse(R"({"operation":"renameLoop"})");
  rename.getDynamicObject()->setProperty("track",static_cast<int>(target));
  rename.getDynamicObject()->setProperty("name",name);
  expect(static_cast<bool>(p->request({rename})["ok"]),"custom UTF-8 loop name accepted");
 }
 auto apply=juce::JSON::parse(R"json({"operation":"fullPreset","action":"apply","name":"Voice (Lead)"})json");
 apply.getDynamicObject()->setProperty("track",static_cast<int>(target));
 apply.getDynamicObject()->setProperty("generation",generation);
 const auto reply=p->request({apply});
 expect(static_cast<bool>(reply["ok"]),"full preset admitted");
 const auto request=static_cast<std::uint32_t>(static_cast<juce::int64>(reply["requestId"]));
 bool adopted=false;
 for(unsigned n=0;n<40000&&!adopted;++n){audio.clear();p->processBlock(audio,midi);AionJointEffectsProcessorTestAccess::drainViews(*p);
  const auto now=p->inspectAudioThread(target).track;adopted=now.eqRequest==request&&now.arpRequest==request;}
 expect(adopted,"exact preset identity reached audio");
 expect(p->fullPresetPending(),"message-side preset adoption is still unread");
 // Real callbacks only: let the audio-owned adoption fades retire while the
 // message owner still has not consumed the receipt.
 for(unsigned n=0;n<40000;++n){const auto now=p->inspectAudioThread(target).track;
  if(!now.delayTransitioning&&!now.reverbTransitioning)break;
  audio.clear();p->processBlock(audio,midi);AionJointEffectsProcessorTestAccess::drainViews(*p);}
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*p);
 const auto before=p->inspectAudioThread(target).track;
 expect(!before.delayTransitioning&&!before.reverbTransitioning,"audio adoption fades retired");
 expect(before.delay==candidate.delay&&before.reverb==candidate.reverb,"audio committed the exact preset Delay/Reverb base");
 expect(before.delaySettingsRevision==1&&before.reverbSettingsRevision==1,"preset member base revision");
 const double changed=reverbCase?(before.reverb.values[0]==0.7?1.35:0.7):(before.delay.values[3]==0.6?0.3:0.6);
 const bool edited=reverbCase?AionJointEffectsProcessorTestAccess::newerReverb(*p,generation,target,"volume",changed)
                            :AionJointEffectsProcessorTestAccess::newerDelay(*p,generation,target,"mix",changed);
 expect(edited,"newer member scalar edit admitted on the adopted preset base");
 for(unsigned n=0;n<4000&&p->fullPresetPending();++n){audio.clear();p->processBlock(audio,midi);p->serviceOwnersForTest();}
 expect(!p->fullPresetPending(),"older full preset reached an explicit terminal state");
 const auto after=p->inspectAudioThread(target).track;
 std::cerr<<"AUDIT member terminal: status="<<p->fullPresetStatusText()<<" accepted="<<p->fullPresetAccepted()
          <<" delayRev="<<after.delaySettingsRevision<<" reverbRev="<<after.reverbSettingsRevision
          <<" mix="<<after.delay.values[3]<<" volume="<<after.reverb.values[0]<<" newer="<<changed<<'\n';
 auto expectedDelay=candidate.delay;auto expectedReverb=candidate.reverb;
 if(reverbCase)expect(aion::setReverbControl(expectedReverb,0,changed),"reverb expectation");
 else expect(aion::setDelayControl(expectedDelay,3,changed),"delay expectation");
 expect(after.delay==expectedDelay&&after.reverb==expectedReverb,"newer member value sits on the committed preset base");
 expect(reverbCase?after.reverbSettingsRevision==before.reverbSettingsRevision+1:after.delaySettingsRevision==before.delaySettingsRevision+1,
        "newer member revision advanced exactly once");
 expect(reverbCase?after.delaySettingsRevision==before.delaySettingsRevision:after.reverbSettingsRevision==before.reverbSettingsRevision,
        "unchanged member revision is retained");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*p,target),"member owners/caches match audio after the newer edit");
 expect(AionJointEffectsProcessorTestAccess::scalarCachesMatchAudio(*p,target),"unrelated target controls keep their committed preset values");
 expect(AionJointEffectsProcessorTestAccess::delayCache(*p,target)==after.delay&&AionJointEffectsProcessorTestAccess::reverbCache(*p,target)==after.reverb,"Processor member caches match audio");
 snapshot=p->request({snapshotRequest});
 expect(static_cast<juce::int64>(snapshot["fullPresetRequest"])==request,"terminal keeps the admitted request identity");
 expect(static_cast<int>(snapshot["fullPresetTarget"])==static_cast<int>(target),"terminal keeps the admitted target");
 expect(static_cast<juce::int64>(snapshot["fullPresetGeneration"])==generation,"terminal keeps the admitted generation");
 expect(!static_cast<bool>(snapshot["fullPresetPending"]),"terminal record is not pending");
 expect(!static_cast<bool>(snapshot["fullPresetAccepted"]),"superseded preset is not reported as adopted");
 expect(snapshot["fullPresetStatus"].toString()=="superseded","newer member edit terminates the older preset as superseded");
 expect(snapshot["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString()==name,
        "target keeps its exact name and is never renamed from the stale candidate");
 expect(p->inspectAudioThread(other).track.delay==otherBefore.delay&&p->inspectAudioThread(other).track.reverb==otherBefore.reverb
        &&p->inspectAudioThread(other).track.signalChain.text()==otherBefore.signalChain.text(),"independent nonmember track is untouched");
 // Saved state: the newer member and the unchanged counterpart must round trip.
 juce::MemoryBlock state;p->getStateInformation(state);
 auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
 restored.setStateInformation(state.getData(),static_cast<int>(state.getSize()));
 juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;bool restoredMatch=false;
 for(unsigned n=0;n<20000&&!restoredMatch;++n){restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);restored.serviceOwnersForTest();
  const auto t=restored.inspectAudioThread(target).track;
  restoredMatch=t.delay==after.delay&&t.reverb==after.reverb&&t.signalChain.text()==after.signalChain.text();}
 expect(restoredMatch,"saved state restores the newer member and the unchanged counterpart");
 expect(restored.inspectAudioThread(other).track.delay==otherBefore.delay,"saved state keeps the nonmember track");
 // Repeated service must not detach the owners or revive the stale candidate.
 for(unsigned n=0;n<6;++n){audio.clear();p->processBlock(audio,midi);p->serviceOwnersForTest();}
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*p,target),"repeated service keeps member owners coherent");
 expect(p->inspectAudioThread(target).track.delay==expectedDelay&&p->inspectAudioThread(target).track.reverb==expectedReverb,
        "repeated service does not revive the stale candidate");
 // A fresh user command still succeeds without re-preparing the preset original.
 const double second=reverbCase?(changed==1.35?1.1:1.35):(changed==0.6?0.45:0.6);
 const bool fresh=reverbCase?AionJointEffectsProcessorTestAccess::newerReverb(*p,generation,target,"volume",second)
                           :AionJointEffectsProcessorTestAccess::newerDelay(*p,generation,target,"mix",second);
 expect(fresh,"fresh member command admitted after the superseded terminal");
 for(unsigned n=0;n<2000;++n){audio.clear();p->processBlock(audio,midi);p->serviceOwnersForTest();
  const auto t=p->inspectAudioThread(target).track;if((reverbCase?t.reverb.values[0]:t.delay.values[3])==second)break;}
 const auto finalAudio=p->inspectAudioThread(target).track;
 expect((reverbCase?finalAudio.reverb.values[0]:finalAudio.delay.values[3])==second,"fresh member command reached audio on the adopted base");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*p,target),"member owners stay coherent after the fresh command");
 std::cerr<<"AUDIT newer member edit: "<<label<<" status=superseded request="<<request<<'\n';
}
// A member command for the preset's own target while the admitted audio
// transaction is still preparing must follow one bounded policy: refuse it
// before admission, never retarget it, and leave the admitted preset intact.
static void auditMemberEditWhilePending(int block,unsigned target){
 const juce::String label=juce::String("AUDIT member while pending target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 const auto snapshotRequest=juce::JSON::parse(R"({"operation":"snapshot"})");
 auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
 juce::AudioBuffer<float> audio(2,block);audio.clear();juce::MidiBuffer midi;
 p->processBlock(audio,midi);p->serviceOwnersForTest();
 auto snapshot=p->request({snapshotRequest});
 const int generation=static_cast<int>(snapshot["generation"]);
 auto apply=juce::JSON::parse(R"json({"operation":"fullPreset","action":"apply","name":"Voice (Lead)"})json");
 apply.getDynamicObject()->setProperty("track",static_cast<int>(target));
 apply.getDynamicObject()->setProperty("generation",generation);
 const auto reply=p->request({apply});
 expect(static_cast<bool>(reply["ok"]),"full preset admitted");
 const auto request=static_cast<std::uint32_t>(static_cast<juce::int64>(reply["requestId"]));
 expect(p->fullPresetPending(),"admitted preset is pending");
 // No callback yet: the audio transaction has not produced its receipt.
 const bool refused=AionJointEffectsProcessorTestAccess::newerDelay(*p,generation,target,"mix",0.9);
 expect(!refused,"member edit during preset preparation is refused before admission");
 expect(!AionJointEffectsProcessorTestAccess::delayOwned(*p,target).pending&&AionJointEffectsProcessorTestAccess::delayOwned(*p,target).revision==0,
        "refused member edit leaves no pending or committed Delay command");
 expect(p->fullPresetPending(),"refused member edit keeps the admitted preset pending");
 for(unsigned n=0;n<4000&&p->fullPresetPending();++n){audio.clear();p->processBlock(audio,midi);p->serviceOwnersForTest();}
 expect(!p->fullPresetPending()&&p->fullPresetAccepted()&&p->fullPresetStatusText()=="ready","admitted preset still commits after the refused edit");
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*p);
 const auto committed=p->inspectAudioThread(target).track;
 expect(committed.delay==candidate.delay&&committed.reverb==candidate.reverb,"refused member edit did not supersede the preset audio");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*p,target),"member owners match the committed preset");
 snapshot=p->request({snapshotRequest});
 expect(static_cast<juce::int64>(snapshot["fullPresetRequest"])==request,"preset keeps its admitted request identity");
 // A genuinely new command after actual readiness succeeds.
 const bool recovered=AionJointEffectsProcessorTestAccess::newerDelay(*p,generation,target,"mix",0.9);
 expect(recovered,"fresh member edit admitted after the preset committed");
 for(unsigned n=0;n<2000;++n){audio.clear();p->processBlock(audio,midi);p->serviceOwnersForTest();
  if(p->inspectAudioThread(target).track.delay.values[3]==0.9)break;}
 const auto finalAudio=p->inspectAudioThread(target).track;
 expect(finalAudio.delay.values[3]==0.9&&finalAudio.delaySettingsRevision==committed.delaySettingsRevision+1,
        "fresh member edit applied on the committed preset base");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*p,target),"member owners stay coherent after recovery");
}
// Unlike the handler seam, a real CC reaches audio before any message-side
// syncFullPresetMemberBase call. Keep its receipt unread until snapshot service.
static void auditUnreadMidiMember(int block,unsigned target,bool reverbCase){
 auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;midi.ensureSize(4096);
 const auto pump=[&]{audio.clear();p->processBlock(audio,midi);midi.clear();};
 const auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
 pump();(void)snap();
 // Configure a real persisted mapping using the same schema as native MIDI tests.
 juce::MemoryBlock state;p->getStateInformation(state);
 auto xml=p->getXmlFromBinary(state.getData(),static_cast<int>(state.getSize()));
 auto* mapping=xml->getChildByName("MidiSettings");check(mapping!=nullptr,"MIDI audit settings exist");
 mapping->setAttribute("enabled",1);mapping->setAttribute("eqTrack",static_cast<int>(target));
 mapping->setAttribute(reverbCase?"binding153":"binding150",static_cast<int>(aion::midiBinding(2,20)));
 p->copyXmlToBinary(*xml,state);p->setStateInformation(state.getData(),static_cast<int>(state.getSize()));
 bool ready=false;juce::var snapshot;
 for(unsigned n=0;n<2000&&!ready;++n){pump();snapshot=snap();const auto row=snapshot["tracks"][static_cast<int>(target)];
  ready=static_cast<bool>(row["delayReady"])&&static_cast<bool>(row["reverbReady"]);}
 check(ready,"MIDI audit configured owners ready");
 // Independent nonmember track and a custom UTF-8 target name, both set through
 // production commands before the preset is admitted (never around the CC).
 const unsigned other=target==0?1u:0u;
 const auto otherBefore=p->inspectAudioThread(other).track;
 const juce::String customName=juce::String::fromUTF8("Mid\xC3\xA9 UDI");
 {auto rename=juce::JSON::parse(R"({"operation":"renameLoop"})");
  rename.getDynamicObject()->setProperty("track",static_cast<int>(target));
  rename.getDynamicObject()->setProperty("name",customName);
  check(static_cast<bool>(p->request({rename})["ok"]),"MIDI audit custom name accepted");}
 const int generation=static_cast<int>(snapshot["generation"]);
 auto apply=juce::JSON::parse(R"json({"operation":"fullPreset","action":"apply","name":"Voice (Lead)"})json");
 apply.getDynamicObject()->setProperty("track",static_cast<int>(target));apply.getDynamicObject()->setProperty("generation",generation);
 const auto reply=p->request({apply});check(static_cast<bool>(reply["ok"]),"MIDI audit preset admitted");
 const auto request=static_cast<std::uint32_t>(static_cast<juce::int64>(reply["requestId"]));
 bool adopted=false;
 for(unsigned n=0;n<40000&&!adopted;++n){pump();AionJointEffectsProcessorTestAccess::drainViews(*p);const auto t=p->inspectAudioThread(target).track;
  adopted=t.eqRequest==request&&t.arpRequest==request&&!t.delayTransitioning&&!t.reverbTransitioning;}
 check(adopted&&p->fullPresetPending(),"MIDI audit audio ready with preset receipt unread");
 const auto before=p->inspectAudioThread(target).track;
 midi.addEvent(juce::MidiMessage::controllerEvent(1,20,127),17);pump();
 const auto after=p->inspectAudioThread(target).track;
 check(reverbCase?(after.reverb.values[0]==aion::reverbMidiValue(0,127)&&after.reverbSettingsRevision==before.reverbSettingsRevision+1)
                 :(after.delay.values[3]==aion::delayMidiValue(3,127)&&after.delaySettingsRevision==before.delaySettingsRevision+1),
       "MIDI audit real CC changed audio before message adoption");
 snapshot=snap();
 std::cerr<<"AUDIT unread MIDI member: target="<<target<<" member="<<(reverbCase?"B":"D")
          <<" status="<<snapshot["fullPresetStatus"].toString()<<'\n';
 check(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*p,target),
       "AUDIT FAILURE: unread MIDI member receipt must reconcile from the committed preset base");
 // Truthful terminal identity plus exact changed/counterpart/cache/name state.
 const juce::String label=juce::String("AUDIT unread MIDI member target ")+juce::String(static_cast<int>(target))+(reverbCase?" reverb":" delay");
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 expect(!static_cast<bool>(snapshot["fullPresetPending"]),"terminal record is not pending");
 expect(!static_cast<bool>(snapshot["fullPresetAccepted"]),"superseded preset is not reported as adopted");
 expect(static_cast<juce::int64>(snapshot["fullPresetRequest"])==request,"terminal keeps the admitted request identity");
 expect(static_cast<int>(snapshot["fullPresetTarget"])==static_cast<int>(target),"terminal keeps the admitted target");
 expect(static_cast<juce::int64>(snapshot["fullPresetGeneration"])==generation,"terminal keeps the admitted generation");
 expect(snapshot["fullPresetStatus"].toString()=="superseded","newer member MIDI terminates the older preset as superseded");
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*p);
 auto expectedDelay=candidate.delay;auto expectedReverb=candidate.reverb;
 if(reverbCase)expect(aion::setReverbControl(expectedReverb,0,aion::reverbMidiValue(0,127)),"reverb expectation");
 else expect(aion::setDelayControl(expectedDelay,3,aion::delayMidiValue(3,127)),"delay expectation");
 const auto finalAudio=p->inspectAudioThread(target).track;
 expect(finalAudio.delay==expectedDelay&&finalAudio.reverb==expectedReverb,"changed member sits on the committed preset base");
 expect(reverbCase?finalAudio.reverbSettingsRevision==before.reverbSettingsRevision+1:finalAudio.delaySettingsRevision==before.delaySettingsRevision+1,
        "changed member advanced exactly one revision");
 expect(reverbCase?finalAudio.delaySettingsRevision==before.delaySettingsRevision:finalAudio.reverbSettingsRevision==before.reverbSettingsRevision,
        "untouched counterpart revision is retained");
 expect(AionJointEffectsProcessorTestAccess::delayCache(*p,target)==finalAudio.delay&&AionJointEffectsProcessorTestAccess::reverbCache(*p,target)==finalAudio.reverb,
        "Processor member caches match audio");
 expect(AionJointEffectsProcessorTestAccess::scalarCachesMatchAudio(*p,target),"unrelated target controls keep their committed preset values");
 expect(snapshot["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString()==customName,
        "custom name survives and is never replaced by the stale candidate");
 expect(p->inspectAudioThread(other).track.delay==otherBefore.delay&&p->inspectAudioThread(other).track.reverb==otherBefore.reverb
        &&p->inspectAudioThread(other).track.signalChain.text()==otherBefore.signalChain.text(),"independent nonmember track is untouched");
}
// A short burst of mapped CCs with distinct sample offsets, all applied by audio
// before any message-side service: one seeded preset base plus a contiguous
// member receipt replay, then repeated service, a fresh command and saved state.
static void auditUnreadMidiBurst(int block,unsigned target,bool reverbCase){
 auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;midi.ensureSize(4096);
 const auto pump=[&]{audio.clear();p->processBlock(audio,midi);midi.clear();};
 const auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
 pump();(void)snap();
 juce::MemoryBlock state;p->getStateInformation(state);
 auto xml=p->getXmlFromBinary(state.getData(),static_cast<int>(state.getSize()));
 auto* mapping=xml->getChildByName("MidiSettings");check(mapping!=nullptr,"MIDI burst settings exist");
 mapping->setAttribute("enabled",1);mapping->setAttribute("eqTrack",static_cast<int>(target));
 mapping->setAttribute(reverbCase?"binding153":"binding150",static_cast<int>(aion::midiBinding(2,20)));
 p->copyXmlToBinary(*xml,state);p->setStateInformation(state.getData(),static_cast<int>(state.getSize()));
 bool ready=false;juce::var snapshot;
 for(unsigned n=0;n<2000&&!ready;++n){pump();snapshot=snap();const auto row=snapshot["tracks"][static_cast<int>(target)];
  ready=static_cast<bool>(row["delayReady"])&&static_cast<bool>(row["reverbReady"]);}
 check(ready,"MIDI burst configured owners ready");
 const unsigned other=target==0?1u:0u;
 const auto otherBefore=p->inspectAudioThread(other).track;
 const int generation=static_cast<int>(snapshot["generation"]);
 auto apply=juce::JSON::parse(R"json({"operation":"fullPreset","action":"apply","name":"Voice (Lead)"})json");
 apply.getDynamicObject()->setProperty("track",static_cast<int>(target));apply.getDynamicObject()->setProperty("generation",generation);
 const auto reply=p->request({apply});check(static_cast<bool>(reply["ok"]),"MIDI burst preset admitted");
 const auto request=static_cast<std::uint32_t>(static_cast<juce::int64>(reply["requestId"]));
 bool adopted=false;
 for(unsigned n=0;n<40000&&!adopted;++n){pump();AionJointEffectsProcessorTestAccess::drainViews(*p);const auto t=p->inspectAudioThread(target).track;
  adopted=t.eqRequest==request&&t.arpRequest==request&&!t.delayTransitioning&&!t.reverbTransitioning;}
 check(adopted&&p->fullPresetPending(),"MIDI burst audio ready with preset receipt unread");
 const auto before=p->inspectAudioThread(target).track;
 // Distinct offsets inside one callback; nothing is serviced between them.
 midi.addEvent(juce::MidiMessage::controllerEvent(1,20,64),17);
 midi.addEvent(juce::MidiMessage::controllerEvent(1,20,96),33);
 midi.addEvent(juce::MidiMessage::controllerEvent(1,20,127),49);
 pump();
 const auto after=p->inspectAudioThread(target).track;
 check(reverbCase?(after.reverb.values[0]==aion::reverbMidiValue(0,127)&&after.reverbSettingsRevision==before.reverbSettingsRevision+3)
                 :(after.delay.values[3]==aion::delayMidiValue(3,127)&&after.delaySettingsRevision==before.delaySettingsRevision+3),
       "MIDI burst advanced audio once per CC before message adoption");
 snapshot=snap();
 const juce::String label=juce::String("AUDIT MIDI burst target ")+juce::String(static_cast<int>(target))+(reverbCase?" reverb":" delay");
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*p,target),"owners replay every contiguous member receipt");
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*p);
 auto expectedDelay=candidate.delay;auto expectedReverb=candidate.reverb;
 if(reverbCase)expect(aion::setReverbControl(expectedReverb,0,aion::reverbMidiValue(0,127)),"reverb expectation");
 else expect(aion::setDelayControl(expectedDelay,3,aion::delayMidiValue(3,127)),"delay expectation");
 const auto finalAudio=p->inspectAudioThread(target).track;
 expect(finalAudio.delay==expectedDelay&&finalAudio.reverb==expectedReverb,"burst result sits on the committed preset base");
 expect(reverbCase?finalAudio.reverbSettingsRevision==before.reverbSettingsRevision+3:finalAudio.delaySettingsRevision==before.delaySettingsRevision+3,
        "every burst revision is replayed exactly once");
 expect(!static_cast<bool>(snapshot["fullPresetAccepted"])&&snapshot["fullPresetStatus"].toString()=="superseded",
        "burst keeps the older preset's truthful superseded terminal");
 expect(static_cast<juce::int64>(snapshot["fullPresetRequest"])==request,"burst terminal keeps the admitted request identity");
 expect(p->inspectAudioThread(other).track.delay==otherBefore.delay&&p->inspectAudioThread(other).track.reverb==otherBefore.reverb,
        "burst leaves the independent nonmember track untouched");
 // Repeated service must not detach the owners or replay anything again.
 for(unsigned n=0;n<6;++n){pump();p->serviceOwnersForTest();}
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*p,target),"repeated service keeps the replayed owners coherent");
 expect(p->inspectAudioThread(target).track.delay==expectedDelay&&p->inspectAudioThread(target).track.reverb==expectedReverb,
        "repeated service does not replay the burst into the audio state");
 // A fresh user command after the burst still applies on the adopted base.
 const double fresh=reverbCase?aion::reverbMidiValue(0,90):aion::delayMidiValue(3,90);
 const bool accepted=reverbCase?AionJointEffectsProcessorTestAccess::newerReverb(*p,generation,target,"volume",fresh)
                              :AionJointEffectsProcessorTestAccess::newerDelay(*p,generation,target,"mix",fresh);
 expect(accepted,"fresh member command admitted after the burst");
 for(unsigned n=0;n<2000;++n){pump();p->serviceOwnersForTest();
  const auto t=p->inspectAudioThread(target).track;if((reverbCase?t.reverb.values[0]:t.delay.values[3])==fresh)break;}
 const auto freshAudio=p->inspectAudioThread(target).track;
 expect((reverbCase?freshAudio.reverb.values[0]:freshAudio.delay.values[3])==fresh,"fresh member command reached audio");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*p,target),"owners stay coherent after the fresh command");
 // Production saved state keeps the exact replayed member and the counterpart.
 juce::MemoryBlock saved;p->getStateInformation(saved);
 auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
 restored.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
 juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;bool restoredMatch=false;
 for(unsigned n=0;n<20000&&!restoredMatch;++n){restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);restored.serviceOwnersForTest();
  const auto t=restored.inspectAudioThread(target).track;
  restoredMatch=t.delay==freshAudio.delay&&t.reverb==freshAudio.reverb&&t.signalChain.text()==freshAudio.signalChain.text();}
 expect(restoredMatch,"saved state restores the replayed member and the unchanged counterpart");
 expect(restored.inspectAudioThread(other).track.delay==otherBefore.delay,"saved state keeps the nonmember track");
}
// Production fixture for the worker-prepared Reverb SHAPE ordering. The whole
// stimulus is real: persisted MIDI mapping, real MidiBuffer CCs, the production
// shape-intent queue, the preparation worker and the normal owner result
// consumer. Only message-side preset adoption is withheld where a case says so.
struct PresetShapeFixture {
 std::unique_ptr<AionProcessor> p=std::make_unique<AionProcessor>();
 juce::AudioBuffer<float> audio;
 juce::MidiBuffer midi;
 juce::var snapshot;
 unsigned target=0;
 int generation=0;
 std::uint32_t request=0;
 PresetShapeFixture(int block,unsigned track,const char* binding,const char* binding2=nullptr):audio(2,block),target(track){
  p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);midi.ensureSize(4096);
  pump();(void)snap();
  juce::MemoryBlock state;p->getStateInformation(state);
  auto xml=p->getXmlFromBinary(state.getData(),static_cast<int>(state.getSize()));
  auto* mapping=xml->getChildByName("MidiSettings");check(mapping!=nullptr,"shape fixture settings exist");
  mapping->setAttribute("enabled",1);mapping->setAttribute("eqTrack",static_cast<int>(target));
  mapping->setAttribute(binding,static_cast<int>(aion::midiBinding(2,20)));
  if(binding2!=nullptr)mapping->setAttribute(binding2,static_cast<int>(aion::midiBinding(2,21)));
  p->copyXmlToBinary(*xml,state);p->setStateInformation(state.getData(),static_cast<int>(state.getSize()));
  bool ready=false;
  for(unsigned n=0;n<2000&&!ready;++n){pump();snapshot=snap();const auto row=snapshot["tracks"][static_cast<int>(target)];
   ready=static_cast<bool>(row["delayReady"])&&static_cast<bool>(row["reverbReady"]);}
  check(ready,"shape fixture owners ready");
  generation=static_cast<int>(snapshot["generation"]);
 }
 void pump(){audio.clear();p->processBlock(audio,midi);midi.clear();}
 juce::var snap(){return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});}
 void cc(unsigned value,unsigned offset=17,unsigned number=20){midi.addEvent(juce::MidiMessage::controllerEvent(1,number,value),static_cast<int>(offset));}
 juce::MemoryBlock save(){juce::MemoryBlock block;p->getStateInformation(block);return block;}
 // Production stopped-lifecycle reprepare, serialized with the message owner.
 void reprepare(double rate){p->prepareToPlay(rate,audio.getNumSamples());}
 // Bounded test wait: drive real callbacks/services until the documented
 // transition/edit acknowledgements allow a fresh member command, then admit it.
 bool admitFresh(const char* parameter,double value){
  for(unsigned attempt=0;attempt<64;++attempt){
   for(unsigned n=0;n<8;++n){pump();p->serviceOwnersForTest();}
   if(AionJointEffectsProcessorTestAccess::newerReverb(*p,generation,target,parameter,value))return true;
  }
  return false;
 }
 bool applyPreset(const char* name="Voice (Lead)"){return applyPresetFor(target,generation,name);}
 bool applyPresetFor(unsigned track,int generationValue,const char* name="Voice (Lead)"){
  auto apply=juce::JSON::parse(R"json({"operation":"fullPreset","action":"apply","name":"Voice (Lead)"})json");
  apply.getDynamicObject()->setProperty("track",static_cast<int>(track));
  apply.getDynamicObject()->setProperty("generation",generationValue);
  apply.getDynamicObject()->setProperty("name",juce::String(name));
  const auto reply=p->request({apply});
  request=static_cast<std::uint32_t>(static_cast<juce::int64>(reply["requestId"]));
  return static_cast<bool>(reply["ok"]);
 }
 // Real callbacks only until the exact preset identity is on audio; the published
 // views are drained so the sole owner never reads the preset receipt.
 bool awaitPresetAdoption(){
  for(unsigned n=0;n<40000;++n){pump();AionJointEffectsProcessorTestAccess::drainViews(*p);
   const auto t=p->inspectAudioThread(target).track;
   if(t.eqRequest==request&&t.arpRequest==request&&!t.delayTransitioning&&!t.reverbTransitioning)return p->fullPresetPending();}
  return false;
 }
 bool clear(unsigned track){
  auto command=juce::JSON::parse(R"({"operation":"loop","action":"clear","track":0})");
  command.getDynamicObject()->setProperty("track",static_cast<int>(track));
  command.getDynamicObject()->setProperty("generation",generation);
  command.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
  return static_cast<bool>(p->request({command})["ok"]);
 }
};
static aion::ReverbSettings shapeExpected(const aion::ReverbSettings& base,unsigned control,double value){
 auto expected=base;check(aion::setReverbControl(expected,control,value),"shape expectation");return expected;
}
// Records the latest intent per member while preparation is pending, then the
// exact worker-adopted value. Duration (control 2) and Decay (control 3) travel
// the same prepared path, so both are covered from separate cases.
static void auditPresetShapeEdit(int block,unsigned target,bool decayCase,bool customName){
 const juce::String label=juce::String("AUDIT preset shape ")+(decayCase?"decay":"duration")+" target "+juce::String(static_cast<int>(target))+(customName?" custom-name":" auto-name");
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,decayCase?"binding158":"binding157");
 const unsigned other=target==0?1u:0u;
 const auto otherBefore=f.p->inspectAudioThread(other).track;
 const juce::String customNameText=juce::String::fromUTF8("Sh\xC3\xA1pe Lead");
 if(customName){auto rename=juce::JSON::parse(R"({"operation":"renameLoop"})");
  rename.getDynamicObject()->setProperty("track",static_cast<int>(target));
  rename.getDynamicObject()->setProperty("name",customNameText);
  expect(static_cast<bool>(f.p->request({rename})["ok"]),"custom UTF-8 loop name accepted");}
 expect(f.applyPreset(),"full preset admitted");
 expect(f.awaitPresetAdoption(),"exact preset identity reached audio with the receipt unread");
 const auto base=f.p->inspectAudioThread(target).track;
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
 const unsigned control=decayCase?3u:2u;
 const unsigned slider=decayCase?5u:4u;
 const double value=aion::reverbMidiValue(slider,decayCase?64:48);
 const auto expected=shapeExpected(candidate.reverb,control,value);
 expect(expected.values[control]!=candidate.reverb.values[control],"stimulus changes the committed shape value");
 // One real CC while message adoption is still withheld: audio only publishes the
 // bounded intent, so the committed shape must not move yet.
 f.cc(decayCase?64:48);f.pump();
 const auto intentOnly=f.p->inspectAudioThread(target).track;
 expect(intentOnly.reverb==base.reverb&&intentOnly.reverbSettingsRevision==base.reverbSettingsRevision,
        "shape CC alone publishes only an intent");
 // One message service: the preset base is established, the intent is accepted by
 // the single owner and handed to the worker. Audio still holds the old shape.
 f.snapshot=f.snap();
 const auto accepted=f.p->inspectAudioThread(target).track;
 expect(accepted.reverb==base.reverb&&accepted.reverbSettingsRevision==base.reverbSettingsRevision,
        "old shape is retained until the worker adopts");
 expect(AionJointEffectsProcessorTestAccess::reverbOwnedPending(*f.p,target),"worker-prepared edit owns the member");
 expect(f.snapshot["fullPresetStatus"].toString()=="superseded"&&!static_cast<bool>(f.snapshot["fullPresetAccepted"]),
        "newer shape supersedes whole-preset presentation adoption");
 expect(static_cast<juce::int64>(f.snapshot["fullPresetRequest"])==f.request,"terminal keeps the admitted request identity");
 // Drive real callbacks/services until the worker installs the new impulse.
 bool adopted=false;
 for(unsigned n=0;n<40000&&!adopted;++n){f.pump();f.p->serviceOwnersForTest();
  const auto t=f.p->inspectAudioThread(target).track;
  adopted=t.reverb==expected&&t.reverbSettingsRevision==base.reverbSettingsRevision+1;}
 expect(adopted,"worker-adopted shape commits the exact new value and one revision");
 const auto settled=f.p->inspectAudioThread(target).track;
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"member owners and caches match the adopted shape");
 expect(AionJointEffectsProcessorTestAccess::reverbCache(*f.p,target)==expected,"Processor Reverb cache matches the adopted shape");
 expect(settled.delay==candidate.delay&&settled.delaySettingsRevision==base.delaySettingsRevision,
        "Delay counterpart keeps its committed preset values");
 expect(AionJointEffectsProcessorTestAccess::scalarCachesMatchAudio(*f.p,target),"unrelated target controls keep their committed values");
 // The inactive Machine bank and its preset identity are not rewritten.
 expect(settled.reverb.plate==candidate.reverb.plate&&settled.reverb.machinePreset==candidate.reverb.machinePreset
        &&settled.reverb.engine==candidate.reverb.engine,"the other Reverb bank and engine metadata are preserved");
 expect(settled.reverb.room==candidate.reverb.room&&settled.reverb.values[0]==candidate.reverb.values[0]
        &&settled.reverb.values[1]==candidate.reverb.values[1]&&settled.reverb.values[4]==candidate.reverb.values[4]
        &&settled.reverb.values[5]==candidate.reverb.values[5],"unrelated Reverb controls and room are preserved");
 expect(f.snapshot["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString()==(customName?customNameText:juce::String()),
        "target name is kept and never renamed from the stale candidate");
 expect(f.p->inspectAudioThread(other).track.delay==otherBefore.delay&&f.p->inspectAudioThread(other).track.reverb==otherBefore.reverb,
        "independent nonmember track is untouched");
 // Repeated service must not detach the owners or replay the shape.
 for(unsigned n=0;n<6;++n){f.pump();f.p->serviceOwnersForTest();}
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"repeated service keeps the adopted shape coherent");
 expect(f.p->inspectAudioThread(target).track.reverb==expected&&f.p->inspectAudioThread(target).track.reverbSettingsRevision==settled.reverbSettingsRevision,
        "repeated service does not replay or detach the adopted shape");
 // Production saved state restores the exact adopted shape and its counterpart.
 juce::MemoryBlock saved;f.p->getStateInformation(saved);
 auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
 restored.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
 juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;bool restoredMatch=false;
 for(unsigned n=0;n<20000&&!restoredMatch;++n){restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);restored.serviceOwnersForTest();
  const auto t=restored.inspectAudioThread(target).track;
  restoredMatch=t.reverb==expected&&t.delay==settled.delay&&t.signalChain.text()==settled.signalChain.text();}
 expect(restoredMatch,"saved state restores the adopted shape, Delay counterpart and chain");
 expect(restored.inspectAudioThread(other).track.reverb==otherBefore.reverb,"saved state keeps the nonmember track");
 std::cerr<<"AUDIT shape edit: "<<label<<" status=superseded revision="<<settled.reverbSettingsRevision<<'\n';
}
// A short burst of shape CCs while the first worker preparation is still owned:
// the documented policy stores the latest accepted intent per member, so exactly
// one further prepared edit commits with the newest value.
static void auditPresetShapeBurst(int block,unsigned target,bool decayCase){
 const juce::String label=juce::String("AUDIT preset shape burst ")+(decayCase?"decay":"duration")+" target "+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,decayCase?"binding158":"binding157");
 expect(f.applyPreset(),"full preset admitted");
 expect(f.awaitPresetAdoption(),"exact preset identity reached audio with the receipt unread");
 const auto base=f.p->inspectAudioThread(target).track;
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
 const unsigned control=decayCase?3u:2u;const unsigned slider=decayCase?5u:4u;
 const double first=aion::reverbMidiValue(slider,32);
 const double second=aion::reverbMidiValue(slider,64);
 const double third=aion::reverbMidiValue(slider,96);
 // First CC + one service: the owner accepts and hands it to the worker.
 f.cc(32);f.pump();f.snapshot=f.snap();
 expect(AionJointEffectsProcessorTestAccess::reverbOwnedPending(*f.p,target),"first shape edit owns the member");
 expect(f.p->inspectAudioThread(target).track.reverb==base.reverb,"old shape retained while preparing");
 // Burst while that preparation is pending; nothing is serviced between the CCs.
 f.cc(64,33);f.cc(96,49);f.pump();
 std::cerr<<"AUDIT burst after pump: audioRev="<<f.p->inspectAudioThread(target).track.reverbSettingsRevision
          <<" ownerPending="<<AionJointEffectsProcessorTestAccess::reverbOwnedPending(*f.p,target)
          <<" intentSlot="<<AionJointEffectsProcessorTestAccess::shapeIntentPending(*f.p,target,0)<<'\n';
 f.snapshot=f.snap();
 std::cerr<<"AUDIT burst after service: audioRev="<<f.p->inspectAudioThread(target).track.reverbSettingsRevision
          <<" ownerPending="<<AionJointEffectsProcessorTestAccess::reverbOwnedPending(*f.p,target)
          <<" ownerRev="<<AionJointEffectsProcessorTestAccess::reverbOwned(*f.p,target).revision
          <<" intentSlot="<<AionJointEffectsProcessorTestAccess::shapeIntentPending(*f.p,target,0)<<'\n';
 bool settled=false;
 for(unsigned n=0;n<40000&&!settled;++n){f.pump();f.p->serviceOwnersForTest();
  const auto t=f.p->inspectAudioThread(target).track;
  settled=t.reverb==shapeExpected(candidate.reverb,control,third)&&t.reverbSettingsRevision==base.reverbSettingsRevision+2;}
 std::cerr<<"AUDIT burst state: duration="<<f.p->inspectAudioThread(target).track.reverb.values[control]
          <<" want="<<third<<" rev="<<f.p->inspectAudioThread(target).track.reverbSettingsRevision
          <<" base="<<base.reverbSettingsRevision<<" ownerPending="<<AionJointEffectsProcessorTestAccess::reverbOwnedPending(*f.p,target)
          <<" ownerRev="<<AionJointEffectsProcessorTestAccess::reverbOwned(*f.p,target).revision<<'\n';
 expect(settled,"burst coalesces to the latest accepted intent with exactly one extra revision");
 const auto finalAudio=f.p->inspectAudioThread(target).track;
 expect(finalAudio.reverb.values[control]==third,"latest burst value wins");
 expect(finalAudio.reverb.values[control]!=second&&finalAudio.reverb.values[control]!=first,"superseded burst values are not replayed");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"burst owners and caches match audio");
 expect(AionJointEffectsProcessorTestAccess::reverbCache(*f.p,target)==finalAudio.reverb,"burst Reverb cache matches audio");
 expect(finalAudio.delay==candidate.delay,"burst keeps the Delay counterpart");
 for(unsigned n=0;n<6;++n){f.pump();f.p->serviceOwnersForTest();}
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"repeated service keeps the burst coherent");
 expect(f.p->inspectAudioThread(target).track.reverbSettingsRevision==finalAudio.reverbSettingsRevision,"repeated service does not replay the burst");
 std::cerr<<"AUDIT shape burst: "<<label<<" revisions="<<finalAudio.reverbSettingsRevision<<'\n';
}
// Target DEL barrier. Two real timings: an accepted-but-unsubmitted intent, and a
// worker preparation already owned by the audio path. Obsolete worker work is
// delivered after the clear and must never resurrect Reverb, Delay or the name.
static void auditPresetShapeClear(int block,unsigned target,bool unreadIntent){
 const juce::String label=juce::String("AUDIT preset shape clear ")+(unreadIntent?"unread-intent":"preparing")+" target "+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 expect(f.applyPreset(),"full preset admitted");
 expect(f.awaitPresetAdoption(),"exact preset identity reached audio with the receipt unread");
 const auto base=f.p->inspectAudioThread(target).track;
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
 const double value=aion::reverbMidiValue(4,48);
 f.cc(48);f.pump();
 if(!unreadIntent){
  f.snapshot=f.snap();
  expect(AionJointEffectsProcessorTestAccess::reverbOwnedPending(*f.p,target),"worker preparation owned before the clear");
  f.pump();
 }else{
  expect(f.p->inspectAudioThread(target).track.reverb==base.reverb,"unread intent has not changed audio");
 }
 expect(f.clear(target),"target DEL admitted");
 // Drive the real worker completion and normal services past the clear.
 bool cleared=false;
 for(unsigned n=0;n<20000&&!cleared;++n){f.pump();f.p->serviceOwnersForTest();
  const auto t=f.p->inspectAudioThread(target).track;
  cleared=t.reverb==aion::ReverbSettings{}&&t.reverbSettingsRevision==0&&t.clearEpoch==base.clearEpoch+1;}
 expect(cleared,"target DEL clears the member and retires the obsolete shape work");
 expect(f.p->inspectAudioThread(target).track.delay==aion::DelaySettings{},"target DEL clears the Delay counterpart");
 expect(AionJointEffectsProcessorTestAccess::reverbCache(*f.p,target)==aion::ReverbSettings{},"cleared Reverb cache");
 expect(f.p->inspectAudioThread(target).track.reverb!=shapeExpected(candidate.reverb,2,value),"obsolete worker work cannot resurrect the shape");
 expect(f.p->inspectAudioThread(target).track.reverb.values[2]==aion::ReverbSettings{}.values[2],"duration stays at the cleared default");
 // Extra callbacks service any late worker completion without reviving the track.
 for(unsigned n=0;n<400;++n){f.pump();f.p->serviceOwnersForTest();}
 expect(f.p->inspectAudioThread(target).track.reverb==aion::ReverbSettings{}&&f.p->inspectAudioThread(target).track.reverbSettingsRevision==0,
        "late obsolete completion cannot resurrect Reverb");
 expect(f.p->inspectAudioThread(target).track.delay==aion::DelaySettings{},"late completion cannot resurrect Delay");
 f.snapshot=f.snap();
 expect(f.snapshot["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString().isEmpty(),
        "late completion cannot resurrect the preset name");
 expect(!static_cast<bool>(f.snapshot["fullPresetPending"]),"cleared request is not left pending");
 // A fresh post-clear value must survive all older completions.
 const bool fresh=AionJointEffectsProcessorTestAccess::newerReverb(*f.p,f.generation,target,"volume",0.73);
 expect(fresh,"fresh post-clear member command admitted");
 for(unsigned n=0;n<2000;++n){f.pump();f.p->serviceOwnersForTest();
  if(f.p->inspectAudioThread(target).track.reverb.values[0]==0.73)break;}
 const auto freshAudio=f.p->inspectAudioThread(target).track;
 expect(freshAudio.reverb.values[0]==0.73&&freshAudio.reverbSettingsRevision==1,"fresh post-clear value commits on the cleared base");
 for(unsigned n=0;n<400;++n){f.pump();f.p->serviceOwnersForTest();}
 expect(f.p->inspectAudioThread(target).track.reverb.values[0]==0.73&&f.p->inspectAudioThread(target).track.reverbSettingsRevision==1,
        "fresh post-clear value survives older completions");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"post-clear owners stay coherent");
 expect(f.p->inspectAudioThread(target).track.clearEpoch==base.clearEpoch+1,"clear epoch is retained");
 std::cerr<<"AUDIT shape clear: "<<label<<" cleared epoch="<<f.p->inspectAudioThread(target).track.clearEpoch<<'\n';
}
// A clear of another track must not cancel the target's owned preparation.
static void auditNonmemberClearKeepsShape(int block,unsigned target){
 const juce::String label=juce::String("AUDIT nonmember clear target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 expect(f.applyPreset(),"full preset admitted");
 expect(f.awaitPresetAdoption(),"exact preset identity reached audio with the receipt unread");
 const auto base=f.p->inspectAudioThread(target).track;
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
 const double value=aion::reverbMidiValue(4,48);
 f.cc(48);f.pump();f.snapshot=f.snap();
 expect(AionJointEffectsProcessorTestAccess::reverbOwnedPending(*f.p,target),"target preparation owned before the nonmember clear");
 expect(f.clear(other),"nonmember DEL admitted");
 bool adopted=false;
 for(unsigned n=0;n<40000&&!adopted;++n){f.pump();f.p->serviceOwnersForTest();
  const auto t=f.p->inspectAudioThread(target).track;
  adopted=t.reverb==shapeExpected(candidate.reverb,2,value)&&t.reverbSettingsRevision==base.reverbSettingsRevision+1;}
 expect(adopted,"nonmember clear does not cancel the target's valid shape work");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"target owners coherent after the nonmember clear");
 expect(f.p->inspectAudioThread(other).track.reverb==aion::ReverbSettings{},"nonmember track is cleared");
 expect(f.p->inspectAudioThread(target).track.clearEpoch==base.clearEpoch,"target clear epoch is untouched");
 std::cerr<<"AUDIT nonmember clear: "<<label<<" target revision="<<f.p->inspectAudioThread(target).track.reverbSettingsRevision<<'\n';
}
// Negative coverage for the historical adoption entry itself. Real owner/view/
// receipt objects; each call mutates one fact that the entry must reject, and the
// owner record must be unchanged afterwards. Labels say which fact was supplied.
static void auditPresetAdoptionRejections(int block,unsigned target){
 const juce::String label=juce::String("AUDIT adoption rejection target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 expect(f.applyPreset(),"full preset admitted");
 expect(f.awaitPresetAdoption(),"exact preset identity reached audio with the receipt unread");
 f.snapshot=f.snap(); // Establishes the exact base and the terminal record.
 const auto& view=AionJointEffectsProcessorTestAccess::latestView(*f.p);
 const auto& receipt=AionJointEffectsProcessorTestAccess::presetReceipt(*f.p);
 const auto& admission=AionJointEffectsProcessorTestAccess::admissionView(*f.p);
 const auto& candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
 const auto before=AionJointEffectsProcessorTestAccess::reverbOwned(*f.p,target);
 const auto epoch=admission.clearEpoch,revision=admission.reverbSettingsRevision;
 expect(receipt.requestId!=0&&receipt.status==aion::ArpPreparationStatus::ready,"matched ready receipt retained");
 auto call=[&](const aion::ReverbSettings& original,const aion::ArpBankResult& r,std::uint64_t e,std::uint64_t v){
  return AionJointEffectsProcessorTestAccess::adoptPresetReverb(*f.p,view,target,original,r,e,v);};
 auto receiptWith=[&](auto mutate){auto r=receipt;mutate(r);return r;};
 expect(!call(candidate.reverb,receiptWith([](auto& r){++r.requestId;}),epoch,revision),"mismatched receipt request is refused");
 expect(!call(candidate.reverb,receiptWith([](auto& r){--r.generation;}),epoch,revision),"old receipt generation is refused");
 expect(!call(candidate.reverb,receiptWith([&](auto& r){r.trackMask=aion::singleLoopTrack(static_cast<unsigned>(target==0?1:0));}),epoch,revision),"wrong receipt member mask is refused");
 expect(!call(candidate.reverb,receiptWith([](auto& r){r.status=aion::ArpPreparationStatus::busy;}),epoch,revision),"non-ready receipt is refused");
 expect(!call(candidate.reverb,receipt,epoch+1,revision),"stale clear epoch is refused");
 expect(!call(candidate.reverb,receipt,epoch,revision+1),"mismatched receipt revision is refused");
 {auto invalid=candidate.reverb;invalid.values[0]=99;expect(!call(invalid,receipt,epoch,revision),"invalid original candidate is refused");}
 expect(!call(candidate.reverb,receipt,epoch,revision),"owner already holds a newer accepted value and is not overwritten");
 const auto after=AionJointEffectsProcessorTestAccess::reverbOwned(*f.p,target);
 expect(after.revision==before.revision&&after.committed==before.committed&&after.requestId==before.requestId,
        "rejected adoption never mutates the owner record");
 // A real owned pending member command also refuses the historical adoption.
 PresetShapeFixture pending(block,target,"binding157");
 expect(pending.applyPreset(),"pending-case preset admitted");
 expect(pending.awaitPresetAdoption(),"pending-case audio adoption with the receipt unread");
 {const unsigned id=target;
  const bool ok=AionJointEffectsProcessorTestAccess::delayOwnerSet(*pending.p,id,3,0.5,
                  AionJointEffectsProcessorTestAccess::nextRequestOf(*pending.p)+1);
  expect(ok,"real pending Delay command submitted on the pre-preset base");
  expect(AionJointEffectsProcessorTestAccess::delayOwned(*pending.p,id).pending,"pending command owns the Delay record");}
 {const auto& pv=AionJointEffectsProcessorTestAccess::latestView(*pending.p);
  const auto& pr=AionJointEffectsProcessorTestAccess::presetReceipt(*pending.p);
  const auto& pa=AionJointEffectsProcessorTestAccess::admissionView(*pending.p);
  const auto& pc=AionJointEffectsProcessorTestAccess::admittedCandidate(*pending.p);
  const auto beforePending=AionJointEffectsProcessorTestAccess::delayOwned(*pending.p,target).committed;
  const bool adopted=AionJointEffectsProcessorTestAccess::adoptPresetDelay(*pending.p,pv,target,pc.delay,pr,pa.clearEpoch,pa.delaySettingsRevision);
  expect(!adopted,"owned pending member command refuses the historical adoption");
  expect(AionJointEffectsProcessorTestAccess::delayOwned(*pending.p,target).committed==beforePending,"pending refusal leaves the record unchanged");}
 std::cerr<<"AUDIT adoption rejections: "<<label<<" refused every mutated fact\n";
}
// Where the serialized snapshot is taken while the newest accepted shape work is
// still in flight. Each point is produced by the production stimulus only; no
// settling loop or normal snapshot is inserted before the save that would remove
// the ordering under test.
enum class ShapeSavePoint {audioUnread,workerOwned,coalescedWaiting,presetUnread};
static const char* shapeSavePointName(ShapeSavePoint point){
 return point==ShapeSavePoint::audioUnread?"audio-unread":point==ShapeSavePoint::workerOwned?"worker-owned"
  :point==ShapeSavePoint::coalescedWaiting?"coalesced-waiting":"preset-unread";
}
static void auditShapeSavedIntent(int block,unsigned target,bool decayCase,ShapeSavePoint point){
 const juce::String label=juce::String("AUDIT shape save ")+shapeSavePointName(point)+" "
  +(decayCase?"decay":"duration")+" target "+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,decayCase?"binding158":"binding157");
 const unsigned other=target==0?1u:0u;
 const auto otherBefore=f.p->inspectAudioThread(other).track;
 const juce::String customName=juce::String::fromUTF8("S\xC3\xA1ve Lead");
 {auto rename=juce::JSON::parse(R"({"operation":"renameLoop"})");
  rename.getDynamicObject()->setProperty("track",static_cast<int>(target));
  rename.getDynamicObject()->setProperty("name",customName);
  expect(static_cast<bool>(f.p->request({rename})["ok"]),"custom UTF-8 loop name accepted");}
 expect(f.applyPreset(),"full preset admitted");
 expect(f.awaitPresetAdoption(),"exact preset identity reached audio with the receipt unread");
 const unsigned control=decayCase?3u:2u;
 const unsigned slider=decayCase?5u:4u;
 const double first=aion::reverbMidiValue(slider,48);
 const double newer=aion::reverbMidiValue(slider,96);
 // The preset is adopted by a normal service everywhere except the unread point.
 if(point!=ShapeSavePoint::presetUnread){f.snapshot=f.snap();expect(!f.p->fullPresetPending(),"preset terminal adopted before the stimulus");}
 const auto base=f.p->inspectAudioThread(target).track;
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
 aion::ReverbSettings expectedBase;
 if(point==ShapeSavePoint::presetUnread)expectedBase=candidate.reverb; // adopted by the save itself
 else expectedBase=base.reverb;
 // Stimulus per point, always ending exactly where the save is taken.
 f.cc(48);f.pump();
 if(point==ShapeSavePoint::workerOwned||point==ShapeSavePoint::coalescedWaiting)f.snapshot=f.snap(); // owner accepts, worker prepares
 if(point==ShapeSavePoint::coalescedWaiting){f.cc(96,33);f.cc(120,49);f.pump();}
 if(point==ShapeSavePoint::workerOwned||point==ShapeSavePoint::coalescedWaiting)
  expect(AionJointEffectsProcessorTestAccess::reverbOwnedPending(*f.p,target),"the first prepared shape still owns the member at save time");
 if(point==ShapeSavePoint::coalescedWaiting)
  expect(!AionJointEffectsProcessorTestAccess::shapeIntentPending(*f.p,target,decayCase?1u:0u),"newer coalesced intents are still unread by message service at save time");
 if(point==ShapeSavePoint::audioUnread)expect(!AionJointEffectsProcessorTestAccess::reverbOwnedPending(*f.p,target),"intent is only published on audio at save time");
 if(point==ShapeSavePoint::presetUnread)expect(f.p->fullPresetPending(),"preset receipt is still unread at save time");
 const double expectedValue=point==ShapeSavePoint::coalescedWaiting?aion::reverbMidiValue(slider,120):first;
 const auto expected=shapeExpected(expectedBase,control,expectedValue);
 // Production save at the ordering point, decoded with the production reader.
 const auto saved=f.save();
 aion::ReverbSettingsOwner::Bank bank{};
 expect(AionJointEffectsProcessorTestAccess::readSavedReverbs(saved.getData(),static_cast<int>(saved.getSize()),bank),
        "saved bytes decode with the production Reverberation reader");
 unsigned valid=0;for(const auto& row:bank)if(aion::validReverbSettings(row))++valid;
 expect(valid==static_cast<unsigned>(bank.size()),"saved bank holds a complete valid row per track");
 expect(bank[target]==expected,"saved Reverb row is the latest accepted intent on the committed preset base");
 expect(bank[other]==otherBefore.reverb,"saved bank keeps the independent nonmember track");
 aion::DelaySettingsOwner::Bank delays{};
 expect(AionJointEffectsProcessorTestAccess::readSavedDelays(saved.getData(),static_cast<int>(saved.getSize()),delays),
        "saved bytes decode with the production Delay reader");
 expect(delays[target]==candidate.delay,"saved Delay counterpart is the committed preset member");
 f.snapshot=f.snap();
 std::cerr<<"AUDIT save name: got=["<<f.snapshot["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString()
          <<"] want=["<<customName<<"] status="<<f.snapshot["fullPresetStatus"].toString()<<'\n';
 expect(f.snapshot["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString()==customName,
        "custom name survives the pending save");
 expect(!static_cast<bool>(f.snapshot["fullPresetPending"]),"saved request reached an explicit terminal");
 // Restore the exact saved bytes into a fresh Processor and settle the real path.
 auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
 restored.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
 juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;bool restoredMatch=false;
 for(unsigned n=0;n<20000&&!restoredMatch;++n){restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);restored.serviceOwnersForTest();
  const auto t=restored.inspectAudioThread(target).track;
  restoredMatch=t.reverb==expected&&t.delay==candidate.delay&&t.signalChain.text()==candidate.chain.text();}
 expect(restoredMatch,"restored state settles the saved intent on the committed preset base");
 expect(restored.inspectAudioThread(other).track.reverb==otherBefore.reverb,"restored state keeps the nonmember track");
 // The save must not consume, cancel or retarget the original instance's work.
 // The audio view already includes the preset commit at every save point.
 const auto expectedRevision=base.reverbSettingsRevision+1;
 const auto expectedCoalescedRevision=base.reverbSettingsRevision+2;
 bool settled=false;
 for(unsigned n=0;n<40000&&!settled;++n){f.pump();f.p->serviceOwnersForTest();
  const auto t=f.p->inspectAudioThread(target).track;
  const auto wantRevision=point==ShapeSavePoint::coalescedWaiting?expectedCoalescedRevision:expectedRevision;
  settled=t.reverb==expected&&t.reverbSettingsRevision==wantRevision;}
 expect(settled,"original instance settles the same latest shape once after the save");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"original owners stay coherent after the save");
 const auto settledAudio=f.p->inspectAudioThread(target).track;
 expect(settledAudio.reverb.values[control]==expectedValue,"original instance commits the same latest value");
 expect(settledAudio.delay==candidate.delay,"original Delay counterpart is unchanged by the save");
 const bool fresh=f.admitFresh("volume",0.66);
 expect(fresh,"fresh member command admitted after the pending save");
 for(unsigned n=0;n<2000;++n){f.pump();f.p->serviceOwnersForTest();if(f.p->inspectAudioThread(target).track.reverb.values[0]==0.66)break;}
 expect(f.p->inspectAudioThread(target).track.reverb.values[0]==0.66,"fresh member command applies after the pending save");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"owners stay coherent after the fresh command");
 std::cerr<<"AUDIT shape save: "<<label<<" savedValue="<<bank[target].values[control]<<" settledRev="<<settledAudio.reverbSettingsRevision<<'\n';
}
// Both independently prepared shape members must be saved from their own pending
// intent, on the same committed base, without one replacing the other.
static void auditShapeSavedBothMembers(int block,unsigned target){
 const juce::String label=juce::String("AUDIT shape save both-members target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157","binding158");
 expect(f.applyPreset(),"full preset admitted");
 expect(f.awaitPresetAdoption(),"exact preset identity reached audio with the receipt unread");
 f.snapshot=f.snap();
 const auto base=f.p->inspectAudioThread(target).track;
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
 const double duration=aion::reverbMidiValue(4,48);
 const double decay=aion::reverbMidiValue(5,64);
 f.cc(48,17,20);f.cc(64,33,21);f.pump();
 expect(!AionJointEffectsProcessorTestAccess::reverbOwnedPending(*f.p,target),"no shape edit is owned before the save");
 auto expected=shapeExpected(candidate.reverb,2,duration);
 expect(aion::setReverbControl(expected,3,decay),"both-member expectation");
 const auto saved=f.save();
 aion::ReverbSettingsOwner::Bank bank{};
 expect(AionJointEffectsProcessorTestAccess::readSavedReverbs(saved.getData(),static_cast<int>(saved.getSize()),bank),"both-member save decodes");
 expect(bank[target]==expected,"saved row carries both independently accepted shape values on the preset base");
 bool settled=false;
 for(unsigned n=0;n<40000&&!settled;++n){f.pump();f.p->serviceOwnersForTest();
  const auto t=f.p->inspectAudioThread(target).track;settled=t.reverb==expected;}
 expect(settled,"original instance settles both shape members after the save");
 expect(f.p->inspectAudioThread(target).track.reverbSettingsRevision==base.reverbSettingsRevision+2,
        "both shape members commit exactly one revision each");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"both-member owners stay coherent");
 std::cerr<<"AUDIT shape save: "<<label<<" duration="<<bank[target].values[2]<<" decay="<<bank[target].values[3]<<'\n';
}
// A target clear followed by a fresh accepted value must be what the saved state
// contains; the older preset/shape work must never reappear.
static void auditShapeSavedAfterClear(int block,unsigned target){
 const juce::String label=juce::String("AUDIT shape save after-clear target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 expect(f.applyPreset(),"full preset admitted");
 expect(f.awaitPresetAdoption(),"exact preset identity reached audio with the receipt unread");
 f.snapshot=f.snap();
 f.cc(48);f.pump();
 bool shapeSettled=false;
 for(unsigned n=0;n<20000&&!shapeSettled;++n){f.pump();f.p->serviceOwnersForTest();
  shapeSettled=f.p->inspectAudioThread(target).track.reverb.values[2]==aion::reverbMidiValue(4,48);}
 expect(shapeSettled,"preset shape settled before the clear");
 expect(f.clear(target),"target DEL admitted");
 for(unsigned n=0;n<4000;++n){f.pump();f.p->serviceOwnersForTest();}
 const bool fresh=f.admitFresh("volume",0.72);
 expect(fresh,"fresh post-clear value accepted before the save");
 for(unsigned n=0;n<2000;++n){f.pump();f.p->serviceOwnersForTest();if(f.p->inspectAudioThread(target).track.reverb.values[0]==0.72)break;}
 auto expectedClear=aion::ReverbSettings{};
 expect(aion::setReverbControl(expectedClear,0,0.72),"cleared-base expectation");
 expect(f.p->inspectAudioThread(target).track.reverb==expectedClear,"fresh post-clear value is the committed audio state");
 const auto saved=f.save();
 aion::ReverbSettingsOwner::Bank bank{};
 expect(AionJointEffectsProcessorTestAccess::readSavedReverbs(saved.getData(),static_cast<int>(saved.getSize()),bank),"after-clear save decodes");
 expect(bank[target]==expectedClear,"saved row is the cleared base with the fresh value, never the older preset/shape");
 auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
 restored.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
 juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;bool restoredMatch=false;
 for(unsigned n=0;n<20000&&!restoredMatch;++n){restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);restored.serviceOwnersForTest();
  const auto t=restored.inspectAudioThread(target).track;
  restoredMatch=t.reverb==expectedClear&&t.reverbSettingsRevision>=1&&t.delay==aion::DelaySettings{};}
 expect(restoredMatch,"restored state reflects the clear and the fresh value only");
 f.snapshot=f.snap();
 expect(f.snapshot["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString().isEmpty(),
        "no obsolete preset name survives the clear and save");
 std::cerr<<"AUDIT shape save: "<<label<<" clearedVolume="<<bank[target].values[0]<<'\n';
}
// Full-preset prepare/generation lifecycle. Real admission, callbacks, workers and
// the production stopped-lifecycle prepareToPlay; nothing is fabricated.
enum class PresetPrepareCase {admittedUncommitted,readyUnread,committedWithShape};
static const char* presetPrepareCaseName(PresetPrepareCase which){
 return which==PresetPrepareCase::admittedUncommitted?"admitted-uncommitted"
  :which==PresetPrepareCase::readyUnread?"ready-unread":"committed-with-shape";
}
static void auditPresetPrepareLifecycle(int block,unsigned target,bool changedRate,PresetPrepareCase which,bool saveAtBoundary){
 const juce::String label=juce::String("AUDIT preset prepare ")+presetPrepareCaseName(which)
  +(changedRate?" changed-rate":" same-rate")+" target "+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 const auto otherBefore=f.p->inspectAudioThread(other).track;
 expect(f.applyPreset(),"full preset admitted");
 const auto admittedGeneration=f.generation;
 const auto request=f.request;
 aion::ReverbSettings committedBase{};
 if(which==PresetPrepareCase::admittedUncommitted){
  f.pump(); // The audio transaction is preparing; nothing is ready.
  expect(f.p->fullPresetPending(),"admitted preset is pending");
  expect(f.p->inspectAudioThread(target).track.arpRequest!=request,"no ready audio receipt yet");
 }else{
  expect(f.awaitPresetAdoption(),"exact preset identity reached audio with the receipt unread");
  expect(f.p->fullPresetPending(),"message adoption is still unread");
  committedBase=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p).reverb;
 }
 if(which==PresetPrepareCase::committedWithShape){
  f.snapshot=f.snap();
  committedBase=f.p->inspectAudioThread(target).track.reverb;
  const double shape=aion::reverbMidiValue(4,48);
  f.cc(48);f.pump();f.snapshot=f.snap();
  expect(AionJointEffectsProcessorTestAccess::reverbOwnedPending(*f.p,target),"accepted shape worker work is owned before reprepare");
  f.cc(96,33);f.pump(); // A newer coalesced intent waits behind it.
  (void)shape;
 }
 // Production reprepare across the generation.
 f.reprepare(changedRate?44100.0:8000.0);
 for(unsigned n=0;n<4000&&(f.p->fullPresetPending()||!AionJointEffectsProcessorTestAccess::reverbOwnedBound(*f.p));++n){
  f.pump();f.p->serviceOwnersForTest();}
 for(unsigned n=0;n<600;++n){f.pump();f.p->serviceOwnersForTest();}
 f.snapshot=f.snap();
 const auto newGeneration=static_cast<int>(f.snapshot["generation"]);
 expect(newGeneration!=admittedGeneration,"prepare crossed the audio generation");
 expect(!static_cast<bool>(f.snapshot["fullPresetPending"]),"admitted preset reached an explicit terminal across prepare");
 expect(static_cast<juce::int64>(f.snapshot["fullPresetRequest"])==request,"terminal keeps the admitted request identity");
 expect(static_cast<int>(f.snapshot["fullPresetTarget"])==static_cast<int>(target),"terminal keeps the admitted target");
 expect(static_cast<juce::int64>(f.snapshot["fullPresetGeneration"])==admittedGeneration,"terminal keeps the admitted generation");
 const auto status=f.snapshot["fullPresetStatus"].toString();
 const auto after=f.p->inspectAudioThread(target).track;
 std::cerr<<"AUDIT prepare state: "<<label<<" status="<<status<<" accepted="<<static_cast<bool>(f.snapshot["fullPresetAccepted"])
          <<" pending="<<static_cast<bool>(f.snapshot["fullPresetPending"])
          <<" audioDur="<<after.reverb.values[2]<<" audioMix="<<after.reverb.values[1]
          <<" wantDur="<<committedBase.values[2]<<" wantMix="<<committedBase.values[1]<<'\n';
 if(which==PresetPrepareCase::admittedUncommitted){
  expect(status=="cancelled"||status=="stale"||status=="failed","uncommitted admission gets a bounded non-applied terminal");
  expect(!static_cast<bool>(f.snapshot["fullPresetAccepted"]),"uncommitted admission is not reported as adopted");
  expect(!static_cast<bool>(f.snapshot["fullPresetAudioReady"])&&static_cast<juce::int64>(f.snapshot["fullPresetCallbackSerial"])==0,
         "uncommitted admission records no audio-completion evidence");
  expect(after.reverb==aion::ReverbSettings{}&&after.delay==aion::DelaySettings{},"uncommitted preset was never applied to audio");
  expect(f.snapshot["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString().isEmpty(),
         "uncommitted work never renames the target");
 }else{
  expect(status=="ready"||status=="superseded","committed audio fact keeps a ready/superseded terminal");
  expect(static_cast<bool>(f.snapshot["fullPresetAudioReady"])&&static_cast<juce::int64>(f.snapshot["fullPresetCallbackSerial"])!=0,
         "committed audio fact keeps its matched callback evidence");
  expect(after.reverb==committedBase&&after.delay==AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p).delay,
         "committed base survives the generation change");
  if(which==PresetPrepareCase::readyUnread)expect(static_cast<bool>(f.snapshot["fullPresetAccepted"]),"committed ready completion stays adopted");
 }
 // New-generation coherence: audio, original-precision owners and caches agree.
 for(unsigned n=0;n<200;++n){f.pump();f.p->serviceOwnersForTest();}
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"new-generation Delay/Reverb owners match audio");
 expect(AionJointEffectsProcessorTestAccess::scalarCachesMatchAudio(*f.p,target),"new-generation scalar caches match audio");
 expect(AionJointEffectsProcessorTestAccess::reverbCache(*f.p,target)==f.p->inspectAudioThread(target).track.reverb,"new-generation Reverb cache matches audio");
 expect(f.p->inspectAudioThread(other).track.reverb==otherBefore.reverb,"nonmember track is untouched by reprepare");
 // Old worker completions must not revive old values or ownership.
 const auto settled=f.p->inspectAudioThread(target).track;
 for(unsigned n=0;n<300;++n){f.pump();f.p->serviceOwnersForTest();}
 expect(f.p->inspectAudioThread(target).track.reverb==settled.reverb&&f.p->inspectAudioThread(target).track.reverbSettingsRevision==settled.reverbSettingsRevision,
        "old completions cannot revive Reverb values");
 expect(f.p->inspectAudioThread(target).track.delay==settled.delay,"old completions cannot revive Delay values");
 // Saving at this boundary encodes the truthful adopted state only.
 if(saveAtBoundary){
  const auto saved=f.save();
  aion::ReverbSettingsOwner::Bank bank{};
  expect(AionJointEffectsProcessorTestAccess::readSavedReverbs(saved.getData(),static_cast<int>(saved.getSize()),bank),"boundary save decodes");
  aion::DelaySettingsOwner::Bank delays{};
  expect(AionJointEffectsProcessorTestAccess::readSavedDelays(saved.getData(),static_cast<int>(saved.getSize()),delays),"boundary Delay save decodes");
  if(which==PresetPrepareCase::admittedUncommitted){
   expect(bank[target]==aion::ReverbSettings{}&&delays[target]==aion::DelaySettings{},"uncommitted preset is not encoded as adopted");
  }else{
   expect(bank[target]==committedBase,"committed base is encoded across prepare");
   // Restore the accepted boundary bytes into a fresh Processor and settle.
   auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
   restored.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
   juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;bool restoredMatch=false;
   for(unsigned n=0;n<20000&&!restoredMatch;++n){restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);restored.serviceOwnersForTest();
    const auto t=restored.inspectAudioThread(target).track;
    restoredMatch=t.reverb==committedBase&&t.delay==delays[target]&&t.signalChain.text()==AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p).chain.text();}
   expect(restoredMatch,"boundary save restores the committed base into a fresh Processor");
   expect(restored.inspectAudioThread(other).track.reverb==otherBefore.reverb,"boundary restore keeps the nonmember track");
  }
  expect(bank[other]==otherBefore.reverb,"boundary save keeps the nonmember track");
 }
 // A new valid command with the NEW generation recovers without a new Processor.
 auto apply=juce::JSON::parse(R"json({"operation":"fullPreset","action":"apply","name":"Voice (Lead)"})json");
 apply.getDynamicObject()->setProperty("track",static_cast<int>(target));
 apply.getDynamicObject()->setProperty("generation",newGeneration);
 const auto reply=f.p->request({apply});
 expect(static_cast<bool>(reply["ok"]),"new-generation preset command is admitted");
 const auto second=static_cast<std::uint32_t>(static_cast<juce::int64>(reply["requestId"]));
 bool ready=false;
 for(unsigned n=0;n<40000&&!ready;++n){f.pump();f.p->serviceOwnersForTest();
  ready=f.p->fullPresetAccepted()&&!f.p->fullPresetPending()&&f.p->fullPresetStatusText()=="ready";}
 expect(ready,"new-generation preset completes after recovery");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"recovered owners match audio");
 expect(f.p->inspectAudioThread(target).track.reverb==AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p).reverb,
        "recovered audio holds the new preset");
 std::cerr<<"AUDIT preset prepare: "<<label<<" status="<<status<<" newRequest="<<second<<'\n';
}
// A proven preset commit is a historical fact. A later reprepare (generation
// change) and a target DEL change only the CURRENT ownership: the retained
// terminal keeps its own admitted request/target/generation, ready status and
// matched audio evidence, while fullPresetTerminal.settingsMatch follows the
// current confirmed caches. The unchanged-JS controller contract consumes exactly
// this shape (tests/FullPresetControllerTests.cjs, "native history shape" block).
static void auditPresetHistoricalFact(int block,unsigned target){
 const juce::String label=juce::String("AUDIT preset historical fact target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 const auto otherBefore=f.p->inspectAudioThread(other).track;
 expect(f.applyPreset(),"full preset admitted");
 const auto request=f.request;
 const auto admittedGeneration=f.generation;
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 expect(!f.p->fullPresetPending()&&f.p->fullPresetAccepted()&&f.p->fullPresetStatusText()=="ready",
        "the preset reached its exact ready completion");
 f.snapshot=f.snap();
 const auto committed=f.snapshot["fullPresetTerminal"];
 const auto committedCallback=static_cast<juce::int64>(committed["callbackSerial"]);
 expect(static_cast<bool>(committed["present"])&&committed["status"].toString()=="ready"
        &&static_cast<bool>(committed["audioReady"])&&committedCallback!=0,
        "the ready completion carries its matched audio evidence");
 // Production stopped-lifecycle reprepare: the audio generation moves, the
 // confirmed caches and the historical completion stay.
 f.reprepare(8000.0);
 for(unsigned n=0;n<4000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 for(unsigned n=0;n<600;++n){f.pump();f.p->serviceOwnersForTest();}
 f.snapshot=f.snap();
 const auto preparedGeneration=static_cast<int>(f.snapshot["generation"]);
 const auto prepared=f.snapshot["fullPresetTerminal"];
 std::cerr<<"AUDIT preset history prepare: "<<label<<" request="<<request
          <<" admittedGeneration="<<admittedGeneration<<" current="<<preparedGeneration
          <<" terminalGeneration="<<static_cast<juce::int64>(prepared["generation"])
          <<" status="<<prepared["status"].toString()
          <<" audioReady="<<static_cast<bool>(prepared["audioReady"])
          <<" settingsMatch="<<static_cast<bool>(prepared["settingsMatch"])<<'\n';
 expect(preparedGeneration!=admittedGeneration,"reprepare crossed the audio generation");
 expect(static_cast<juce::int64>(prepared["request"])==request
        &&static_cast<int>(prepared["target"])==static_cast<int>(target)
        &&static_cast<juce::int64>(prepared["generation"])==admittedGeneration,
        "the retained terminal keeps its own admitted request/target/generation");
 expect(prepared["status"].toString()=="ready"&&static_cast<bool>(prepared["audioReady"])
        &&static_cast<juce::int64>(prepared["callbackSerial"])==committedCallback,
        "the proven audio completion survives the generation change unchanged");
 expect(static_cast<bool>(prepared["settingsMatch"])&&prepared["settings"].isObject(),
        "the confirmed caches still match the adopted candidate after reprepare");
 expect(!static_cast<bool>(f.snapshot["fullPresetPending"]),"no new preset work was submitted by prepare");
 // A later DEL of the target moves the clear epoch and clears the current caches;
 // the historical completion keeps its ready/audio facts and loses only the match.
 f.generation=preparedGeneration;
 const auto epochBefore=static_cast<juce::int64>(f.snapshot["tracks"].getArray()
  ->getReference(static_cast<int>(target)).getProperty("clearEpoch",juce::var()));
 expect(f.clear(target),"target DEL admitted after the proven commit");
 for(unsigned n=0;n<20000;++n){f.pump();f.p->serviceOwnersForTest();
  const auto t=f.p->inspectAudioThread(target).track;
  if(t.delay==aion::DelaySettings{}&&t.reverb==aion::ReverbSettings{})break;}
 for(unsigned n=0;n<400;++n){f.pump();f.p->serviceOwnersForTest();}
 f.snapshot=f.snap();
 const auto cleared=f.snapshot["fullPresetTerminal"];
 const auto epochAfter=static_cast<juce::int64>(f.snapshot["tracks"].getArray()
  ->getReference(static_cast<int>(target)).getProperty("clearEpoch",juce::var()));
 std::cerr<<"AUDIT preset history clear: "<<label<<" request="<<request
          <<" epoch="<<epochBefore<<"->"<<epochAfter
          <<" terminalStatus="<<cleared["status"].toString()
          <<" terminalAudioReady="<<static_cast<bool>(cleared["audioReady"])
          <<" settingsMatch="<<static_cast<bool>(cleared["settingsMatch"])<<'\n';
 expect(epochAfter==epochBefore+1,"the later DEL moved the target clear epoch");
 expect(static_cast<juce::int64>(cleared["request"])==request
        &&static_cast<juce::int64>(cleared["generation"])==admittedGeneration
        &&cleared["status"].toString()=="ready"&&static_cast<bool>(cleared["audioReady"])
        &&static_cast<juce::int64>(cleared["callbackSerial"])==committedCallback,
        "a later clear does not falsify the proven historical completion");
 expect(!static_cast<bool>(cleared["settingsMatch"]),
        "the cleared caches no longer match the adopted candidate");
 expect(f.p->inspectAudioThread(other).track.delay==otherBefore.delay
        &&f.p->inspectAudioThread(other).track.reverb==otherBefore.reverb,
        "the independent nonmember track is untouched by the history");
}
// A newer explicit host-state load around reprepare. The older pending preset work
// must reach a bounded non-applied terminal and may not overwrite the loaded state.
static void auditHostStateLoadAroundPrepare(int block,unsigned target){
 const juce::String label=juce::String("AUDIT host-state load around prepare target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 const unsigned other=target==0?1u:0u;
 // Donor state through the production command handlers, saved with the real path.
 auto donorOwner=std::make_unique<AionProcessor>();auto& donor=*donorOwner;donor.setPlayConfigDetails(2,2,8000,block);donor.prepareToPlay(8000,block);
 juce::AudioBuffer<float> donorAudio(2,block);juce::MidiBuffer donorMidi;
 for(unsigned n=0;n<40;++n){donorAudio.clear();donor.processBlock(donorAudio,donorMidi);donor.serviceOwnersForTest();}
 const int donorGeneration=static_cast<int>(donor.request({juce::JSON::parse(R"({"operation":"snapshot"})")})["generation"]);
 expect(AionJointEffectsProcessorTestAccess::newerReverb(donor,donorGeneration,target,"volume",0.61),"donor Reverb command accepted");
 expect(AionJointEffectsProcessorTestAccess::newerDelay(donor,donorGeneration,target,"mix",0.35),"donor Delay command accepted");
 for(unsigned n=0;n<2000;++n){donorAudio.clear();donor.processBlock(donorAudio,donorMidi);donor.serviceOwnersForTest();
  const auto t=donor.inspectAudioThread(target).track;if(t.reverb.values[0]==0.61&&t.delay.values[3]==0.35)break;}
 const auto loaded=donor.inspectAudioThread(target).track;
 expect(loaded.reverb.values[0]==0.61&&loaded.delay.values[3]==0.35,"donor state settled on audio");
 juce::MemoryBlock newer;donor.getStateInformation(newer);
 // The target instance admits a preset that has not committed, then a newer explicit
 // host state is loaded and the processor reprepared.
 PresetShapeFixture f(block,target,"binding157");
 expect(f.applyPreset(),"full preset admitted");
 f.pump();
 expect(f.p->fullPresetPending(),"preset is pending when the newer state is loaded");
 f.p->setStateInformation(newer.getData(),static_cast<int>(newer.getSize()));
 f.reprepare(44100.0);
 for(unsigned n=0;n<8000&&(f.p->fullPresetPending()||!AionJointEffectsProcessorTestAccess::reverbOwnedBound(*f.p));++n){f.pump();f.p->serviceOwnersForTest();}
 for(unsigned n=0;n<600;++n){f.pump();f.p->serviceOwnersForTest();}
 f.snapshot=f.snap();
 expect(!static_cast<bool>(f.snapshot["fullPresetPending"]),"older preset reaches a bounded terminal after the newer load");
 const auto status=f.snapshot["fullPresetStatus"].toString();
 expect(status=="cancelled"||status=="stale"||status=="failed"||status=="superseded","older preset is not reported as applied");
 expect(!static_cast<bool>(f.snapshot["fullPresetAudioReady"]),"older uncommitted preset records no audio-completion evidence");
 const auto after=f.p->inspectAudioThread(target).track;
 expect(after.reverb==loaded.reverb&&after.delay==loaded.delay,"newer host state survives the old pending preset work");
 expect(f.p->inspectAudioThread(other).track.reverb==donor.inspectAudioThread(other).track.reverb&&
        f.p->inspectAudioThread(other).track.delay==donor.inspectAudioThread(other).track.delay,"newer host state keeps the nonmember track");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"owners match the loaded state");
 expect(AionJointEffectsProcessorTestAccess::scalarCachesMatchAudio(*f.p,target),"caches match the loaded state");
 expect(f.snapshot["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString().isEmpty(),
        "older preset name never overwrites the loaded state");
 // Recovery on the new generation without a new Processor.
 const int newGeneration=static_cast<int>(f.snapshot["generation"]);
 auto apply=juce::JSON::parse(R"json({"operation":"fullPreset","action":"apply","name":"Voice (Lead)"})json");
 apply.getDynamicObject()->setProperty("track",static_cast<int>(target));
 apply.getDynamicObject()->setProperty("generation",newGeneration);
 expect(static_cast<bool>(f.p->request({apply})["ok"]),"new-generation preset admitted after the newer load");
 bool ready=false;
 for(unsigned n=0;n<40000&&!ready;++n){f.pump();f.p->serviceOwnersForTest();
  ready=f.p->fullPresetAccepted()&&!f.p->fullPresetPending()&&f.p->fullPresetStatusText()=="ready";}
 expect(ready,"new-generation preset completes after the newer load");
 expect(f.p->inspectAudioThread(target).track.reverb==AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p).reverb,
        "recovered audio holds the new preset after the newer load");
 std::cerr<<"AUDIT host-state load around prepare: "<<label<<" status="<<status<<'\n';
}
// Snapshot identity/evidence coherence. Every published identity, pending/status,
// acceptance and audio-evidence field must describe the SAME request, while the
// retained terminal record keeps its own complete identity/status/evidence.
enum class FirstPresetTerminal {ready,superseded,noAudio};
static const char* firstTerminalName(FirstPresetTerminal t){
 return t==FirstPresetTerminal::ready?"ready":t==FirstPresetTerminal::superseded?"superseded":"no-audio";
}
static void auditSnapshotEvidenceCoherence(int block,unsigned firstTarget,unsigned secondTarget,FirstPresetTerminal first,bool generationChange){
 const juce::String label=juce::String("AUDIT snapshot evidence ")+firstTerminalName(first)
  +" first "+juce::String(static_cast<int>(firstTarget))+" next "+juce::String(static_cast<int>(secondTarget))
  +(generationChange?" generation-change":" same-generation");
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,firstTarget,"binding157");
 expect(f.applyPreset(),"first preset admitted");
 const auto firstRequest=f.request;
 if(first==FirstPresetTerminal::noAudio){
  f.pump(); // Never committed; the prepare generation guard produces the terminal.
  expect(f.p->fullPresetPending(),"first preset is uncommitted before reprepare");
  f.reprepare(44100.0);
  for(unsigned n=0;n<4000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
  expect(!f.p->fullPresetPending(),"uncommitted first preset reached a bounded terminal");
 }else{
  expect(f.awaitPresetAdoption(),"first preset reached exact audio");
  if(first==FirstPresetTerminal::superseded){
   // Audio committed, but a newer shape edit supersedes presentation adoption.
   f.cc(48);f.pump();f.snapshot=f.snap();
   expect(f.p->fullPresetStatusText()=="superseded","first preset ends superseded by the shape edit");
  }else{
   f.snapshot=f.snap();
   expect(f.p->fullPresetStatusText()=="ready","first preset ends ready");
  }
 }
 if(generationChange){
  f.reprepare(44100.0);
  for(unsigned n=0;n<4000&&(f.p->fullPresetPending()||!AionJointEffectsProcessorTestAccess::reverbOwnedBound(*f.p));++n){f.pump();f.p->serviceOwnersForTest();}
  for(unsigned n=0;n<400;++n){f.pump();f.p->serviceOwnersForTest();}
 }
 const auto terminalBefore=f.snap();
 const auto terminal=terminalBefore["fullPresetTerminal"];
 expect(static_cast<bool>(terminal["present"]),"retained terminal record is present");
 expect(static_cast<juce::int64>(terminal["request"])==firstRequest,"retained terminal keeps the first request identity");
 expect(static_cast<int>(terminal["target"])==static_cast<int>(firstTarget),"retained terminal keeps the first target");
 const auto firstStatus=terminal["status"].toString();
 const bool firstReady=first==FirstPresetTerminal::ready||first==FirstPresetTerminal::superseded;
 expect(first==FirstPresetTerminal::noAudio?(firstStatus=="stale"||firstStatus=="cancelled"||firstStatus=="failed"):firstStatus==firstTerminalName(first),
        "retained terminal keeps its own status");
 expect(static_cast<bool>(terminal["audioReady"])==firstReady,"retained terminal keeps its own audio evidence");
 expect((static_cast<juce::int64>(terminal["callbackSerial"])!=0)==firstReady,"retained terminal keeps its own matched callback evidence");
 const auto firstCallback=static_cast<juce::int64>(terminal["callbackSerial"]);
 const auto currentGeneration=static_cast<int>(terminalBefore["generation"]);
 if(generationChange)expect(currentGeneration!=static_cast<int>(terminal["generation"]),"terminal generation is the old generation");
 // A new admission must publish only its own identity and no audio evidence.
 // The audio-owned readiness fence may still refuse the target while the first
 // request's installed work retires; wait for real readiness, never a guessed delay.
 bool admittedSecond=false;
 for(unsigned attempt=0;attempt<200&&!admittedSecond;++attempt){
  admittedSecond=f.applyPresetFor(secondTarget,currentGeneration);
  if(!admittedSecond)for(unsigned n=0;n<8;++n){f.pump();f.p->serviceOwnersForTest();}
 }
 expect(admittedSecond,"second preset admitted");
 const auto secondRequest=f.request;
 const auto pending=f.snap();
 expect(secondRequest!=firstRequest,"second request has a distinct identity");
 expect(static_cast<juce::int64>(pending["fullPresetRequest"])==secondRequest,"pending snapshot publishes the second request identity");
 expect(static_cast<bool>(pending["fullPresetPending"]),"pending snapshot reports pending");
 expect(pending["fullPresetStatus"].toString()=="queued","pending snapshot reports queued admission");
 expect(static_cast<int>(pending["fullPresetTarget"])==static_cast<int>(secondTarget),"pending snapshot publishes the second target");
 expect(static_cast<juce::int64>(pending["fullPresetGeneration"])==currentGeneration,"pending snapshot publishes the second generation");
 expect(!static_cast<bool>(pending["fullPresetAccepted"]),"pending snapshot is not accepted");
 expect(!static_cast<bool>(pending["fullPresetAudioReady"])&&static_cast<juce::int64>(pending["fullPresetCallbackSerial"])==0,
        "pending request publishes no confirmed audio evidence");
 const auto retained=pending["fullPresetTerminal"];
 expect(static_cast<bool>(retained["present"])&&static_cast<juce::int64>(retained["request"])==firstRequest
        &&static_cast<int>(retained["target"])==static_cast<int>(firstTarget)&&retained["status"].toString()==firstStatus
        &&static_cast<juce::int64>(retained["callbackSerial"])==firstCallback&&static_cast<bool>(retained["audioReady"])==firstReady,
        "retained terminal record is unchanged by the new admission");
 // An immediate rejection must leave the whole record untouched.
 expect(!f.p->applyFullPresetTrack(1,"Ambient Wash"),"needs-decision preset rejected during the pending admission");
 const auto rejected=f.snap();
 expect(static_cast<juce::int64>(rejected["fullPresetRequest"])==secondRequest&&static_cast<bool>(rejected["fullPresetPending"])
        &&!static_cast<bool>(rejected["fullPresetAudioReady"]),"rejection leaves the pending record unchanged");
 const auto retainedAfterReject=rejected["fullPresetTerminal"];
 expect(static_cast<juce::int64>(retainedAfterReject["request"])==firstRequest&&retainedAfterReject["status"].toString()==firstStatus
        &&static_cast<juce::int64>(retainedAfterReject["callbackSerial"])==firstCallback,"rejection leaves the retained terminal unchanged");
 // The second request's own terminal publishes only its matched evidence.
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 const auto done=f.snap();
 expect(static_cast<juce::int64>(done["fullPresetRequest"])==secondRequest,"completed snapshot keeps the second identity");
 expect(static_cast<int>(done["fullPresetTarget"])==static_cast<int>(secondTarget),"completed snapshot keeps the second target");
 expect(static_cast<juce::int64>(done["fullPresetGeneration"])==currentGeneration,"completed snapshot keeps the second generation");
 expect(done["fullPresetStatus"].toString()=="ready"&&static_cast<bool>(done["fullPresetAccepted"]),"completed second preset reports accepted ready");
 expect(static_cast<bool>(done["fullPresetAudioReady"])&&static_cast<juce::int64>(done["fullPresetCallbackSerial"])!=0,
        "completed second preset publishes its own audio evidence");
 expect(static_cast<juce::int64>(done["fullPresetCallbackSerial"])!=firstCallback,"second evidence is not the first completion's evidence");
 const auto doneTerminal=done["fullPresetTerminal"];
 expect(static_cast<juce::int64>(doneTerminal["request"])==secondRequest&&doneTerminal["status"].toString()=="ready"
        &&static_cast<juce::int64>(doneTerminal["callbackSerial"])==static_cast<juce::int64>(done["fullPresetCallbackSerial"]),
        "retained terminal now describes the second request coherently");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,secondTarget),"second target owners match audio");
 std::cerr<<"AUDIT snapshot evidence: "<<label<<" first="<<firstRequest<<" second="<<secondRequest
          <<" firstCallback="<<firstCallback<<" secondCallback="<<static_cast<juce::int64>(done["fullPresetCallbackSerial"])<<'\n';
}
// ---------------------------------------------------------------------------
// STOP ALL / MIDI Stop / panic lifecycle around an admitted full preset.
//
// Entry paths and what each one can order:
//  * A loop `stopAll` request is a public RPC, and `request()` runs the message
//    service before dispatch, so it always observes an already-published ready
//    receipt. It therefore covers "invalidated before audio adoption" and
//    "committed preset plus accepted worker shape work", not the ready-unread
//    window.
//  * An actual `juce::MidiBuffer` MIDI Stop reaches the audio owner directly and
//    is dispatched from the callback, so it is the entry path that can cross a
//    published-but-unread ready receipt. Both are exercised below.
//  * A CC120/123 panic is a musical panic: it must not cancel unrelated effect
//    work, so an admitted preset still completes.
// Everything else is production: real requests, real callbacks, the real
// preparation worker and the sole owner receipt consumer.
// ---------------------------------------------------------------------------
enum class StopPresetCase {admittedUncommitted,readyUnread,committedWithShape};
static const char* stopPresetCaseName(StopPresetCase which){
 return which==StopPresetCase::admittedUncommitted?"admitted-uncommitted":
        which==StopPresetCase::readyUnread?"ready-unread":"committed-with-shape";
}
static bool stopAllRequest(AionProcessor& p,int generation){
 auto command=juce::JSON::parse(R"({"operation":"loop","action":"stopAll","track":0})");
 command.getDynamicObject()->setProperty("track",0);
 command.getDynamicObject()->setProperty("generation",generation);
 command.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
 const auto reply=p.request({command});
 std::cerr<<"AUDIT stop entry: ok="<<static_cast<bool>(reply["ok"])
          <<" request="<<static_cast<juce::int64>(reply["requestId"])
          <<" error="<<reply["error"].toString()<<'\n';
 return static_cast<bool>(reply["ok"]);
}
// Test deadline only: the wait ends as soon as the audio-published admission
// readiness reports this target, so no guessed settling block count is used.
static bool awaitObservedReady(PresetShapeFixture& f,unsigned track,unsigned& blocks){
 for(blocks=0;blocks<40000;++blocks){
  if(AionJointEffectsProcessorTestAccess::targetReady(*f.p,track))return true;
  f.pump();f.p->serviceOwnersForTest();
 }
 return false;
}
static void auditStopAllPreset(int block,unsigned target,StopPresetCase which,bool viaMidiStop,bool customName){
 const juce::String label=juce::String("AUDIT ")+(viaMidiStop?"MIDI Stop ":"STOP ALL ")
  +stopPresetCaseName(which)+" target "+juce::String(static_cast<int>(target))+(customName?" custom-name":" auto-name");
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 const juce::String customText=juce::String::fromUTF8("Pr\xC3\xA9set Panic");
 const auto otherBefore=f.p->inspectAudioThread(other).track;
 const auto prePreset=f.p->inspectAudioThread(target).track;
 if(customName){
  auto rename=juce::JSON::parse(R"({"operation":"renameLoop"})");
  rename.getDynamicObject()->setProperty("track",static_cast<int>(target));
  rename.getDynamicObject()->setProperty("name",customText);
  expect(static_cast<bool>(f.p->request({rename})["ok"]),"custom UTF-8 loop name accepted");
 }
 expect(f.applyPreset(),"full preset admitted");
 const auto request=f.request;
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
 if(which==StopPresetCase::committedWithShape){
  // The preset is settled first: a shape CC always supersedes a whole-preset
  // presentation adoption, so accepted worker shape work only exists after it.
  expect(f.awaitPresetAdoption(),"exact preset identity reached audio");
  f.snapshot=f.snap();
  expect(f.p->fullPresetStatusText()=="ready"&&f.p->fullPresetAccepted(),"preset completed before the shape work");
  f.cc(48);f.pump();
  f.snapshot=f.snap();
  expect(AionJointEffectsProcessorTestAccess::reverbOwnedPending(*f.p,target),"accepted shape work is owned by the worker");
  expect(!AionJointEffectsProcessorTestAccess::shapeIntentPending(*f.p,target,0),"the shape intent was handed to the worker");
 }else if(which==StopPresetCase::readyUnread){
  expect(f.awaitPresetAdoption(),"exact preset identity reached audio with the receipt unread");
  expect(f.p->fullPresetPending(),"receipt is still unread by the message owner");
 }
 const auto shapeBase=f.p->inspectAudioThread(target).track;
 if(viaMidiStop){
  // Real MIDI Stop packet in the next callback; no message service precedes it.
  f.midi.addEvent(juce::MidiMessage::midiStop(),17);
  f.pump();
  if(which==StopPresetCase::readyUnread){
   // Delayed consumption: keep the audio owner running with the message receipt
   // still unread, then let the first snapshot consume it.
   for(unsigned n=0;n<400;++n){f.pump();AionJointEffectsProcessorTestAccess::drainViews(*f.p);}
   expect(f.p->fullPresetPending(),"ready receipt stays unread through the delayed window");
  }
 }else expect(stopAllRequest(*f.p,f.generation),"production STOP ALL admitted");
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 expect(!f.p->fullPresetPending(),"the admitted preset reaches a bounded terminal instead of staying queued");
 for(unsigned n=0;n<600;++n){f.pump();f.p->serviceOwnersForTest();}
 const auto snap=f.snap();
 const auto terminal=snap["fullPresetTerminal"];
 const auto audio=f.p->inspectAudioThread(target).track;
 const auto status=snap["fullPresetStatus"].toString();
 std::cerr<<"AUDIT stop terminal: "<<label<<" request="<<static_cast<juce::int64>(snap["fullPresetRequest"])
          <<" want="<<request<<" status="<<status<<" accepted="<<static_cast<bool>(snap["fullPresetAccepted"])
          <<" audioReady="<<static_cast<bool>(snap["fullPresetAudioReady"])
          <<" callback="<<static_cast<juce::int64>(snap["fullPresetCallbackSerial"])
          <<" delayRev="<<audio.delaySettingsRevision<<" reverbRev="<<audio.reverbSettingsRevision<<'\n';
 expect(static_cast<juce::int64>(snap["fullPresetRequest"])==request,"terminal keeps the admitted request identity");
 expect(static_cast<int>(snap["fullPresetTarget"])==static_cast<int>(target),"terminal keeps the admitted target");
 expect(static_cast<juce::int64>(snap["fullPresetGeneration"])==f.generation,"terminal keeps the admitted generation");
 expect(static_cast<bool>(terminal["present"])&&static_cast<juce::int64>(terminal["request"])==request
        &&static_cast<int>(terminal["target"])==static_cast<int>(target)
        &&static_cast<juce::int64>(terminal["generation"])==f.generation,
        "the retained terminal record carries the same request/target/generation");
 expect(terminal["status"].toString()==status,"current and retained terminal statuses agree");
 if(which==StopPresetCase::admittedUncommitted){
  expect(status=="cancelled","work invalidated before audio adoption terminates as cancelled");
  expect(!static_cast<bool>(snap["fullPresetAccepted"]),"a cancelled preset is never reported as adopted");
  expect(!static_cast<bool>(snap["fullPresetAudioReady"])&&static_cast<juce::int64>(snap["fullPresetCallbackSerial"])==0,
         "a cancelled preset records no audio completion");
  expect(!static_cast<bool>(terminal["audioReady"]),"the retained cancelled terminal keeps no audio evidence");
  expect(audio.delay==prePreset.delay&&audio.reverb==prePreset.reverb
         &&audio.delaySettingsRevision==prePreset.delaySettingsRevision
         &&audio.reverbSettingsRevision==prePreset.reverbSettingsRevision,
         "a cancelled preset never reached audio");
 }else{
  expect(status=="ready"&&static_cast<bool>(snap["fullPresetAccepted"]),"a proven pre-panic audio commit keeps its ready terminal");
  expect(static_cast<bool>(snap["fullPresetAudioReady"])&&static_cast<juce::int64>(snap["fullPresetCallbackSerial"])!=0,
         "the ready terminal keeps its matched audio evidence");
  expect(static_cast<bool>(terminal["audioReady"])
         &&static_cast<juce::int64>(terminal["callbackSerial"])==static_cast<juce::int64>(snap["fullPresetCallbackSerial"]),
         "the retained terminal keeps the same matched callback evidence");
  if(which==StopPresetCase::readyUnread){
   expect(audio.delay==candidate.delay&&audio.reverb==candidate.reverb,"the committed preset audio survives the panic");
  }
 }
 const auto nameAfter=snap["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString();
 const juce::String expectedName=customName?customText:(status=="ready"?juce::String("Voice (Lead)"):juce::String());
 expect(nameAfter==expectedName,"the name follows the exact terminal outcome with no stale rename");
 if(which==StopPresetCase::readyUnread){
  // A later transport/source-state change must not retroactively falsify the
  // proven commit: the retained terminal keeps its own identity and audio fact.
  const auto callbackBefore=static_cast<juce::int64>(terminal["callbackSerial"]);
  expect(f.clear(target),"target DEL admitted after the completed request");
  for(unsigned n=0;n<20000;++n){f.pump();f.p->serviceOwnersForTest();
   const auto t=f.p->inspectAudioThread(target).track;
   if(t.delay==aion::DelaySettings{}&&t.reverb==aion::ReverbSettings{})break;}
  for(unsigned n=0;n<400;++n){f.pump();f.p->serviceOwnersForTest();}
  const auto cleared=f.snap();
  const auto keptTerminal=cleared["fullPresetTerminal"];
  expect(static_cast<juce::int64>(keptTerminal["request"])==request&&keptTerminal["status"].toString()=="ready"
         &&static_cast<bool>(keptTerminal["audioReady"])&&static_cast<juce::int64>(keptTerminal["callbackSerial"])==callbackBefore,
         "a later target DEL does not retroactively falsify the proven audio commit");
  expect(f.p->inspectAudioThread(target).track.delay==aion::DelaySettings{}
         &&f.p->inspectAudioThread(target).track.reverb==aion::ReverbSettings{},
         "the later DEL itself clears the target it was asked to clear");
 }
 if(which==StopPresetCase::committedWithShape){
  expect(!AionJointEffectsProcessorTestAccess::reverbOwnedPending(*f.p,target),"the panic retired the accepted worker shape work");
  expect(audio.reverb==shapeBase.reverb&&audio.reverbSettingsRevision==shapeBase.reverbSettingsRevision,
         "pre-panic shape work never reached audio");
  expect(!AionJointEffectsProcessorTestAccess::shapeIntentPending(*f.p,target,0)
         &&!AionJointEffectsProcessorTestAccess::shapeIntentPending(*f.p,target,1),
         "the panic cleared the bounded shape intent record");
  // A newer post-panic value must survive any late pre-panic completion.
  expect(AionJointEffectsProcessorTestAccess::newerReverb(*f.p,f.generation,target,"volume",0.42),
         "fresh post-panic member command admitted");
  bool applied=false;
  for(unsigned n=0;n<8000&&!applied;++n){f.pump();f.p->serviceOwnersForTest();
   applied=f.p->inspectAudioThread(target).track.reverb.values[0]==0.42;}
  expect(applied,"the fresh post-panic value reached audio");
  for(unsigned n=0;n<600;++n){f.pump();f.p->serviceOwnersForTest();}
  const auto settled=f.p->inspectAudioThread(target).track;
  expect(settled.reverb.values[0]==0.42,"late pre-panic completions cannot overwrite the newer post-panic value");
  expect(settled.reverbSettingsRevision==shapeBase.reverbSettingsRevision+1,
         "the cancelled shape edit consumed no revision");
  expect(settled.reverb.plate==shapeBase.reverb.plate&&settled.reverb.machinePreset==shapeBase.reverb.machinePreset
         &&settled.reverb.engine==shapeBase.reverb.engine,"the inactive Reverb bank and metadata are preserved");
  expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"owners stay coherent after the newer post-panic command");
  juce::MemoryBlock state;f.p->getStateInformation(state);
  aion::ReverbSettingsOwner::Bank savedReverbs;aion::DelaySettingsOwner::Bank savedDelays;
  expect(AionJointEffectsProcessorTestAccess::readSavedReverbs(state.getData(),static_cast<int>(state.getSize()),savedReverbs),
         "settled saved state decodes with the production Reverb reader");
  expect(AionJointEffectsProcessorTestAccess::readSavedDelays(state.getData(),static_cast<int>(state.getSize()),savedDelays),
         "settled saved state decodes with the production Delay reader");
  expect(savedReverbs[target]==settled.reverb&&savedDelays[target]==settled.delay,
         "the saved target row is the accepted post-panic state");
  expect(savedReverbs[other]==otherBefore.reverb&&savedDelays[other]==otherBefore.delay,
         "the saved nonmember row is untouched");
  auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
  restored.setStateInformation(state.getData(),static_cast<int>(state.getSize()));
  juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;bool restoredMatch=false;
  for(unsigned n=0;n<20000&&!restoredMatch;++n){restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);restored.serviceOwnersForTest();
   const auto t=restored.inspectAudioThread(target).track;
   restoredMatch=t.reverb==settled.reverb&&t.delay==settled.delay;}
  expect(restoredMatch,"the post-panic accepted state restores into a fresh Processor");
  expect(restored.inspectAudioThread(other).track.reverb==otherBefore.reverb,"the restored nonmember track is untouched");
 }
 if(which==StopPresetCase::admittedUncommitted){
  // Observed-readiness recovery: one new user request, no blind resubmission.
  unsigned waited=0;
  expect(awaitObservedReady(f,target,waited),"the audio owner published admission readiness after the cancellation");
  std::cerr<<"AUDIT stop recovery: "<<label<<" waitedBlocks="<<waited<<'\n';
  expect(f.applyPresetFor(target,f.generation,"Ambient Pad"),"ONE new user request admitted after observed readiness");
  const auto recoveredRequest=f.request;
  expect(recoveredRequest!=request,"the recovery request has a distinct identity");
  for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
  expect(f.p->fullPresetAccepted()&&f.p->fullPresetStatusText()=="ready","the recovery preset reached exact completion");
  const auto recoveredCandidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
  const auto recoveredAudio=f.p->inspectAudioThread(target).track;
  expect(recoveredAudio.delay==recoveredCandidate.delay&&recoveredAudio.reverb==recoveredCandidate.reverb,
         "the recovery preset audio holds its committed member settings");
  const auto recoveredName=f.snap()["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString();
  expect(recoveredName==(customName?customText:juce::String("Ambient Pad")),"the recovery name follows the naming rule");
  expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"owners match the recovered preset");
 }
 expect(f.p->inspectAudioThread(other).track.delay==otherBefore.delay&&f.p->inspectAudioThread(other).track.reverb==otherBefore.reverb
        &&f.p->inspectAudioThread(other).track.signalChain.text()==otherBefore.signalChain.text(),
        "the independent nonmember track is untouched");
}
// A CC120/123 panic is a musical panic: it clears note ownership and transport,
// never an admitted effect transaction, so the preset still completes and keeps
// its exact identity, committed settings and name.
static void auditPanicPreset(int block,unsigned target,unsigned controller,bool customName){
 const juce::String label=juce::String("AUDIT panic CC")+juce::String(static_cast<int>(controller))
  +" target "+juce::String(static_cast<int>(target))+(customName?" custom-name":" auto-name");
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 const juce::String customText=juce::String::fromUTF8("P\xC3\xA1nic Lead");
 const auto otherBefore=f.p->inspectAudioThread(other).track;
 if(customName){
  auto rename=juce::JSON::parse(R"({"operation":"renameLoop"})");
  rename.getDynamicObject()->setProperty("track",static_cast<int>(target));
  rename.getDynamicObject()->setProperty("name",customText);
  expect(static_cast<bool>(f.p->request({rename})["ok"]),"custom UTF-8 loop name accepted");
 }
 expect(f.applyPreset(),"full preset admitted");
 const auto request=f.request;
 f.midi.addEvent(juce::MidiMessage::controllerEvent(1,static_cast<int>(controller),0),17);
 f.pump();
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 expect(!f.p->fullPresetPending(),"the admitted preset still reaches a terminal after the panic");
 const auto snap=f.snap();
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
 const auto audio=f.p->inspectAudioThread(target).track;
 std::cerr<<"AUDIT panic terminal: "<<label<<" request="<<static_cast<juce::int64>(snap["fullPresetRequest"])
          <<" status="<<snap["fullPresetStatus"].toString()<<" accepted="<<static_cast<bool>(snap["fullPresetAccepted"])
          <<" audioReady="<<static_cast<bool>(snap["fullPresetAudioReady"])<<'\n';
 expect(snap["fullPresetStatus"].toString()=="ready"&&static_cast<bool>(snap["fullPresetAccepted"]),
        "a musical panic must not cancel the admitted effect transaction");
 expect(static_cast<juce::int64>(snap["fullPresetRequest"])==request,"the panicked request keeps its exact identity");
 expect(static_cast<bool>(snap["fullPresetAudioReady"])&&static_cast<juce::int64>(snap["fullPresetCallbackSerial"])!=0,
        "the completed request keeps its matched audio evidence");
 expect(audio.delay==candidate.delay&&audio.reverb==candidate.reverb,"the panic did not erase the committed member settings");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"owners stay coherent across the panic");
 expect(snap["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString()
        ==(customName?customText:juce::String("Voice (Lead)")),"the name follows the naming rule");
 expect(f.p->inspectAudioThread(other).track.delay==otherBefore.delay&&f.p->inspectAudioThread(other).track.reverb==otherBefore.reverb,
        "the independent nonmember track is untouched");
}
// Readiness-driven recovery: wait on the same audio-published admission readiness
// the production fence consults, then issue exactly ONE new user request. This is
// the documented replacement for a guessed settling block count.
static void auditObservedReadinessRecovery(int block,unsigned firstTarget,unsigned secondTarget){
 const juce::String label=juce::String("AUDIT observed readiness first ")+juce::String(static_cast<int>(firstTarget))
  +" next "+juce::String(static_cast<int>(secondTarget));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,firstTarget,"binding157");
 expect(f.applyPreset(),"first preset admitted");
 expect(f.awaitPresetAdoption(),"first preset reached exact audio");
 const auto firstRequest=f.request;
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 expect(f.p->fullPresetAccepted()&&f.p->fullPresetStatusText()=="ready","first preset completed");
 const auto firstCandidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
 expect(f.p->inspectAudioThread(firstTarget).track.reverb==firstCandidate.reverb,"first preset audio is committed");
 // The installed prepared storage still retires, so the production admission
 // fence can legitimately refuse a request here. The wait below is bound to the
 // published mask, not to a magic number of blocks.
 const bool readyAtCompletion=AionJointEffectsProcessorTestAccess::targetReady(*f.p,firstTarget);
 unsigned waited=0;
 expect(awaitObservedReady(f,firstTarget,waited),"the audio owner published admission readiness for the target");
 std::cerr<<"AUDIT observed readiness: "<<label<<" readyAtCompletion="<<readyAtCompletion<<" waitedBlocks="<<waited<<'\n';
 expect(f.applyPresetFor(secondTarget,f.generation,"Ambient Pad"),"ONE new user request admitted after observed readiness");
 const auto secondRequest=f.request;
 expect(secondRequest!=firstRequest,"the observed-readiness request has a distinct identity");
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 expect(f.p->fullPresetAccepted()&&f.p->fullPresetStatusText()=="ready","the observed-readiness request completed exactly");
 const auto secondCandidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
 const auto secondAudio=f.p->inspectAudioThread(secondTarget).track;
 expect(secondAudio.delay==secondCandidate.delay&&secondAudio.reverb==secondCandidate.reverb,
        "the observed-readiness request audio holds its committed member settings");
 expect(f.snap()["tracks"].getArray()->getReference(static_cast<int>(secondTarget)).getProperty("name",juce::var()).toString()
        =="Ambient Pad","the observed-readiness request applied its name");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,secondTarget),"owners match the observed-readiness preset");
}
// Host parameter automation can arrive without request() first servicing the
// unread preset receipt. Maintenance must not erase that preset's audio fact.
static bool enableArpTrack(PresetShapeFixture& f,unsigned track){
 auto command=juce::JSON::parse(R"({"operation":"arp","action":"enable"})");
 command.getDynamicObject()->setProperty("track",static_cast<int>(track));
 command.getDynamicObject()->setProperty("enabled",true);
 command.getDynamicObject()->setProperty("generation",f.generation);
 command.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
 const auto reply=f.p->request({command});
 std::cerr<<"AUDIT tempo Arp enable: track="<<track<<" ok="<<static_cast<bool>(reply["ok"])
          <<" error="<<reply["error"].toString()<<'\n';
 return static_cast<bool>(reply["ok"]);
}
static void setHostBpm(AionProcessor& p,double value){
 auto* bpm=p.parameters.getParameter("syncBpm");check(bpm!=nullptr,"host BPM parameter exists");
 bpm->setValueNotifyingHost(bpm->convertTo0to1(static_cast<float>(value)));
}
static void auditUnreadPresetTempoMaintenance(int block,unsigned target,bool customName=false){
 const juce::String label=juce::String("AUDIT unread preset tempo target ")+juce::String(static_cast<int>(target))
  +(customName?" custom-name":" auto-name");
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 const juce::String customText=juce::String::fromUTF8("Tempo Panic");
 if(customName){
  auto rename=juce::JSON::parse(R"({"operation":"renameLoop"})");
  rename.getDynamicObject()->setProperty("track",static_cast<int>(target));
  rename.getDynamicObject()->setProperty("name",customText);
  check(static_cast<bool>(f.p->request({rename})["ok"]),"tempo audit custom UTF-8 loop name accepted");
 }
 // Tempo maintenance is global but preset ownership is member-scoped, so give the
 // nonmember track its own enabled Arp through the production command.
 check(enableArpTrack(f,other),"tempo audit nonmember Arp enabled");
 for(unsigned n=0;n<4000;++n){f.pump();f.p->serviceOwnersForTest();
  if(f.p->inspectAudioThread(other).track.arp.enabled)break;}
 check(f.p->inspectAudioThread(other).track.arp.enabled,"tempo audit nonmember Arp reached audio");
 const auto otherControls=AionJointEffectsProcessorTestAccess::arpCache(*f.p,other).controls;
 const auto otherBefore=f.p->inspectAudioThread(other).track;
 check(f.applyPresetFor(target,f.generation,"Electronic Pulse"),"tempo audit Arp-enabled preset admitted");
 check(f.awaitPresetAdoption(),"tempo audit exact audio commit remains unread");
 const auto request=f.request;
 check(f.p->inspectAudioThread(target).track.arp.enabled,"tempo audit committed Arp is enabled");
 // Short rapid host BPM gesture sequence before the receipt is consumed: only the
 // latest accepted intent may apply.
 setHostBpm(*f.p,120.0);setHostBpm(*f.p,141.0);setHostBpm(*f.p,137.0);
 // This is the real serialized owner service, including automatic maintenance.
 f.p->serviceOwnersForTest();
 // Immediate production save at this ordering: maintenance owns its own bank, and
 // the encoded target row must still be the accepted preset, not a hybrid.
 juce::MemoryBlock inFlight;f.p->getStateInformation(inFlight);
 aion::ReverbSettingsOwner::Bank inFlightReverbs;aion::DelaySettingsOwner::Bank inFlightDelays;
 check(AionJointEffectsProcessorTestAccess::readSavedReverbs(inFlight.getData(),static_cast<int>(inFlight.getSize()),inFlightReverbs)
       &&AionJointEffectsProcessorTestAccess::readSavedDelays(inFlight.getData(),static_cast<int>(inFlight.getSize()),inFlightDelays),
       "tempo audit immediate saved state decodes with the production readers");
 const auto inFlightAudio=f.p->inspectAudioThread(target).track;
 check(inFlightReverbs[target]==inFlightAudio.reverb&&inFlightDelays[target]==inFlightAudio.delay,
       "AUDIT FAILURE: the immediate save must encode the accepted preset row, not a hybrid bank");
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 const auto snapshot=f.snap();
 std::cerr<<"AUDIT unread preset tempo: target="<<target<<" request="<<request
          <<" status="<<snapshot["fullPresetStatus"].toString()
          <<" audioReady="<<static_cast<bool>(snapshot["fullPresetAudioReady"])
          <<" callback="<<static_cast<juce::int64>(snapshot["fullPresetCallbackSerial"])<<'\n';
 check(static_cast<juce::int64>(snapshot["fullPresetRequest"])==request&&!static_cast<bool>(snapshot["fullPresetPending"]),
       "tempo audit exact preset reaches terminal");
 check(static_cast<bool>(snapshot["fullPresetAudioReady"])&&static_cast<juce::int64>(snapshot["fullPresetCallbackSerial"])!=0,
       "AUDIT FAILURE: tempo maintenance must preserve the unread preset's proven audio completion");
 // Both facts must survive: the preset really committed and the newer BPM really
 // applies through native maintenance.
 expect(snapshot["fullPresetStatus"].toString()=="ready"&&static_cast<bool>(snapshot["fullPresetAccepted"]),
        "the proven commit keeps a ready presentation terminal");
 const auto terminal=snapshot["fullPresetTerminal"];
 expect(static_cast<bool>(terminal["present"])&&static_cast<juce::int64>(terminal["request"])==request
        &&static_cast<int>(terminal["target"])==static_cast<int>(target)
        &&static_cast<juce::int64>(terminal["generation"])==f.generation,
        "the retained terminal keeps the original request/target/generation");
 expect(static_cast<juce::int64>(terminal["callbackSerial"])==static_cast<juce::int64>(snapshot["fullPresetCallbackSerial"]),
        "the retained terminal keeps the preset's own matched callback, never the maintenance one");
 // Both facts must survive together: the preset commit and the newer BPM. Wait
 // for the observed maintenance completion (bounded deadline), never a guess.
 bool bpmApplied=false;
 for(unsigned n=0;n<40000&&!bpmApplied;++n){f.pump();f.p->serviceOwnersForTest();
  bpmApplied=f.p->inspectAudioThread(target).track.arp.values[6]==137.0f;}
 expect(bpmApplied,"the newer host BPM reached the enabled Arp render state");
 const auto audio=f.p->inspectAudioThread(target).track;
 expect(audio.arp.enabled,"the committed Arp stays enabled through maintenance");
 expect(AionJointEffectsProcessorTestAccess::arpCache(*f.p,target).bpm==137.0,"the whole-preset Arp original carries the newer BPM");
 expect(AionJointEffectsProcessorTestAccess::arpCache(*f.p,target).controls==AionJointEffectsProcessorTestAccess::admittedArp(*f.p).controls,
        "the whole-preset Arp controls are preserved");
 expect(AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"preset member owners and caches match audio after maintenance");
 expect(AionJointEffectsProcessorTestAccess::scalarCachesMatchAudio(*f.p,target),"whole-preset scalar caches remain coherent");
 expect(AionJointEffectsProcessorTestAccess::delayCache(*f.p,target)==audio.delay
        &&AionJointEffectsProcessorTestAccess::reverbCache(*f.p,target)==audio.reverb,"Delay/Reverb caches remain coherent");
 const auto otherAudio=f.p->inspectAudioThread(other).track;
 expect(otherAudio.arp.enabled&&otherAudio.arp.values[6]==137.0f,"the global BPM reached the nonmember enabled Arp");
 expect(AionJointEffectsProcessorTestAccess::arpCache(*f.p,other).bpm==137.0&&AionJointEffectsProcessorTestAccess::arpCache(*f.p,other).controls==otherControls,
        "the nonmember keeps its own Arp controls and gains only the newer BPM");
 expect(otherAudio.reverb==otherBefore.reverb&&otherAudio.delay==otherBefore.delay
        &&otherAudio.signalChain.text()==otherBefore.signalChain.text(),"the nonmember preset state is untouched");
 expect(snapshot["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString()
        ==(customName?customText:juce::String("Electronic Pulse")),"the name follows the documented naming rule");
 // Repeated service must neither detach owners nor replay the maintenance bank.
 for(unsigned n=0;n<8;++n){f.pump();f.p->serviceOwnersForTest();}
 expect(f.p->inspectAudioThread(target).track.arp.values[6]==137.0f
        &&AionJointEffectsProcessorTestAccess::storageOwnersMatchAudio(*f.p,target),"repeated service keeps the accepted state");
 // Production saved state restores the accepted preset plus the newer BPM.
 juce::MemoryBlock state;f.p->getStateInformation(state);
 aion::ReverbSettingsOwner::Bank savedReverbs;aion::DelaySettingsOwner::Bank savedDelays;
 check(AionJointEffectsProcessorTestAccess::readSavedReverbs(state.getData(),static_cast<int>(state.getSize()),savedReverbs)
       &&AionJointEffectsProcessorTestAccess::readSavedDelays(state.getData(),static_cast<int>(state.getSize()),savedDelays),
       "tempo audit settled saved state decodes with the production readers");
 expect(savedReverbs[target]==audio.reverb&&savedDelays[target]==audio.delay,
       "the settled saved target row is the accepted preset state");
 expect(savedReverbs[other]==otherBefore.reverb&&savedDelays[other]==otherBefore.delay,
       "the settled saved nonmember row is untouched");
 auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
 restored.setStateInformation(state.getData(),static_cast<int>(state.getSize()));
 juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;bool restoredMatch=false;
 for(unsigned n=0;n<20000&&!restoredMatch;++n){restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);restored.serviceOwnersForTest();
  const auto t=restored.inspectAudioThread(target).track;
  restoredMatch=t.delay==audio.delay&&t.reverb==audio.reverb&&t.equalizer==audio.equalizer&&t.arp.values[6]==137.0f;}
 expect(restoredMatch,"a fresh Processor restores the accepted preset plus the newer BPM");
 expect(restored.inspectAudioThread(other).track.arp.values[6]==137.0f,"the restored nonmember keeps the accepted BPM");
 // A fresh user command still succeeds without re-preparing the original.
 unsigned waited=0;
 expect(awaitObservedReady(f,target,waited),"the audio owner published admission readiness after maintenance");
 expect(f.applyPresetFor(target,f.generation,"Ambient Pad"),"a fresh preset request is admitted after maintenance");
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 expect(f.p->fullPresetAccepted()&&f.p->fullPresetStatusText()=="ready","the fresh preset request completes after maintenance");
 std::cerr<<"AUDIT unread preset tempo settled: "<<label<<" bpm="<<restored.inspectAudioThread(target).track.arp.values[6]<<'\n';
}
// A genuinely cancelled preset must never gain audio evidence from a later ready
// maintenance receipt.
static void auditCancelledPresetTempoIntent(int block,unsigned target){
 const juce::String label=juce::String("AUDIT cancelled preset tempo target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 expect(enableArpTrack(f,other),"nonmember Arp enabled for global tempo maintenance");
 for(unsigned n=0;n<4000;++n){f.pump();f.p->serviceOwnersForTest();
  if(f.p->inspectAudioThread(other).track.arp.enabled)break;}
 expect(f.p->inspectAudioThread(other).track.arp.enabled,"nonmember Arp reached audio");
 expect(f.applyPreset(),"preset admitted");
 const auto request=f.request;
 expect(f.p->fullPresetPending(),"admitted preset is pending");
 expect(stopAllRequest(*f.p,f.generation),"STOP ALL admitted before any audio commit");
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 expect(!f.p->fullPresetPending(),"the cancelled preset reached a bounded terminal");
 const auto cancelled=f.snap();
 expect(cancelled["fullPresetStatus"].toString()=="cancelled","the invalidated preset terminates as cancelled");
 expect(!static_cast<bool>(cancelled["fullPresetAudioReady"])&&static_cast<juce::int64>(cancelled["fullPresetCallbackSerial"])==0,
        "the cancelled preset carries no audio evidence");
 // A newer BPM intent now produces a genuinely ready maintenance receipt.
 setHostBpm(*f.p,152.0);
 for(unsigned n=0;n<4000;++n){f.pump();f.p->serviceOwnersForTest();}
 const auto after=f.snap();
 const auto terminal=after["fullPresetTerminal"];
 expect(f.p->inspectAudioThread(other).track.arp.values[6]==152.0f,"the newer BPM still applied through maintenance");
 expect(after["fullPresetStatus"].toString()=="cancelled"&&terminal["status"].toString()=="cancelled",
        "a later ready maintenance receipt cannot re-label the cancelled preset");
 expect(static_cast<juce::int64>(after["fullPresetRequest"])==request
        &&static_cast<juce::int64>(terminal["request"])==request,"the cancelled terminal keeps its exact identity");
 expect(!static_cast<bool>(after["fullPresetAudioReady"])&&static_cast<juce::int64>(after["fullPresetCallbackSerial"])==0
        &&!static_cast<bool>(terminal["audioReady"]),
        "the cancelled preset never borrows the maintenance receipt's audio evidence");
 std::cerr<<"AUDIT cancelled preset tempo: target="<<target<<" request="<<request
          <<" status="<<after["fullPresetStatus"].toString()
          <<" audioReady="<<static_cast<bool>(after["fullPresetAudioReady"])<<'\n';
}
// ---------------------------------------------------------------------------
// Pending full-preset state and deferred name intent.
//
// A save taken while an accepted preset is still pending must retain that
// intent as a coherent intended-settings record: the confirmed bank rows stay
// authoritative and the intent is admitted by the RESTORED instance as its own
// new request. Saving intent is never a claim that audio adopted it.
// ---------------------------------------------------------------------------
enum class PresetSavePoint {admitted,preparing,readyUnread,adopted};
static const char* presetSavePointName(PresetSavePoint point){
 return point==PresetSavePoint::admitted?"admitted":point==PresetSavePoint::preparing?"preparing":
        point==PresetSavePoint::readyUnread?"ready-unread":"adopted";
}
static void auditPendingPresetSave(int block,unsigned target,PresetSavePoint point){
 const juce::String label=juce::String("AUDIT pending preset save ")+presetSavePointName(point)
  +" target "+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 const auto otherBefore=f.p->inspectAudioThread(other).track;
 const auto prePreset=f.p->inspectAudioThread(target).track;
 expect(f.applyPreset("Voice (Lead)"),"full preset admitted");
 const auto request=f.request;
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
 const bool expectIntent=point==PresetSavePoint::admitted||point==PresetSavePoint::preparing;
 if(point==PresetSavePoint::preparing){
  f.pump(); // The prepared transaction owns the target; nothing is committed yet.
  expect(f.p->fullPresetPending(),"preparation still owns the request");
 }
 if(point==PresetSavePoint::readyUnread){
  bool onAudio=false;
  for(unsigned n=0;n<40000&&!onAudio;++n){f.pump();AionJointEffectsProcessorTestAccess::drainViews(*f.p);
   const auto t=f.p->inspectAudioThread(target).track;onAudio=t.eqRequest==request&&t.arpRequest==request;}
  expect(onAudio,"exact preset identity reached audio");
  expect(f.p->fullPresetPending(),"the audio receipt is still unread before the save");
 }
 if(point==PresetSavePoint::adopted){
  for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
  expect(f.p->fullPresetAccepted()&&f.p->fullPresetStatusText()=="ready","preset adopted before the save");
 }
 // The save is the first message-side service after the ordering under test.
 juce::MemoryBlock saved;f.p->getStateInformation(saved);
 const auto tree=AionJointEffectsProcessorTestAccess::savedTree(saved.getData(),static_cast<int>(saved.getSize()));
 expect(tree.isValid(),"the saved state decodes as XML");
 const bool hasIntent=tree.getChildWithName("FullPresetIntent").isValid();
 expect(hasIntent==expectIntent,"the saved intent records exactly the still-pending request state");
 aion::ReverbSettingsOwner::Bank savedReverbs;aion::DelaySettingsOwner::Bank savedDelays;
 expect(AionJointEffectsProcessorTestAccess::readSavedReverbs(saved.getData(),static_cast<int>(saved.getSize()),savedReverbs)
        &&AionJointEffectsProcessorTestAccess::readSavedDelays(saved.getData(),static_cast<int>(saved.getSize()),savedDelays),
        "the saved banks decode with the production readers");
 const auto afterSave=f.p->inspectAudioThread(target).track;
 if(expectIntent){
  const auto intent=AionJointEffectsProcessorTestAccess::savedIntent(*f.p,saved.getData(),static_cast<int>(saved.getSize()));
  expect(intent.present,"the intent node parses with the production reader");
  expect(intent.track==target&&intent.name=="Voice (Lead)","the intent keeps the exact target and factory name");
  expect(intent.bpm==AionJointEffectsProcessorTestAccess::admittedArp(*f.p).bpm
         &&intent.seed==AionJointEffectsProcessorTestAccess::admittedArp(*f.p).seed
         &&intent.voicing==(AionJointEffectsProcessorTestAccess::admittedArp(*f.p).controls.voicing==aion::ArpVoicing::loose?1:0),
         "the intent keeps the exact compile input");
  expect(savedReverbs[target]==prePreset.reverb&&savedDelays[target]==prePreset.delay,
         "a pre-adoption save keeps the confirmed prior bank instead of a hybrid");
 }else{
  expect(savedReverbs[target]==afterSave.reverb&&savedDelays[target]==afterSave.delay,
         "an adopted save encodes the accepted bank");
  expect(!f.p->fullPresetPending(),"the save's service resolved the ready receipt exactly once");
 }
 expect(savedReverbs[other]==otherBefore.reverb&&savedDelays[other]==otherBefore.delay,
        "the saved nonmember row is untouched");
 // Restore the exact bytes into a fresh Processor. Loading must not claim adoption.
 auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
 restored.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
 auto restoredSnapshot=restored.request({juce::JSON::parse(R"({"operation":"snapshot"})")});
 expect(!static_cast<bool>(restoredSnapshot["fullPresetAccepted"])&&restoredSnapshot["fullPresetStatus"].toString()!="ready",
        "loading the state never reports the preset as adopted");
 expect(AionJointEffectsProcessorTestAccess::hasRestoredIntent(restored)==expectIntent,
        "only a still-pending intent is carried into the restored instance");
 if(expectIntent){
  // No restored audio callback has run: loading is still waiting for its bank
  // restore/admission, so re-saving must preserve the validated deferred work.
  juce::MemoryBlock resaved;restored.getStateInformation(resaved);
  const auto resavedTree=AionJointEffectsProcessorTestAccess::savedTree(resaved.getData(),static_cast<int>(resaved.getSize()));
  expect(resavedTree.getChildWithName("FullPresetIntent").isValid(),
         "AUDIT FAILURE: re-save before restored admission must retain the deferred intent");
 }
 // The original instance keeps running and settles exactly once.
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 for(unsigned n=0;n<8;++n){f.pump();f.p->serviceOwnersForTest();}
 expect(!f.p->fullPresetPending()&&f.p->fullPresetAccepted()&&f.p->fullPresetStatusText()=="ready",
        "the original request still settles exactly once after the save");
 const auto originalSettled=f.p->inspectAudioThread(target).track;
 expect(originalSettled.delay==candidate.delay&&originalSettled.reverb==candidate.reverb,
        "the original instance keeps its committed preset audio");
 expect(f.snap()["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString()
        =="Voice (Lead)","the original instance follows the naming rule exactly once");
 // The restored instance reaches the same accepted state through its own request.
 juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;bool restoredMatch=false;
 for(unsigned n=0;n<40000&&!restoredMatch;++n){restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);restored.serviceOwnersForTest();
  restoredMatch=AionJointEffectsProcessorTestAccess::tracksEqual(restored.inspectAudioThread(target).track,originalSettled);}
 expect(restoredMatch,"the restored instance reaches the exact accepted settings");
 const auto settledSnapshot=restored.request({juce::JSON::parse(R"({"operation":"snapshot"})")});
 if(expectIntent){
  // The saved record is intent only: it never serializes request/callback identity
  // or an adoption claim, and the restored terminal reports its own request.
  const auto intentNode=tree.getChildWithName("FullPresetIntent");
  expect(!intentNode.hasProperty("request")&&!intentNode.hasProperty("callbackSerial")
         &&!intentNode.hasProperty("accepted")&&!intentNode.hasProperty("audioReady"),
         "the saved intent never carries audio identity or adoption evidence");
  expect(static_cast<juce::int64>(settledSnapshot["fullPresetRequest"])==static_cast<juce::int64>(restored.fullPresetLastRequestId()),
         "the restored terminal reports its own request, never the serialized one");
  expect(static_cast<juce::int64>(settledSnapshot["fullPresetGeneration"])==static_cast<juce::int64>(settledSnapshot["generation"]),
         "the restored completion is scoped to the restored generation");
  expect(settledSnapshot["fullPresetStatus"].toString()=="ready"&&static_cast<bool>(settledSnapshot["fullPresetAccepted"]),
         "the restored request completes ready through its own audio adoption");
  expect(static_cast<juce::int64>(settledSnapshot["fullPresetCallbackSerial"])!=0,
         "the restored completion carries its own matched audio evidence");
 }
 expect(restored.inspectAudioThread(other).track.reverb==otherBefore.reverb
        &&restored.inspectAudioThread(other).track.delay==otherBefore.delay,"the restored nonmember track is untouched");
 // Both instances still accept a fresh member command on the settled base.
 expect(AionJointEffectsProcessorTestAccess::newerDelay(*f.p,f.generation,target,"mix",0.55),"the original accepts a fresh member command");
 const int restoredGeneration=static_cast<int>(settledSnapshot["generation"]);
 // The restored instance's own admission fence is the audio-published one; wait
 // for it rather than assuming a settling block count.
 unsigned restoredWait=0;
 for(;restoredWait<40000&&!AionJointEffectsProcessorTestAccess::targetReady(restored,target);++restoredWait){
  restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);restored.serviceOwnersForTest();}
 expect(AionJointEffectsProcessorTestAccess::targetReady(restored,target),"the restored target publishes admission readiness");
 expect(AionJointEffectsProcessorTestAccess::newerDelay(restored,restoredGeneration,target,"mix",0.55),
        "the restored instance accepts a fresh member command");
 std::cerr<<"AUDIT pending preset save: "<<label<<" intent="<<(expectIntent?1:0)
          <<" originalRequest="<<request<<" restoredRequest="<<restored.fullPresetLastRequestId()<<'\n';
}
// Deferred automatic-name intent: the rule applies only at the restored work's own
// exact ready completion, newer name intent wins, and a cancelled restore renames
// nothing.
enum class RestoredNameCase {autoName,customNameNewerEdit,cancelled};
static const char* restoredNameCaseName(RestoredNameCase which){
 return which==RestoredNameCase::autoName?"auto-name":which==RestoredNameCase::customNameNewerEdit?"newer-edit":"cancelled";
}
static void auditRestoredPresetNameIntent(int block,unsigned target,RestoredNameCase which){
 const juce::String label=juce::String("AUDIT restored preset name ")+restoredNameCaseName(which)
  +" target "+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const juce::String customText=juce::String::fromUTF8("Caf\xC3\xA9 Restored");
 if(which==RestoredNameCase::customNameNewerEdit){
  auto rename=juce::JSON::parse(R"({"operation":"renameLoop"})");
  rename.getDynamicObject()->setProperty("track",static_cast<int>(target));
  rename.getDynamicObject()->setProperty("name",customText);
  expect(static_cast<bool>(f.p->request({rename})["ok"]),"custom UTF-8 loop name accepted");
 }
 expect(f.applyPreset("Voice (Lead)"),"full preset admitted");
 juce::MemoryBlock saved;f.p->getStateInformation(saved);
 expect(AionJointEffectsProcessorTestAccess::savedTree(saved.getData(),static_cast<int>(saved.getSize()))
         .getChildWithName("FullPresetIntent").isValid(),"the pending intent is saved");
 expect(f.snap()["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString()
        ==(which==RestoredNameCase::customNameNewerEdit?customText:juce::String()),
        "saving never renames the original instance");
 auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
 restored.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
 juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;
 const auto restoredName=[&]{
  return restored.request({juce::JSON::parse(R"({"operation":"snapshot"})")})["tracks"].getArray()
   ->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString();
 };
 if(which==RestoredNameCase::customNameNewerEdit){
  // A rename admitted before the restored completion retires the deferred name.
  auto rename=juce::JSON::parse(R"({"operation":"renameLoop"})");
  rename.getDynamicObject()->setProperty("track",static_cast<int>(target));
  rename.getDynamicObject()->setProperty("name",juce::String("Mine"));
  expect(static_cast<bool>(restored.request({rename})["ok"]),"a newer restored rename is accepted");
 }
 if(which==RestoredNameCase::cancelled){
  // The restored intent must first become a real admitted request, then STOP ALL
  // cancels it through the production transport command.
  bool admitted=false;
  for(unsigned n=0;n<40000&&!admitted;++n){restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);restored.serviceOwnersForTest();
   admitted=restored.fullPresetPending();}
  expect(admitted,"the restored intent was admitted as its own request");
  const auto generationBeforeStop=static_cast<int>(restored.request({juce::JSON::parse(R"({"operation":"snapshot"})")})["generation"]);
  expect(stopAllRequest(restored,generationBeforeStop),"STOP ALL admitted before the restored completion");
 }
 bool completed=false;
 for(unsigned n=0;n<40000&&!completed;++n){restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);restored.serviceOwnersForTest();
  completed=!restored.fullPresetPending()&&restored.fullPresetStatusText()!="idle"
   &&(restored.fullPresetStatusText()!="queued");}
 expect(completed,"the restored request reached a terminal");
 const auto status=restored.fullPresetStatusText();
 const auto nameNow=restoredName();
 std::cerr<<"AUDIT restored preset name: "<<label<<" status="<<status<<" name='"<<nameNow<<"'\n";
 if(which==RestoredNameCase::autoName){
  expect(status=="ready"&&restored.fullPresetAccepted(),"the restored request completes ready");
  expect(nameNow=="Voice (Lead)","the deferred name applies only at the restored ready completion");
 }else if(which==RestoredNameCase::customNameNewerEdit){
  expect(status=="ready","the restored request still completes");
  expect(nameNow=="Mine","a newer restored rename wins over the deferred factory name");
 }else{
  expect(status=="cancelled","the cancelled restored request has a bounded terminal");
  expect(!restored.fullPresetAccepted()&&nameNow.isEmpty(),"a cancelled restored request never renames the loop");
 }
 // A known terminal failure/cancellation is never encoded as an active adopted
 // factory state: a save taken now carries no deferred intent at all.
 juce::MemoryBlock afterTerminal;restored.getStateInformation(afterTerminal);

 expect(!AionJointEffectsProcessorTestAccess::savedTree(afterTerminal.getData(),static_cast<int>(afterTerminal.getSize()))
         .getChildWithName("FullPresetIntent").isValid(),
        "a terminated request is never saved as a pending factory intent");
}
// Malformed new nodes must leave the whole previous state untouched; legacy states
// without the node still load.
// Malformed new nodes must leave the WHOLE previous state untouched (APVTS,
// MIDI, every effect bank, metadata and intent), and legacy states still load.
static void auditRestoredPresetIntentValidation(int block){
 const juce::String label=juce::String("AUDIT restored preset intent validation block ")+juce::String(block);
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,0,"binding157");
 f.applyPreset("Electronic Pulse");
 juce::MemoryBlock saved;f.p->getStateInformation(saved);
 const auto original=AionJointEffectsProcessorTestAccess::savedTree(saved.getData(),static_cast<int>(saved.getSize()));
 expect(original.getChildWithName("FullPresetIntent").isValid(),"the donor state carries an intent");
 const auto corrupted=[&](const char* property,const juce::var& value,juce::MemoryBlock& out){
  auto tree=original.createCopy();
  auto child=tree.getChildWithName("FullPresetIntent");
  if(property==nullptr)tree.removeChild(child,nullptr);else child.setProperty(property,value,nullptr);
  juce::MemoryBlock block;
  if(auto xml=tree.createXml())AionProcessor::copyXmlToBinary(*xml,block);
  out=std::move(block);
 };
 // A donor with distinctive committed state must survive every rejected load.
 auto targetProcessorOwner=std::make_unique<AionProcessor>();auto& targetProcessor=*targetProcessorOwner;targetProcessor.setPlayConfigDetails(2,2,8000,block);targetProcessor.prepareToPlay(8000,block);
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
 audio.clear();targetProcessor.processBlock(audio,midi);targetProcessor.serviceOwnersForTest();
 const int donorGeneration=static_cast<int>(
  targetProcessor.request({juce::JSON::parse(R"({"operation":"snapshot"})")})["generation"]);
 expect(AionJointEffectsProcessorTestAccess::newerDelay(targetProcessor,donorGeneration,0,"mix",0.35),
        "the rejected-load donor accepts a committed Delay value");
 for(unsigned n=0;n<4000;++n){audio.clear();targetProcessor.processBlock(audio,midi);targetProcessor.serviceOwnersForTest();
  if(targetProcessor.inspectAudioThread(0).track.delay.values[3]==0.35)break;}
 const auto donorBefore=targetProcessor.inspectAudioThread(0).track;
 expect(donorBefore.delay.values[3]==0.35,"the donor committed its distinctive value");
 auto donorState=std::make_unique<AionJointEffectsProcessorTestAccess::DonorState>(
  AionJointEffectsProcessorTestAccess::captureDonor(targetProcessor));
 const auto rejected=[&](const char* property,const juce::var& value,const char* why){
  juce::MemoryBlock bad;corrupted(property,value,bad);
  targetProcessor.setStateInformation(bad.getData(),static_cast<int>(bad.getSize()));
  std::cerr<<"AUDIT intent validation: field="<<property<<" value="<<value.toString()
           <<" deferred="<<AionJointEffectsProcessorTestAccess::hasRestoredIntent(targetProcessor)<<'\n';
  expect(AionJointEffectsProcessorTestAccess::donorMatches(targetProcessor,*donorState),why);
  expect(!AionJointEffectsProcessorTestAccess::hasRestoredIntent(targetProcessor),
         "a rejected load leaves no deferred intent behind");
  // Real callbacks must not reveal a delayed mutation/revival of the rejected load.
  for(unsigned n=0;n<64;++n){audio.clear();targetProcessor.processBlock(audio,midi);targetProcessor.serviceOwnersForTest();}
  expect(AionJointEffectsProcessorTestAccess::donorMatches(targetProcessor,*donorState),
         "a rejected load causes no delayed mutation after servicing");
  expect(targetProcessor.inspectAudioThread(0).track.delay==donorBefore.delay
         &&targetProcessor.inspectAudioThread(0).track.reverb==donorBefore.reverb,
         "a rejected load leaves the donor audio unchanged");
 };
 rejected("format",2,"an unknown intent format rejects the whole load");
 rejected("track",static_cast<int>(aion::LoopBank::trackCount),"an out-of-range target rejects the whole load");
 rejected("name",juce::String(),"an empty name rejects the whole load");
 rejected("name",juce::String("Not A Factory Preset"),"an unknown factory name rejects the whole load");
 rejected("bpm",5.0,"an out-of-range BPM rejects the whole load");
 rejected("seed",static_cast<juce::int64>(0),"a zero seed rejects the whole load");
 rejected("voicing",juce::String("shout"),"an unknown voicing rejects the whole load");
 rejected("seed",static_cast<juce::int64>(4294967297LL),"AUDIT FAILURE: overflowing seed must reject the whole load before narrowing");
 rejected("bpm",juce::String("120trailing"),"AUDIT FAILURE: BPM with trailing garbage must reject the whole load");
 // Duplicate intent nodes are malformed.
 juce::MemoryBlock duplicated;
 {
  auto tree=original.createCopy();
  tree.appendChild(tree.getChildWithName("FullPresetIntent").createCopy(),nullptr);
  if(auto xml=tree.createXml())AionProcessor::copyXmlToBinary(*xml,duplicated);
 }
 targetProcessor.setStateInformation(duplicated.getData(),static_cast<int>(duplicated.getSize()));
 expect(AionJointEffectsProcessorTestAccess::donorMatches(targetProcessor,*donorState),
        "duplicate intent nodes reject the whole load");
 expect(!AionJointEffectsProcessorTestAccess::hasRestoredIntent(targetProcessor),
        "duplicate intent nodes leave no deferred intent");
 // A legacy state without the node still loads its complete confirmed banks.
 juce::MemoryBlock legacy;corrupted(nullptr,juce::var(),legacy);
 auto legacyProcessorOwner=std::make_unique<AionProcessor>();auto& legacyProcessor=*legacyProcessorOwner;legacyProcessor.setPlayConfigDetails(2,2,8000,block);legacyProcessor.prepareToPlay(8000,block);
 legacyProcessor.setStateInformation(legacy.getData(),static_cast<int>(legacy.getSize()));
 expect(!AionJointEffectsProcessorTestAccess::hasRestoredIntent(legacyProcessor),"a legacy state carries no deferred intent");
 juce::AudioBuffer<float> legacyAudio(2,block);juce::MidiBuffer legacyMidi;bool legacyMatch=false;
 for(unsigned n=0;n<20000&&!legacyMatch;++n){legacyAudio.clear();legacyProcessor.processBlock(legacyAudio,legacyMidi);legacyProcessor.serviceOwnersForTest();
  legacyMatch=AionJointEffectsProcessorTestAccess::tracksEqual(legacyProcessor.inspectAudioThread(0).track,f.p->inspectAudioThread(0).track);}
 expect(legacyMatch,"a legacy state without the intent node still restores its confirmed banks");
 std::cerr<<"AUDIT restored preset intent validation: "<<label<<" rejectedCases=10 legacyLoaded=1\n";
}
// ---------------------------------------------------------------------------
// Deferred-intent re-save and strict intent validation.
// ---------------------------------------------------------------------------
// Two successive load -> immediate save -> load hops before any restored audio
// admission: the deferred record and the confirmed banks must survive each hop,
// and nothing may be admitted by loading.
static void auditDeferredIntentResave(int block,unsigned target){
 const juce::String label=juce::String("AUDIT deferred intent re-save target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 const auto otherBefore=f.p->inspectAudioThread(other).track;
 const auto prePreset=f.p->inspectAudioThread(target).track;
 expect(f.applyPreset("Electronic Pulse"),"preset admitted");
 const auto request=f.request;
 juce::MemoryBlock bytes;f.p->getStateInformation(bytes);
 aion::ReverbSettingsOwner::Bank referenceReverbs;aion::DelaySettingsOwner::Bank referenceDelays;
 expect(AionJointEffectsProcessorTestAccess::readSavedReverbs(bytes.getData(),static_cast<int>(bytes.getSize()),referenceReverbs)
        &&AionJointEffectsProcessorTestAccess::readSavedDelays(bytes.getData(),static_cast<int>(bytes.getSize()),referenceDelays),
        "the initial save decodes");
 expect(referenceReverbs[target]==prePreset.reverb&&referenceDelays[target]==prePreset.delay,
        "the initial save keeps the confirmed prior bank");
 for(unsigned hop=1;hop<=2;++hop){
  auto owner=std::make_unique<AionProcessor>();auto& loaded=*owner;
  loaded.setPlayConfigDetails(2,2,8000,block);loaded.prepareToPlay(8000,block);
  loaded.setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
  const auto hopLabel=juce::String(" hop ")+juce::String(static_cast<int>(hop));
  const auto hopExpect=[&](bool ok,const char* why){check(ok,(label+hopLabel+": "+why).toRawUTF8());};
  hopExpect(AionJointEffectsProcessorTestAccess::hasRestoredIntent(loaded),"the deferred intent survives the load");
  hopExpect(!loaded.fullPresetPending(),"loading admits nothing");
  hopExpect(loaded.fullPresetStatusText()!="ready","loading never reports adoption");
  const auto intent=AionJointEffectsProcessorTestAccess::savedIntent(loaded,bytes.getData(),static_cast<int>(bytes.getSize()));
  hopExpect(intent.present&&intent.track==target&&intent.name=="Electronic Pulse"
            &&intent.bpm==AionJointEffectsProcessorTestAccess::admittedArp(*f.p).bpm
            &&intent.seed==AionJointEffectsProcessorTestAccess::admittedArp(*f.p).seed,"the hop keeps the exact intent record");
  // Immediate re-save before any restored audio callback.
  juce::MemoryBlock resaved;loaded.getStateInformation(resaved);
  const auto resavedTree=AionJointEffectsProcessorTestAccess::savedTree(resaved.getData(),static_cast<int>(resaved.getSize()));
  hopExpect(resavedTree.getChildWithName("FullPresetIntent").isValid(),"re-saving before restored admission keeps the intent");
  const auto resavedIntent=AionJointEffectsProcessorTestAccess::savedIntent(loaded,resaved.getData(),static_cast<int>(resaved.getSize()));
  hopExpect(resavedIntent.present&&resavedIntent.track==target&&resavedIntent.name==intent.name
            &&resavedIntent.seed==intent.seed&&resavedIntent.bpm==intent.bpm,"the re-saved record is identical");
  aion::ReverbSettingsOwner::Bank hopReverbs;aion::DelaySettingsOwner::Bank hopDelays;
  hopExpect(AionJointEffectsProcessorTestAccess::readSavedReverbs(resaved.getData(),static_cast<int>(resaved.getSize()),hopReverbs)
            &&AionJointEffectsProcessorTestAccess::readSavedDelays(resaved.getData(),static_cast<int>(resaved.getSize()),hopDelays),
            "the re-saved banks decode");
  hopExpect(hopReverbs==referenceReverbs&&hopDelays==referenceDelays,"the re-save keeps the same confirmed banks");
  hopExpect(hopReverbs[other]==otherBefore.reverb&&hopDelays[other]==otherBefore.delay,"the re-save keeps the nonmember row");
  bytes=resaved;
 }
 // The last hop settles exactly once through its own admission.
 auto finalOwner=std::make_unique<AionProcessor>();auto& finalProcessor=*finalOwner;
 finalProcessor.setPlayConfigDetails(2,2,8000,block);finalProcessor.prepareToPlay(8000,block);
 finalProcessor.setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;bool ready=false;
 for(unsigned n=0;n<40000&&!ready;++n){audio.clear();finalProcessor.processBlock(audio,midi);finalProcessor.serviceOwnersForTest();
  ready=finalProcessor.fullPresetAccepted()&&finalProcessor.fullPresetStatusText()=="ready";}
 expect(ready,"the hop chain settles ready through its own admission");
 const auto settled=finalProcessor.inspectAudioThread(target).track;
 expect(settled.reverb==AionJointEffectsProcessorTestAccess::admittedCandidate(finalProcessor).reverb,
        "the settled hop audio holds the committed preset");
 const auto finalSnapshot=finalProcessor.request({juce::JSON::parse(R"({"operation":"snapshot"})")});
 expect(static_cast<juce::int64>(finalSnapshot["fullPresetGeneration"])==static_cast<juce::int64>(finalSnapshot["generation"]),
        "the settled hop completion is scoped to its own generation");
 expect(finalSnapshot["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString()
        =="Electronic Pulse","the settled hop applies the name rule at its own completion");
 expect(finalProcessor.inspectAudioThread(other).track.reverb==otherBefore.reverb
        &&finalProcessor.inspectAudioThread(other).track.delay==otherBefore.delay,"the settled hop leaves the nonmember track");
 // A save after that completion no longer publishes a pending intent.
 juce::MemoryBlock afterCompletion;finalProcessor.getStateInformation(afterCompletion);
 expect(!AionJointEffectsProcessorTestAccess::savedTree(afterCompletion.getData(),static_cast<int>(afterCompletion.getSize()))
         .getChildWithName("FullPresetIntent").isValid(),"a completed hop chain is not re-saved as pending intent");
 // The ORIGINAL instance still settles once and keeps its request identity.
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 expect(!f.p->fullPresetPending()&&f.p->fullPresetAccepted()&&f.p->fullPresetStatusText()=="ready",
        "the original request still settles exactly once after the hops");
 expect(f.p->fullPresetLastRequestId()==request,"the original keeps its own request identity");
 std::cerr<<"AUDIT deferred intent re-save: "<<label<<" hops=2 settled=ready\n";
}
// Legitimate UINT32 boundary seeds must load and complete; malformed numerics must
// not.
static void auditIntentBoundarySeeds(int block){
 const juce::String label=juce::String("AUDIT intent boundary seeds block ")+juce::String(block);
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,0,"binding157");
 expect(f.applyPreset("Electronic Pulse"),"the boundary fixture preset is admitted");
 juce::MemoryBlock saved;f.p->getStateInformation(saved);
 const auto original=AionJointEffectsProcessorTestAccess::savedTree(saved.getData(),static_cast<int>(saved.getSize()));
 expect(original.getChildWithName("FullPresetIntent").isValid(),"the boundary fixture carries an intent");
 for(const std::uint32_t seed:{std::uint32_t{1},std::uint32_t{4294967295u}}){
  auto tree=original.createCopy();
  tree.getChildWithName("FullPresetIntent").setProperty("seed",static_cast<juce::int64>(seed),nullptr);
  juce::MemoryBlock bytes;if(auto xml=tree.createXml())AionProcessor::copyXmlToBinary(*xml,bytes);
  auto owner=std::make_unique<AionProcessor>();auto& loaded=*owner;
  loaded.setPlayConfigDetails(2,2,8000,block);loaded.prepareToPlay(8000,block);
  loaded.setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
  const auto intent=AionJointEffectsProcessorTestAccess::savedIntent(loaded,bytes.getData(),static_cast<int>(bytes.getSize()));
  expect(intent.present&&intent.seed==seed,"a legitimate boundary seed round-trips exactly");
  juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;bool ready=false;
  for(unsigned n=0;n<40000&&!ready;++n){audio.clear();loaded.processBlock(audio,midi);loaded.serviceOwnersForTest();
   ready=loaded.fullPresetAccepted()&&loaded.fullPresetStatusText()=="ready";}
  expect(ready,"the boundary-seed intent still completes ready");
  expect(loaded.inspectAudioThread(0).track.arp.seed==seed,"the admitted audio carries the boundary seed");
 }
 std::cerr<<"AUDIT intent boundary seeds: "<<label<<" 1 and 4294967295 round-trip\n";
}
// Same-target readiness: the fence really closes after the exact ready receipt and
// reopens later for that SAME target.
static void auditSameTargetReadinessFence(int block,unsigned target){
 const juce::String label=juce::String("AUDIT same-target readiness target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 expect(f.applyPreset(),"preset admitted");
 const auto request=f.request;
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 expect(!f.p->fullPresetPending()&&f.p->fullPresetAccepted()&&f.p->fullPresetStatusText()=="ready","the first preset completed ready");
 const bool closed=!AionJointEffectsProcessorTestAccess::targetReady(*f.p,target);
 const auto terminalBefore=f.snap();
 expect(closed,"the same target's admission fence is still closed right after its ready receipt");
 // One immediate request must be refused without changing any retained evidence.
 const auto refused=f.p->applyFullPresetTrack(target,"Ambient Pad");
 expect(!refused,"one immediate same-target request is refused before admission");
 expect(!f.p->fullPresetPending(),"the refused request leaves no pending owner");
 const auto afterRefusal=f.snap();
 expect(static_cast<juce::int64>(afterRefusal["fullPresetRequest"])==request
        &&afterRefusal["fullPresetStatus"].toString()=="ready"
        &&static_cast<juce::int64>(afterRefusal["fullPresetCallbackSerial"])==static_cast<juce::int64>(terminalBefore["fullPresetCallbackSerial"]),
        "the refusal leaves the proven terminal evidence unchanged");
 // Observe the SAME target's fence opening, then submit exactly ONE new command.
 unsigned waited=0;
 expect(awaitObservedReady(f,target,waited),"the same target's fence opens after its installed work retires");
 expect(f.applyPresetFor(target,f.generation,"Ambient Pad"),"one new same-target request is admitted after the fence opens");
 const auto secondRequest=f.request;
 expect(secondRequest!=request,"the reopened request has a distinct identity");
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 expect(f.p->fullPresetAccepted()&&f.p->fullPresetStatusText()=="ready","the reopened same-target request completes ready");
 expect(f.p->inspectAudioThread(target).track.reverb==AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p).reverb,
        "the reopened request audio holds its committed member settings");
 std::cerr<<"AUDIT same-target readiness: "<<label<<" closed="<<(closed?1:0)<<" waitedBlocks="<<waited
          <<" first="<<request<<" second="<<secondRequest<<'\n';
}
// Both commands use public RPCs; save before any audio callback can process
// their cancellation/order. Restoring must agree with the original continuation.
static void auditPendingPresetNewerChainSave(int block,unsigned target){
 PresetShapeFixture f(block,target,"binding157");
 check(f.applyPreset("Voice (Lead)"),"manual-save audit preset admitted");
 auto edit=juce::JSON::parse(R"({"operation":"signalChain","action":"set","order":"Q"})");
 edit.getDynamicObject()->setProperty("track",static_cast<int>(target));edit.getDynamicObject()->setProperty("generation",f.generation);
 edit.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
 check(static_cast<bool>(f.p->request({edit})["ok"]),"manual-save audit newer public chain command accepted");
 const auto saved=f.save(); // No audio callback since either admission.
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 const auto original=f.p->inspectAudioThread(target).track;
 check(original.signalChain.text()=="Q","manual-save audit original honors newer chain");
 auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
 restored.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
 bool matched=false;
 for(unsigned n=0;n<40000;++n){audio.clear();restored.processBlock(audio,midi);restored.serviceOwnersForTest();
  matched=AionJointEffectsProcessorTestAccess::tracksEqual(restored.inspectAudioThread(target).track,original)
       &&!restored.fullPresetPending()&&!AionJointEffectsProcessorTestAccess::hasRestoredIntent(restored);
  if(matched||restored.fullPresetAccepted())break;}
 std::cerr<<"AUDIT pending newer-chain save: target="<<target<<" originalStatus="<<f.p->fullPresetStatusText()
          <<" originalChain="<<original.signalChain.text()<<" restoredChain="<<restored.inspectAudioThread(target).track.signalChain.text()
          <<" restoredStatus="<<restored.fullPresetStatusText()<<'\n';
 check(matched,"AUDIT FAILURE: pending-preset save must preserve newer accepted chain intent across restore");
}
// A newer accepted scalar (EQ) edit on the still-preparing preset's target must be
// what a save carries. Two load/save hops must not revive the superseded recipe,
// and the complete restored settings must equal the original continuation.
static void auditPendingPresetNewerEqSave(int block,unsigned target){
 const juce::String label=juce::String("AUDIT pending newer-EQ save target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 const auto otherBefore=f.p->inspectAudioThread(other).track;
 expect(f.applyPreset("Voice (Lead)"),"preset admitted");
 auto edit=juce::JSON::parse(R"({"operation":"equalizer","action":"set","values":{"lsGain":6}})");
 edit.getDynamicObject()->setProperty("track",static_cast<int>(target));
 edit.getDynamicObject()->setProperty("generation",f.generation);
 edit.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
 expect(static_cast<bool>(f.p->request({edit})["ok"]),"newer public EQ command accepted before any audio callback");
 const auto saved=f.save(); // No audio callback since either admission.
 const auto savedTree=AionJointEffectsProcessorTestAccess::savedTree(saved.getData(),static_cast<int>(saved.getSize()));
 expect(!savedTree.getChildWithName("FullPresetIntent").isValid(),
        "the recipe superseded by the newer accepted edit is not persisted");
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 const auto original=f.p->inspectAudioThread(target).track;
 expect(original.equalizer.values[2]==6.0f,"the original continuation applies the newer EQ gain");
 expect(f.p->fullPresetStatusText()!="ready","the superseded preset never reports presentation adoption");
 const auto originalSnap=f.snap();
 const auto originalName=originalSnap["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString();
 expect(originalName.isEmpty(),"the superseded preset never applies its factory name");
 const auto terminal=originalSnap["fullPresetTerminal"];
 expect(static_cast<bool>(terminal["present"])&&static_cast<juce::int64>(terminal["request"])==static_cast<juce::int64>(f.request)
        &&terminal["status"].toString()!="ready"&&!static_cast<bool>(terminal["audioReady"]),
        "the superseded request keeps its own non-ready terminal identity");
 auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;
 restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
 restored.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;bool matched=false;
 for(unsigned n=0;n<40000;++n){audio.clear();restored.processBlock(audio,midi);restored.serviceOwnersForTest();
  matched=AionJointEffectsProcessorTestAccess::tracksEqual(restored.inspectAudioThread(target).track,original)
       &&!restored.fullPresetPending()&&!AionJointEffectsProcessorTestAccess::hasRestoredIntent(restored);
  if(matched||restored.fullPresetAccepted())break;}
 expect(matched,"the restored instance reproduces every accepted setting of the original continuation");
 expect(restored.fullPresetStatusText()=="idle","the restored instance never admits the dropped recipe");
 const auto restoredSnap=restored.request({juce::JSON::parse(R"({"operation":"snapshot"})")});
 expect(restoredSnap["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString()==originalName,
        "the restored instance keeps the same session label");
 juce::MemoryBlock resaved;restored.getStateInformation(resaved);
 expect(!AionJointEffectsProcessorTestAccess::savedTree(resaved.getData(),static_cast<int>(resaved.getSize()))
         .getChildWithName("FullPresetIntent").isValid(),"a second save revives no recipe");
 auto reloadedOwner=std::make_unique<AionProcessor>();auto& reloaded=*reloadedOwner;
 reloaded.setPlayConfigDetails(2,2,8000,block);reloaded.prepareToPlay(8000,block);
 reloaded.setStateInformation(resaved.getData(),static_cast<int>(resaved.getSize()));
 bool stable=false;
 for(unsigned n=0;n<40000&&!stable;++n){audio.clear();reloaded.processBlock(audio,midi);reloaded.serviceOwnersForTest();
  stable=AionJointEffectsProcessorTestAccess::tracksEqual(reloaded.inspectAudioThread(target).track,original)
       &&reloaded.inspectAudioThread(other).track.signalChain.text()==otherBefore.signalChain.text();}
 expect(stable,"the second hop keeps the accepted settings and the independent nonmember track");
 std::cerr<<"AUDIT pending newer-EQ save: target="<<target<<" originalStatus="<<f.p->fullPresetStatusText()
          <<" gain="<<original.equalizer.values[2]<<" hops=2\n";
}
// Rejected gestures and accepted NONMEMBER edits keep the pending recipe authoritative
// for its own target; only a same-target accepted edit supersedes it.
static void auditPendingSavePreservedControls(int block,unsigned target){
 const juce::String label=juce::String("AUDIT pending-save preserved controls target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 const auto otherBefore=f.p->inspectAudioThread(other).track;
 expect(f.applyPreset("Voice (Lead)"),"preset admitted");
 // An expired (rejected) target gesture changes no persistence priority.
 auto expired=juce::JSON::parse(R"({"operation":"signalChain","action":"set","order":"Q"})");
 expired.getDynamicObject()->setProperty("track",static_cast<int>(target));
 expired.getDynamicObject()->setProperty("generation",f.generation);
 expired.getDynamicObject()->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()-1000));
 expect(!static_cast<bool>(f.p->request({expired})["ok"]),"an expired target command is rejected");
 // An accepted NONMEMBER edit on an independent track is not this target's intent.
 expect(AionJointEffectsProcessorTestAccess::newerChain(*f.p,f.generation,other),"nonmember chain accepted");
 expect(f.p->inspectAudioThread(other).track.signalChain.text()==otherBefore.signalChain.text(),
        "the nonmember edit is still preparing on audio at save time");
 const auto saved=f.save();
 const auto savedTree=AionJointEffectsProcessorTestAccess::savedTree(saved.getData(),static_cast<int>(saved.getSize()));
 expect(savedTree.getChildWithName("FullPresetIntent").isValid(),
        "rejected and nonmember edits retain the pending target recipe");
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 const auto original=f.p->inspectAudioThread(target).track;
 expect(f.p->fullPresetAccepted()&&f.p->fullPresetStatusText()=="ready","the untouched target recipe still completes ready");
 auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;
 restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
 restored.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;bool matched=false;
 for(unsigned n=0;n<40000&&!matched;++n){audio.clear();restored.processBlock(audio,midi);restored.serviceOwnersForTest();
  matched=AionJointEffectsProcessorTestAccess::tracksEqual(restored.inspectAudioThread(target).track,original)
       &&restored.fullPresetAccepted()&&restored.fullPresetStatusText()=="ready";}
 expect(matched,"the retained recipe restores the exact accepted target settings");
 std::cerr<<"AUDIT pending-save preserved controls: target="<<target<<" status="<<restored.fullPresetStatusText()<<'\n';
}
// Ready-unread counterpart: once the preset audio commit is proven but message-side
// adoption is still unread, a later manual edit must save the full committed base
// plus that edit, never the pre-preset base or the obsolete recipe.
static void auditCommittedPresetThenNewerChainSave(int block,unsigned target){
 const juce::String label=juce::String("AUDIT committed newer-chain save target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 const auto otherBefore=f.p->inspectAudioThread(other).track;
 expect(f.applyPreset("Voice (Lead)"),"preset admitted");
 expect(f.awaitPresetAdoption(),"the preset audio commit is proven with its receipt unread");
 const auto candidate=AionJointEffectsProcessorTestAccess::admittedCandidate(*f.p);
 expect(AionJointEffectsProcessorTestAccess::newerChain(*f.p,f.generation,target),
        "a later manual chain edit is accepted on the committed preset");
 const auto saved=f.save();
 const auto savedTree=AionJointEffectsProcessorTestAccess::savedTree(saved.getData(),static_cast<int>(saved.getSize()));
 expect(!savedTree.getChildWithName("FullPresetIntent").isValid(),
        "the committed preset is saved as confirmed settings, not as a replayed recipe");
 for(unsigned n=0;n<40000&&f.p->inspectAudioThread(target).track.signalChain.text()!="Q";++n){f.pump();f.p->serviceOwnersForTest();}
 const auto original=f.p->inspectAudioThread(target).track;
 expect(original.signalChain.text()=="Q","the original continuation applies the newer chain on the committed base");
 expect(original.equalizer==candidate.eq&&original.delay==candidate.delay&&original.reverb==candidate.reverb,
        "the committed preset base is retained beside the newer chain");
 expect(f.p->fullPresetStatusText()=="superseded"&&!f.p->fullPresetAccepted(),
        "the committed request keeps its own superseded terminal");
 const auto committedSnap=f.snap();
 const auto committedName=committedSnap["tracks"].getArray()->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString();
 expect(committedName.isEmpty(),"the superseded commit never renames the target");
 const auto terminal=committedSnap["fullPresetTerminal"];
 expect(static_cast<bool>(terminal["present"])&&static_cast<juce::int64>(terminal["request"])==static_cast<juce::int64>(f.request)
        &&terminal["status"].toString()=="superseded"&&static_cast<bool>(terminal["audioReady"])
        &&static_cast<juce::int64>(terminal["callbackSerial"])!=0,
        "the exact audio-ready superseded terminal is retained");
 auto restoredOwner=std::make_unique<AionProcessor>();auto& restored=*restoredOwner;
 restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
 restored.setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;bool matched=false;
 for(unsigned n=0;n<40000&&!matched;++n){audio.clear();restored.processBlock(audio,midi);restored.serviceOwnersForTest();
  matched=AionJointEffectsProcessorTestAccess::tracksEqual(restored.inspectAudioThread(target).track,original)
       &&!restored.fullPresetPending()&&!AionJointEffectsProcessorTestAccess::hasRestoredIntent(restored);}
 expect(matched,"the restored instance reproduces the committed base plus the newer field");
 expect(restored.fullPresetStatusText()=="idle","the committed preset is not re-admitted on restore");
 expect(restored.request({juce::JSON::parse(R"({"operation":"snapshot"})")})["tracks"].getArray()
         ->getReference(static_cast<int>(target)).getProperty("name",juce::var()).toString()==committedName,
        "the restored instance keeps the same session label");
 expect(restored.inspectAudioThread(other).track.signalChain.text()==otherBefore.signalChain.text(),
        "the independent nonmember track is untouched");
 std::cerr<<"AUDIT committed newer-chain save: target="<<target<<" chain="<<original.signalChain.text()
          <<" terminal="<<f.p->fullPresetStatusText()<<'\n';
}
// A deferred host-state record must not replay over a newer accepted edit of its own
// target, while an accepted NONMEMBER edit leaves it admissible.
static void auditDeferredIntentSuperseded(int block,unsigned target){
 const juce::String label=juce::String("AUDIT deferred-intent supersession target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 expect(f.applyPreset("Voice (Lead)"),"deferred-record donor admitted");
 const auto donorBytes=f.save();
 AionJointEffectsProcessorTestAccess::RestoredIntent intent;
 expect(AionJointEffectsProcessorTestAccess::parseIntentNode(*f.p,
         AionJointEffectsProcessorTestAccess::savedTree(donorBytes.getData(),static_cast<int>(donorBytes.getSize())),intent)
        &&intent.present&&intent.track==target,"the donor state carries a valid deferred record");
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 // A newer accepted same-target edit while the record is still deferred.
 AionJointEffectsProcessorTestAccess::installDeferredIntent(*f.p,intent);
 expect(AionJointEffectsProcessorTestAccess::newerChain(*f.p,f.generation,target),"newer target chain accepted while the record is deferred");
 AionJointEffectsProcessorTestAccess::serviceRestoredIntent(*f.p);
 expect(!AionJointEffectsProcessorTestAccess::hasRestoredIntent(*f.p),"a newer accepted target edit drops the deferred record");
 expect(!f.p->fullPresetPending(),"the dropped record is never admitted");
 const auto saved=f.save();
 expect(!AionJointEffectsProcessorTestAccess::savedTree(saved.getData(),static_cast<int>(saved.getSize()))
         .getChildWithName("FullPresetIntent").isValid(),"the dropped record is not re-saved");
 // Positive control: a NONMEMBER edit keeps the same record admissible.
 AionJointEffectsProcessorTestAccess::installDeferredIntent(*f.p,intent);
 expect(AionJointEffectsProcessorTestAccess::newerChain(*f.p,f.generation,other),"nonmember chain accepted");
 expect(AionJointEffectsProcessorTestAccess::hasRestoredIntent(*f.p),"a nonmember edit keeps the deferred record");
 // The retained record is admitted by the ordinary service as soon as the shared
 // owners allow it; drive real callbacks/services until that admission happens.
 bool admitted=f.p->fullPresetPending();
 for(unsigned n=0;n<40000&&!admitted;++n){f.pump();f.p->serviceOwnersForTest();admitted=f.p->fullPresetPending();}
 expect(admitted,"the retained record is still admitted through its own request");
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 expect(f.p->fullPresetAccepted()&&f.p->fullPresetStatusText()=="ready","the retained record completes ready");
 std::cerr<<"AUDIT deferred-intent supersession: target="<<target<<" droppedByTarget=1 keptByNonmember=1\n";
}
static void auditPresetSettingsIdentity(int block,unsigned target){
 // The terminal publishes an authoritative current-settings match against the
 // exact candidate the ready completion adopted. A manual edit invalidates the
 // match while keeping the historical ready/audio fact; a new preset becomes the
 // next authoritative candidate.
 auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
 juce::AudioBuffer<float> audio(2,block);audio.clear();juce::MidiBuffer midi;
 p->processBlock(audio,midi);p->serviceOwnersForTest();
 const auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
 auto state=snap();const int generation=static_cast<int>(state["generation"]);
 const auto apply=[&](const char* name){auto r=juce::JSON::parse(R"({"operation":"fullPreset","action":"apply"})");
  auto* object=r.getDynamicObject();object->setProperty("track",static_cast<int>(target));object->setProperty("name",juce::String(name));
  object->setProperty("generation",generation);return p->request({r});};
 const auto settle=[&]{for(unsigned n=0;n<40000&&p->fullPresetPending();++n){p->processBlock(audio,midi);p->serviceOwnersForTest();}};
 check(static_cast<bool>(apply("Voice (Lead)")["ok"]),"settings identity admission");
 settle();state=snap();auto terminal=state["fullPresetTerminal"];
 check(terminal["status"].toString()=="ready"&&static_cast<bool>(terminal["settingsMatch"]),"a ready completion proves the current settings match");
 check(terminal["settings"]["signalChain"].toString()==state["tracks"][static_cast<int>(target)]["signalChain"].toString(),"the adopted chain is the settings baseline");
 // Production manual chain command; the terminal stays ready but the match fails.
 check(AionJointEffectsProcessorTestAccess::newerChain(*p,generation,target),"manual chain edit accepted");
 p->processBlock(audio,midi);p->serviceOwnersForTest();state=snap();terminal=state["fullPresetTerminal"];
 check(terminal["status"].toString()=="ready"&&static_cast<bool>(terminal["audioReady"]),"the historical ready/audio fact survives the edit");
 check(!static_cast<bool>(terminal["settingsMatch"]),"newer manual settings invalidate the match");
 check(!terminal.hasProperty("settings"),"no adopted baseline is published while the match fails");
 // Reopen the target's readiness fence, then a new preset is the new baseline.
 for(unsigned n=0;n<4000&&!AionJointEffectsProcessorTestAccess::targetReady(*p,target);++n){p->processBlock(audio,midi);p->serviceOwnersForTest();}
 check(AionJointEffectsProcessorTestAccess::targetReady(*p,target),"target readiness reopened for the next preset");
 check(static_cast<bool>(apply("Ambient Pad")["ok"]),"second settings identity admission");
 settle();state=snap();terminal=state["fullPresetTerminal"];
 check(terminal["status"].toString()=="ready"&&static_cast<bool>(terminal["settingsMatch"]),"the new ready completion proves the new settings");
 check(terminal["settings"]["signalChain"].toString()==state["tracks"][static_cast<int>(target)]["signalChain"].toString(),"the new adopted chain is the baseline");
 std::cerr<<"AUDIT preset settings identity: target="<<target<<" matched="<<static_cast<bool>(terminal["settingsMatch"])<<'\n';
}
// Read-only fullPreset get: current target FX via the same serializers snapshot()
// uses, scoped pending/terminal evidence, and a foreign target's terminal never
// presented as this track's outcome. No request is admitted and no identity moves.
static void auditFullPresetGet(int block,unsigned target){
 const juce::String label=juce::String("AUDIT full preset get target ")+juce::String(static_cast<int>(target));
 const auto expect=[&](bool ok,const char* why){check(ok,(label+": "+why).toRawUTF8());};
 PresetShapeFixture f(block,target,"binding157");
 const unsigned other=target==0?1u:0u;
 const auto getRequest=[&](unsigned track){
  auto request=juce::JSON::parse(R"json({"operation":"fullPreset","action":"get","track":0})json");
  request.getDynamicObject()->setProperty("track",static_cast<int>(track));
  return f.p->request({request});
 };
 const auto sameJson=[](const juce::var& a,const juce::var& b){
  return juce::JSON::toString(a,false,17)==juce::JSON::toString(b,false,17);
 };
 const auto before=f.snap();
 const auto row=before["tracks"][static_cast<int>(target)];
 const auto fresh=getRequest(target);
 expect(static_cast<bool>(fresh["ok"]),"get succeeds on a fresh target");
 expect(static_cast<int>(fresh["track"])==static_cast<int>(target),"get reports the requested track");
 for(const char* key:{"signalChain","equalizer","compressor","drives","delay","reverb","dusk","zigZ","griz","arp"})
  expect(sameJson(fresh["settings"][key],row[key]),(juce::String("get settings must reuse the snapshot serializer: ")+key).toRawUTF8());
 expect(fresh["settings"]["name"].toString()==row["name"].toString()
        &&static_cast<juce::int64>(fresh["settings"]["clearEpoch"])==static_cast<juce::int64>(row["clearEpoch"]),
        "get settings carry the current name/clear identity");
 expect(!static_cast<bool>(fresh["fullPreset"]["pending"])
        &&!static_cast<bool>(fresh["fullPreset"]["outcome"]["present"])
        &&fresh["fullPreset"]["outcome"]["phase"].toString()=="none",
        "fresh get invents no pending or terminal evidence");
 expect(!static_cast<bool>(fresh["fullPreset"]["latestTerminal"]["present"]),"fresh processor retains no terminal");
 // Read-only proof: a get must not advance the request id or any stored identity.
 const auto afterGet=f.snap();
 expect(static_cast<juce::int64>(afterGet["lastRequestId"])==static_cast<juce::int64>(before["lastRequestId"])
        &&static_cast<int>(afterGet["generation"])==static_cast<int>(before["generation"]),
        "get advances no request id and no audio generation");
 expect(afterGet["fullPresetStatus"].toString()==before["fullPresetStatus"].toString()
        &&static_cast<juce::int64>(afterGet["fullPresetRequest"])==static_cast<juce::int64>(before["fullPresetRequest"]),
        "get does not mutate the retained terminal/status");
 expect(sameJson(afterGet["tracks"][static_cast<int>(target)],row),"get leaves the target's confirmed settings untouched");
 // Exact owned ready completion.
 expect(f.applyPreset(),"full preset admitted");
 const auto request=f.request;const int admittedGeneration=f.generation;
 for(unsigned n=0;n<40000&&f.p->fullPresetPending();++n){f.pump();f.p->serviceOwnersForTest();}
 expect(!f.p->fullPresetPending()&&f.p->fullPresetAccepted()&&f.p->fullPresetStatusText()=="ready",
        "the preset reached its exact ready completion");
 f.snapshot=f.snap();
 const auto owned=getRequest(target);
 const auto outcome=owned["fullPreset"]["outcome"];
 expect(static_cast<bool>(owned["fullPreset"]["owned"])&&outcome["phase"].toString()=="terminal",
        "the owned target reports a terminal outcome");
 expect(static_cast<juce::int64>(outcome["request"])==static_cast<juce::int64>(request)
        &&static_cast<int>(outcome["target"])==static_cast<int>(target)
        &&static_cast<juce::int64>(outcome["generation"])==static_cast<juce::int64>(admittedGeneration),
        "get retains the admitted request/target/generation");
 expect(outcome["status"].toString()=="ready"&&static_cast<bool>(outcome["accepted"])
        &&static_cast<bool>(outcome["audioReady"])&&static_cast<bool>(outcome["settingsMatch"])
        &&outcome["lifecycle"].toString()=="current",
        "an adopted ready commit is reported current and matches the stored settings");
 expect(sameJson(owned["settings"]["equalizer"],f.snapshot["tracks"][static_cast<int>(target)]["equalizer"])
        &&sameJson(owned["settings"]["reverb"],f.snapshot["tracks"][static_cast<int>(target)]["reverb"])
        &&owned["settings"]["signalChain"].toString()==f.snapshot["tracks"][static_cast<int>(target)]["signalChain"].toString(),
        "the adopted settings are identical to the shared snapshot serializer output");
 std::cerr<<"AUDIT full preset get ready: "<<label<<" request="<<request
          <<" generation="<<admittedGeneration<<" status="<<outcome["status"].toString()
          <<" settingsMatch="<<static_cast<bool>(outcome["settingsMatch"])<<'\n';
 // A terminal owned by another target is not this track's outcome.
 const auto foreign=getRequest(other);
 expect(!static_cast<bool>(foreign["fullPreset"]["owned"])
        &&!static_cast<bool>(foreign["fullPreset"]["outcome"]["present"])
        &&foreign["fullPreset"]["outcome"]["phase"].toString()=="none",
        "a foreign target has no outcome of its own");
 expect(!static_cast<bool>(foreign["fullPreset"]["latestTerminal"]["owned"])
        &&static_cast<int>(foreign["fullPreset"]["latestTerminal"]["target"])==static_cast<int>(target)
        &&static_cast<juce::int64>(foreign["fullPreset"]["latestTerminal"]["request"])==static_cast<juce::int64>(request),
        "the retained terminal is reported separately with its own target identity");
 expect(foreign["settings"]["signalChain"].toString()==before["tracks"][static_cast<int>(other)]["signalChain"].toString(),
        "the foreign target still returns its own current settings");
 // A newer accepted manual edit keeps the historical ready/audio fact but the
 // current-settings match and label eligibility go away.
 f.generation=static_cast<int>(f.snapshot["generation"]);
 expect(AionJointEffectsProcessorTestAccess::newerChain(*f.p,f.generation,target),"newer chain edit accepted");
 for(unsigned n=0;n<600;++n){f.pump();f.p->serviceOwnersForTest();}
 f.snapshot=f.snap();
 const auto edited=getRequest(target);
 expect(edited["fullPreset"]["outcome"]["status"].toString()=="ready"
        &&static_cast<bool>(edited["fullPreset"]["outcome"]["audioReady"])
        &&!static_cast<bool>(edited["fullPreset"]["outcome"]["settingsMatch"])
        &&edited["fullPreset"]["outcome"]["lifecycle"].toString()=="modified",
        "a newer edit keeps the audio fact but reports a modified current state");
 expect(edited["settings"]["signalChain"].toString()=="Q","get returns the newer accepted chain");
 const auto idBeforeEdit=f.snap()["lastRequestId"];
 (void)getRequest(target);
 expect(static_cast<juce::int64>(f.snap()["lastRequestId"])==static_cast<juce::int64>(idBeforeEdit),
        "repeated get never advances the request id");
 // Reprepare: the terminal keeps its admitted generation; current lifecycle moves.
 f.reprepare(16000.0);
 for(unsigned n=0;n<600;++n){f.pump();f.p->serviceOwnersForTest();}
 f.snapshot=f.snap();
 f.generation=static_cast<int>(f.snapshot["generation"]);
 const auto prepared=getRequest(target);
 expect(f.generation!=admittedGeneration,"reprepare crossed the audio generation");
 expect(static_cast<juce::int64>(prepared["fullPreset"]["outcome"]["generation"])==static_cast<juce::int64>(admittedGeneration)
        &&prepared["fullPreset"]["outcome"]["status"].toString()=="ready"
        &&static_cast<bool>(prepared["fullPreset"]["outcome"]["audioReady"])
        &&prepared["fullPreset"]["outcome"]["lifecycle"].toString()=="reconfigured",
        "get keeps the historical generation and marks the current lifecycle reconfigured");
 std::cerr<<"AUDIT full preset get reconfigured: "<<label<<" current="<<f.generation
          <<" terminal="<<static_cast<juce::int64>(prepared["fullPreset"]["outcome"]["generation"])
          <<" lifecycle="<<prepared["fullPreset"]["outcome"]["lifecycle"].toString()<<'\n';
 // Clear: current settings reset, the historical commit stays provable.
 const auto epochBefore=static_cast<juce::int64>(f.snapshot["tracks"][static_cast<int>(target)]["clearEpoch"]);
 expect(f.clear(target),"target DEL admitted");
 for(unsigned n=0;n<20000;++n){f.pump();f.p->serviceOwnersForTest();
  const auto t=f.p->inspectAudioThread(target).track;
  if(t.delay==aion::DelaySettings{}&&t.reverb==aion::ReverbSettings{})break;}
 for(unsigned n=0;n<400;++n){f.pump();f.p->serviceOwnersForTest();}
 f.snapshot=f.snap();
 const auto cleared=getRequest(target);
 expect(static_cast<juce::int64>(f.snapshot["tracks"][static_cast<int>(target)]["clearEpoch"])==epochBefore+1,
        "the later DEL moved the target clear epoch");
 expect(cleared["fullPreset"]["outcome"]["status"].toString()=="ready"
        &&static_cast<bool>(cleared["fullPreset"]["outcome"]["audioReady"])
        &&!static_cast<bool>(cleared["fullPreset"]["outcome"]["settingsMatch"]),
        "a clear does not falsify the proven historical commit");
 expect(cleared["settings"]["signalChain"].toString()==before["tracks"][static_cast<int>(target)]["signalChain"].toString(),
        "get returns the post-clear default chain");
 expect(cleared["settings"]["name"].toString().isEmpty(),"get returns the cleared name");
}
// D2b5.7: actual Processor FULL PRESET transaction from a playing C-absent
// chain, with a second preset adopted before the new stage's glide settles.
static void auditPresetCompressorInsertion(int block,unsigned target,const char* boundary=nullptr,unsigned point=1){
 auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,48000,block);p->prepareToPlay(48000,block);
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;midi.ensureSize(4096);
 std::uint64_t frame=0;int generation=0;
 auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
 auto invoke=[&](const char* text,unsigned track){auto request=juce::JSON::parse(text);auto* o=request.getDynamicObject();
  o->setProperty("track",static_cast<int>(track));o->setProperty("generation",generation);
  o->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));return p->request({request});};
 auto pump=[&](bool input=false){for(int n=0;n<block;++n){const double phase=2*3.141592653589793*375.0*double(frame+n)/48000.0;
   audio.setSample(0,n,input?float(.13*std::sin(phase)):0);audio.setSample(1,n,input?float(.09*std::cos(phase)):0);}
  p->processBlock(audio,midi);midi.clear();p->serviceOwnersForTest();frame+=block;
  for(int n=0;n<block;++n)for(unsigned ch=0;ch<2;++ch)check(std::isfinite(audio.getSample(ch,n)),"full-preset insertion finite stereo output");};
 pump();generation=static_cast<int>(snap()["generation"]);
 for(const auto* text:{R"({"operation":"setParameter","id":"masterGain","value":1})",
                      R"({"operation":"setParameter","id":"syncMode","value":0})",
                      R"({"operation":"setParameter","id":"inputMonitor","value":0})",
                      R"({"operation":"setParameter","id":"autoPlayAfterRecord","value":0})"})
  check(static_cast<bool>(invoke(text,target)["ok"]),"preset insertion fixture parameter");
 const unsigned witness=target==0?1u:0u;
 auto record=[&](unsigned track){check(static_cast<bool>(invoke(R"({"operation":"loop","action":"record"})",track)["ok"]),"preset insertion record");
  for(unsigned n=0;n<98304u/unsigned(block);++n)pump(true);
  check(static_cast<bool>(invoke(R"({"operation":"loop","action":"finish"})",track)["ok"]),"preset insertion finish");
  for(unsigned n=0;n<4000;++n){pump();if(p->inspectAudioThread(track).track.state==aion::LoopState::stopped)break;}
  check(p->inspectAudioThread(track).track.length==98304,"preset insertion stored clip length");};
 record(target);record(witness);
 check(static_cast<bool>(invoke(R"({"operation":"signalChain","action":"set","order":"Q"})",target)["ok"]),"preset insertion omit C");
 pump();check(static_cast<bool>(invoke(R"({"operation":"loop","action":"play"})",target)["ok"]),"preset insertion playback");
 for(unsigned n=0;n<1024u/unsigned(block);++n)pump();
 const auto source=p->inspectAudioThread(target).track,other=p->inspectAudioThread(witness).track;
 auto apply=[&](const char* name){auto request=juce::JSON::parse(R"({"operation":"fullPreset","action":"apply"})");auto* o=request.getDynamicObject();
  o->setProperty("name",name);o->setProperty("track",static_cast<int>(target));o->setProperty("generation",generation);
  const auto reply=p->request({request});check(static_cast<bool>(reply["ok"]),"missing-C full preset admitted");
  return static_cast<std::uint32_t>(static_cast<juce::int64>(reply["requestId"]));};
 auto await=[&](std::uint32_t request){juce::var state;
  for(unsigned n=0;n<40000;++n){pump();state=snap();const auto terminal=state["fullPresetTerminal"];
   if(static_cast<juce::int64>(terminal["request"])==request&&terminal["status"].toString()=="ready"){
    check(static_cast<bool>(terminal["audioReady"])&&static_cast<bool>(terminal["settingsMatch"]),"preset transaction audio-ready identity");
    check(static_cast<int>(terminal["target"])==static_cast<int>(target)&&static_cast<int>(terminal["generation"])==generation,"preset target/generation identity");return state;}}
  check(false,"missing-C full preset reached terminal");return state;};
 juce::MemoryBlock cleanState;if(boundary&&std::string_view(boundary)=="load")p->getStateInformation(cleanState);
 if(boundary&&(std::string_view(boundary)=="midi-stop"||std::string_view(boundary)=="cc120"||std::string_view(boundary)=="cc123")){
  check(static_cast<bool>(invoke(R"({"operation":"midiConfig","action":"enable","enabled":true})",target)["ok"]),"glide fixture MIDI enabled");pump();
 }
 auto exerciseBoundary=[&](std::uint32_t request){
  const std::string_view kind(boundary);const auto before=p->inspectAudioThread(target).track;
  if(point==1||point==3)check(before.compressorTransitions[0].active,"boundary genuinely intersects the adopted glide");
  const std::array<float,2> stopFrom{audio.getSample(0,block-1),audio.getSample(1,block-1)};
  if(kind=="prepare")p->prepareToPlay(48000,block);
  else if(kind=="load")p->setStateInformation(cleanState.getData(),static_cast<int>(cleanState.getSize()));
  else if(kind=="midi-stop")midi.addEvent(juce::MidiMessage::midiStop(),17);
  else if(kind=="cc120"||kind=="cc123")midi.addEvent(juce::MidiMessage::controllerEvent(1,kind=="cc120"?120:123,0),17);
  else {
   const auto text=kind=="clear"?R"({"operation":"loop","action":"clear"})":
                   kind=="stop-all"?R"({"operation":"loop","action":"stopAll"})":R"({"operation":"loop","action":"stop"})";
   check(static_cast<bool>(invoke(text,target)["ok"]),"full-preset glide boundary admitted");
  }
  pump();
  if(point==3){
   const int offset=kind=="midi-stop"?17:0;
   for(unsigned ch=0;ch<2;++ch){const float from=offset?audio.getSample(ch,offset-1):stopFrom[ch];
    for(int n=offset;n<block;++n){const float expected=from*float(240-(n-offset+1))/240.f;
     check(std::abs(audio.getSample(ch,n)-expected)<=1e-6,"stopping an insertion glide must fade the actual post-effect output, without a delay/gain jump");}}
  }
  for(unsigned n=0;n<40000&&p->fullPresetPending();++n)pump();
  check(!p->fullPresetPending(),"glide boundary leaves no stranded preset owner");
  const bool continuePlaying=kind=="cc120"||kind=="cc123"||kind=="load";
  // Retain STOP/clear's finite source and preset bridge tails. Check every later
  // callback through and beyond the complete nominal glide, not one late sample.
  for(unsigned done=0;done<25024;done+=unsigned(block)){
   pump();if(!continuePlaying&&done>=1024)for(int n=0;n<block;++n)for(unsigned ch=0;ch<2;++ch)
    check(audio.getSample(ch,n)==0,"boundary must not revive PCM after bounded STOP/clear tails");
  }
  const auto after=p->inspectAudioThread(target).track;const auto state=snap();
  check(after.state==(kind=="clear"?aion::LoopState::empty:continuePlaying?aion::LoopState::playing:aion::LoopState::stopped),"glide boundary preserves intended transport state");
  if(kind=="clear"){
   check(after.length==0&&after.waveformId==0&&after.undoCount==0&&!after.compressor.enabled,"DEL cannot resurrect a source or disabled effect");
   check(state["tracks"][static_cast<int>(target)]["name"].toString().isEmpty(),"DEL cannot receive a stale automatic name");
  }else check(after.length==source.length&&after.waveformId==source.waveformId&&after.undoCount==source.undoCount,"non-destructive boundary retains source/history");
  for(const auto& tr:after.compressorTransitions)check(!tr.active,"boundary leaves no revived compressor transition");
  if(kind=="load"){
   check(after.signalChain.text()=="Q"&&!after.compressor.enabled,"host settings load restores dry C-absent intent");
   if(static_cast<juce::int64>(state["fullPresetTerminal"]["request"])==request)
    check(!static_cast<bool>(state["fullPresetTerminal"]["settingsMatch"]),"historical preset receipt cannot claim loaded settings still match");
  }
  if(kind=="prepare")check(static_cast<int>(state["generation"])!=generation,"prepare fences the old generation");
  const auto untouched=p->inspectAudioThread(witness).track;
  check(untouched.length==other.length&&untouched.waveformId==other.waveformId&&untouched.undoCount==other.undoCount
    &&untouched.equalizer==other.equalizer&&untouched.compressor==other.compressor&&untouched.signalChain==other.signalChain
    &&untouched.drives==other.drives&&untouched.delay==other.delay&&untouched.reverb==other.reverb
    &&untouched.dusk==other.dusk&&untouched.zigZ==other.zigZ&&untouched.griz==other.griz,"glide boundary preserves non-target source/effect ownership");
  std::cout<<"PASS full-preset glide boundary "<<boundary<<" phase "<<point<<" block "<<block<<" track "<<target<<" request "<<request<<"\n";
 };
 const auto first=apply("Voice (Lead)");
 if(boundary&&point==0){check(p->fullPresetPending(),"boundary starts after admission before audio adoption");exerciseBoundary(first);return;}
 const auto adopted=await(first);
 const auto firstReceipt=p->inspectAudioThread(target).track.compressorTransitions[0];
 check(firstReceipt.request==first&&firstReceipt.active&&firstReceipt.direction==1&&firstReceipt.total==24000,"full preset owns fresh active compressor glide");
 check(static_cast<bool>(adopted["fullPresetTerminal"]["audioReady"])&&firstReceipt.remaining>0,"adopted audio-ready is distinct from glide settled");
 if(boundary&&point==1){exerciseBoundary(first);return;}
 if(boundary&&point==3){for(unsigned n=0;n<12000u;n+=unsigned(block))pump();exerciseBoundary(first);return;}
 for(unsigned n=0;n<2000&&!AionJointEffectsProcessorTestAccess::targetReady(*p,target);++n)pump();
 check(p->inspectAudioThread(target).track.compressorTransitions[0].active,"replacement begins before glide settles");
 const auto second=apply("Init / Clean");await(second);
 if(boundary&&point==2){exerciseBoundary(second);return;}
 const auto result=p->inspectAudioThread(target).track;
 const auto receipt=result.compressorTransitions[0];
 check(receipt.request==first&&receipt.cancelled&&!receipt.active&&receipt.endFrame<receipt.startFrame+receipt.total,"newer full preset actually cancels the partial insertion");
 check(result.eqRequest==second&&result.compressorRequest==second&&result.arpRequest==second&&!result.compressor.enabled,"Clean owns coherent Q/C/A settings");
 check(result.state==aion::LoopState::playing&&result.length==source.length&&result.waveformId==source.waveformId&&result.undoCount==source.undoCount,"full preset preserves source identity/history");
 const auto untouched=p->inspectAudioThread(witness).track;
 check(untouched.length==other.length&&untouched.waveformId==other.waveformId&&untouched.undoCount==other.undoCount
       &&untouched.equalizer==other.equalizer&&untouched.compressor==other.compressor&&untouched.signalChain==other.signalChain
       &&untouched.drives==other.drives&&untouched.delay==other.delay&&untouched.reverb==other.reverb
       &&untouched.dusk==other.dusk&&untouched.zigZ==other.zigZ&&untouched.griz==other.griz,"full preset preserves nonmember source/settings/history");
 std::cout<<"PASS missing-C full preset insertion/replacement "<<block<<" track "<<target<<" requests "<<first<<"/"<<second
          <<" insertion "<<(receipt.endFrame-receipt.startFrame)<<"/"<<receipt.total<<" frames\n";
}
// D2b8.2: the new pre-C compressor handoff is a distinct half-second lifecycle
// from the missing-C insertion/removal suite above. Exercise the production
// Rock->Glue transaction, rapid Rock/Glue overrides while that glide is in flight,
// and STOP/STOP ALL/DEL at the admission, active-glide and near-completion points.
static void auditPresetPreStageHandoff(int block,unsigned target,const char* boundary=nullptr,unsigned point=1){
 auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,48000,block);p->prepareToPlay(48000,block);
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;midi.ensureSize(4096);
 std::uint64_t frame=0;int generation=0;
 auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
 auto invoke=[&](const char* text,unsigned track){auto request=juce::JSON::parse(text);auto* o=request.getDynamicObject();
  o->setProperty("track",static_cast<int>(track));o->setProperty("generation",generation);
  o->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));return p->request({request});};
 auto pump=[&](bool input=false){for(int n=0;n<block;++n){const double phase=2*3.141592653589793*375.0*double(frame+n)/48000.0;
   audio.setSample(0,n,input?float(.13*std::sin(phase)):0);audio.setSample(1,n,input?float(.09*std::cos(phase)):0);}
  p->processBlock(audio,midi);midi.clear();p->serviceOwnersForTest();frame+=block;
  for(int n=0;n<block;++n)for(unsigned ch=0;ch<2;++ch)check(std::isfinite(audio.getSample(ch,n)),"pre-C handoff finite stereo output");};
 pump();generation=static_cast<int>(snap()["generation"]);
 for(const auto* text:{R"({"operation":"setParameter","id":"masterGain","value":1})",
                      R"({"operation":"setParameter","id":"syncMode","value":0})",
                      R"({"operation":"setParameter","id":"inputMonitor","value":0})",
                      R"({"operation":"setParameter","id":"autoPlayAfterRecord","value":0})"})
  check(static_cast<bool>(invoke(text,target)["ok"]),"pre-C handoff fixture parameter");
 const unsigned witness=target==0?1u:0u;
 auto record=[&](unsigned track){check(static_cast<bool>(invoke(R"({"operation":"loop","action":"record"})",track)["ok"]),"pre-C handoff record");
  for(unsigned n=0;n<98304u/unsigned(block);++n)pump(true);
  check(static_cast<bool>(invoke(R"({"operation":"loop","action":"finish"})",track)["ok"]),"pre-C handoff finish");
  for(unsigned n=0;n<4000;++n){pump();if(p->inspectAudioThread(track).track.state==aion::LoopState::stopped)break;}
  check(p->inspectAudioThread(track).track.length==98304,"pre-C handoff stored clip length");};
 record(target);record(witness);
 auto apply=[&](const char* name){
  for(unsigned attempt=0;attempt<40000;++attempt){
   auto request=juce::JSON::parse(R"({"operation":"fullPreset","action":"apply"})");auto* o=request.getDynamicObject();
   o->setProperty("name",name);o->setProperty("track",static_cast<int>(target));o->setProperty("generation",generation);
   o->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
   const auto reply=p->request({request});
   if(static_cast<bool>(reply["ok"]))return static_cast<std::uint32_t>(static_cast<juce::int64>(reply["requestId"]));
   check(reply["error"].toString()=="Full preset unavailable or busy",
    "pre-C handoff admission is the documented bounded busy state");
   pump();
  }
  check(false,"pre-C handoff full preset was never admitted");return 0u;};
 auto await=[&](std::uint32_t request){juce::var state;
  for(unsigned n=0;n<40000;++n){pump();state=snap();const auto terminal=state["fullPresetTerminal"];
   if(static_cast<juce::int64>(terminal["request"])==request&&terminal["status"].toString()=="ready"){
    check(static_cast<bool>(terminal["audioReady"])&&static_cast<bool>(terminal["settingsMatch"]),"pre-C handoff audio-ready identity");
    check(static_cast<int>(terminal["target"])==static_cast<int>(target)&&static_cast<int>(terminal["generation"])==generation,"pre-C handoff target/generation identity");return state;}}
  check(false,"pre-C handoff reached terminal");return state;};
 // Establish a real live Rock state, then measure the Glue pre-C handoff.
 const auto rock=apply("Style: Rock");await(rock);
 check(static_cast<bool>(invoke(R"({"operation":"loop","action":"play"})",target)["ok"]),"pre-C handoff playback");
 for(unsigned n=0;n<1024u/unsigned(block);++n)pump();
 const auto source=p->inspectAudioThread(target).track,other=p->inspectAudioThread(witness).track;
 check(source.signalChain.text()=="OCQATFDBVKZG","pre-C handoff starts from the factory Rock chain");
 auto activeReceipt=[&]{const auto t=p->inspectAudioThread(target).track;
  return t.compressorTransitions[0].active&&t.compressorTransitions[0].direction==1;};
 // Rapid replacement with no transport boundary. The first handoff must be
 // stamped by the admitted Glue request and be genuinely in flight after ready.
 const auto glue=apply("Master (Glue)");
 if(boundary&&point==0){
  const auto before=p->inspectAudioThread(target).track;check(!before.compressorTransitions[0].active,"pre-C admission boundary has no stale receipt yet");
 }
 if(!boundary||point!=0)await(glue);
 if(boundary){
  const std::string_view kind(boundary);
  if(point==1)check(activeReceipt(),"pre-C boundary genuinely intersects the adopted glide");
  // Point 3 retains the original midpoint coverage (half of the half-second
  // handoff). Point 4 is the true endpoint neighbourhood: within two audio
  // blocks of the advertised receipt end, with the receipt still in flight.
  if(point==3){for(unsigned n=0;n<12000u;n+=unsigned(block))pump();check(activeReceipt(),"midpoint boundary still owns the glide");}
  if(point==4){
   for(unsigned n=0;n<40000;++n){const auto tr=p->inspectAudioThread(target).track.compressorTransitions[0];
    if(tr.active&&tr.direction==1&&tr.remaining>0&&tr.remaining<=2u*unsigned(block))break;
    pump();}
   const auto tr=p->inspectAudioThread(target).track.compressorTransitions[0];
   check(tr.active&&tr.direction==1&&tr.remaining>0&&tr.remaining<=2u*unsigned(block),
    "near-end boundary is within two audio blocks of the handoff endpoint");
  }
  const auto before=p->inspectAudioThread(target).track;
  const auto receiptEndBefore=before.compressorTransitions[0].endFrame;
  const auto receiptRemainingBefore=before.compressorTransitions[0].remaining;
  const std::array<float,2> stopFrom{audio.getSample(0,block-1),audio.getSample(1,block-1)};
  if(kind=="clear")check(static_cast<bool>(invoke(R"({"operation":"loop","action":"clear"})",target)["ok"]),"pre-C clear admitted");
  else if(kind=="stop-all")check(static_cast<bool>(invoke(R"({"operation":"loop","action":"stopAll"})",target)["ok"]),"pre-C STOP ALL admitted");
  else check(static_cast<bool>(invoke(R"({"operation":"loop","action":"stop"})",target)["ok"]),"pre-C STOP admitted");
  pump();
  if(point==4){
   const auto closed=p->inspectAudioThread(target).track.compressorTransitions[0];
   if(kind=="stop-all"||kind=="clear"){
    // STOP ALL and DEL are reset paths: they retire the whole compressor stage at
    // the command callback, so the receipt itself is reset rather than closed.
    check(!closed.active&&closed.request==0&&closed.endFrame==0,
     "near-end boundary resets the in-flight handoff before its endpoint");
   }else{
    check(!closed.active&&closed.cancelled&&closed.endFrame<receiptEndBefore,
     "near-end boundary closes the in-flight handoff before its advertised endpoint");
    check(receiptRemainingBefore>0&&receiptEndBefore>closed.endFrame,
     "near-end boundary had remaining frames when the command applied");
   }
   std::cout<<"PASS pre-C handoff near-end "<<kind<<" block "<<block<<" target "<<target
    <<" remaining "<<receiptRemainingBefore<<"/"<<before.compressorTransitions[0].nominalTotal
    <<" receipt end "<<closed.endFrame<<" of "<<receiptEndBefore<<" active "<<closed.active<<'\n';
  }
  for(unsigned n=0;n<40000&&p->fullPresetPending();++n)pump();
  check(!p->fullPresetPending(),"pre-C boundary leaves no stranded preset owner");
  for(unsigned done=0;done<25024;done+=unsigned(block)){pump();if(kind!="clear"&&done>=1024)for(int n=0;n<block;++n)for(unsigned ch=0;ch<2;++ch)
   check(audio.getSample(ch,n)==0,"pre-C STOP/clear must not revive PCM after the bounded tail");}
  const auto after=p->inspectAudioThread(target).track;
  check(after.state==(kind=="clear"?aion::LoopState::empty:aion::LoopState::stopped),"pre-C boundary transport state");
  if(kind=="clear")check(after.length==0&&after.waveformId==0&&after.undoCount==0&&!after.compressor.enabled,"pre-C DEL cannot resurrect source or effects");
  else check(after.length==source.length&&after.waveformId==source.waveformId&&after.undoCount==source.undoCount,"pre-C STOP preserves source/history");
  for(const auto& tr:after.compressorTransitions)check(!tr.active,"pre-C boundary leaves no revived compressor transition");
  const auto untouched=p->inspectAudioThread(witness).track;
  check(untouched.length==other.length&&untouched.waveformId==other.waveformId&&untouched.undoCount==other.undoCount
    &&untouched.equalizer==other.equalizer&&untouched.compressor==other.compressor&&untouched.signalChain==other.signalChain
    &&untouched.drives==other.drives&&untouched.delay==other.delay&&untouched.reverb==other.reverb,
    "pre-C boundary preserves non-target ownership");
  (void)stopFrom;
  std::cout<<"PASS pre-C handoff boundary "<<kind<<" point "<<point<<" block "<<block<<" target "<<target
   <<" request "<<glue<<" receipt "<<before.compressorTransitions[0].remaining<<"/"<<before.compressorTransitions[0].nominalTotal<<'\n';
  return;
 }
 // Boundary-free rapid replacement: Rock interrupts Glue, then Glue returns, then
 // Clean disables C. Verify request identity, superseded receipt closure, no
 // active stale transition, source/Undo identity and non-target ownership.
 const auto adopted=await(glue);
 const auto glueReceipt=p->inspectAudioThread(target).track.compressorTransitions[0];
 check(glueReceipt.request==glue&&glueReceipt.active&&glueReceipt.direction==1&&glueReceipt.nominalTotal==24000&&glueReceipt.remaining>0,
  "pre-C Glue owns a fresh active 0.5 s handoff receipt");
 check(glueReceipt.startFrame>0,"pre-C handoff receipt is on the audio sample clock");
 const auto second=apply("Style: Rock");await(second);
 const auto afterSecond=p->inspectAudioThread(target).track;
 check(afterSecond.compressorTransitions[0].request==second,"pre-C Rock owns the latest handoff request");
 check(afterSecond.compressorTransitions[0].cancelled||afterSecond.compressorTransitions[0].completed
   ||afterSecond.compressorTransitions[0].active,"pre-C Rock receipt is closed, completed or in flight");
 check(!afterSecond.compressorTransitions[1].active,"pre-C Rock never leaves a stale active predecessor");
 check(afterSecond.eqRequest==second&&afterSecond.compressorRequest==second
   &&afterSecond.driveRequest==second&&afterSecond.chainRequest==second,"pre-C members share the admitted request");
 const auto third=apply("Master (Glue)");await(third);
 const auto afterThird=p->inspectAudioThread(target).track;
 check(afterThird.compressorTransitions[0].request==third,"pre-C second Glue owns its own handoff request");
 check(!afterThird.compressorTransitions[1].active,"pre-C second Glue predecessor is inactive");
 const auto fourth=apply("Init / Clean");await(fourth);
 const auto afterClean=p->inspectAudioThread(target).track;
 check(!afterClean.compressor.enabled,"pre-C Clean terminal disables C");
 for(const auto& tr:afterClean.compressorTransitions)check(!tr.active,"pre-C Clean leaves no active compressor receipt");
 check(afterClean.length==source.length&&afterClean.waveformId==source.waveformId&&afterClean.undoCount==source.undoCount,
  "pre-C rapid overrides preserve source identity/history");
 check(afterClean.signalChain.text()=="QCATFODBVKZG"&&afterClean.eqRequest==fourth&&afterClean.compressorRequest==fourth
   &&afterClean.driveRequest==fourth&&afterClean.chainRequest==fourth,"pre-C Clean owns coherent Q/C/drive/chain requests");
 const auto undo=invoke(R"({"operation":"loop","action":"undo"})",target);
 const auto redo=invoke(R"({"operation":"loop","action":"redo"})",target);
 for(unsigned n=0;n<8;++n)pump();
 check(static_cast<bool>(undo["ok"])&&static_cast<bool>(redo["ok"]),"pre-C Undo/Redo remain admitted");
 const auto afterUndo=p->inspectAudioThread(target).track;
 check(afterUndo.length==afterClean.length&&afterUndo.waveformId==afterClean.waveformId
   &&afterUndo.signalChain.text()==afterClean.signalChain.text()&&afterUndo.compressorRequest==afterClean.compressorRequest,
  "pre-C Undo/Redo does not rewrite source or preset ownership");
 const auto untouched=p->inspectAudioThread(witness).track;
 check(untouched.length==other.length&&untouched.waveformId==other.waveformId&&untouched.undoCount==other.undoCount
   &&untouched.equalizer==other.equalizer&&untouched.compressor==other.compressor&&untouched.signalChain==other.signalChain
   &&untouched.drives==other.drives&&untouched.delay==other.delay&&untouched.reverb==other.reverb,
  "pre-C rapid overrides preserve non-target source/effect ownership");
 std::cout<<"PASS pre-C handoff rapid overrides block "<<block<<" target "<<target<<" requests "
  <<glue<<"/"<<second<<"/"<<third<<"/"<<fourth<<" source "<<afterClean.length<<" frames\n";
}
// D2b14: the snapshot/CLI listing must reuse one prepared factory-availability
// projection while the compile input is unchanged, rebuild exactly once on a BPM
// change, and leave direct admission of the requested preset untouched.
static void auditCatalogAvailabilityCache(int block){
 auto pOwner=std::make_unique<AionProcessor>();auto& p=*pOwner;p.setPlayConfigDetails(2,2,8000,block);p.prepareToPlay(8000,block);
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
 p.processBlock(audio,midi);p.serviceOwnersForTest();
 const auto snap=[&]{return p.request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
 auto first=snap();auto* firstList=first["fullPresets"].getArray();
 check(firstList!=nullptr&&firstList->size()==21,"catalog cache snapshot size");
 check(AionJointEffectsProcessorTestAccess::catalogCompileCount(p)==21&&AionJointEffectsProcessorTestAccess::catalogRefreshCount(p)==1,
       "first snapshot builds the catalog once");
 unsigned available=0;bool initReady=false,noiseDecision=false;
 for(const auto& item:*firstList){const auto name=item.getProperty("name",{}).toString();const bool ready=static_cast<bool>(item.getProperty("available",false));
  if(ready)++available;
  if(name=="Init / Clean")initReady=ready;
  if(name=="Guitar (Noise)")noiseDecision=!ready&&item.getProperty("status",{}).toString()=="needsDecision"
   &&item.getProperty("reason",{}).toString().contains("Machine");}
 check(available==18&&initReady&&noiseDecision,"catalog cache retains representative available/unavailable records");
 auto second=snap();auto* secondList=second["fullPresets"].getArray();
 check(secondList==firstList&&AionJointEffectsProcessorTestAccess::catalogCompileCount(p)==21
   &&AionJointEffectsProcessorTestAccess::catalogRefreshCount(p)==1,"unchanged snapshot reuses prepared catalog projection");
 auto listRequest=juce::JSON::parse(R"({"operation":"fullPreset","action":"list"})");
 auto listReply=p.request({listRequest});
 check(listReply["presets"].getArray()==firstList&&AionJointEffectsProcessorTestAccess::catalogCompileCount(p)==21
   &&AionJointEffectsProcessorTestAccess::catalogRefreshCount(p)==1,"CLI list shares the prepared catalog projection");
 setHostBpm(p,73.25);
 for(int n=0;n<4;++n){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 auto refreshed=snap();auto* refreshedList=refreshed["fullPresets"].getArray();
 check(refreshedList!=nullptr&&refreshedList!=firstList&&AionJointEffectsProcessorTestAccess::catalogCompileCount(p)==42
   &&AionJointEffectsProcessorTestAccess::catalogRefreshCount(p)==2,"BPM change rebuilds catalog availability exactly once");
 auto stable=snap();
 check(stable["fullPresets"].getArray()==refreshedList&&AionJointEffectsProcessorTestAccess::catalogCompileCount(p)==42
   &&AionJointEffectsProcessorTestAccess::catalogRefreshCount(p)==2,"repeated poll after BPM change reuses the rebuilt catalog");
 check(p.applyFullPresetTrack(0,"Voice (Lead)"),"admission after catalog invalidation is still compiled directly");
 for(unsigned n=0;n<4000&&p.fullPresetPending();++n){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 check(p.fullPresetAccepted()&&!p.fullPresetPending()&&p.fullPresetStatusText()=="ready",
       "admission after catalog invalidation reaches ready");
 check(AionJointEffectsProcessorTestAccess::catalogCompileCount(p)==42&&AionJointEffectsProcessorTestAccess::catalogRefreshCount(p)==2,
       "snapshot during/after admission does not recompile the unchanged catalog");
 std::cout<<"PASS catalog availability cache: unchanged snapshot/CLI polls reuse one prepared projection; BPM change rebuilds once; direct admission still compiles the requested preset\n";
}
int main(int argc,char** argv){
 juce::ScopedJuceInitialiser_GUI gui;
 // argv[2] is an optional diagnostic case filter. CTest registers only the
 // unfiltered default path, so the registered 64/128 tests always run every case.
 const int block=argc>1?std::atoi(argv[1]):64;
 const juce::String only=argc>2?juce::String(argv[2]):juce::String();
 const bool all=only.isEmpty();
 if(all||only=="catalog"){auditCatalogAvailabilityCache(block);if(only=="catalog")return 0;}
 if(all||only=="glue-handoff"){
  for(unsigned target:{0u,19u}){
   for(const auto* action:{"stop","stop-all","clear"})
    for(unsigned point:{0u,1u,3u,4u})auditPresetPreStageHandoff(block,target,action,point);
   auditPresetPreStageHandoff(block,target);
  }
 }
 if(only=="glue-handoff")return 0;
 if(all||only=="compressor-insertion"){auditPresetCompressorInsertion(block,0);auditPresetCompressorInsertion(block,19);}
 if(only=="compressor-insertion")return 0;
 if(all||only=="glide-boundary"){
  for(unsigned target:{0u,19u}){
   for(const auto* action:{"stop","stop-all","midi-stop","clear"})
    for(unsigned point:{0u,1u})auditPresetCompressorInsertion(block,target,action,point);
   for(const auto* action:{"prepare","load","cc120","cc123"})auditPresetCompressorInsertion(block,target,action,1);
   for(const auto* action:{"clear","prepare"})auditPresetCompressorInsertion(block,target,action,2);
  }
 }
 if(only=="glide-boundary")return 0; if(all||only=="glide-stop-tail"){
  for(unsigned target:{0u,19u})for(const auto* action:{"stop","stop-all","midi-stop","clear"})
   auditPresetCompressorInsertion(block,target,action,3);
 }
 if(only=="glide-stop-tail")return 0;


 auto pOwner=std::make_unique<AionProcessor>();auto& p=*pOwner;p.setPlayConfigDetails(2,2,8000,block);p.prepareToPlay(8000,block);juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
 p.processBlock(audio,midi);p.serviceOwnersForTest();
 juce::Array<juce::var> snapReq;auto* snapOp=new juce::DynamicObject;snapOp->setProperty("operation","snapshot");snapReq.add(juce::var(snapOp));auto snapReply=p.request(snapReq);auto* snapshot=snapReply.getDynamicObject();check(snapshot!=nullptr,"snapshot reply");
 const auto call=[&](const char* name,unsigned target=0){juce::Array<juce::var> r;auto* o=new juce::DynamicObject;o->setProperty("operation","fullPreset");o->setProperty("action","apply");o->setProperty("track",static_cast<int>(target));o->setProperty("name",name);o->setProperty("generation",snapshot->getProperty("generation"));r.add(juce::var(o));return p.request(r);};
 auto first=call("Voice (Lead)");check(static_cast<bool>(first.getProperty("ok",juce::var(false))),"first command admission");
 auto duringPending=call("Ambient Pad");check(!static_cast<bool>(duringPending.getProperty("ok",juce::var(false)))&&!p.fullPresetPending()==false,"rapid second while first pending follows busy policy");
 for(unsigned t=0;t<4000&&p.fullPresetPending();++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 check(p.fullPresetAccepted()&&!p.fullPresetPending()&&p.fullPresetStatusText()=="ready","first command ready");
 const auto track=p.inspectAudioThread(0).track;
 check(track.equalizer.values[0]==90&&track.compressor.values[0]==-18&&track.equalizer.values[3]==1200,"Processor target FX caches/audio");
 // No settling callbacks between the first ready receipt and these immediate requests.
 auto immediateSame=call("Voice (Lead)");check(!static_cast<bool>(immediateSame.getProperty("ok",juce::var(false)))&&!p.fullPresetPending(),"immediate identical preset rejected before admission");
 auto immediate=call("Ambient Pad");
 check(!static_cast<bool>(immediate.getProperty("ok",juce::var(false)))&&!p.fullPresetPending(),"immediate second rejected before admission");
 snapReply=p.request(snapReq);snapshot=snapReply.getDynamicObject();auto* tracks=snapshot->getProperty("tracks").getArray();check(tracks&&tracks->getReference(0).getProperty("name",juce::var()).toString()=="Voice (Lead)","first terminal/name preserved after busy reject");
 check(p.fullPresetAccepted()&&p.fullPresetStatusText()=="ready","first accepted terminal retained");
 // Bounded recovery: a new user request after actual readiness succeeds.
 for(unsigned t=0;t<500;++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 auto settled=call("Ambient Pad");check(static_cast<bool>(settled.getProperty("ok",juce::var(false))),"settled second admission");
 // No audio callback for this new request yet. Its public evidence must not
 // borrow the previous Voice (Lead) completion's ready bit/callback identity.
 const auto pendingSecond=p.request(snapReq);
 check(static_cast<juce::int64>(pendingSecond["fullPresetRequest"])==static_cast<juce::int64>(settled["requestId"])
       &&static_cast<bool>(pendingSecond["fullPresetPending"]),"new pending snapshot has the admitted second identity");
 std::cerr<<"AUDIT pending evidence: request="<<static_cast<juce::int64>(pendingSecond["fullPresetRequest"])
          <<" status="<<pendingSecond["fullPresetStatus"].toString()
          <<" audioReady="<<static_cast<bool>(pendingSecond["fullPresetAudioReady"])
          <<" callback="<<static_cast<juce::int64>(pendingSecond["fullPresetCallbackSerial"])<<'\n';
 check(!static_cast<bool>(pendingSecond["fullPresetAudioReady"])&&static_cast<juce::int64>(pendingSecond["fullPresetCallbackSerial"])==0,
       "AUDIT FAILURE: pending request must not publish the prior completion's audio evidence");
 for(unsigned t=0;t<4000&&p.fullPresetPending();++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 check(p.fullPresetAccepted()&&!p.fullPresetPending()&&p.fullPresetStatusText()=="ready","settled second accepted");
 auto* presets=snapshot->getProperty("fullPresets").getArray();check(presets&&presets->size()==21,"snapshot catalog size");unsigned available=0;for(const auto& item:*presets)if(static_cast<bool>(item.getProperty("available",juce::var(false))))++available;check(available==18,"snapshot 18 available");

 // Target 19 follows the same immediate-busy and settled-recovery policy.
 auto first19=call("Voice (Lead)",19);check(static_cast<bool>(first19.getProperty("ok",juce::var(false))),"target19 first admission");
 for(unsigned t=0;t<4000&&p.fullPresetPending();++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 check(p.fullPresetAccepted()&&!p.fullPresetPending(),"target19 first ready");
 auto immediate19=call("Ambient Pad",19);check(!static_cast<bool>(immediate19.getProperty("ok",juce::var(false)))&&!p.fullPresetPending(),"target19 immediate rejected");
 for(unsigned t=0;t<500;++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 auto settled19=call("Ambient Pad",19);check(static_cast<bool>(settled19.getProperty("ok",juce::var(false))),"target19 settled admission");
 for(unsigned t=0;t<4000&&p.fullPresetPending();++t){p.processBlock(audio,midi);p.serviceOwnersForTest();}
 check(p.fullPresetAccepted()&&!p.fullPresetPending(),"target19 settled ready");
 check(!p.applyFullPresetTrack(1,"Ambient Wash"),"needs-decision preset rejected");check(!p.fullPresetPending(),"rejected preset leaves no pending owner");
 auditUnreadReadySuperseded(block,0);auditUnreadReadySuperseded(block,19);
 // Newer Delay/Reverb member edits admitted after the exact audio-ready commit
 // but before message-side preset adoption, on both targets and both name rules.
 if(all||only=="member"){
  auditNewerMemberEdit(block,0,false,true);
  auditNewerMemberEdit(block,0,true,false);
  auditNewerMemberEdit(block,19,false,false);
  auditNewerMemberEdit(block,19,true,true);
 }
 // A member command for the same target while the preset audio transaction is
 // still preparing is refused before admission and never retargets it.
 if(all||only=="pending"){
  auditMemberEditWhilePending(block,0);
  auditMemberEditWhilePending(block,19);
 }
 if(all||only=="midi"){
  auditUnreadMidiMember(block,0,false);auditUnreadMidiMember(block,0,true);
  auditUnreadMidiMember(block,19,false);auditUnreadMidiMember(block,19,true);
 }
 if(all||only=="midi"||only=="burst"){
  auditUnreadMidiBurst(block,0,false);auditUnreadMidiBurst(block,19,true);
 }
 if(all||only=="shape"){
  auditPresetShapeEdit(block,0,false,true);
  auditPresetShapeEdit(block,0,true,false);
  auditPresetShapeEdit(block,19,false,false);
  auditPresetShapeEdit(block,19,true,true);
  auditPresetShapeBurst(block,0,false);
  auditPresetShapeBurst(block,19,true);
  auditPresetShapeClear(block,0,true);
  auditPresetShapeClear(block,19,false);
  auditNonmemberClearKeepsShape(block,0);
  auditPresetAdoptionRejections(block,19);
 }
 // Individually runnable save points for evidence; the default path runs all.
 if(all||only=="save"||only=="save-a")auditShapeSavedIntent(block,0,false,ShapeSavePoint::audioUnread);
 if(all||only=="save"||only=="save-d")auditShapeSavedIntent(block,19,true,ShapeSavePoint::presetUnread);
 if(all||only=="save"||only=="save-b")auditShapeSavedIntent(block,0,false,ShapeSavePoint::workerOwned);
 if(all||only=="save"||only=="save-c")auditShapeSavedIntent(block,19,true,ShapeSavePoint::coalescedWaiting);
 if(all||only=="save"||only=="save-both")auditShapeSavedBothMembers(block,0);
 if(all||only=="save"||only=="save-clear")auditShapeSavedAfterClear(block,19);
 if(all||only=="prepare"||only=="prep-a")auditPresetPrepareLifecycle(block,0,false,PresetPrepareCase::admittedUncommitted,true);
 if(all||only=="prepare"||only=="prep-a2")auditPresetPrepareLifecycle(block,19,true,PresetPrepareCase::admittedUncommitted,false);
 if(all||only=="prepare"||only=="prep-b")auditPresetPrepareLifecycle(block,0,true,PresetPrepareCase::readyUnread,true);
 if(all||only=="prepare"||only=="prep-b2")auditPresetPrepareLifecycle(block,19,false,PresetPrepareCase::readyUnread,false);
 if(all||only=="prepare"||only=="prep-c")auditPresetPrepareLifecycle(block,0,false,PresetPrepareCase::committedWithShape,false);
 if(all||only=="prepare"||only=="prep-c2")auditPresetPrepareLifecycle(block,19,true,PresetPrepareCase::committedWithShape,false);
 if(all||only=="prepare"||only=="prep-load")auditHostStateLoadAroundPrepare(block,0);
 // Historical completion vs current generation/clear ownership: the shape the
 // FULL PRESET controller consumes for its label/status lifetime.
 if(all||only=="history"){auditPresetHistoricalFact(block,0);auditPresetHistoricalFact(block,19);}
 if(all||only=="evidence"||only=="ev-ready")
  auditSnapshotEvidenceCoherence(block,0,19,FirstPresetTerminal::ready,false);
 if(all||only=="evidence"||only=="ev-generation")
  auditSnapshotEvidenceCoherence(block,19,0,FirstPresetTerminal::ready,true);
 if(all||only=="evidence"||only=="ev-superseded")
  auditSnapshotEvidenceCoherence(block,0,0,FirstPresetTerminal::superseded,false);
 if(all||only=="evidence"||only=="ev-noaudio")
  auditSnapshotEvidenceCoherence(block,19,19,FirstPresetTerminal::noAudio,false);
 if(all||only=="stop"||only=="stop-a")
  auditStopAllPreset(block,0,StopPresetCase::admittedUncommitted,false,true);
 if(all||only=="stop"||only=="stop-c")
  auditStopAllPreset(block,19,StopPresetCase::committedWithShape,false,false);
 if(all||only=="stop"||only=="stop-b")
  auditStopAllPreset(block,0,StopPresetCase::readyUnread,true,true);
 if(all||only=="stop"||only=="stop-d")
  auditStopAllPreset(block,19,StopPresetCase::admittedUncommitted,true,false);
 if(all||only=="stop"||only=="stop-panic")auditPanicPreset(block,0,120,true);
 if(all||only=="stop"||only=="stop-panic")auditPanicPreset(block,19,123,false);
 if(all||only=="stop"||only=="stop-ready")auditObservedReadinessRecovery(block,0,19);
 if(all||only=="stop"||only=="stop-ready")auditObservedReadinessRecovery(block,19,0);
 if(all||only=="tempo"){auditUnreadPresetTempoMaintenance(block,0);auditUnreadPresetTempoMaintenance(block,19);}
 if(all||only=="tempo"||only=="tempo-name")auditUnreadPresetTempoMaintenance(block,19,true);
 if(all||only=="tempo"||only=="tempo-cancel"){auditCancelledPresetTempoIntent(block,0);auditCancelledPresetTempoIntent(block,19);}
 // Pending full-preset state and deferred name intent.
 if(all||only=="savepoint"||only=="save-a")auditPendingPresetSave(block,0,PresetSavePoint::admitted);
 if(all||only=="savepoint"||only=="save-a")auditPendingPresetSave(block,19,PresetSavePoint::admitted);
 if(all||only=="savepoint"||only=="save-b")auditPendingPresetSave(block,0,PresetSavePoint::preparing);
 if(all||only=="savepoint"||only=="save-b")auditPendingPresetSave(block,19,PresetSavePoint::preparing);
 if(all||only=="savepoint"||only=="save-c")auditPendingPresetSave(block,0,PresetSavePoint::readyUnread);
 if(all||only=="savepoint"||only=="save-c")auditPendingPresetSave(block,19,PresetSavePoint::readyUnread);
 if(all||only=="savepoint"||only=="save-d")auditPendingPresetSave(block,0,PresetSavePoint::adopted);
 if(all||only=="savepoint"||only=="save-d")auditPendingPresetSave(block,19,PresetSavePoint::adopted);
 if(all||only=="name"||only=="name-auto")auditRestoredPresetNameIntent(block,0,RestoredNameCase::autoName);
 if(all||only=="name"||only=="name-auto")auditRestoredPresetNameIntent(block,19,RestoredNameCase::autoName);
 if(all||only=="name"||only=="name-newer")auditRestoredPresetNameIntent(block,19,RestoredNameCase::customNameNewerEdit);
 if(all||only=="name"||only=="name-cancel")auditRestoredPresetNameIntent(block,0,RestoredNameCase::cancelled);
 if(all||only=="intent-validation")auditRestoredPresetIntentValidation(block);
 if(all||only=="resave"||only=="resave-0")auditDeferredIntentResave(block,0);
 if(all||only=="resave"||only=="resave-19")auditDeferredIntentResave(block,19);
 if(all||only=="resave"||only=="seeds")auditIntentBoundarySeeds(block);
 if(all||only=="fence"||only=="fence-0")auditSameTargetReadinessFence(block,0);
 if(all||only=="fence"||only=="fence-19")auditSameTargetReadinessFence(block,19);
 if(all||only=="manual-save"){auditPendingPresetNewerChainSave(block,0);auditPendingPresetNewerChainSave(block,19);}
 // Accepted command order across saving: a newer same-target edit (chain and EQ)
 // outranks a still-preparing recipe; the ready-unread commit saves the committed
 // base plus the newer field; rejected/nonmember edits preserve a valid recipe and
 // a deferred host-state record is dropped only by a newer own-target edit.
 if(all||only=="order"){auditPendingPresetNewerEqSave(block,0);auditPendingPresetNewerEqSave(block,19);}
 if(all||only=="order"){auditPendingSavePreservedControls(block,0);auditPendingSavePreservedControls(block,19);}
 if(all||only=="order"){auditCommittedPresetThenNewerChainSave(block,0);auditCommittedPresetThenNewerChainSave(block,19);}
 if(all||only=="order"){auditDeferredIntentSuperseded(block,0);auditDeferredIntentSuperseded(block,19);}
 if(all||only=="identity"){auditPresetSettingsIdentity(block,0);auditPresetSettingsIdentity(block,19);}
 // Read-only CLI/GUI get contract: current settings plus scoped history.
 if(all||only=="get"){auditFullPresetGet(block,0);auditFullPresetGet(block,19);}
 std::cout<<"PASS production Processor full-preset owner: first/zero-delay/immediate-busy/settled commands, snapshot, needs-decision rejection, newer member edits after the audio-ready commit and the STOP/MIDI-Stop/panic lifecycle\n";
}
