// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <atomic>
// The editor's message-owner service must never pulse idle MIDI gates off.
static void grizMidiGate(int block){
 auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer messages;messages.ensureSize(2048);
 const auto pump=[&]{audio.clear();watch=true;p->processBlock(audio,messages);watch=false;messages.clear();};
 const auto snap=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};pump();(void)snap();
 auto enable=juce::JSON::parse(R"({"operation":"midiConfig","action":"enable","enabled":true})");check(p->request({enable})["ok"],"gate test MIDI enabled");pump();(void)snap();
 for(unsigned i=0;i<3;++i){auto learn=juce::JSON::parse(R"({"operation":"midiConfig","action":"learn"})");learn.getDynamicObject()->setProperty("target",i==0?159:i==1?167:170);check(p->request({learn})["ok"],"gate test Learn");messages.addEvent(juce::MidiMessage::controllerEvent(2,90+static_cast<int>(i),0),0);pump();(void)snap();}
 const auto before=snap();const int rejected=before["midi"]["rejected"],actions=before["midi"]["actions"];
 std::atomic<bool> run{true},started{false};unsigned callbacks=0;
 std::thread audioOwner([&]{while(run.load(std::memory_order_acquire)){
  for(unsigned i=0;i<3;++i)messages.addEvent(juce::MidiMessage::controllerEvent(2,90+static_cast<int>(i),64),static_cast<int>(i));
  pump();++callbacks;started.store(true,std::memory_order_release);
 }});
 while(!started.load(std::memory_order_acquire))std::this_thread::yield();
 for(unsigned n=0;n<1000;++n)(void)snap();
 run.store(false,std::memory_order_release);audioOwner.join();
 // Drain lossy snapshots, then publish one fresh event-free callback. A stale
 // saturated view is not authority for either action or rejection counts.
 (void)snap();pump();const auto after=snap();
 const int lost=static_cast<int>(after["midi"]["rejected"])-rejected;
 if(lost)std::cerr<<"idle service lost="<<lost<<" callbacks="<<callbacks<<'\n';
 check(callbacks>10&&!heap,"concurrent real callbacks and zero callback heap");
 check(lost==0&&static_cast<int>(after["midi"]["actions"])-actions==static_cast<int>(callbacks*3),"ordinary snapshot service cannot reject K/Z/G MIDI");
 std::cout<<"PASS concurrent snapshot/MIDI "<<block<<": callbacks="<<callbacks<<" rejected="<<lost<<'\n';
}
