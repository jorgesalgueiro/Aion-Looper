// SPDX-License-Identifier: AGPL-3.0-only
// D2b28 persistence S1: native save-only .aionp archive. This unit is embedded
// in an existing production-processor test target because the CMake source list
// is owner-protected. It exercises the shared GUI/CLI save admission, the S0
// coherent snapshot, the bounded archive writer and failure/overwrite policy.
#ifndef AION_PROJECT_SAVE_TESTS_EMBEDDED
#include "plugin/Processor.h"
#include "plugin/LocalCommandServer.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <vector>
#endif
#ifndef AION_CLI_PYTHON
#define AION_CLI_PYTHON "python"
#endif
namespace {
std::string projectAfxDocument(std::string_view name,std::string_view code,double gain,double pan){
    const auto number=[](double value){char buffer[32]{};std::snprintf(buffer,sizeof buffer,"%.6g",value);return std::string(buffer);};
    return "{\"name\":\""+std::string(name)+"\",\"code\":\""+std::string(code)
        +"\",\"nativeBackend\":\"aion.afx.stereo-gain.v1\",\"processorName\":\"AfxStereoGainProcessor\""
        +",\"parameters\":[{\"name\":\"gain\",\"defaultValue\":"+number(gain)+",\"min\":0,\"max\":2}"
        +",{\"name\":\"pan\",\"defaultValue\":"+number(pan)+",\"min\":-1,\"max\":1}]}";
}
std::vector<std::uint8_t> readArchiveEntry(juce::ZipFile& archive,const juce::String& path){
    const auto* entry=archive.getEntry(path);
    loadCheck(entry!=nullptr,("archive entry present: "+path).toRawUTF8());
    std::unique_ptr<juce::InputStream> stream(archive.createStreamForEntry(*entry));
    loadCheck(stream!=nullptr,("archive entry stream: "+path).toRawUTF8());
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(entry->uncompressedSize));
    const auto read=stream->read(bytes.data(),static_cast<int>(bytes.size()));
    loadCheck(read==static_cast<int>(bytes.size()),("archive entry read: "+path).toRawUTF8());
    return bytes;
}
std::uint32_t read32(const std::vector<std::uint8_t>& bytes,std::size_t offset){
    return static_cast<std::uint32_t>(bytes[offset])|(static_cast<std::uint32_t>(bytes[offset+1])<<8)
        |(static_cast<std::uint32_t>(bytes[offset+2])<<16)|(static_cast<std::uint32_t>(bytes[offset+3])<<24);
}
std::uint16_t read16(const std::vector<std::uint8_t>& bytes,std::size_t offset){
    return static_cast<std::uint16_t>(bytes[offset]|(bytes[offset+1]<<8));
}
void inspectArchiveWithExternalPython(const juce::File& archive){
    auto script=juce::File(juce::String(__FILE__)).getSiblingFile("ProjectSaveCliTests.py");
    if(!script.existsAsFile())script=juce::File::getCurrentWorkingDirectory().getChildFile("tests/ProjectSaveCliTests.py");
    loadCheck(script.existsAsFile(),"ProjectSaveCliTests.py present");
    juce::ChildProcess child;
    loadCheck(child.start(juce::StringArray{AION_CLI_PYTHON,script.getFullPathName(),
        archive.getFullPathName()}),"external project archive inspector starts");
    const auto deadline=juce::Time::getMillisecondCounterHiRes()+30000;
    while(child.isRunning()&&juce::Time::getMillisecondCounterHiRes()<deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if(child.isRunning())child.kill();
    const auto output=child.readAllProcessOutput();
    if(child.getExitCode()!=0)std::cerr<<output.toRawUTF8()<<'\n';
    loadCheck(child.getExitCode()==0,"independent archive/hash inspection");
}
} // namespace
int projectSaveProcessorTests(int block){
    loadCheck(block==64||block==128,"project save 64/128 only");
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-project-save-"+juce::Uuid().toString());
    loadCheck(root.createDirectory().wasOk(),"project fixture directory");
    auto p=std::make_unique<AionProcessor>();
    p->setPlayConfigDetails(2,2,48000,block);p->prepareToPlay(48000,block);
    juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;midi.ensureSize(2048);
    auto snapshot=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto pump=[&]{
        audio.clear();const auto before=operations;watching=true;p->processBlock(audio,midi);watching=false;
        loadCheck(operations==before,"project save zero callback allocation/free");
        return snapshot();
    };
    auto send=[&](juce::var request){
        auto* value=request.getDynamicObject();loadCheck(value!=nullptr,"request object");
        if(!value->hasProperty("generation"))value->setProperty("generation",snapshot()["generation"]);
        if(!value->hasProperty("expiresAt"))
            value->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({request});
    };
    auto waitFor=[&](auto predicate,const char* why){
        for(unsigned n=0;n<8000;++n){auto state=pump();if(predicate(state))return state;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        const auto last=snapshot();
        std::cerr<<why<<" projectSaveState='"<<last["projectSaveState"].toString().toRawUTF8()
            <<"' status='"<<last["projectSaveStatus"].toString().toRawUTF8()<<'\n';
        loadCheck(false,why);return last;
    };
    auto load=[&](unsigned track,const juce::File& file,const char* why){
        auto state=pump();
        auto reply=send(object({{"operation","loadLoop"},{"track",static_cast<int>(track)},
            {"path",file.getFullPathName()},{"clearEpoch",state["tracks"][track]["clearEpoch"]}}));
        loadCheck(reply["ok"]&&reply["queued"],why);
        return waitFor([&](const juce::var& value){
            return !static_cast<bool>(value["loadBusy"])&&static_cast<int>(value["tracks"][track]["length"])>0;
        },why);
    };
    auto waitSave=[&](const juce::var& reply,const char* why){
        const auto wanted=static_cast<int>(reply["requestId"]);
        return waitFor([&](const juce::var& value){
            return static_cast<int>(value["projectSaveRequest"])==wanted
                &&!static_cast<bool>(value["projectSaveBusy"]);
        },why);
    };
    auto saveTo=[&](const juce::File& target,bool overwrite,const juce::String& name){
        auto state=snapshot();
        return send(object({{"operation","project"},{"action","save"},{"path",target.getFullPathName()},
            {"overwrite",overwrite},{"projectName",name},{"generation",state["generation"]}}));
    };
    loadCheck(pump()["audioReady"],"project test audio prepared");
    const juce::File monoFile=root.getChildFile("mono.wav");
    const juce::File stereoFile=root.getChildFile("stereo.wav");
    const std::vector<std::int16_t> monoSamples{-32768,-1,0,1,32767};
    const std::vector<std::int16_t> stereoSamples{-32768,-32767,-12345,12345,-1,0,1,32767,
        1111,-2222,3333,-4444,5555,-6666,7777,-8888};
    writeFile(monoFile,wav(1,48000,monoSamples));
    writeFile(stereoFile,wav(2,48000,stereoSamples));
    load(0,monoFile,"mono fixture loads");
    load(1,stereoFile,"stereo fixture loads");
    const juce::String monoName=juce::String::fromUTF8("Bajo \xC3\x91" "and\xC3\xBA");
    const juce::String stereoName=juce::String::fromUTF8("Bater\xC3\xAD" "a \xF0\x9F\x8E\xB5");
    const juce::String projectName=juce::String::fromUTF8("Proyecto \xC3\x91" "and\xC3\xBA \xF0\x9F\x8E\xB5");
    loadCheck(send(object({{"operation","renameLoop"},{"track",0},{"name",monoName}}))["ok"],"mono rename");
    loadCheck(send(object({{"operation","renameLoop"},{"track",1},{"name",stereoName}}))["ok"],"stereo rename");
    loadCheck(send(object({{"operation","loop"},{"track",0},{"action","volume"},{"value",0.25}}))["ok"],"mono volume");
    loadCheck(send(object({{"operation","loop"},{"track",0},{"action","pan"},{"value",7}}))["ok"],"mono pan");
    loadCheck(send(object({{"operation","loop"},{"track",0},{"action","feedback"},{"value",0.4}}))["ok"],"mono feedback");
    loadCheck(send(object({{"operation","loop"},{"track",0},{"action","mute"},{"value",1}}))["ok"],"mono mute");
    loadCheck(send(object({{"operation","loop"},{"track",0},{"action","reverse"},{"value",1}}))["ok"],"mono reverse");
    loadCheck(send(object({{"operation","loop"},{"track",1},{"action","volume"},{"value",1.5}}))["ok"],"stereo volume");
    loadCheck(send(object({{"operation","loop"},{"track",1},{"action","pan"},{"value",2}}))["ok"],"stereo pan");
    loadCheck(send(object({{"operation","loop"},{"track",1},{"action","feedback"},{"value",0.9}}))["ok"],"stereo feedback");
    loadCheck(send(object({{"operation","equalizer"},{"track",0},{"action","set"},{"values",juce::JSON::parse(R"({"p1Gain":3})")}}))["ok"],"equalizer state");
    auto afx=juce::JSON::parse(R"({"operation":"afx","action":"import"})");
    afx.getDynamicObject()->setProperty("document",juce::String(projectAfxDocument("Gain","E",0.8,-0.3)));
    afx.getDynamicObject()->setProperty("letter",juce::String("E"));
    auto afxReply=send(afx);
    loadCheck(afxReply["ok"]&&afxReply["afxStatus"].toString()=="queued","AFX import queued");
    waitFor([](const juce::var& state){return static_cast<int>(state["afxCount"])==1;}, "AFX import commits");
    loadCheck(send(object({{"operation","midiConfig"},{"action","eqTrack"},{"track",3}}))["ok"],"MIDI control state");
    loadCheck(send(object({{"operation","setParameter"},{"id","masterGain"},{"value",1.25}}))["ok"],"global master state");
    loadCheck(send(object({{"operation","setParameter"},{"id","syncBpm"},{"value",97}}))["ok"],"global tempo state");
    auto state=waitFor([](const juce::var& value){
        return std::abs(static_cast<double>(value["tracks"][0]["equalizer"]["values"]["p1Gain"])-3.0)<1e-6;
    },"equalizer commits");

    const juce::File target=root.getChildFile("session.aionp");
    auto reply=saveTo(target,false,projectName);
    loadCheck(reply["ok"]&&reply["queued"],"project save admitted");
    state=waitSave(reply,"project save completes");
    loadCheck(state["projectSaveState"].toString()=="saved",("project save state "+state["projectSaveStatus"].toString()).toRawUTF8());
    loadCheck(target.existsAsFile()&&target.getSize()>0,"project archive exists");
    juce::ZipFile archive(target);
    loadCheck(archive.getNumEntries()>=4,"archive has manifest/state/two WAVs");
    const auto manifestBytes=readArchiveEntry(archive,"manifest.json");
    const auto manifest=juce::JSON::parse(juce::String::fromUTF8(
        reinterpret_cast<const char*>(manifestBytes.data()),static_cast<int>(manifestBytes.size())));
    loadCheck(manifest["format"].toString()=="aion-project","manifest format");
    loadCheck(static_cast<int>(manifest["formatVersion"])==1,"manifest version");
    loadCheck(static_cast<int>(manifest["sampleRate"])==48000,"manifest sample rate");
    loadCheck(manifest["projectName"].toString()==projectName,"manifest Unicode project name");
    loadCheck(manifest["tracks"].size()==static_cast<int>(aion::LoopBank::trackCount),"manifest exactly 20 tracks");
    for(int id=0;id<static_cast<int>(aion::LoopBank::trackCount);++id)
        loadCheck(static_cast<int>(manifest["tracks"][id]["id"])==id,"manifest ordered track IDs");
    loadCheck(manifest["tracks"][0]["name"].toString()==monoName,"manifest mono Unicode name");
    loadCheck(manifest["tracks"][1]["name"].toString()==stereoName,"manifest stereo Unicode name");
    loadCheck(std::abs(static_cast<double>(manifest["tracks"][0]["volume"])-0.25)<1e-6,"manifest mono volume");
    loadCheck(static_cast<bool>(manifest["tracks"][0]["muted"]),"manifest mono mute");
    loadCheck(static_cast<bool>(manifest["tracks"][0]["reverse"]),"manifest mono reverse");
    loadCheck(std::abs(static_cast<double>(manifest["tracks"][1]["feedback"])-0.9)<1e-6,"manifest stereo feedback");
    loadCheck(manifest["tracks"][0].getDynamicObject()->hasProperty("audio")
        &&manifest["tracks"][1].getDynamicObject()->hasProperty("audio"),"manifest audio entries");
    loadCheck(!manifest["tracks"][2].getDynamicObject()->hasProperty("audio"),"empty track has no audio entry");
    const auto stateBytes=readArchiveEntry(archive,"state.bin");
    loadCheck(stateBytes.size()>0&&stateBytes.size()<=1024u*1024u,"state block bounded");
    loadCheck(p->getXmlFromBinary(stateBytes.data(),static_cast<int>(stateBytes.size()))!=nullptr,"state block parses as native XML");
    const auto wav0=readArchiveEntry(archive,"audio/loop-00.wav");
    const auto wav1=readArchiveEntry(archive,"audio/loop-01.wav");
    loadCheck(std::string(reinterpret_cast<const char*>(wav0.data()),4)=="RIFF","mono WAV RIFF");
    loadCheck(read16(wav0,20)==3&&read16(wav0,22)==1&&read32(wav0,24)==48000&&read16(wav0,34)==32,
        "mono float32 channel/rate/bits");
    loadCheck(read32(wav0,52)==static_cast<std::uint32_t>(monoSamples.size()*4),"mono WAV exact data length");
    loadCheck(read16(wav1,20)==3&&read16(wav1,22)==2,"stereo WAV format/channels");
    loadCheck(read32(wav1,52)==static_cast<std::uint32_t>(stereoSamples.size()*4),"stereo WAV exact byte length");
    loadCheck(std::bit_cast<std::uint32_t>(static_cast<float>(monoSamples[0]/32768.0f))==read32(wav0,56),
        "mono WAV preserves stored float bits");
    loadCheck(std::bit_cast<std::uint32_t>(static_cast<float>(stereoSamples[1]/32768.0f))==read32(wav1,60),
        "stereo WAV preserves stored float bits");
    inspectArchiveWithExternalPython(target);
    // Actual external CLI: a real LocalCommandServer plus tools/aion.py project
    // save. The child process is the product CLI, not a direct request replay.
    {
        const auto cliRoot=root.getChildFile("cli");loadCheck(cliRoot.createDirectory().wasOk(),"project CLI root");
        auto cliScript=juce::File(juce::String(__FILE__)).getParentDirectory().getParentDirectory()
            .getChildFile("tools").getChildFile("aion.py");
        if(!cliScript.existsAsFile())
            cliScript=juce::File::getCurrentWorkingDirectory().getChildFile("tools/aion.py");
        loadCheck(cliScript.existsAsFile(),"tools/aion.py present");
        const auto cliTarget=root.getChildFile("cli-save.aionp");
        aion::LocalCommandServer server([&](const juce::var& value){return p->request({value});},cliRoot);
        loadCheck(server.ready(),"project CLI server");
        juce::ChildProcess child;
        loadCheck(child.start(juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
            "--root",cliRoot.getFullPathName(),"--instance",server.id(),
            "project","save","--path",cliTarget.getFullPathName(),"--name","CLI Project"}),
            "external project save CLI starts");
        const auto deadline=juce::Time::getMillisecondCounterHiRes()+30000;
        struct Pump final:juce::Timer{std::function<void()> tick;void timerCallback()override{tick();}} timer;
        timer.tick=[&]{pump();if(!child.isRunning()||juce::Time::getMillisecondCounterHiRes()>deadline)
            juce::MessageManager::getInstance()->stopDispatchLoop();};
        timer.startTimer(3);juce::MessageManager::getInstance()->runDispatchLoop();timer.stopTimer();
        if(child.isRunning())child.kill();
        const auto output=child.readAllProcessOutput();
        if(child.getExitCode()!=0)std::cerr<<output.toRawUTF8()<<'\n';
        loadCheck(child.getExitCode()==0,"external project save CLI acceptance");
        loadCheck(cliTarget.existsAsFile(),"external CLI created the archive");
        inspectArchiveWithExternalPython(cliTarget);
    }

    // Native state parser round-trip: the exact state block still restores the
    // global/MIDI/AFX values through the ordinary host-state entry.
    {
        AionProcessor restored;
        restored.setPlayConfigDetails(2,2,48000,block);restored.prepareToPlay(48000,block);
        restored.setStateInformation(stateBytes.data(),static_cast<int>(stateBytes.size()));
        juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;
        auto restoredState=juce::var{};
        for(unsigned n=0;n<4000;++n){
            restoredState=restored.request({juce::JSON::parse(R"({"operation":"snapshot"})")});
            if(static_cast<int>(restoredState["afxCount"])==1)break;
            restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(std::abs(static_cast<double>(restoredState["masterGain"])-1.25)<1e-6,"state round-trip master");
        loadCheck(static_cast<int>(restoredState["midi"]["eqTrack"])==3,"state round-trip MIDI config");
        loadCheck(static_cast<int>(restoredState["afxCount"])==1,"state round-trip AFX registry");
    }

    // In-flight FX intent is not adopted yet: a save must refuse rather than
    // combine the new message cache with the old audio state.
    loadCheck(send(object({{"operation","equalizer"},{"track",1},{"action","set"},
        {"values",juce::JSON::parse(R"({"p2Gain":1.5})")}}))["ok"],"pending EQ accepted");
    auto pendingSave=saveTo(root.getChildFile("pending.aionp"),false,"Pending");
    loadCheck(!pendingSave["ok"]&&pendingSave["error"].toString().contains("awaiting"),
        "save refuses an unconsumed FX edit");
    waitFor([](const juce::var& value){
        return std::abs(static_cast<double>(value["tracks"][1]["equalizer"]["values"]["p2Gain"])-1.5)<1e-6;
    },"pending EQ commits");

    // Overwrite policy and injected failures preserve the previous target.
    juce::MemoryBlock original;loadCheck(target.loadFileAsData(original),"read original archive bytes");
    // Cancel before the first audio capture: discarding its receipt must not
    // strand the save transaction in its capturing state.
    const auto cancelledCapture=root.getChildFile("cancel-before-capture.aionp");
    auto cancelledReply=saveTo(cancelledCapture,false,"Cancel before capture");
    loadCheck(cancelledReply["ok"],"capture cancellation save admitted");
    p->cancelProjectSave();
    bool captureCancelTerminal=false;
    for(unsigned n=0;n<200;++n){
        const auto cancelledState=pump();
        if(!static_cast<bool>(cancelledState["projectSaveBusy"])){captureCancelTerminal=true;break;}
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    loadCheck(captureCancelTerminal,"cancel before audio capture reaches terminal status");
    loadCheck(!cancelledCapture.exists(),"cancel before capture creates no archive");

    // A ready-but-unconsumed terminal snapshot is this transaction's receipt.
    // Cancellation must consume it and release S0, not discard it and strand the
    // state machine.
    const auto readyTarget=root.getChildFile("ready-cancel.aionp");
    auto readyReply=saveTo(readyTarget,false,"Ready cancel");
    loadCheck(readyReply["ok"],"ready-receipt cancellation save admitted");
    for(unsigned n=0;n<4000&&!p->projectSnapshotReadyForTest();++n){
        audio.clear();p->processBlock(audio,midi);std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    loadCheck(p->projectSnapshotReadyForTest(),"ready snapshot result reached");
    p->cancelProjectSave();
    state=waitSave(readyReply,"ready-receipt cancellation terminal");
    loadCheck(state["projectSaveState"].toString()=="cancelled","ready receipt cancellation is terminal");
    loadCheck(!readyTarget.exists(),"ready receipt cancellation creates no archive");

    // Cancellation while validation is paused must bypass the test pause and
    // settle, leaving S0 idle for a fresh save.
    const auto pauseCancelTarget=root.getChildFile("pause-cancel.aionp");
    p->pauseProjectSaveValidationForTest(true);
    reply=saveTo(pauseCancelTarget,false,"Paused cancel");
    loadCheck(reply["ok"],"paused cancellation save admitted");
    for(unsigned n=0;n<4000&&!p->projectSaveValidationPausedForTest();++n){pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(p->projectSaveValidationPausedForTest(),"validation pause reached before cancel");
    p->cancelProjectSave();
    state=waitSave(reply,"paused cancellation terminal");
    loadCheck(state["projectSaveState"].toString()=="cancelled","paused validation cancel is terminal");
    loadCheck(!pauseCancelTarget.exists(),"paused validation cancel creates no archive");
    p->pauseProjectSaveValidationForTest(false);

    auto refused=saveTo(target,false,"Refused");
    loadCheck(!refused["ok"],"existing target without overwrite is refused");
    juce::MemoryBlock unchanged;target.loadFileAsData(unchanged);
    loadCheck(unchanged==original,"refused overwrite leaves bytes untouched");
    p->injectProjectSaveFailureForTest(AionProcessor::ProjectSaveInjectedFailure::write);
    reply=saveTo(target,true,"Injected write");
    state=waitSave(reply,"injected write terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","injected write fails clearly");
    unchanged.reset();target.loadFileAsData(unchanged);
    loadCheck(unchanged==original,"injected write leaves previous target identical");
    p->injectProjectSaveFailureForTest(AionProcessor::ProjectSaveInjectedFailure::encode);
    reply=saveTo(target,true,"Injected encode");
    state=waitSave(reply,"injected encode terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","injected encode fails clearly");
    unchanged.reset();target.loadFileAsData(unchanged);
    loadCheck(unchanged==original,"injected encode leaves previous target identical");
    p->injectProjectSaveFailureForTest(AionProcessor::ProjectSaveInjectedFailure::outOfMemory);
    reply=saveTo(target,true,"Injected OOM");
    state=waitSave(reply,"injected OOM terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","injected OOM fails clearly");
    unchanged.reset();target.loadFileAsData(unchanged);
    loadCheck(unchanged==original,"injected OOM leaves previous target identical");
    p->injectProjectSaveFailureForTest(AionProcessor::ProjectSaveInjectedFailure::rename);
    reply=saveTo(target,true,"Injected rename");
    state=waitSave(reply,"injected rename terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","injected rename fails clearly");
    unchanged.reset();target.loadFileAsData(unchanged);
    loadCheck(unchanged==original,"injected rename leaves previous target identical");
    reply=saveTo(target,true,"Retry success");
    state=waitSave(reply,"retry after injected failure succeeds");
    loadCheck(state["projectSaveState"].toString()=="saved","retry writes the archive");
    unchanged.reset();target.loadFileAsData(unchanged);
    loadCheck(unchanged!=original,"retry replaced the target");
    const auto failedDirectoryEntries=root.findChildFiles(juce::File::findFiles,false,"*");
    for(const auto& file:failedDirectoryEntries)
        loadCheck(!file.getFileName().startsWith("session.aionp")||file==target,
            "failed save removed its sibling temporary");

    // No-replace TOCTOU: hold after the archive is written to its temporary but
    // before the commit point, create the destination externally, then release.
    // The newly created destination must survive byte-for-byte and the temporary
    // must be removed; an explicitly authorized save can then recover.
    const juce::File commitRace=root.getChildFile("commit-race.aionp");
    loadCheck(!commitRace.exists(),"commit-race destination starts absent");
    p->holdProjectSaveCommitForTest(true);
    reply=saveTo(commitRace,false,"Commit race");
    loadCheck(reply["ok"],"commit-race save admitted");
    for(unsigned n=0;n<4000&&!p->projectSaveCommitHeldForTest();++n){pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(p->projectSaveCommitHeldForTest(),"post-write pre-commit hold reached");
    juce::MemoryBlock sentinel;sentinel.append("external destination",20);
    loadCheck(commitRace.replaceWithData(sentinel.getData(),sentinel.getSize()),
        "external destination created during save");
    p->holdProjectSaveCommitForTest(false);
    state=waitSave(reply,"commit-race refusal terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","no-replace commit refuses an external destination");
    juce::MemoryBlock onDisk;loadCheck(commitRace.loadFileAsData(onDisk),"external destination readable");
    loadCheck(onDisk==sentinel,"no-replace refusal keeps external destination bytes identical");
    for(const auto& file:root.findChildFiles(juce::File::findFiles,false,"commit-race_temp*"))
        loadCheck(false,("no-replace refusal left temporary "+file.getFileName()).toRawUTF8());
    reply=saveTo(commitRace,true,"Commit race recovered");
    state=waitSave(reply,"authorized recovery after refusal terminal");
    loadCheck(state["projectSaveState"].toString()=="saved","authorized overwrite recovers after refusal");
    juce::ZipFile recoveredArchive(commitRace);
    loadCheck(recoveredArchive.getNumEntries()>=4,"recovered archive is complete");

    // Cancellation before the commit point aborts and removes the temporary.
    const juce::File cancelCommit=root.getChildFile("cancel-commit.aionp");
    p->holdProjectSaveCommitForTest(true);
    reply=saveTo(cancelCommit,false,"Cancel commit");
    loadCheck(reply["ok"],"pre-commit cancellation save admitted");
    for(unsigned n=0;n<4000&&!p->projectSaveCommitHeldForTest();++n){pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(p->projectSaveCommitHeldForTest(),"pre-commit cancellation hold reached");
    p->cancelProjectSave();
    p->holdProjectSaveCommitForTest(false);
    state=waitSave(reply,"pre-commit cancellation terminal");
    loadCheck(state["projectSaveState"].toString()=="cancelled","pre-commit cancellation settles as cancelled");
    loadCheck(!cancelCommit.exists(),"pre-commit cancellation creates no archive");
    for(const auto& file:root.findChildFiles(juce::File::findFiles,false,"cancel-commit_temp*"))
        loadCheck(false,("pre-commit cancellation left temporary "+file.getFileName()).toRawUTF8());

    // Cancellation after the commit point cannot undo successful publication.
    const juce::File publishedCommit=root.getChildFile("published-commit.aionp");
    p->holdProjectSavePublicationForTest(true);
    reply=saveTo(publishedCommit,false,"Published commit");
    loadCheck(reply["ok"],"post-commit cancellation save admitted");
    for(unsigned n=0;n<4000&&!p->projectSavePublicationHeldForTest();++n){pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(p->projectSavePublicationHeldForTest(),"post-publication hold reached");
    p->cancelProjectSave();
    p->holdProjectSavePublicationForTest(false);
    state=waitSave(reply,"post-commit cancellation terminal");
    loadCheck(state["projectSaveState"].toString()=="saved","late cancellation cannot undo committed archive");
    juce::ZipFile publishedArchive(publishedCommit);
    loadCheck(publishedArchive.getNumEntries()>=4,"post-commit cancellation leaves a complete archive");

    // Chooser cancel then selected chooser write.
    const juce::File chooserTarget=root.getChildFile("chosen.aionp");
    p->setProjectSaveDestinationForTest([](const juce::String&,bool,std::function<void(juce::File)> choose){
        choose(juce::File{});
    });
    auto chooser=send(object({{"operation","project"},{"action","save"},{"projectName","Chooser"}}));
    loadCheck(chooser["ok"],"chooser save admitted");
    state=waitFor([](const juce::var& value){
        return !static_cast<bool>(value["projectSaveBusy"])
            &&value["projectSaveState"].toString()=="cancelled";
    },"chooser cancel terminal");
    loadCheck(state["projectSaveState"].toString()=="cancelled","chooser cancel is cancelled");
    loadCheck(!chooserTarget.existsAsFile(),"chooser cancel creates no file");
    // Closing the editor before a selection retires the token; a late completion
    // from that dialog must not create a file or touch a newer save.
    const juce::File lateTarget=root.getChildFile("late.aionp");
    auto lateCallback=std::make_shared<std::function<void(juce::File)>>();
    p->setProjectSaveDestinationForTest([lateCallback](const juce::String&,bool,std::function<void(juce::File)> choose){
        *lateCallback=std::move(choose);
    });
    auto lateReply=send(object({{"operation","project"},{"action","save"},{"projectName","Late"}}));
    loadCheck(lateReply["ok"]&&*lateCallback,"late chooser opened");
    p->cancelProjectSaveChooser();
    state=waitFor([](const juce::var& value){
        return !static_cast<bool>(value["projectSaveBusy"])
            &&value["projectSaveState"].toString()=="cancelled";
    },"editor-close chooser cancel terminal");
    (*lateCallback)(lateTarget);
    state=pump();
    loadCheck(!lateTarget.existsAsFile(),"late chooser completion creates no file");
    p->setProjectSaveDestinationForTest([chooserTarget](const juce::String&,bool,std::function<void(juce::File)> choose){
        choose(chooserTarget);
    });
    chooser=send(object({{"operation","project"},{"action","save"},{"projectName","Chooser selected"}}));
    loadCheck(chooser["ok"],"selected chooser save admitted");
    state=waitFor([](const juce::var& value){
        return !static_cast<bool>(value["projectSaveBusy"])
            &&value["projectSaveState"].toString()=="saved";
    },"selected chooser write terminal");
    loadCheck(state["projectSaveState"].toString()=="saved","selected chooser writes");
    loadCheck(chooserTarget.existsAsFile(),"selected chooser file exists");

    // Coherence fence: a rename after audio capture is rejected, never a hybrid.
    p->setProjectSaveDestinationForTest({});
    const juce::File raced=root.getChildFile("raced.aionp");
    p->pauseProjectSaveValidationForTest(true);
    reply=saveTo(raced,false,"Race");
    loadCheck(reply["ok"],"race save admitted");
    for(unsigned n=0;n<4000&&!p->projectSaveValidationPausedForTest();++n){pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(p->projectSaveValidationPausedForTest(),"race validation paused");
    loadCheck(send(object({{"operation","renameLoop"},{"track",0},{"name","Changed after capture"}}))["ok"],"race rename accepted");
    p->pauseProjectSaveValidationForTest(false);
    state=waitFor([&](const juce::var& value){
        return static_cast<int>(value["projectSaveRequest"])==static_cast<int>(reply["requestId"])
            &&!static_cast<bool>(value["projectSaveBusy"]);
    },"race save terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","rename after capture rejects the save");
    loadCheck(!raced.existsAsFile(),"rejected hybrid creates no archive");

    // STOP ALL/DEL/re-prepare while the worker owns the already-copied snapshot:
    // the archive still completes from the immutable snapshot.
    p->holdProjectSaveWorkerForTest(true);
    const juce::File held=root.getChildFile("held.aionp");
    reply=saveTo(held,false,"Held");
    loadCheck(reply["ok"],"held save admitted");
    for(unsigned n=0;n<4000&&!p->projectSaveWorkerHeldForTest();++n){pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(p->projectSaveWorkerHeldForTest(),"worker hold reached");
    loadCheck(send(object({{"operation","loop"},{"track",0},{"action","stopAll"}}))["ok"],"STOP ALL during save");
    loadCheck(send(object({{"operation","loop"},{"track",1},{"action","clear"}}))["ok"],"DEL during save");
    p->prepareToPlay(44100,block);
    p->holdProjectSaveWorkerForTest(false);
    state=waitSave(reply,"held save completes after re-prepare");
    loadCheck(state["projectSaveState"].toString()=="saved","snapshot survives STOP ALL/DEL/re-prepare");
    loadCheck(held.existsAsFile(),"held archive exists");
    {
        juce::ZipFile heldArchive(held);
        loadCheck(heldArchive.getNumEntries()>=4,"held archive remains complete");
        const auto heldManifest=readArchiveEntry(heldArchive,"manifest.json");
        loadCheck(heldManifest.size()>0,"held archive manifest readable");
    }

    // A reconfigure during capture retires that generation's S0 request. The
    // save reaches one terminal failure with its own request identity, leaves no
    // archive, releases the ready receipt for the next save, and recovers.
    const juce::File reconfigured=root.getChildFile("reconfigured.aionp");
    reply=saveTo(reconfigured,false,"Reconfigure");
    loadCheck(reply["ok"],"reconfigure-during-capture save admitted");
    p->prepareToPlay(44100,block);
    state=waitSave(reply,"reconfigure-during-capture terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","reconfigure fails the capture transaction clearly");
    loadCheck(!reconfigured.exists(),"reconfigured capture creates no archive");
    reply=saveTo(reconfigured,false,"After reconfigure");
    state=waitSave(reply,"fresh save after reconfigure succeeds");
    loadCheck(state["projectSaveState"].toString()=="saved","fresh save after reconfigure recovered");
    juce::ZipFile configuredArchive(reconfigured);
    loadCheck(configuredArchive.getNumEntries()>=2,"fresh archive after reconfigure is complete");
    loadCheck(readArchiveEntry(configuredArchive,"manifest.json").size()>0,
        "fresh archive after reconfigure has a manifest");

    std::cout<<"PASS project save "<<block<<": coherent 20-track manifest/state/float32 WAVs, Unicode names, controls/FX/AFX/MIDI/global, exact bytes, overwrite/failure/cancel/chooser/race, STOP ALL/DEL/re-prepare, zero callback allocation\n";
    root.deleteRecursively();
    return 0;
}
