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
int main(int argc,char** argv){
 const int block=argc>1?std::atoi(argv[1]):64;AionProcessor p;p.setPlayConfigDetails(2,2,8000,block);p.prepareToPlay(8000,block);juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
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
 std::cout<<"PASS production Processor full-preset owner: first/zero-delay/immediate-busy/settled commands, snapshot and needs-decision rejection\n";
}
