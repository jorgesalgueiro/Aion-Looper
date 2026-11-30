// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/Processor.h"
#include <cstdlib>
#include <iostream>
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
 static const aion::DelaySettings& delayCache(AionProcessor& p,unsigned track){return p.delaySettings[track];}
 static const aion::ReverbSettings& reverbCache(AionProcessor& p,unsigned track){return p.reverbSettings[track];}
 static const aion::DelayOwnedTrack& delayOwned(AionProcessor& p,unsigned track){return *p.delayOwner.track(track);}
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
 AionProcessor restored;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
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
 const juce::String name=customName?juce::JSON::parse(R"json("Caf\u00e9 Lead")json").toString():juce::String();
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
 AionProcessor restored;restored.setPlayConfigDetails(2,2,8000,block);restored.prepareToPlay(8000,block);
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
int main(int argc,char** argv){
 // argv[2] is an optional diagnostic case filter. CTest registers only the
 // unfiltered default path, so the registered 64/128 tests always run every case.
 const int block=argc>1?std::atoi(argv[1]):64;
 const juce::String only=argc>2?juce::String(argv[2]):juce::String();
 const bool all=only.isEmpty();
 AionProcessor p;p.setPlayConfigDetails(2,2,8000,block);p.prepareToPlay(8000,block);juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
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
 std::cout<<"PASS production Processor full-preset owner: first/zero-delay/immediate-busy/settled commands, snapshot, needs-decision rejection and newer member edits after the audio-ready commit\n";
}
