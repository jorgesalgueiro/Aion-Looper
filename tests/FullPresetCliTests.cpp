// SPDX-License-Identifier: AGPL-3.0-only
// Real external CLI subprocess against the production Processor and the real
// LocalCommandServer. No second engine, no Python mocks: tools/aion.py talks to
// this exact processor's mailbox, and audio callbacks are supplied by the host.
#include "plugin/Processor.h"
#include "plugin/LocalCommandServer.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <thread>
namespace {void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}}
int main(int argc,char** argv){
 juce::ScopedJuceInitialiser_GUI gui;
 const int block=argc>1?juce::String(argv[1]).getIntValue():64;check(block==64||block==128,"Block size");
 const auto root=juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory()
  .getChildFile("full-preset-cli-"+juce::Uuid().toString());
 auto processor=std::make_unique<AionProcessor>();
 processor->setPlayConfigDetails(2,2,48000,block);processor->prepareToPlay(48000,block);
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;midi.ensureSize(2048);
 audio.clear();processor->processBlock(audio,midi);processor->serviceOwnersForTest();
 {
  aion::LocalCommandServer server([&](const juce::var& command){return processor->request({command});},root);
  check(server.ready(),"Full preset CLI mailbox ready");
  juce::ChildProcess child;
  juce::StringArray args{AION_CLI_PYTHON,AION_FULL_PRESET_CLI_TEST,root.getFullPathName(),server.id()};
  check(child.start(args),"External full preset CLI starts");
  // Test-host-only audio pause handshake. The script uses it to hold one admitted
  // request pending (deterministic busy rejection) and to observe an unconfirmed
  // CLI timeout. No product RPC/state is added or faked.
  const auto pauseFile=root.getChildFile("pause-audio"),pausedAck=root.getChildFile("audio-paused");
  struct Pump final:juce::Timer{std::function<void()> tick;void timerCallback()override{tick();}} pump;
  const auto deadline=juce::Time::getMillisecondCounterHiRes()+120000;
  pump.tick=[&]{
   const bool paused=pauseFile.existsAsFile();
   if(paused)(void)pausedAck.replaceWithText("1");else (void)pausedAck.deleteFile();
   if(!paused){audio.clear();processor->processBlock(audio,midi);midi.clear();}
   processor->serviceOwnersForTest();
   // Test-host-only stopped-lifecycle reprepare: the script pauses audio and asks
   // for a real prepareToPlay, so the get contract can be checked across a real
   // generation change. No product RPC/state is added.
   if(paused){
    const auto reprepare=root.getChildFile("reprepare-audio");
    if(reprepare.existsAsFile()){(void)reprepare.deleteFile();processor->prepareToPlay(48000,block);
     (void)root.getChildFile("reprepare-ack").replaceWithText("1");}
   }
   if(!child.isRunning()||juce::Time::getMillisecondCounterHiRes()>=deadline)juce::MessageManager::getInstance()->stopDispatchLoop();
  };
  pump.startTimer(2);
  juce::MessageManager::getInstance()->runDispatchLoop();
  pump.stopTimer();
  if(child.isRunning()){child.kill();check(false,"External full preset CLI deadline");}
  std::cout<<child.readAllProcessOutput();
  check(child.getExitCode()==0,"Shared external full preset CLI");
  (void)pauseFile.deleteFile();(void)pausedAck.deleteFile();
  for(unsigned n=0;n<40000&&processor->fullPresetPending();++n){audio.clear();processor->processBlock(audio,midi);processor->serviceOwnersForTest();}
  check(!processor->fullPresetPending(),"The paused admitted request is not stranded after resume");
  auto state=processor->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
  auto* tracks=state.getProperty("tracks",{}).getArray();check(tracks!=nullptr&&tracks->size()==20,"Snapshot tracks");
  check((*tracks)[0].getProperty("signalChain","")=="CQBATFODVKZG","The get pending case committed Voice (Lead) on its own target");
  check((*tracks)[1].getProperty("signalChain","")=="CQBATFODVKZG","An owned get target kept its committed chain through reprepare");
  check((*tracks)[2].getProperty("signalChain","")=="KQBVDG","The superseded-then-recovered target committed its new request");
  check((*tracks)[2].getProperty("name","")=="Ambient Pad","The recovery request auto-named the empty target");
  check((*tracks)[4].getProperty("signalChain","")=="DQCATFOBVKZG","The CLI-unconfirmed admitted transaction still committed later");
  check((*tracks)[6].getProperty("signalChain","")=="KQBVDG","A later track committed its own factory chain");
  check((*tracks)[19].getProperty("signalChain","")=="QCATFODBVKZG","The cleared get target keeps the default chain");
  check((*tracks)[19].getProperty("name","").toString().isEmpty(),"The cleared get target keeps no stale name");
 }
 check(root.deleteRecursively(),"Test mailbox removed");
 std::cout<<"PASS external FULL PRESET CLI at block "<<block<<": list 21/18, busy rejection, exact identity, unavailable/invalid, custom name, newer edit and unconfirmed output\n";
}
