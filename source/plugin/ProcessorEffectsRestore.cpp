// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/Processor.h"
bool AionProcessor::serviceEffectsRestore(){
    // Called only by the message owner, with midiSettingsMutex held. Host state
    // setters publish FX intent/cancellation under that mutex, never a second FX
    // request producer. The original settings owner is the sole Arp receipt consumer.
    for(unsigned n=0;n<8&&engine.popView(latest);++n){} // Bounded Timer service also owns closed-editor Arp edits/clears.
    serviceDusk();
    serviceZigZ();
    serviceGriz();
    // The file-defined registry is its own bounded transaction. It must commit
    // before any restored chain that names its letters can be admitted.
    serviceAfx();
    // An idle snapshot/Timer service must not briefly close these audio gates:
    // concurrent real MIDI can arrive between the disable and re-enable stores.
    // State setters already suspend before publishing intent; preserve that
    // suspension here only while ownership really is pending or failed.
    const bool pending=effectsRestore.active||eqRestorePending||compressorRestorePending||chainRestorePending||arpRestorePending||driveRestorePending||delayRestorePending||reverbRestorePending||duskRestorePending||zigZRestorePending||grizRestorePending||!meterPrepared()||latest.generation!=engine.generation();
    if(pending||duskRestoreFailed)engine.enableDuskMidi(false);
    if(pending||zigZRestoreFailed)engine.enableZigZMidi(false);
    if(pending||grizRestoreFailed)engine.enableGrizMidi(false);
    bool retainedDelayFailure=false;
    if(delayRestoreFailed){bool pending=false;
        for(unsigned id=0;id<delaySettings.size();++id){retainedDelayFailure|=delaySettings[id]!=delayOwner.track(id)->committed;pending|=delayOwner.track(id)->pending;}
        if(!retainedDelayFailure&&!pending)delayRestoreFailed=false;
    }
    delayOwner.suspendMidi(retainedDelayFailure||effectsRestore.active||eqRestorePending||compressorRestorePending||chainRestorePending||arpRestorePending||driveRestorePending||delayRestorePending||zigZRestorePending||grizRestorePending);
    const auto retainedReverbFailure=[&]{
        if(!reverbRestoreFailed)return false;
        bool differs=false,pending=false;
        for(unsigned id=0;id<reverbSettings.size();++id){differs|=reverbSettings[id]!=reverbOwner.track(id)->committed;pending|=reverbOwner.track(id)->pending;}
        if(!differs&&!pending)reverbRestoreFailed=false;
        return differs;
    };
    reverbOwner.suspendMidi(retainedReverbFailure()||effectsRestore.active||eqRestorePending||compressorRestorePending||chainRestorePending||arpRestorePending||driveRestorePending||delayRestorePending||reverbRestorePending||zigZRestorePending||grizRestorePending);
    // The sole Arp receipt consumer runs first so the pending single-track preset
    // can publish its exact member originals before Delay/Reverb consume a newer
    // member receipt. Maintenance is still retired before a new FX restore can
    // own the bank receipt.
    arpOwner.service(latest);
    // Capture this admission's exact matched completion before tempo maintenance
    // (serviceArpTempo(true) later in this same service) or any newer shared-bank
    // request can take ownership of the single-track bank receipt.
    latchFullPresetReceipt();
    serviceArpTempo(false);
    (void)syncFullPresetMemberBase();
    serviceDelay();
    serviceReverb();
    if(!arpOwner.bound()){
        // A changed-rate prepare resets graphs; a same-rate prepare can retain
        // them. Choose only confirmed originals or known reset defaults, never
        // reconstruct original precision/preset metadata from render floats.
        if(latest.generation!=engine.generation())return false;
        aion::ArpSettingsOwner::Bank known{};
        for(unsigned id=0;id<known.size();++id){const auto& old=arpOwner.track(id)->committed;aion::ArpRenderSettings render;
            if(aion::compileArpSettings(old.controls,old.bpm,old.seed,render)&&render==latest.tracks[id].arp)known[id]=old;
        }
        if(!arpOwner.bind(latest,known))return false;
    }
    if(effectsRestore.active){
        if(!effectsRestore.completed){
            if(arpOwner.restoring())return false;
            const auto result=arpOwner.restoreReceipt();
            if(result.requestId!=effectsRestore.request||result.generation!=effectsRestore.generation)return false;
            effectsRestore.terminal=result;effectsRestore.completed=true;
        }
        const auto& result=effectsRestore.terminal;
        if(result.generation!=engine.generation()){effectsRestore={};}
        else {
            // A closed consumer may still have old snapshots at the same sample
            // frame. Fence with the producing callback serial, not global IDs.
            if(latest.generation!=result.generation||latest.callbackClock.serial<result.callbackSerial)return false;
            if(result.status==aion::ArpPreparationStatus::ready){
                if(effectsRestore.includesDusks){
                    if(!result.includesDusks)return false;
                    for(unsigned id=0;id<duskSettings.size();++id)
                        if(result.clearEpochs[id]!=effectsRestore.duskEpochs[id]||result.duskSettingsRevisions[id]!=effectsRestore.duskRevisions[id]+1)return false;
                }
                if(effectsRestore.includesZigZs){
                    if(!result.includesZigZs)return false;
                    for(unsigned id=0;id<zigZSettings.size();++id)
                        if(result.clearEpochs[id]!=effectsRestore.zigZEpochs[id]||result.zigZSettingsRevisions[id]!=effectsRestore.zigZRevisions[id]+1)return false;
                }
                if(effectsRestore.includesGrizs){
                    if(!result.includesGrizs)return false;
                    for(unsigned id=0;id<grizSettings.size();++id)
                        if(result.clearEpochs[id]!=effectsRestore.grizEpochs[id]||result.grizSettingsRevisions[id]!=effectsRestore.grizRevisions[id]+1)return false;
                }
                if(!delayOwner.acceptEffectsRestore(latest,effectsRestore.delays,result,effectsRestore.delayEpochs,effectsRestore.delayRevisions))return false;
                if(effectsRestore.includesReverbs&&!reverbOwner.acceptEffectsRestore(latest,effectsRestore.reverbs,result,effectsRestore.reverbEpochs,effectsRestore.reverbRevisions))return false;
            }
            if(effectsRestore.intent==effectsIntent){
                // A clear admitted after this load is ordered before the joint bank
                // receipt. Keep the newer intent so the next service submits the
                // cleared candidate, rather than latching a terminal B failure.
                bool newerReverbClear=false;
                if(effectsRestore.includesReverbs)for(unsigned id=0;id<reverbSettings.size();++id)
                    if(reverbOwner.track(id)->clearEpoch>effectsRestore.reverbEpochs[id]){newerReverbClear=true;break;}
                bool newerDuskClear=false;
                if(effectsRestore.includesDusks)for(unsigned id=0;id<duskSettings.size();++id)
                    newerDuskClear|=latest.tracks[id].clearEpoch>effectsRestore.duskEpochs[id];
                bool newerZigZClear=false;
                if(effectsRestore.includesZigZs)for(unsigned id=0;id<zigZSettings.size();++id)
                    newerZigZClear|=latest.tracks[id].clearEpoch>effectsRestore.zigZEpochs[id];
                bool newerGrizClear=false;
                if(effectsRestore.includesGrizs)for(unsigned id=0;id<grizSettings.size();++id)
                    newerGrizClear|=latest.tracks[id].clearEpoch>effectsRestore.grizEpochs[id];
                const bool clearRace=result.status==aion::ArpPreparationStatus::cancelled&&(newerReverbClear||newerDuskClear||newerZigZClear||newerGrizClear);
                const bool retainReverb=effectsRestore.retainReverbOnFailure&&(result.status==aion::ArpPreparationStatus::failed||result.status==aion::ArpPreparationStatus::busy||clearRace);
                for(unsigned i=0;i<eqSettings.size();++i){
                    eqSettings[i]=latest.tracks[i].equalizer;compressorSettings[i]=latest.tracks[i].compressor;chainSettings[i]=latest.tracks[i].signalChain;
                    driveSettings[i]=latest.tracks[i].drives;
                    arpSettings[i]=arpOwner.track(i)->committed;
                    const bool retain=effectsRestore.retainDelayOnFailure&&(result.status==aion::ArpPreparationStatus::failed||result.status==aion::ArpPreparationStatus::busy);
                    if(!retain&&!pendingDelayClears[i].request)delaySettings[i]=delayOwner.track(i)->committed;
                    if(effectsRestore.includesReverbs&&!retainReverb&&!pendingReverbClears[i].request)reverbSettings[i]=reverbOwner.track(i)->committed;
                    if(effectsRestore.includesDusks&&result.status==aion::ArpPreparationStatus::ready&&!duskPending[i].request){duskSettings[i]=latest.tracks[i].dusk;duskAccepted[i]=true;}
                    if(effectsRestore.includesZigZs&&result.status==aion::ArpPreparationStatus::ready&&!zigZPending[i].request){zigZSettings[i]=latest.tracks[i].zigZ;zigZAccepted[i]=true;}
                    if(effectsRestore.includesGrizs&&result.status==aion::ArpPreparationStatus::ready&&!grizPending[i].request){grizSettings[i]=latest.tracks[i].griz;grizAccepted[i]=true;}
                }
                delayRestorePending=false;delayRestoreFailed=result.status!=aion::ArpPreparationStatus::ready;
                if(effectsRestore.includesReverbs&&!clearRace){reverbRestorePending=false;reverbRestoreFailed=result.status!=aion::ArpPreparationStatus::ready;}
                if(effectsRestore.includesDusks&&!clearRace){duskRestorePending=false;duskRestoreFailed=result.status!=aion::ArpPreparationStatus::ready;}
                if(effectsRestore.includesZigZs&&!clearRace){zigZRestorePending=false;zigZRestoreFailed=result.status!=aion::ArpPreparationStatus::ready;}
                if(effectsRestore.includesGrizs&&!clearRace){grizRestorePending=false;grizRestoreFailed=result.status!=aion::ArpPreparationStatus::ready;}
                eqRestorePending=compressorRestorePending=chainRestorePending=arpRestorePending=driveRestorePending=false;
            }
            effectsRestore={};
        }
    }
    if(!(eqRestorePending||compressorRestorePending||chainRestorePending||arpRestorePending||driveRestorePending||delayRestorePending||reverbRestorePending||duskRestorePending||zigZRestorePending||grizRestorePending)){
        engine.enableDuskMidi(!duskRestoreFailed&&meterPrepared()&&latest.generation==engine.generation());
        engine.enableZigZMidi(!zigZRestoreFailed&&meterPrepared()&&latest.generation==engine.generation());
        engine.enableGrizMidi(!grizRestoreFailed&&meterPrepared()&&latest.generation==engine.generation());
        delayOwner.suspendMidi(retainedDelayFailure);
        // Include a failure delivered in this very service: there must be no
        // callback window where MIDI owns the old graph against retained intent.
        reverbOwner.suspendMidi(retainedReverbFailure());
        for(unsigned i=0;i<arpSettings.size();++i)if(!arpOwner.track(i)->pending)arpSettings[i]=arpOwner.track(i)->committed;
        return true;
    }
    if(!meterPrepared()||latest.generation!=engine.generation()||nextRequest==UINT32_MAX)return false;
    if(afxRestorePending)return false; // Registry install precedes the restored chain bank.
    if(!delayOwner.bound())return false;
    if(reverbRestorePending&&!reverbOwner.bound())return false;
    // This is an ordering fence, never evidence of successful settings. All
    // these IDs belong to the ordinary FIFO. An earlier bank ID is already
    // covered by its exact terminal receipt and must not strand the next load.
    if(latest.lastRequestId<lastOrdinaryRequest)return false;
    aion::LoopBank::EffectsBank effects{eqSettings,compressorSettings,chainSettings,driveSettings};
    effects.restoreDelays=true;effects.delays=delaySettings;
    for(unsigned id=0;id<delaySettings.size();++id)effects.delayRevisions[id]=delayOwner.track(id)->revision;
    if(reverbRestorePending){
        for(unsigned id=0;id<reverbSettings.size();++id)if(reverbOwner.track(id)->pending)return false;
        effects.restoreReverbs=true;effects.reverbs=reverbSettings;
        for(unsigned id=0;id<reverbSettings.size();++id)effects.reverbRevisions[id]=reverbOwner.track(id)->revision;
    }
    if(duskRestorePending){
        for(const auto& pending:duskPending)if(pending.request)return false;
        effects.restoreDusks=true;effects.dusks=duskSettings;
        for(unsigned id=0;id<duskSettings.size();++id)effects.duskRevisions[id]=latest.tracks[id].duskSettingsRevision;
    }
    if(zigZRestorePending){
        for(const auto& pending:zigZPending)if(pending.request)return false;
        effects.restoreZigZs=true;effects.zigZs=zigZSettings;
        for(unsigned id=0;id<zigZSettings.size();++id)effects.zigZRevisions[id]=latest.tracks[id].zigZSettingsRevision;
    }
    if(grizRestorePending){
        for(const auto& pending:grizPending)if(pending.request)return false;
        effects.restoreGrizs=true;effects.grizs=grizSettings;
        for(unsigned id=0;id<grizSettings.size();++id)effects.grizRevisions[id]=latest.tracks[id].grizSettingsRevision;
    }
    if(!arpOwner.restore(arpSettings,nextRequest+1,&effects))return false;
    lastEffectsRequest=++nextRequest;
    effectsRestore={};effectsRestore.active=true;effectsRestore.request=nextRequest;effectsRestore.generation=engine.generation();effectsRestore.intent=effectsIntent;
    effectsRestore.delays=delaySettings;effectsRestore.delayRevisions=effects.delayRevisions;effectsRestore.retainDelayOnFailure=delayRestorePending;
    for(unsigned id=0;id<delaySettings.size();++id)effectsRestore.delayEpochs[id]=delayOwner.track(id)->clearEpoch;
    effectsRestore.includesReverbs=reverbRestorePending;
    effectsRestore.reverbs=reverbSettings;effectsRestore.reverbRevisions=effects.reverbRevisions;effectsRestore.retainReverbOnFailure=reverbRestorePending;
    for(unsigned id=0;id<reverbSettings.size();++id)effectsRestore.reverbEpochs[id]=reverbOwner.track(id)->clearEpoch;
    effectsRestore.includesDusks=duskRestorePending;effectsRestore.dusks=duskSettings;effectsRestore.duskRevisions=effects.duskRevisions;
    for(unsigned id=0;id<duskSettings.size();++id)effectsRestore.duskEpochs[id]=latest.tracks[id].clearEpoch;
    effectsRestore.includesZigZs=zigZRestorePending;effectsRestore.zigZs=zigZSettings;effectsRestore.zigZRevisions=effects.zigZRevisions;
    for(unsigned id=0;id<zigZSettings.size();++id)effectsRestore.zigZEpochs[id]=latest.tracks[id].clearEpoch;
    effectsRestore.includesGrizs=grizRestorePending;effectsRestore.grizs=grizSettings;effectsRestore.grizRevisions=effects.grizRevisions;
    for(unsigned id=0;id<grizSettings.size();++id)effectsRestore.grizEpochs[id]=latest.tracks[id].clearEpoch;
    return false;
}
