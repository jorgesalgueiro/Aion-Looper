// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/Processor.h"
#include "plugin/LocalCommandServer.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <cstdlib>
#include <iostream>
static thread_local bool watching=false;
static unsigned operations=0;
void* operator new(std::size_t n){if(watching)++operations;if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{if(watching)++operations;std::free(p);}
void operator delete[](void* p)noexcept{::operator delete(p);}
void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}
void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
static void check(bool b,const char* m){if(!b){std::cerr<<m<<'\n';std::exit(1);}}
int main(int argc,char** argv){
 juce::ScopedJuceInitialiser_GUI gui;const int block=argc==2?juce::String(argv[1]).getIntValue():64;check(block==64||block==128,"64/128 only");
 auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,48000,block);p->prepareToPlay(48000,block);
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;midi.ensureSize(1024);
 auto snapshot=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
 auto process=[&]{audio.clear();watching=true;p->processBlock(audio,midi);watching=false;return snapshot();};
 auto state=process();auto generation=static_cast<int>(state["generation"]);
 auto request=[&](const char* json){auto v=juce::JSON::parse(json);auto* o=v.getDynamicObject();o->setProperty("generation",generation);o->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));return p->request({v});};
 auto send=[&](juce::var v){auto* o=v.getDynamicObject();o->setProperty("generation",generation);o->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));return p->request({v});};
 auto catalog=request(R"({"operation":"signalChain","action":"presets","track":19})");check(catalog["ok"]&&catalog["presets"].size()==27,"factory list has 27 entries");check(catalog["presets"][0]["name"].toString()=="Vocal Air"&&catalog["presets"][0]["order"].toString()=="CQATFODBVKZG"&&catalog["presets"][26]["name"].toString()=="Master Glue"&&catalog["presets"][26]["order"].toString()=="QCG","factory names/order endpoints");
 auto* catalogArray=catalog["presets"].getArray();for(int i=0;i<catalogArray->size();++i){const auto& entry=catalogArray->getReference(i);auto preset=juce::JSON::parse(R"({"operation":"signalChain","action":"preset","track":19})");preset.getDynamicObject()->setProperty("preset",entry.getProperty("name",{}));check(send(preset).getProperty("ok",false),"every factory preset accepted");state=process();check(state["tracks"][19]["signalChain"].toString()==entry.getProperty("order",{}).toString(),"factory preset resolves canonical order");auto manual=juce::JSON::parse(R"({"operation":"signalChain","action":"set","track":19})");manual.getDynamicObject()->setProperty("order",entry.getProperty("order",{}));check(send(manual).getProperty("ok",false),"matching manual order accepted");state=process();check(state["tracks"][19]["signalChain"].toString()==entry.getProperty("order",{}).toString(),"preset and manual order share the chain path");}
 check(request(R"({"operation":"signalChain","action":"preset","track":19,"preset":"Vocal Air"})")["ok"],"factory preset accepted");state=process();check(p->inspectAudioThread(19).track.signalChain.text()=="CQATFODBVKZG","factory preset reaches audio owner");
 check(request(R"({"operation":"signalChain","action":"preset","track":19,"preset":"Guitar Clean"})")["ok"],"duplicate order preset accepted");state=process();check(state["tracks"][19]["signalChain"].toString()=="CQATFODBVKZG","duplicate order applies same canonical chain");
 check(!static_cast<bool>(request(R"({"operation":"signalChain","action":"preset","track":19,"preset":"Missing"})")["ok"]),"unknown preset rejected");process();check(p->inspectAudioThread(19).track.signalChain.text()=="CQATFODBVKZG","unknown preset preserves order");
 for(const char* invalid:{R"({"operation":"signalChain","action":"preset","track":19})",R"({"operation":"signalChain","action":"preset","track":19,"preset":123})",R"({"operation":"signalChain","action":"preset","track":19,"preset":null})",R"({"operation":"signalChain","action":"preset","track":19,"preset":"vocal air"})"}){
  check(!static_cast<bool>(request(invalid)["ok"]),"missing, non-string and non-exact factory names reject");check(snapshot()["tracks"][19]["signalChain"].toString()=="CQATFODBVKZG","malformed preset cannot mutate accepted intent");
 }
 check(request(R"({"operation":"signalChain","action":"preset","track":19,"preset":"Master Glue"})")["ok"],"Master Glue accepted");state=process();check(p->inspectAudioThread(19).track.signalChain.text()=="QCG","Master Glue is QCG");
 check(request(R"({"operation":"signalChain","action":"set","track":19,"order":" c q a c ! "})")["ok"],"expanded track chain normalized");
 juce::MemoryBlock saved;p->getStateInformation(saved); // Pending intent saved without an audio callback.
 state=process();check(state["tracks"][19]["signalChain"].toString()=="CQA"&&p->inspectAudioThread(19).track.signalChain.text()=="CQA","metadata and audio owner agree");
 check(state["tracks"][0]["signalChain"].toString()=="QCATFODBVKZG","track isolation");
 for(const char* bad:{R"({"operation":"signalChain","action":"set","track":20,"order":"Q"})",R"({"operation":"signalChain","action":"set","track":19,"order":123})",R"({"operation":"signalChain","action":"wat","track":19})"})check(!static_cast<bool>(request(bad)["ok"]),"malformed request rejected");
 check(request(R"({"operation":"signalChain","action":"reset","track":19})")["ok"],"reset accepted");process();
 // Pause audio while filling the real command FIFO with preset choices. A
 // rejected final choice must not leak into snapshots or immediately saved state.
 juce::String acceptedOrder;bool full=false;
 for(unsigned n=0;n<260;++n){const bool glue=(n%2)==0;const auto reply=request(glue?R"({"operation":"signalChain","action":"preset","track":19,"preset":"Master Glue"})":R"({"operation":"signalChain","action":"preset","track":19,"preset":"Vocal Air"})");if(!static_cast<bool>(reply["ok"])){check(reply["error"].toString().contains("queue is full"),"bounded preset rejection is the actual FIFO capacity");full=true;break;}acceptedOrder=glue?"QCG":"CQATFODBVKZG";}
 check(full&&!acceptedOrder.isEmpty(),"preset choices saturate the bounded FIFO");check(snapshot()["tracks"][19]["signalChain"].toString()==acceptedOrder,"queue-full preset keeps last accepted intent");
 juce::MemoryBlock pendingPreset;p->getStateInformation(pendingPreset);const auto pendingXml=p->getXmlFromBinary(pendingPreset.getData(),static_cast<int>(pendingPreset.getSize()));check(pendingXml!=nullptr,"pending preset serializes");const auto* pendingBank=pendingXml->getChildByName("LoopSignalChains");check(pendingBank&&pendingBank->getChildElement(19)->getStringAttribute("order")==acceptedOrder,"saved preset intent excludes rejected choice");
 for(unsigned n=0;n<8;++n)process();check(p->inspectAudioThread(19).track.signalChain.text()==acceptedOrder.toStdString(),"audio FIFO settles at last accepted preset");
 p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));snapshot();state=process();
 check(state["tracks"][19]["signalChain"].toString()=="CQA"&&p->inspectAudioThread(19).track.signalChain.text()=="CQA","versioned restore follows audio acknowledgement");
 auto load=[&](juce::XmlElement& xml){juce::MemoryBlock bytes;p->copyXmlToBinary(xml,bytes);p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));snapshot();return process();};
 for(unsigned corruption=0;corruption<5;++corruption){
  auto xml=p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));check(xml!=nullptr,"saved XML");auto* bank=xml->getChildByName("LoopSignalChains");check(bank!=nullptr,"versioned chain bank exists");
  if(corruption==0)bank->setAttribute("version",999);
  if(corruption==1)bank->getFirstChildElement()->setAttribute("order","CCQ");
  if(corruption==2)bank->getFirstChildElement()->setAttribute("track",19);
  if(corruption==3)bank->deleteAllChildElements();
  if(corruption==4)xml->addChildElement(new juce::XmlElement(*bank));
  state=load(*xml);check(state["tracks"][19]["signalChain"].toString()=="CQA"&&p->inspectAudioThread(19).track.signalChain.text()=="CQA","malformed bank preserves complete old state");
 }
 auto legacy=p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));legacy->removeChildElement(legacy->getChildByName("LoopSignalChains"),true);state=load(*legacy);check(state["tracks"][19]["signalChain"].toString()=="QCATFODBVKZG","legacy sessions default chain");
 p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));snapshot();process();
 for(double rate:{48000.,32000.,96000.}){p->prepareToPlay(rate,block);state=process();generation=static_cast<int>(state["generation"]);check(p->inspectAudioThread(19).track.signalChain.text()=="CQA","rate change retains native order");}
 check(request(R"({"operation":"loop","action":"clear","track":19})")["ok"],"DEL admitted");process();check(p->inspectAudioThread(19).track.signalChain==aion::SignalChain{},"DEL restores default");
 const auto root=juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory().getChildFile("chain-cli-"+juce::Uuid().toString());
 const auto chainCli=juce::File(AION_CHAIN_CLI_TEST);
 {aion::LocalCommandServer server([&](const juce::var& r){return p->request({r});},root);check(server.ready(),"CLI mailbox");
  // One dispatch loop owns both CLI children: JUCE does not reset its quit flag.
  const auto inputCli=chainCli.getSiblingFile("InputCliTests.py");
  const auto clientFile=chainCli.getParentDirectory().getParentDirectory().getChildFile("tools/aion.py");
  const auto runner=juce::String("import runpy,sys;chain,input,root,instance=sys.argv[1:5];"
      "sys.argv=[chain,root,instance];runpy.run_path(chain,run_name='__main__');"
      "sys.argv=[input,root,instance];runpy.run_path(input,run_name='__main__')");
  juce::ChildProcess cliChild,queueChild;
  check(cliChild.start(juce::StringArray{AION_CLI_PYTHON,"-c",runner,chainCli.getFullPathName(),
      inputCli.getFullPathName(),root.getFullPathName(),server.id()}),"external CLI");
  const auto deadline=juce::Time::getMillisecondCounterHiRes()+240000;
  enum class Stage{cli,queue,done} stage=Stage::cli;
  unsigned queued=0;juce::String acceptedTrim;
  struct Pump final:juce::Timer{std::function<void()> tick;void timerCallback()override{tick();}} pump;
  pump.tick=[&]{
   if(stage==Stage::cli){
    process();
    if(!cliChild.isRunning()){
     const auto output=cliChild.readAllProcessOutput();std::cout<<output;check(cliChild.getExitCode()==0,"CLI results");
     // A full native mixer queue rejects the edit without changing accepted intent.
     bool full=false;
     for(;queued<64;++queued){
      const auto reply=request(R"({"operation":"mixer","action":"set","inputId":0,"trim":0.25})");
      if(!static_cast<bool>(reply["ok"])){check(reply["error"].toString().contains("queue is full"),"mixer saturation is the bounded queue");full=true;break;}
     }
     check(full&&queued>0,"mixer queue saturated");
     acceptedTrim=snapshot()["mixer"]["inputs"][0]["trim"].toString();
     const auto raw=juce::String(R"({"operation":"mixer","action":"set","inputId":0,"trim":1.5,"generation":)")
         +juce::String(static_cast<int>(snapshot()["generation"]))+"}";
     check(queueChild.start(juce::StringArray{AION_CLI_PYTHON,clientFile.getFullPathName(),"--root",
         root.getFullPathName(),"--instance",server.id(),"request",raw}),"queue-full CLI starts");
     stage=Stage::queue;
    }
   }else if(stage==Stage::queue&&!queueChild.isRunning()){
    const auto output=queueChild.readAllProcessOutput();std::cout<<output;
    check(queueChild.getExitCode()==1,"queue-full CLI exit");
    check(output.contains("queue is full"),"queue-full rejection preserved");
    check(snapshot()["mixer"]["inputs"][0]["trim"].toString()==acceptedTrim,"rejected CLI edit left accepted mixer intent unchanged");
    for(unsigned n=0;n<queued+2;++n)process();
    check(snapshot()["mixer"]["inputs"][0]["trim"].toString()==acceptedTrim,"audio owner settled on accepted mixer intent");
    check(request(R"({"operation":"mixer","action":"set","inputId":0,"trim":1})")["ok"],"mixer recovers after drain");
    process();stage=Stage::done;
   }
   if(stage==Stage::done||juce::Time::getMillisecondCounterHiRes()>=deadline)
    juce::MessageManager::getInstance()->stopDispatchLoop();
  };
  pump.startTimer(3);juce::MessageManager::getInstance()->runDispatchLoop();pump.stopTimer();
  if(cliChild.isRunning())cliChild.kill();
  if(queueChild.isRunning())queueChild.kill();
  check(stage==Stage::done,"CLI stages completed");
 }check(root.deleteFile(),"empty fixture mailbox removed");
 check(operations==0,"zero processor callback allocation/free");std::cout<<"PASS production chain state/validation/legacy/clear/rates/CLI at "<<block<<'\n';
}
