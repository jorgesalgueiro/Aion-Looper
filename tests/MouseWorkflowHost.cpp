// Hardware-free host for real WebView mouse integration tests. Production
// processor, APVTS, IPC, editor and DSP are linked without modification.
#include "plugin/Processor.h"
#include "plugin/LocalCommandServer.h"
#include "RenderedOutputCapture.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <cmath>
#include <thread>
#include <cstdlib>

class MouseWorkflowHost final : public juce::JUCEApplication, private juce::Timer {
public:
    const juce::String getApplicationName() override { return "Aion mouse test host"; }
    const juce::String getApplicationVersion() override { return "1"; }
    void initialise(const juce::String& args) override {
        const bool nativePicker=args.trim().isEmpty()||args.contains("--native-picker");
        afxDecisionMode=args.contains("--afx-decision");
       #if JUCE_WINDOWS
        // This EXCLUDE_FROM_ALL fixture also supports an ordinary interactive
        // launch for OS-dialog tests. Production binaries never set this port.
        if(nativePicker)_putenv_s("WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS","--remote-debugging-address=127.0.0.1 --remote-debugging-port=9235 --disable-background-timer-throttling --disable-renderer-backgrounding");
       #endif
        blockSize = args.contains("128") ? 128 : 64;
        // Deterministic picker for the hardware-free integration fixture only.
        // All encoding, ownership, file writing and IPC remain production code.
        const auto exportDirectory=juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory().getChildFile("wav-export-"+juce::String(blockSize));
        (void)exportDirectory.createDirectory();pcmDirectory=exportDirectory;
        (void)pcmDirectory.getChildFile("midi-input.json").deleteFile();(void)pcmDirectory.getChildFile("midi-ack").deleteFile();
        (void)pcmDirectory.getChildFile("navigation-probe-start").deleteFile();(void)pcmDirectory.getChildFile("navigation-probe-stop").deleteFile();(void)pcmDirectory.getChildFile("navigation-evidence.json").deleteFile();
        (void)pcmDirectory.getChildFile("pcm-reset").deleteFile();(void)pcmDirectory.getChildFile("pcm-stop").deleteFile();writePcmEvidence();
        (void)pcmDirectory.getChildFile("visibility-command.json").deleteFile();(void)pcmDirectory.getChildFile("visibility-ack").deleteFile();
        for(const auto* name:{"state-save","state-load","state-save-ack","state-load-ack"})(void)pcmDirectory.getChildFile(name).deleteFile();
        for(const auto* name:{"load-picker.json","load-picker-ack","sampler-picker.json","sampler-picker-ack"})(void)pcmDirectory.getChildFile(name).deleteFile();
        (void)exportDirectory.getChildFile("project-ui.aionp").deleteFile();
        // D2b35 recent-project metadata is isolated to this fixture directory, so
        // the test never reads or writes the owner's real settings.
        (void)exportDirectory.getChildFile("project-recent.json").deleteFile();
        // D2b36: the fixed recovery archive is isolated to this fixture directory
        // so the test never reads or writes the owner's real app-data recovery.
        const auto recoveryDirectory=exportDirectory.getChildFile("recovery");
        (void)recoveryDirectory.deleteRecursively();
        AionProcessor::ExportDestination picker=[this,exportDirectory](const juce::String& filename,std::function<void(juce::File)> done){
            choices.push_back({exportDirectory,filename,std::move(done)});
        };
        (void)pcmDirectory.getChildFile("early-source-start").deleteFile();
        for(const auto* name:{"pause-after-finalizing","resume-audio","audio-paused","pause-after-bank","pause-after-bank-armed","bank-paused","step-bank-audio","pause-after-handoff","handoff-armed","handoff-paused","step-audio","step-paused"})(void)pcmDirectory.getChildFile(name).deleteFile();
        (void)pcmDirectory.getChildFile("input-channels").deleteFile();(void)pcmDirectory.getChildFile("input-channels-ack").deleteFile();
        (void)pcmDirectory.getChildFile("input-pulse").deleteFile();
        // Connected imported-effect acceptance: the rendered output of the real
        // production processor is copied by the audio thread into this fixed,
        // preallocated buffer. Nothing is allocated, freed or locked on audio;
        // the message thread turns a completed capture into a binary evidence
        // file afterwards. The product processor/DSP path is unchanged.
        for(const auto* name:{"output-capture-start","output-capture-stop","output-capture-started","output-capture-armed","output-capture-rejected.json","output-capture.json","output-capture.bin",
            "clip-float-request","clip-float.json","clip-float.bin"})
            (void)pcmDirectory.getChildFile(name).deleteFile();
        processor = std::make_unique<AionProcessor>(nativePicker?AionProcessor::ExportDestination{}:std::move(picker),
            AionProcessor::OutputLatencyReader{}, nullptr, nullptr,
            exportDirectory.getChildFile("project-recent.json"),recoveryDirectory);
        processor->setProjectSaveDestinationForTest([exportDirectory](const juce::String&,bool,std::function<void(juce::File)> done){
            done(exportDirectory.getChildFile("project-ui.aionp"));
        });
        // Same host-owned picker mechanism for the complete-performance .rpp
        // action. Only destination selection is substituted; native admission,
        // formatting and writing stay in the production processor.
        processor->setReaperExportDestinationForTest([this,exportDirectory](const juce::String& filename,std::function<void(juce::File)> done){
            choices.push_back({exportDirectory,filename,std::move(done)});
        });
        processor->setProjectOpenDestinationForTest([exportDirectory](const juce::String&,std::function<void(juce::File)> done){
            done(exportDirectory.getChildFile("project-ui.aionp"));
        });
        processor->setPlayConfigDetails(2, 2, 48000, blockSize);
        processor->prepareToPlay(48000, blockSize);
        // Owned external-CLI mailbox for the real editor tests. It is the SAME
        // LocalCommandServer -> AionProcessor::request route the product uses, on
        // this isolated root, so tools/aion.py can drive and read the exact
        // processor that renders the WebView. The endpoint file carries only the
        // root path and instance id; the token stays in the mailbox directory.
        const auto cliRoot=pcmDirectory.getChildFile("cli");
        (void)cliRoot.deleteRecursively();
        (void)pcmDirectory.getChildFile("cli-endpoint.json").deleteFile();
        cliServer=std::make_unique<aion::LocalCommandServer>([this](const juce::var& command){return processor->request({command});},cliRoot);
        if(cliServer->ready()){
            auto* endpoint=new juce::DynamicObject();juce::var endpointReply(endpoint);
            endpoint->setProperty("root",cliRoot.getFullPathName());
            endpoint->setProperty("instance",cliServer->id());
            (void)pcmDirectory.getChildFile("cli-endpoint.json").replaceWithText(juce::JSON::toString(endpointReply,true));
        }
        window = std::make_unique<Window>();
        if(args.contains("--steady-start")){window->setVisible(true);window->setVisible(false);} // Consume SW_HIDE before constructing a browser.
        window->setContentOwned(processor->createEditor(), true);
        window->centreWithSize(1200, 800);
        window->setVisible(true);
        // Consume Windows' initial SW_HIDE from a background launcher before
        // showing this interactive fixture. A hidden WebView throttles replies.
        if(!args.contains("--steady-start")){window->setVisible(false);window->setVisible(true);}
        running.store(true);
        audio = std::thread([this] {
            juce::AudioBuffer<float> buffer(2, blockSize);
            juce::MidiBuffer midi;
            midi.ensureSize(4096);
            std::uint64_t frame = 0;
            std::uint32_t seenRevision=0;bool heard=false;
            auto deadline = std::chrono::steady_clock::now();
            while (running.load()) {
                if(audioPauseRequested.load(std::memory_order_acquire)){
                    audioPaused.store(true,std::memory_order_release);
                    while(audioPauseRequested.load(std::memory_order_acquire)&&running.load())std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    audioPaused.store(false,std::memory_order_release);deadline=std::chrono::steady_clock::now();
                    if(!running.load())break;
                }
                const auto pulseDelaySamples=pulseMode.load(std::memory_order_acquire)?pulseDelay.load(std::memory_order_acquire):0;
                for (int i = 0; i < blockSize; ++i, ++frame) {
                    if(pulseMode.load(std::memory_order_acquire)){
                        const bool delayed=static_cast<unsigned>(i)<pulseDelaySamples;
                        const auto remaining=pulseRemaining.load(std::memory_order_acquire);
                        const bool active=!delayed&&i>=static_cast<int>(pulseDelaySamples)&&
                            static_cast<unsigned>(i-static_cast<int>(pulseDelaySamples))<remaining;
                        const float pulse=active?0.20f*std::sin(float(frame)*0.1308996939f):0.0f;
                        buffer.setSample(0, i, pulse);
                        buffer.setSample(1, i, pulse);
                    }else{
                        buffer.setSample(0, i, 0.25f * std::sin(float(frame % 48000) * 0.057595865f));
                        buffer.setSample(1, i, 0.17f * std::sin(float(frame % 48000) * 0.079848813f));
                    }
                }
                if(pulseMode.load(std::memory_order_acquire)){
                    const auto delay=pulseDelay.load(std::memory_order_acquire);
                    if(delay){
                        const auto next=delay>static_cast<unsigned>(blockSize)?delay-static_cast<unsigned>(blockSize):0;
                        pulseDelay.store(next,std::memory_order_release);
                        if(next==0)pulseRemaining.store(240,std::memory_order_release);
                    }else{
                        const auto remaining=pulseRemaining.load(std::memory_order_acquire);
                        pulseRemaining.store(remaining>static_cast<unsigned>(blockSize)?remaining-static_cast<unsigned>(blockSize):0,std::memory_order_release);
                    }
                }
                midi.clear();MidiPacket packet{};std::uint32_t midiSequence=0;
                for(unsigned n=0;n<256&&midiPackets.pop(packet);++n){midi.addEvent(packet.bytes.data(),packet.size,packet.offset);midiSequence=packet.sequence;}
                processor->processBlock(buffer, midi);
                const auto renderedClock=processor->inspectCallbackClockAudioThread();
                outputCapture.append(buffer.getReadPointer(0),buffer.getReadPointer(1),
                                     static_cast<std::size_t>(blockSize),renderedClock.beginFrame,renderedClock.generation,
                                     renderedClock.serial);
                // Focused D2b8.2a in-flight override observation. The audio owner
                // freezes itself on the exact callback whose real pre-C compressor
                // handoff satisfies the armed track/remaining condition. No product
                // DSP, timing or request path is changed; the test then admits the
                // replacement through the ordinary UI/CLI path while no sample
                // advances and steps real callbacks to observe the application.
                const int handoffTrack=handoffPauseTrack.load(std::memory_order_acquire);
                if(handoffTrack>=0){
                    const auto inspection=processor->inspectAudioThread(static_cast<unsigned>(handoffTrack));
                    const auto& transition=inspection.track.compressorTransitions[0];
                    if(transition.active&&transition.direction==1&&transition.remaining>0&&
                       transition.remaining<=handoffPauseRemaining.load(std::memory_order_acquire)){
                        handoffPauseFrame.store(inspection.frame,std::memory_order_release);
                        handoffPauseRequest.store(transition.request,std::memory_order_release);
                        handoffPauseRemainingAtFreeze.store(transition.remaining,std::memory_order_release);
                        handoffPauseStart.store(transition.startFrame,std::memory_order_release);
                        handoffPauseEnd.store(transition.endFrame,std::memory_order_release);
                        handoffPauseTrack.store(-1,std::memory_order_release);
                        audioPauseRequested.store(true,std::memory_order_release);
                    }
                }
                const int bankTrack=bankPauseTrack.load(std::memory_order_acquire);
                if(bankTrack>=0){
                    const auto inspected=processor->inspectAudioThread(static_cast<unsigned>(bankTrack));
                    if(!bankPauseArmed.load(std::memory_order_acquire)){
                        bankPauseBaseline.store(inspected.track.arpRequest,std::memory_order_relaxed);
                        bankPauseArmed.store(true,std::memory_order_release);
                    }else if(inspected.track.arpRequest!=bankPauseBaseline.load(std::memory_order_relaxed)){
                        bankPauseFrame.store(inspected.frame,std::memory_order_relaxed);
                        bankPauseRequest.store(inspected.track.arpRequest,std::memory_order_release);
                        bankPauseTrack.store(-1,std::memory_order_release);
                        audioPauseRequested.store(true,std::memory_order_release);
                    }
                }
                if(bankPauseStep.exchange(false,std::memory_order_acq_rel)){
                    const auto inspection=processor->inspectAudioThread();
                    bankPauseFrame.store(inspection.frame,std::memory_order_release);
                    genericStepFrame.store(inspection.frame,std::memory_order_release);
                    if(genericStepState.load(std::memory_order_acquire)==1)genericStepState.store(2,std::memory_order_release);
                    audioPauseRequested.store(true,std::memory_order_release);
                }
                if(pauseAfterFinalizing.load(std::memory_order_acquire)&&processor->inspectAudioThread().track.state==aion::LoopState::finalizing){
                    pauseAfterFinalizing.store(false,std::memory_order_release);audioPauseRequested.store(true,std::memory_order_release);
                }
                if(midiSequence)midiAcknowledged.store(midiSequence,std::memory_order_release);
                pcmClock.store(frame,std::memory_order_release);
                if(navigationActive.load(std::memory_order_acquire)){
                    const auto inspected=processor->inspectAudioThread();float peak=0;
                    for(int c=0;c<2;++c)for(int i=0;i<blockSize;++i)peak=std::max(peak,std::abs(buffer.getSample(c,i)));
                    (void)navigationEvidence.push({inspected.frame,inspected.track.length,inspected.track.waveformId,inspected.track.state,inspected.track.stuttering,peak});
                }
                if(pcmActive.load(std::memory_order_acquire)){
                const auto revision=pcmRevision.load(std::memory_order_acquire);
                if(revision!=seenRevision){seenRevision=revision;heard=false;pcmLastAudible.store(0,std::memory_order_release);(void)pcmEvidence.push({revision});}
                float peak=0;for(int c=0;c<2;++c)for(int i=0;i<blockSize;++i)peak=std::max(peak,std::abs(buffer.getSample(c,i)));
                if(peak>0.01f){
                    pcmLastAudible.store(frame,std::memory_order_release);
                    if(!heard){const auto inspected=processor->inspectAudioThread();
                        if(inspected.track.state==aion::LoopState::armed){heard=true;(void)pcmEvidence.push({revision,true,peak,inspected.masterPeak,inspected.countInFlash,inspected.frame,inspected.track.scheduledFrame});}
                    }
                }
                }
                deadline += std::chrono::nanoseconds(1000000000LL * blockSize / 48000);
                std::this_thread::sleep_until(deadline);
            }
        });
        startTimer(20);
    }
    void shutdown() override {
        stopTimer();choices.clear();
        cliServer.reset(); // Message-thread mailbox destroyed before its processor.
        running.store(false);
        if (audio.joinable()) audio.join();
        window.reset();
        processor->releaseResources();
        processor.reset();
    }
    void systemRequestedQuit() override { quit(); }
private:
    struct MidiPacket {std::array<juce::uint8,3> bytes{};int size=0,offset=0;std::uint32_t sequence=0;};
    aion::SpscQueue<MidiPacket,512> midiPackets;
    std::atomic<std::uint32_t> midiAcknowledged{0};
    std::uint32_t reportedMidi=0;
    // Test-only, fixed-size audio evidence; JSON/file work stays on the message thread.
    struct NavigationEvidence {std::uint64_t frame=0,length=0,waveformId=0;aion::LoopState state{};bool stuttering=false;float peak=0;};
    aion::SpscQueue<NavigationEvidence,8> navigationEvidence;
    std::atomic<bool> navigationActive{false};
    struct PcmEvidence {std::uint32_t epoch=0;bool heard=false;float peak=0,masterPeak=0;unsigned flash=0;std::uint64_t frame=0,deadline=0;};
    aion::SpscQueue<PcmEvidence,8> pcmEvidence; // Audio -> message; reset and first real cue only.
    PcmEvidence latestPcm{};
    std::atomic<std::uint32_t> pcmRevision{0};
    std::atomic<bool> pcmActive{false};
    std::atomic<std::uint64_t> pcmClock{0},pcmLastAudible{0};
    std::uint64_t reportedLastAudible=0;
    juce::File pcmDirectory;
    // Fixed rendered-output evidence storage. Eight seconds of stereo float32 is
    // allocated before the audio thread starts; capture never grows it.
    // Twelve seconds covers the longest connected preset sequences (rapid
    // full-preset overrides while a handoff is in flight) without changing the
    // production processor or its capture path.
    aion::test::RenderedOutputCapture outputCapture{48000*12};
    bool outputCaptureStartReported=false;
    int pendingClipFloatTrack=-1;
    std::uint32_t pendingClipFloatSerial=0;
    void writePcmEvidence(){
        auto* data=new juce::DynamicObject();juce::var report(data);
        data->setProperty("epoch",static_cast<juce::int64>(latestPcm.epoch));data->setProperty("heard",latestPcm.heard);
        data->setProperty("outputPeak",latestPcm.peak);data->setProperty("masterPeak",latestPcm.masterPeak);data->setProperty("countInFlash",static_cast<int>(latestPcm.flash));
        data->setProperty("frame",static_cast<juce::int64>(latestPcm.frame));data->setProperty("scheduledFrame",static_cast<juce::int64>(latestPcm.deadline));
        data->setProperty("currentFrame",static_cast<juce::int64>(pcmClock.load(std::memory_order_acquire)));data->setProperty("lastAudibleFrame",static_cast<juce::int64>(pcmLastAudible.load(std::memory_order_acquire)));
        (void)pcmDirectory.getChildFile("pcm-evidence.json").replaceWithText(juce::JSON::toString(report));
    }
    struct Choice {juce::File directory;juce::String filename;std::function<void(juce::File)> done;};
    std::vector<Choice> choices;
    void timerCallback() override {
        const auto visibility=pcmDirectory.getChildFile("visibility-command.json");
        if(visibility.existsAsFile()){
            const auto command=juce::JSON::parse(visibility.loadFileAsString());(void)visibility.deleteFile();
            const int id=static_cast<int>(command["id"]),delay=static_cast<int>(command["hiddenMs"]);
            if(id>0&&delay>=0&&delay<=2000){
                window->setVisible(false);
                const juce::Component::SafePointer<juce::Component> safe(window.get());const auto ack=pcmDirectory.getChildFile("visibility-ack");
                const auto show=[safe,ack,id]{if(safe){safe->setVisible(true);(void)ack.replaceWithText(juce::String(id));}};
                if(delay==0)show();else juce::Timer::callAfterDelay(delay,show);
            }
        }
        // Owned integration-test pause between callbacks, after an actual job
        // enters finalizing. The real UI/bridge remain live; no forged snapshots.
        const auto pauseSong=pcmDirectory.getChildFile("pause-audio"),pausedAck=pcmDirectory.getChildFile("audio-paused");
        const bool wantPause=pauseSong.existsAsFile();
        if(wantPause&&!hostPauseHeld){hostPauseHeld=true;audioPauseRequested.store(true,std::memory_order_release);}
        else if(!wantPause&&hostPauseHeld){hostPauseHeld=false;audioPauseRequested.store(false,std::memory_order_release);}
        if(audioPaused.load(std::memory_order_acquire)){if(!pausedAck.existsAsFile())(void)pausedAck.replaceWithText("1");}else (void)pausedAck.deleteFile();
        const auto armPause=pcmDirectory.getChildFile("pause-after-finalizing");
        if(armPause.existsAsFile()){(void)armPause.deleteFile();(void)pcmDirectory.getChildFile("audio-paused").deleteFile();pauseAfterFinalizing.store(true,std::memory_order_release);}
        const auto armBank=pcmDirectory.getChildFile("pause-after-bank");
        if(armBank.existsAsFile()){
            const auto words=juce::StringArray::fromTokens(armBank.loadFileAsString()," ","");
            (void)armBank.deleteFile();
            if(words.size()==1){const int track=words[0].getIntValue();
                if(track>=0&&track<20){bankPauseRequest.store(0,std::memory_order_release);
                    bankPauseArmed.store(false,std::memory_order_release);
                    bankPauseTrack.store(track,std::memory_order_release);}}
        }
        // Stable acknowledgements: replacing an unchanged marker every timer
        // tick briefly removes it on Windows and races the reader's existence
        // checks. Only publish a new marker when its evidence changes.
        const auto bankArmed=pcmDirectory.getChildFile("pause-after-bank-armed");
        if(bankPauseArmed.load(std::memory_order_acquire)&&!bankArmed.existsAsFile())
            (void)bankArmed.replaceWithText("1");
        if(audioPaused.load(std::memory_order_acquire)&&bankPauseRequest.load(std::memory_order_acquire)){
            const auto bankEvidence=pcmDirectory.getChildFile("bank-paused");
            const auto text=juce::String(bankPauseRequest.load())+" "+juce::String(static_cast<juce::int64>(bankPauseFrame.load()));
            if(bankEvidence.loadFileAsString()!=text)(void)bankEvidence.replaceWithText(text);
        }
        const auto armPulse=pcmDirectory.getChildFile("input-pulse");
        if(armPulse.existsAsFile()){(void)armPulse.deleteFile();pulseMode.store(true,std::memory_order_release);pulseDelay.store(24576,std::memory_order_release);pulseRemaining.store(0,std::memory_order_release);}
        const auto stepBank=pcmDirectory.getChildFile("step-bank-audio");
        if(stepBank.existsAsFile()){
            (void)stepBank.deleteFile();(void)pcmDirectory.getChildFile("audio-paused").deleteFile();
            bankPauseStep.store(true,std::memory_order_release);audioPauseRequested.store(false,std::memory_order_release);
        }
        // Focused in-flight override control. Arming is acknowledged before the
        // caller admits the first preset, so the audio thread cannot miss the
        // intended handoff. A step resumes exactly one real callback and freezes
        // again; its audio-owned end frame is published for the caller's boundary.
        const auto armHandoff=pcmDirectory.getChildFile("pause-after-handoff");
        if(armHandoff.existsAsFile()){
            const auto words=juce::StringArray::fromTokens(armHandoff.loadFileAsString()," ","");
            (void)armHandoff.deleteFile();
            if(words.size()==2){
                const int track=words[0].getIntValue();
                const auto remaining=static_cast<unsigned>(words[1].getIntValue());
                if(track>=0&&track<static_cast<int>(aion::LoopBank::trackCount)&&remaining>0){
                    handoffPauseRequest.store(0,std::memory_order_release);
                    handoffPauseRemaining.store(remaining,std::memory_order_release);
                    handoffPauseTrack.store(track,std::memory_order_release);
                    (void)pcmDirectory.getChildFile("handoff-armed").replaceWithText(
                        juce::String(track)+" "+juce::String(static_cast<juce::int64>(remaining)));
                }
            }
        }
        const auto stepAudio=pcmDirectory.getChildFile("step-audio");
        if(stepAudio.existsAsFile()){
            (void)stepAudio.deleteFile();
            (void)pcmDirectory.getChildFile("step-paused").deleteFile();
            genericStepState.store(1,std::memory_order_release);
            bankPauseStep.store(true,std::memory_order_release);
            audioPauseRequested.store(false,std::memory_order_release);
        }
        if(genericStepState.load(std::memory_order_acquire)==2&&audioPaused.load(std::memory_order_acquire)){
            (void)pcmDirectory.getChildFile("step-paused").replaceWithText(
                juce::String(static_cast<juce::int64>(genericStepFrame.load(std::memory_order_acquire))));
            genericStepState.store(0,std::memory_order_release);
        }
        if(handoffPauseRequest.load(std::memory_order_acquire)!=0&&audioPaused.load(std::memory_order_acquire)){
            const auto handoffFrame=handoffPauseFrame.load(std::memory_order_acquire);
            if(handoffFrame!=reportedHandoffPauseFrame){
                reportedHandoffPauseFrame=handoffFrame;
                (void)pcmDirectory.getChildFile("handoff-paused").replaceWithText(
                    juce::String(static_cast<juce::int64>(handoffPauseRequest.load()))+" "+
                    juce::String(static_cast<juce::int64>(handoffFrame))+" "+
                    juce::String(static_cast<juce::int64>(handoffPauseRemainingAtFreeze.load()))+" "+
                    juce::String(static_cast<juce::int64>(handoffPauseStart.load()))+" "+
                    juce::String(static_cast<juce::int64>(handoffPauseEnd.load())));
            }
        }
        const auto resume=pcmDirectory.getChildFile("resume-audio");
        if(resume.existsAsFile()){(void)resume.deleteFile();audioPauseRequested.store(false,std::memory_order_release);(void)pcmDirectory.getChildFile("audio-paused").deleteFile();}
        else if(audioPauseRequested.load(std::memory_order_acquire)&&audioPaused.load(std::memory_order_acquire)){
            if(!pausedAck.existsAsFile())(void)pausedAck.replaceWithText("1");
        }
        else (void)pcmDirectory.getChildFile("audio-paused").deleteFile();
        // Test-only bus routing, changed solely on the message thread after an
        // audio-owner pause handshake. No production RPC/parameter is added.
        const auto inputs=pcmDirectory.getChildFile("input-channels");
        if(pendingInputChannels<0&&inputs.existsAsFile()){
            const auto text=inputs.loadFileAsString().trim();(void)inputs.deleteFile();
            if(text=="0"||text=="2"){pendingInputChannels=text.getIntValue();audioPauseRequested.store(true,std::memory_order_release);}
        }
        if(pendingInputChannels>=0&&audioPaused.load(std::memory_order_acquire)){
            processor->setPlayConfigDetails(pendingInputChannels,2,48000,blockSize);
            (void)pcmDirectory.getChildFile("input-channels-ack").replaceWithText(juce::String(pendingInputChannels));
            pendingInputChannels=-1;audioPauseRequested.store(false,std::memory_order_release);
        }
        // Test-host-only audio reconfigure on the production prepare path. The
        // audio thread is paused first, exactly like the input-channel fixture.
        const auto reconfigure=pcmDirectory.getChildFile("reconfigure");
        if(pendingReconfigure<0&&reconfigure.existsAsFile()){
            const auto text=reconfigure.loadFileAsString().trim();(void)reconfigure.deleteFile();
            if(text=="1"){pendingReconfigure=1;audioPauseRequested.store(true,std::memory_order_release);}
        }
        if(pendingReconfigure>0&&audioPaused.load(std::memory_order_acquire)){
            processor->prepareToPlay(48000,blockSize);
            (void)pcmDirectory.getChildFile("reconfigure-ack").replaceWithText("1");
            pendingReconfigure=-1;audioPauseRequested.store(false,std::memory_order_release);
        }
        // Test-host IO only: exercise an early callback through the production
        // message-thread adapter without adding a public/debug RPC operation.
        const auto early=pcmDirectory.getChildFile("early-source-start");
        if(early.existsAsFile()){(void)early.deleteFile();(void)processor->requestQueuedMeterGraphMessageThread(0);}

        const auto startNavigation=pcmDirectory.getChildFile("navigation-probe-start");if(startNavigation.existsAsFile()){(void)startNavigation.deleteFile();navigationActive.store(true,std::memory_order_release);}
        const auto stopNavigation=pcmDirectory.getChildFile("navigation-probe-stop");if(stopNavigation.existsAsFile()){(void)stopNavigation.deleteFile();navigationActive.store(false,std::memory_order_release);}
        NavigationEvidence navigation{},nextNavigation{};bool navigationChanged=false;
        while(navigationEvidence.pop(nextNavigation)){navigation=nextNavigation;navigationChanged=true;}
        if(navigationChanged){auto* data=new juce::DynamicObject();juce::var report(data);
            data->setProperty("frame",static_cast<juce::int64>(navigation.frame));data->setProperty("length",static_cast<juce::int64>(navigation.length));data->setProperty("waveformId",static_cast<juce::int64>(navigation.waveformId));
            data->setProperty("testRun",juce::SystemStats::getEnvironmentVariable("AION_MOUSE_TEST_RUN",{}));
            data->setProperty("playing",navigation.state==aion::LoopState::playing);data->setProperty("stuttering",navigation.stuttering);data->setProperty("outputPeak",navigation.peak);
            (void)pcmDirectory.getChildFile("navigation-evidence.json").replaceWithText(juce::JSON::toString(report));
        }
        const auto injection=pcmDirectory.getChildFile("midi-input.json");
        if(injection.existsAsFile()){
            const auto data=juce::JSON::parse(injection);(void)injection.deleteFile();
            const auto sequence=static_cast<std::uint32_t>(static_cast<int>(data.getProperty("id",0)));
            const auto messages=data.getProperty("messages",{});
            if(const auto* array=messages.getArray();array&&array->size()<=256)for(const auto& value:*array){
                const auto* message=value.getArray();if(!message||message->size()!=5)continue;
                MidiPacket packet{};packet.sequence=sequence;packet.size=static_cast<int>((*message)[3]);packet.offset=static_cast<int>((*message)[4]);
                if(packet.size<1||packet.size>3||packet.offset<0||packet.offset>=blockSize)continue;
                for(int i=0;i<3;++i)packet.bytes[static_cast<unsigned>(i)]=static_cast<juce::uint8>(static_cast<int>((*message)[i]));
                (void)midiPackets.push(packet);
            }
        }
        // Test-host-only D2.4 injection: seed one completed picker selection on
        // the SAME production processor/editor, so the real WebView presents the
        // native chain-letter decision. No production RPC or product state is
        // added; the file hook exists only in this EXCLUDE_FROM_ALL fixture.
        const auto afxDecision=pcmDirectory.getChildFile("afx-decision-command.json");
        if(afxDecisionMode&&afxDecision.existsAsFile()){
            const auto data=juce::JSON::parse(afxDecision.loadFileAsString());(void)afxDecision.deleteFile();
            const auto path=data.getProperty("path",{}).toString();
            const auto token=processor->beginAfxChooserForTest(false);
            if(token){processor->completeAfxChooserForTest(token,path);
                (void)pcmDirectory.getChildFile("afx-decision-ack").replaceWithText("1");}
            else (void)pcmDirectory.getChildFile("afx-decision-ack").replaceWithText("0");
        }
        // Test-host-only destination injection for the real LOAD click: the
        // production chooser completion/admission and worker still run unchanged.
        const auto loadPicker=pcmDirectory.getChildFile("load-picker.json");
        if(loadPicker.existsAsFile()){
            const auto data=juce::JSON::parse(loadPicker.loadFileAsString());(void)loadPicker.deleteFile();
            processor->setLoadPickerPathForTest(data.getProperty("path",{}).toString());
            (void)pcmDirectory.getChildFile("load-picker-ack").replaceWithText("1");
        }
        // Test-host-only destination injection for a real sampler LOAD click: the
        // production picker completion and native WAV decoder still run unchanged.
        const auto samplerPicker=pcmDirectory.getChildFile("sampler-picker.json");
        if(samplerPicker.existsAsFile()){
            const auto data=juce::JSON::parse(samplerPicker.loadFileAsString());(void)samplerPicker.deleteFile();
            processor->setSamplerPickerPathForTest(data.getProperty("path",{}).toString());
            (void)pcmDirectory.getChildFile("sampler-picker-ack").replaceWithText("1");
        }
        // Test-only exact committed float reference. The production WAV export
        // route is unchanged; this uses the same pinned worker ownership and is
        // only reachable through this EXCLUDE_FROM_ALL fixture.
        const auto clipFloatRequest=pcmDirectory.getChildFile("clip-float-request");
        if(pendingClipFloatTrack<0&&clipFloatRequest.existsAsFile()){
            const auto data=juce::JSON::parse(clipFloatRequest.loadFileAsString());(void)clipFloatRequest.deleteFile();
            const int track=static_cast<int>(data.getProperty("track",-1));
            const auto serial=static_cast<std::uint32_t>(static_cast<juce::int64>(data.getProperty("serial",0)));
            if(track>=0&&track<static_cast<int>(aion::LoopBank::trackCount)&&serial>0){
                for(const auto* name:{"clip-float.json","clip-float.bin"})
                    (void)pcmDirectory.getChildFile(name).deleteFile();
                if(processor->exportClipFloatForTest(static_cast<unsigned>(track))){
                    pendingClipFloatTrack=track;pendingClipFloatSerial=serial;
                }else{
                    auto* rejection=new juce::DynamicObject();juce::var value(rejection);
                    rejection->setProperty("serial",static_cast<juce::int64>(serial));
                    rejection->setProperty("rejected","busy");
                    (void)pcmDirectory.getChildFile("clip-float.json").replaceWithText(juce::JSON::toString(value));
                }
            }
        }
        if(pendingClipFloatTrack>=0){
            aion::WavExport out;
            if(processor->takeClipFloatForTest(static_cast<unsigned>(pendingClipFloatTrack),out)){
                const auto frames=out.floatLeft.size();
                juce::MemoryBlock block(frames*2*sizeof(float),true);
                auto* target=static_cast<float*>(block.getData());
                for(std::size_t i=0;i<frames;++i){target[i]=out.floatLeft[i];target[frames+i]=out.floatRight[i];}
                const bool wrote=frames>0&&pcmDirectory.getChildFile("clip-float.bin").replaceWithData(block.getData(),block.getSize());
                auto* data=new juce::DynamicObject();juce::var report(data);
                data->setProperty("serial",static_cast<juce::int64>(pendingClipFloatSerial));
                data->setProperty("track",pendingClipFloatTrack);
                data->setProperty("frames",static_cast<juce::int64>(frames));
                data->setProperty("sampleRate",out.sampleRate);
                data->setProperty("waveformId",static_cast<juce::int64>(out.waveformId));
                data->setProperty("generation",static_cast<juce::int64>(out.generation));
                data->setProperty("bytes",static_cast<juce::int64>(block.getSize()));
                data->setProperty("wrote",wrote);
                if(!frames)data->setProperty("rejected","stale_or_failed");
                (void)pcmDirectory.getChildFile("clip-float.json").replaceWithText(juce::JSON::toString(report));
                pendingClipFloatTrack=-1;
            }
        }
        // Rendered-output capture control and publication. Only the audio thread
        // fills the fixed buffer; file I/O and JSON construction stay here.
        const auto captureStart=pcmDirectory.getChildFile("output-capture-start");
        if(captureStart.existsAsFile()){
            const auto text=captureStart.loadFileAsString().trim();(void)captureStart.deleteFile();
            const auto number=text.getLargeIntValue();
            const bool valid=text.length()<=10&&text.containsOnly("0123456789")&&number>0&&number<=4294967295LL;
            const auto serial=valid?static_cast<std::uint32_t>(number):0;
            if(valid&&outputCapture.requestStart(serial)){
                outputCaptureStartReported=false;
                for(const auto* name:{"output-capture-started","output-capture-armed","output-capture-rejected.json","output-capture.json","output-capture.bin"})
                    (void)pcmDirectory.getChildFile(name).deleteFile();
                // Handshake for boundary tests that must step exactly one real
                // callback while audio is frozen: admission is confirmed before
                // the step, so the first appended callback is the intended one.
                (void)pcmDirectory.getChildFile("output-capture-armed").replaceWithText(juce::String(static_cast<juce::int64>(serial)));
            }else{
                auto* data=new juce::DynamicObject();juce::var rejection(data);
                data->setProperty("serial",static_cast<juce::int64>(serial));
                data->setProperty("reason",valid?"busy":"invalid_serial");
                (void)pcmDirectory.getChildFile("output-capture-rejected.json").replaceWithText(juce::JSON::toString(rejection));
            }
        }
        const auto captureStop=pcmDirectory.getChildFile("output-capture-stop");
        if(captureStop.existsAsFile()){(void)captureStop.deleteFile();outputCapture.requestStop();}
        if(const auto started=outputCapture.started();started&&!outputCaptureStartReported){
            outputCaptureStartReported=true;
            (void)pcmDirectory.getChildFile("output-capture-started").replaceWithText(
                juce::String(static_cast<juce::int64>(started->frame))+"\n"+
                juce::String(static_cast<juce::int64>(started->serial))+"\n"+
                juce::String(static_cast<juce::int64>(started->callbackSerial)));
        }
        if(const auto completed=outputCapture.completed()){
            const auto samples=outputCapture.data();
            const auto bytes=samples.size_bytes();
            const bool wrote=bytes>0&&pcmDirectory.getChildFile("output-capture.bin").replaceWithData(samples.data(),bytes);
            auto* data=new juce::DynamicObject();juce::var report(data);
            data->setProperty("serial",static_cast<juce::int64>(completed->start.serial));
            data->setProperty("testRun",juce::SystemStats::getEnvironmentVariable("AION_MOUSE_TEST_RUN",{}));
            data->setProperty("startFrame",static_cast<juce::int64>(completed->start.frame));
            data->setProperty("generation",static_cast<int>(completed->start.generation));
            data->setProperty("frames",static_cast<juce::int64>(completed->frames));
            data->setProperty("blockSize",blockSize);
            data->setProperty("sampleRate",48000);
            data->setProperty("channels",2);
            data->setProperty("bytes",static_cast<juce::int64>(bytes));
            data->setProperty("truncated",completed->truncated);
            data->setProperty("discontinuous",completed->discontinuous);
            data->setProperty("wrote",wrote);
            (void)pcmDirectory.getChildFile("output-capture.json").replaceWithText(juce::JSON::toString(report));
            (void)outputCapture.release(); // Files are finished before audio may reuse storage.
        }
        const auto acknowledged=midiAcknowledged.load(std::memory_order_acquire);
        if(acknowledged!=reportedMidi){reportedMidi=acknowledged;(void)pcmDirectory.getChildFile("midi-ack").replaceWithText(juce::String(acknowledged));}
        // Test-host-only state round trip for GUI restore acceptance. It calls the
        // production get/setStateInformation; no RPC or product surface is added.
        const auto stateSave=pcmDirectory.getChildFile("state-save");
        if(stateSave.existsAsFile()){
            const auto id=stateSave.loadFileAsString().trim().getLargeIntValue();(void)stateSave.deleteFile();
            if(id>0){juce::MemoryBlock state;processor->getStateInformation(state);
                const auto file=pcmDirectory.getChildFile("state-saved-"+juce::String(id)+".bin");
                if(file.replaceWithData(state.getData(),state.getSize()))
                    (void)pcmDirectory.getChildFile("state-save-ack").replaceWithText(juce::String(id));
            }
        }
        const auto stateLoad=pcmDirectory.getChildFile("state-load");
        if(stateLoad.existsAsFile()){
            const auto id=stateLoad.loadFileAsString().trim().getLargeIntValue();(void)stateLoad.deleteFile();
            const auto file=pcmDirectory.getChildFile("state-saved-"+juce::String(id)+".bin");
            if(id>0&&file.existsAsFile()){
                juce::MemoryBlock state;
                if(file.loadFileAsData(state)){
                    processor->setStateInformation(state.getData(),static_cast<int>(state.getSize()));
                    (void)pcmDirectory.getChildFile("state-load-ack").replaceWithText(juce::String(id));
                }
            }
        }
        const auto reset=pcmDirectory.getChildFile("pcm-reset");if(reset.existsAsFile()){(void)reset.deleteFile();pcmRevision.fetch_add(1,std::memory_order_release);pcmActive.store(true,std::memory_order_release);}
        const auto stop=pcmDirectory.getChildFile("pcm-stop");if(stop.existsAsFile()){(void)stop.deleteFile();pcmActive.store(false,std::memory_order_release);}
        bool changed=false;PcmEvidence evidence;while(pcmEvidence.pop(evidence)){latestPcm=evidence;changed=true;}
        const auto audible=pcmLastAudible.load(std::memory_order_acquire);if(audible!=reportedLastAudible){reportedLastAudible=audible;changed=true;}if(changed)writePcmEvidence();
        for(std::size_t i=0;i<choices.size();){
            auto& choice=choices[i];const auto marker=choice.directory.getChildFile(choice.filename+".choose");
            if(!marker.existsAsFile()){++i;continue;}
            // The fixture's ordinary marker selects the suggested file name.
            // The word "cancel" reproduces the native picker's empty result
            // without adding any product branch.
            const bool cancelled=marker.loadFileAsString().trim().equalsIgnoreCase("cancel");
            (void)marker.deleteFile();auto completed=std::move(choice);choices.erase(choices.begin()+static_cast<std::ptrdiff_t>(i));
            completed.done(cancelled?juce::File{}:(completed.filename.startsWith("Cancel_")?juce::File{}:(completed.filename.startsWith("Fail_")?completed.directory.getChildFile("missing-directory"):completed.directory).getChildFile(completed.filename)));
        }
    }
    struct Window : juce::DocumentWindow {
        Window() : DocumentWindow("Aion mouse test (synthetic audio, no device)", juce::Colours::black, allButtons) { setUsingNativeTitleBar(true); }
        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    };
    int blockSize = 64;
    bool afxDecisionMode = false;
    std::atomic<bool> bankPauseArmed{false},bankPauseStep{false};
    std::atomic<int> bankPauseTrack{-1};
    std::atomic<std::uint32_t> bankPauseBaseline{0},bankPauseRequest{0};
    std::atomic<std::uint64_t> bankPauseFrame{0};
    // Focused in-flight override evidence. Every value below is produced by the
    // audio owner (or armed once by the message owner) and never forged from a
    // wall clock; the caller correlates them with the production snapshot.
    std::atomic<int> handoffPauseTrack{-1};
    std::atomic<unsigned> handoffPauseRemaining{0},handoffPauseRemainingAtFreeze{0};
    std::atomic<std::uint32_t> handoffPauseRequest{0};
    std::atomic<std::uint64_t> handoffPauseFrame{0},handoffPauseStart{0},handoffPauseEnd{0};
    std::atomic<int> genericStepState{0}; // 0 idle, 1 requested, 2 completed by audio.
    std::atomic<std::uint64_t> genericStepFrame{0};
    std::uint64_t reportedHandoffPauseFrame=0;
    std::atomic<bool> running{false},audioPauseRequested{false},audioPaused{false},pauseAfterFinalizing{false};
    // Test-only one-shot pulse input for delay/repeat observation. The marker is
    // armed on the message thread; the audio callback only decrements fixed state.
    std::atomic<bool> pulseMode{false};
    std::atomic<unsigned> pulseRemaining{0};
    std::atomic<unsigned> pulseDelay{0};
    bool hostPauseHeld=false;
    int pendingInputChannels=-1;
    int pendingReconfigure = -1;
    std::thread audio;
    std::unique_ptr<AionProcessor> processor;
    std::unique_ptr<aion::LocalCommandServer> cliServer;
    std::unique_ptr<Window> window;
};
START_JUCE_APPLICATION(MouseWorkflowHost)
JUCE_MAIN_FUNCTION_DEFINITION
