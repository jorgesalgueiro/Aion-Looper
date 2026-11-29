// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <array>
#include <cmath>
#include <vector>
// Public production requests versus actual MidiBuffer events. Splitting only
// the reference callback places its shared UI command at the event's sample.
static void grizMidiPcm(int block){
 struct Fixture{
  std::unique_ptr<AionProcessor> p=std::make_unique<AionProcessor>();
  int block;juce::MidiBuffer empty;
  explicit Fixture(int b):block(b){p->setPlayConfigDetails(2,2,8000,b);p->prepareToPlay(8000,b);}
  juce::var snap(){return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});}
  juce::var request(juce::var value){const auto s=snap();auto* o=value.getDynamicObject();o->setProperty("generation",s["generation"]);o->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));const auto reply=p->request({value});check(reply["ok"],"PCM public command accepted");return reply;}
  void json(const char* s){(void)request(juce::JSON::parse(s));}
  std::vector<std::array<float,2>> render(int count,juce::MidiBuffer& messages,int capture=-1){
   juce::AudioBuffer<float> audio(2,count);audio.clear();
   if(capture>=0)for(int i=0;i<count;++i){audio.setSample(0,i,float(.07*std::sin((capture+i)*.037)));audio.setSample(1,i,float(.06*std::cos((capture+i)*.051)));}
   watch=true;p->processBlock(audio,messages);watch=false;check(!heap,"G MidiBuffer/UI PCM callback new/delete");
   std::vector<std::array<float,2>> out(static_cast<std::size_t>(count));for(int i=0;i<count;++i)out[static_cast<std::size_t>(i)]={audio.getSample(0,i),audio.getSample(1,i)};return out;
  }
  void pump(){(void)render(block,empty);(void)snap();}
  void control(unsigned control,unsigned cc){auto r=juce::JSON::parse(R"({"operation":"griz","track":0,"action":"set"})");auto* o=r.getDynamicObject();o->setProperty("parameter",juce::String(aion::grizControls[control].name.data()));o->setProperty("value",aion::grizMidiValue(control,cc));(void)request(r);}
 } midi(block),ui(block);
 for(auto* f:{&midi,&ui}){
  f->pump();for(const auto& item:std::array<std::pair<const char*,double>,4>{{{"syncMode",0},{"inputMonitor",0},{"autoPlayAfterRecord",0},{"masterGain",1}}}){auto r=juce::JSON::parse(R"({"operation":"setParameter"})");r.getDynamicObject()->setProperty("id",item.first);r.getDynamicObject()->setProperty("value",item.second);(void)f->request(r);}
  f->json(R"({"operation":"loop","track":0,"action":"record"})");
 }
 for(int n=0;n<16;++n)for(auto* f:{&midi,&ui})(void)f->render(block,f->empty,n*block);
 for(auto* f:{&midi,&ui})f->json(R"({"operation":"loop","track":0,"action":"finish"})");
 for(unsigned n=0;;++n){check(n<4000,"paired capture finalization");midi.pump();ui.pump();if(midi.p->inspectAudioThread(0).track.state==aion::LoopState::stopped&&ui.p->inspectAudioThread(0).track.state==aion::LoopState::stopped)break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
 for(auto* f:{&midi,&ui}){
  f->json(R"({"operation":"signalChain","action":"set","track":0,"order":"ZG"})");f->pump();
  f->json(R"({"operation":"zigZ","action":"enable","track":0,"enabled":true})");f->pump();
  f->json(R"({"operation":"griz","action":"enable","track":0,"enabled":true})");f->pump();
  f->json(R"({"operation":"midiConfig","action":"enable","enabled":true})");f->pump();
  f->json(R"({"operation":"loop","track":0,"action":"play"})");f->pump();
 }
 double peak=0,error=0,stereo=0;
 const auto compare=[&](const auto& a,const auto& b){check(a.size()==b.size(),"paired PCM size");for(std::size_t i=0;i<a.size();++i){for(unsigned c=0;c<2;++c){error=std::max(error,std::abs(double(a[i][c])-b[i][c]));peak=std::max(peak,std::abs(double(a[i][c])));}stereo=std::max(stereo,std::abs(double(a[i][0])-a[i][1]));}check(error<=1e-6,"actual learned/preassigned G PCM equals scheduled shared controls");};
 for(unsigned n=0;n<40;++n)compare(midi.render(block,midi.empty),ui.render(block,ui.empty));
 juce::MidiBuffer messages;messages.ensureSize(2048);
 for(unsigned control=0;control<9;++control){
  auto learn=juce::JSON::parse(R"({"operation":"midiConfig","action":"learn"})");learn.getDynamicObject()->setProperty("target",static_cast<int>(170+control));(void)midi.request(learn);
  // The first packet is consumed by Learn; the second acts immediately at 17.
  messages.clear();messages.addEvent(juce::MidiMessage::controllerEvent(2,60+static_cast<int>(control),0),0);messages.addEvent(juce::MidiMessage::controllerEvent(2,60+static_cast<int>(control),100),17);
  const auto learned=midi.render(block,messages);auto reference=ui.render(17,ui.empty);ui.control(control,100);const auto tail=ui.render(block-17,ui.empty);reference.insert(reference.end(),tail.begin(),tail.end());compare(learned,reference);(void)midi.snap();(void)ui.snap();
  // Accepted mapping replay with zero and repeated/nonmonotonic values.
  for(unsigned cc:{0u,64u,64u,127u,32u}){
   messages.clear();messages.addEvent(juce::MidiMessage::controllerEvent(2,60+static_cast<int>(control),static_cast<int>(cc)),17);
   const auto actual=midi.render(block,messages);reference=ui.render(17,ui.empty);ui.control(control,cc);const auto end=ui.render(block-17,ui.empty);reference.insert(reference.end(),end.begin(),end.end());compare(actual,reference);(void)midi.snap();(void)ui.snap();
  }
 }
 check(peak>.001&&stereo>.001,"G comparison uses nonzero stereo playback");
 std::cout<<"PASS actual G learned/preassigned MidiBuffer versus shared UI PCM "<<block<<": max error="<<error<<" peak="<<peak<<" stereo="<<stereo<<'\n';
}
