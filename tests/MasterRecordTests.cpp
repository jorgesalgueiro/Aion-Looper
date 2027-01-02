// SPDX-License-Identifier: AGPL-3.0-only
// Explicit RECORD MASTER through the production processor. The CMake source
// list is owner-protected, so this focused unit is embedded in an existing
// production-processor test target (see DuskProcessorTests.cpp).
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>
#include <utility>
#include "ProcessorTestSupport.h"
#ifndef AION_MASTER_RECORD_TESTS_EMBEDDED
#include "core/Wav.h"
#include "plugin/Processor.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <thread>
#include <vector>
#endif
int inputFxCoreTests(int block){
    using namespace aion;
    auto mixerStorage=std::make_unique<InputMixer>();
    auto& mixer=*mixerStorage;auto settingsStorage=std::make_unique<MixerSettings>(); auto& settings=*settingsStorage;
    auto& fx=settings.input.fx[0];fx.backend=InputFxBackend::equalizer;fx.enabled=true;
    fx.parameters[3]=1200;fx.parameters[4]=12;
    masterCheck(mixer.configure(settings),"input EQ configure");mixer.prepare(48000);
    SmoothedEqualizer oracle;masterCheck(oracle.prepare(48000,fx.parameters),"input EQ oracle prepare");
    double changed=0;
    for(int n=0;n<8192;++n){
        if(n%block==0)mixer.begin();
        const float left=0.1f*std::sin(static_cast<float>(n)*0.15f);
        const float right=-0.08f*std::sin(static_cast<float>(n)*0.25f);
        float expectedLeft=0,expectedRight=0;
        oracle.process(&left,&right,&expectedLeft,&expectedRight,1);
        const auto taps=mixer.process(left,right);
        masterCheck(taps.dry.left==left&&taps.dry.right==right,"input EQ exact DRY preservation");
        masterCheck(std::abs(taps.wet.left-expectedLeft)<1e-6f&&std::abs(taps.wet.right-expectedRight)<1e-6f,"input EQ existing native kernel parity");
        masterCheck(taps.performed.left==taps.wet.left&&taps.performed.right==taps.wet.right,"input EQ single processing before fader/pan");
        changed=std::max(changed,static_cast<double>(std::abs(taps.wet.left-left)));
    }
    masterCheck(changed>0.01,"input EQ non-flat setting changes audio");
    settings.input.fx[0].parameters[4]=-9;
    masterCheck(mixer.configure(settings)&&oracle.setTargets(settings.input.fx[0].parameters),"input EQ smooth parameter update");
    for(int n=0;n<4096;++n){
        if(n%block==0)mixer.begin();
        const float left=0.1f*std::sin(static_cast<float>(n)*0.17f),right=-left;
        float expectedLeft=0,expectedRight=0;oracle.process(&left,&right,&expectedLeft,&expectedRight,1);
        const auto taps=mixer.process(left,right);
        masterCheck(std::isfinite(taps.wet.left)&&std::abs(taps.wet.left-expectedLeft)<1e-6f
            &&std::abs(taps.wet.right-expectedRight)<1e-6f,"input EQ native smoothed edit parity");
    }
    settings.input.fx[0].enabled=false;masterCheck(mixer.configure(settings),"input EQ bypass config");
    for(int n=0;n<2048;++n){
        if(n%block==0)mixer.begin();
        const auto taps=mixer.process(0.125f,-0.0625f);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right),"input EQ finite bypass ramp");
        if(n>=1024)masterCheck(taps.wet.left==taps.dry.left&&taps.wet.right==taps.dry.right,"input EQ settled bypass bit identity");
    }
    auto invalidStorage=std::make_unique<MixerSettings>(settings); auto& invalid=*invalidStorage;invalid.input.fx[0].parameters[4]=25;
    masterCheck(!mixer.configure(invalid),"input EQ invalid setting rejected atomically");
#ifdef AION_MASTER_RECORD_TESTS_EMBEDDED
    settings.input.fx[0].enabled=true;settings.input.fx[0].parameters[4]=6;
    masterCheck(mixer.configure(settings),"input EQ watched update admitted");
    const auto before=operations;watching=true;
    mixer.begin();for(int n=0;n<block;++n)(void)mixer.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==before,"input FX callback zero allocation/free");
#endif
    auto compMixerStorage=std::make_unique<InputMixer>();
    auto& compMixer=*compMixerStorage;auto compSettingsStorage=std::make_unique<MixerSettings>(); auto& compSettings=*compSettingsStorage;
    auto& compFx=compSettings.input.fx[0];
    compFx.backend=InputFxBackend::compressor;compFx.enabled=true;
    compFx.compressorPreset=3;compFx.compressor=compressorPresetValues(3);
    masterCheck(validMixerSettings(compSettings),"input Compressor preset chain valid");
    auto mismatchedCompStorage=std::make_unique<MixerSettings>(compSettings); auto& mismatchedComp=*mismatchedCompStorage;mismatchedComp.input.fx[0].compressorPreset=1;
    masterCheck(!validMixerSettings(mismatchedComp),"input Compressor preset/value mismatch rejected");
    auto outOfRangeCompStorage=std::make_unique<MixerSettings>(compSettings); auto& outOfRangeComp=*outOfRangeCompStorage;outOfRangeComp.input.fx[0].compressorPreset=0;outOfRangeComp.input.fx[0].compressor[0]=1;
    masterCheck(!validMixerSettings(outOfRangeComp),"input Compressor out-of-range rejected");
    masterCheck(compMixer.configure(compSettings),"input Compressor configure");
    compMixer.prepare(48000);
    Compressor compOracle;masterCheck(compOracle.prepare(48000,compFx.compressor),"input Compressor oracle prepare");
    double compChanged=0;
    for(int n=0;n<8192;++n){
        if(n%block==0)compMixer.begin();
        const float left=0.2f*std::sin(static_cast<float>(n)*0.13f);
        const float right=-0.15f*std::sin(static_cast<float>(n)*0.21f);
        float expectedLeft=0,expectedRight=0;
        compOracle.process(&left,&right,2,&expectedLeft,&expectedRight,1);
        const auto taps=compMixer.process(left,right);
        masterCheck(taps.dry.left==left&&taps.dry.right==right,"input Compressor exact DRY preservation");
        masterCheck(std::abs(taps.wet.left-expectedLeft)<1e-6f&&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input Compressor existing native kernel parity");
        masterCheck(taps.performed.left==taps.wet.left&&taps.performed.right==taps.wet.right,
            "input Compressor single processing before fader/pan");
        compChanged=std::max(compChanged,static_cast<double>(std::abs(taps.wet.left-left)));
    }
    masterCheck(compChanged>0.01,"input Compressor preset changes audio");
    auto compNextStorage=std::make_unique<MixerSettings>(compSettings); auto& compNext=*compNextStorage;
    compNext.input.fx[0].compressorPreset=0;
    compNext.input.fx[0].compressor[0]=-24;compNext.input.fx[0].compressor[1]=6;compNext.input.fx[0].compressor[5]=4;
    masterCheck(validMixerSettings(compNext)&&compMixer.configure(compNext),"input Compressor smooth parameter update");
    compOracle.setTargets(compNext.input.fx[0].compressor);
    for(int n=0;n<4096;++n){
        if(n%block==0)compMixer.begin();
        const float left=0.15f*std::sin(static_cast<float>(n)*0.17f),right=-left;
        float expectedLeft=0,expectedRight=0;compOracle.process(&left,&right,2,&expectedLeft,&expectedRight,1);
        const auto taps=compMixer.process(left,right);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right)
            &&std::abs(taps.wet.left-expectedLeft)<1e-6f&&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input Compressor native smoothed edit parity");
    }
    auto compBypassStorage=std::make_unique<MixerSettings>(compNext); auto& compBypass=*compBypassStorage;compBypass.input.fx[0].enabled=false;
    masterCheck(compMixer.configure(compBypass),"input Compressor bypass config");
    for(int n=0;n<2048;++n){
        if(n%block==0)compMixer.begin();
        const auto taps=compMixer.process(0.125f,-0.0625f);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right),"input Compressor finite bypass ramp");
        if(n>=1024)masterCheck(taps.wet.left==taps.dry.left&&taps.wet.right==taps.dry.right,
            "input Compressor settled bypass bit identity");
    }
#ifdef AION_MASTER_RECORD_TESTS_EMBEDDED
    auto compEnabledStorage=std::make_unique<MixerSettings>(compNext); auto& compEnabled=*compEnabledStorage;compEnabled.input.fx[0].enabled=true;
    masterCheck(compMixer.configure(compEnabled),"input Compressor watched update admitted");
    compMixer.begin();
    const auto compBefore=operations;watching=true;
    compMixer.begin();for(int n=0;n<block;++n)(void)compMixer.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==compBefore,"input Compressor callback zero allocation/free");
#endif
    auto delayMixerStorage=std::make_unique<InputMixer>();
    auto& delayMixer=*delayMixerStorage;auto delaySettingsStorage=std::make_unique<MixerSettings>(); auto& delaySettings=*delaySettingsStorage;
    auto& delayFx=delaySettings.input.fx[0];
    delayFx.backend=InputFxBackend::delay;delayFx.enabled=true;
    delayFx.delayPreset=4;delayFx.delay=delayPresetValues(4);
    masterCheck(validMixerSettings(delaySettings),"input Delay preset chain valid");
    auto mismatchedDelayStorage=std::make_unique<MixerSettings>(delaySettings); auto& mismatchedDelay=*mismatchedDelayStorage;mismatchedDelay.input.fx[0].delayPreset=1;
    masterCheck(!validMixerSettings(mismatchedDelay),"input Delay preset/value mismatch rejected");
    auto outOfRangeDelayStorage=std::make_unique<MixerSettings>(delaySettings); auto& outOfRangeDelay=*outOfRangeDelayStorage;outOfRangeDelay.input.fx[0].delayPreset=0;
    outOfRangeDelay.input.fx[0].delay[0]=4.1;
    masterCheck(!validMixerSettings(outOfRangeDelay),"input Delay out-of-range rejected");
    auto fractionalSyncDelayStorage=std::make_unique<MixerSettings>(delaySettings); auto& fractionalSyncDelay=*fractionalSyncDelayStorage;fractionalSyncDelay.input.fx[0].delayPreset=0;
    fractionalSyncDelay.input.fx[0].delay[6]=.5;
    masterCheck(!validMixerSettings(fractionalSyncDelay),"input Delay fractional sync rejected");
    masterCheck(delayMixer.configure(delaySettings),"input Delay configure");
    delayMixer.prepare(48000);
    Delay delayOracle;DelaySettings delayOracleSettings{};
    delayOracleSettings.values=delayFx.delay;delayOracleSettings.enabled=true;delayOracleSettings.preset=4;
    masterCheck(delayOracle.prepare(48000,delayOracleSettings,120),"input Delay oracle prepare");
    double delayChanged=0;
    for(int n=0;n<16384;++n){
        if(n%block==0)delayMixer.begin();
        const float left=0.2f*std::sin(static_cast<float>(n)*0.13f);
        const float right=-0.15f*std::sin(static_cast<float>(n)*0.21f);
        float expectedLeft=0,expectedRight=0;
        delayOracle.tick(left,right,expectedLeft,expectedRight);
        const auto taps=delayMixer.process(left,right);
        masterCheck(taps.dry.left==left&&taps.dry.right==right,"input Delay exact DRY preservation");
        masterCheck(std::abs(taps.wet.left-expectedLeft)<1e-6f&&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input Delay existing native kernel parity");
        masterCheck(taps.performed.left==taps.wet.left&&taps.performed.right==taps.wet.right,
            "input Delay single processing before fader/pan");
        delayChanged=std::max(delayChanged,static_cast<double>(std::abs(taps.wet.left-left)));
    }
    masterCheck(delayChanged>0.01,"input Delay preset changes audio");
    {
        auto syncMixerStorage=std::make_unique<InputMixer>();
        auto& syncMixer=*syncMixerStorage;auto syncSettingsStorage=std::make_unique<MixerSettings>(); auto& syncSettings=*syncSettingsStorage;
        auto& syncFx=syncSettings.input.fx[0];
        syncFx.backend=InputFxBackend::delay;syncFx.enabled=true;
        syncFx.delay=DelayValues{.25,2,4000,.5,0,.8,1};
        masterCheck(validMixerSettings(syncSettings),"input Delay synced settings valid");
        masterCheck(syncMixer.configure(syncSettings),"input Delay synced configure");
        syncMixer.prepare(48000);syncMixer.setTempo(60);
        Delay syncOracle;DelaySettings syncOracleSettings{};
        syncOracleSettings.values=syncFx.delay;syncOracleSettings.enabled=true;
        masterCheck(syncOracle.prepare(48000,syncOracleSettings,60),"input Delay synced oracle prepare");
        double syncedChanged=0;
        for(int n=0;n<14000;++n){
            if(n%block==0)syncMixer.begin();
            const float left=0.2f*std::sin(static_cast<float>(n)*0.11f);
            const float right=-0.15f*std::sin(static_cast<float>(n)*0.19f);
            float expectedLeft=0,expectedRight=0;
            syncOracle.tick(left,right,expectedLeft,expectedRight);
            const auto taps=syncMixer.process(left,right);
            masterCheck(std::abs(taps.wet.left-expectedLeft)<1e-6f&&std::abs(taps.wet.right-expectedRight)<1e-6f,
                "input Delay synced tempo matches native kernel");
            syncedChanged=std::max(syncedChanged,static_cast<double>(std::abs(taps.wet.left-left)));
        }
        masterCheck(syncedChanged>0.01,"input Delay synced tempo changes audio");
    }
    auto delayNextStorage=std::make_unique<MixerSettings>(delaySettings); auto& delayNext=*delayNextStorage;delayNext.input.fx[0].delayPreset=0;
    delayNext.input.fx[0].delay=DelayValues{.05,2,4000,.8,0,.8,0};
    masterCheck(validMixerSettings(delayNext)&&delayMixer.configure(delayNext),"input Delay smooth parameter update");
    DelaySettings delayOracleNext=delayOracleSettings;delayOracleNext.values=delayNext.input.fx[0].delay;delayOracleNext.preset=0;
    masterCheck(delayOracle.set(delayOracleNext,120),"input Delay oracle update");
    for(int n=0;n<4096;++n){
        if(n%block==0)delayMixer.begin();
        const float left=0.15f*std::sin(static_cast<float>(n)*0.17f),right=-left;
        float expectedLeft=0,expectedRight=0;delayOracle.tick(left,right,expectedLeft,expectedRight);
        const auto taps=delayMixer.process(left,right);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right)
            &&std::abs(taps.wet.left-expectedLeft)<1e-6f&&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input Delay native live edit/time-transition parity");
    }
    auto delayBypassStorage=std::make_unique<MixerSettings>(delayNext); auto& delayBypass=*delayBypassStorage;delayBypass.input.fx[0].enabled=false;
    masterCheck(delayMixer.configure(delayBypass),"input Delay bypass config");
    for(int n=0;n<32768;++n){
        if(n%block==0)delayMixer.begin();
        const auto taps=delayMixer.process(0.125f,-0.0625f);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right),"input Delay finite bypass ramp");
        if(n>=20000)masterCheck(taps.wet.left==taps.dry.left&&taps.wet.right==taps.dry.right,
            "input Delay settled bypass bit identity");
    }
#ifdef AION_MASTER_RECORD_TESTS_EMBEDDED
    auto delayWatchStorage=std::make_unique<InputMixer>();
    auto& delayWatch=*delayWatchStorage;auto delayWatchSettingsStorage=std::make_unique<MixerSettings>(); auto& delayWatchSettings=*delayWatchSettingsStorage;
    delayWatchSettings.input.fx[0].backend=InputFxBackend::delay;
    delayWatchSettings.input.fx[0].delay=delayPresetValues(4);
    masterCheck(validMixerSettings(delayWatchSettings)&&delayWatch.configure(delayWatchSettings),"input Delay watched setup");
    delayWatch.prepare(48000);delayWatch.begin();
    auto delayWatchNextStorage=std::make_unique<MixerSettings>(delayWatchSettings); auto& delayWatchNext=*delayWatchNextStorage;delayWatchNext.input.fx[0].enabled=true;
    masterCheck(delayWatch.configure(delayWatchNext),"input Delay watched enable admitted");
    const auto delayBefore=operations;watching=true;
    delayWatch.begin();for(int n=0;n<block;++n)(void)delayWatch.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==delayBefore,"input Delay callback zero allocation/free");
    auto delayWatchEditStorage=std::make_unique<MixerSettings>(delayWatchNext); auto& delayWatchEdit=*delayWatchEditStorage;delayWatchEdit.input.fx[0].delay[0]=.05;
    masterCheck(delayWatch.configure(delayWatchEdit),"input Delay watched update admitted");
    const auto delayEditBefore=operations;watching=true;
    delayWatch.begin();for(int n=0;n<block;++n)(void)delayWatch.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==delayEditBefore,"input Delay update callback zero allocation/free");
#endif
    auto driveMixerStorage=std::make_unique<InputMixer>();
    auto& driveMixer=*driveMixerStorage;auto driveSettingsStorage=std::make_unique<MixerSettings>(); auto& driveSettings=*driveSettingsStorage;
    auto& driveFx=driveSettings.input.fx[0];
    driveFx.backend=InputFxBackend::drive;driveFx.enabled=true;
    driveFx.drivePreset=2;driveFx.drive=drivePresets(inputDriveKind)[1].values;
    masterCheck(validMixerSettings(driveSettings),"input Drive preset chain valid");
    auto mismatchedDriveStorage=std::make_unique<MixerSettings>(driveSettings); auto& mismatchedDrive=*mismatchedDriveStorage;mismatchedDrive.input.fx[0].drivePreset=1;
    masterCheck(!validMixerSettings(mismatchedDrive),"input Drive preset/value mismatch rejected");
    auto outOfRangeDriveStorage=std::make_unique<MixerSettings>(driveSettings); auto& outOfRangeDrive=*outOfRangeDriveStorage;outOfRangeDrive.input.fx[0].drivePreset=0;
    outOfRangeDrive.input.fx[0].drive[0]=101;
    masterCheck(!validMixerSettings(outOfRangeDrive),"input Drive out-of-range rejected");
    auto staleDriveStorage=std::make_unique<MixerSettings>(settings); auto& staleDrive=*staleDriveStorage;staleDrive.input.fx[0].drive[0]=25;
    masterCheck(!validMixerSettings(staleDrive),"input Drive canonical state rejected on other backend");
    masterCheck(driveMixer.configure(driveSettings),"input Drive configure");
    driveMixer.prepare(48000);
    Drive driveOracle;DriveSettings driveOracleSettings{};
    driveOracleSettings.values=driveFx.drive;driveOracleSettings.enabled=true;driveOracleSettings.preset=2;
    masterCheck(driveOracle.prepare(48000,inputDriveKind,driveOracleSettings),"input Drive oracle prepare");
    double driveChanged=0;
    for(int n=0;n<8192;++n){
        if(n%block==0)driveMixer.begin();
        const float left=0.2f*std::sin(static_cast<float>(n)*0.13f);
        const float right=-0.15f*std::sin(static_cast<float>(n)*0.21f);
        const auto expected=driveOracle.tick(left,right);
        const auto taps=driveMixer.process(left,right);
        masterCheck(taps.dry.left==left&&taps.dry.right==right,"input Drive exact DRY preservation");
        masterCheck(std::abs(taps.wet.left-expected[0])<1e-6f
            &&std::abs(taps.wet.right-expected[1])<1e-6f,
            "input Drive existing native kernel parity");
        masterCheck(taps.performed.left==taps.wet.left&&taps.performed.right==taps.wet.right,
            "input Drive single processing before fader/pan");
        driveChanged=std::max(driveChanged,static_cast<double>(std::abs(taps.wet.left-left)));
    }
    masterCheck(driveChanged>0.01,"input Drive preset changes audio");
    auto driveNextStorage=std::make_unique<MixerSettings>(driveSettings); auto& driveNext=*driveNextStorage;driveNext.input.fx[0].drivePreset=0;
    driveNext.input.fx[0].drive=DriveValues{72,.8,6200,.55,.65};
    masterCheck(validMixerSettings(driveNext)&&driveMixer.configure(driveNext),"input Drive smooth parameter update");
    DriveSettings driveOracleNext{};
    driveOracleNext.values=driveNext.input.fx[0].drive;driveOracleNext.enabled=true;driveOracleNext.preset=0;
    masterCheck(driveOracle.set(driveOracleNext),"input Drive oracle update");
    for(int n=0;n<4096;++n){
        if(n%block==0)driveMixer.begin();
        const float left=0.15f*std::sin(static_cast<float>(n)*0.17f),right=-left;
        const auto expected=driveOracle.tick(left,right);
        const auto taps=driveMixer.process(left,right);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right)
            &&std::abs(taps.wet.left-expected[0])<1e-6f
            &&std::abs(taps.wet.right-expected[1])<1e-6f,
            "input Drive native live edit parity");
    }
    auto driveBypassStorage=std::make_unique<MixerSettings>(driveNext); auto& driveBypass=*driveBypassStorage;driveBypass.input.fx[0].enabled=false;
    masterCheck(driveMixer.configure(driveBypass),"input Drive bypass config");
    for(int n=0;n<32768;++n){
        if(n%block==0)driveMixer.begin();
        const auto taps=driveMixer.process(0.125f,-0.0625f);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right),"input Drive finite bypass ramp");
        if(n>=20000)masterCheck(taps.wet.left==taps.dry.left&&taps.wet.right==taps.dry.right,
            "input Drive settled bypass bit identity");
    }
#ifdef AION_MASTER_RECORD_TESTS_EMBEDDED
    auto driveWatchStorage=std::make_unique<InputMixer>();
    auto& driveWatch=*driveWatchStorage;auto driveWatchSettingsStorage=std::make_unique<MixerSettings>(); auto& driveWatchSettings=*driveWatchSettingsStorage;
    driveWatchSettings.input.fx[0].backend=InputFxBackend::drive;
    masterCheck(validMixerSettings(driveWatchSettings)&&driveWatch.configure(driveWatchSettings),
        "input Drive watched setup");
    driveWatch.prepare(48000);driveWatch.begin();
    auto driveWatchNextStorage=std::make_unique<MixerSettings>(driveWatchSettings); auto& driveWatchNext=*driveWatchNextStorage;driveWatchNext.input.fx[0].enabled=true;
    masterCheck(driveWatch.configure(driveWatchNext),"input Drive watched enable admitted");
    const auto driveBefore=operations;watching=true;
    driveWatch.begin();for(int n=0;n<block;++n)(void)driveWatch.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==driveBefore,"input Drive callback zero allocation/free");
    auto driveWatchEditStorage=std::make_unique<MixerSettings>(driveWatchNext); auto& driveWatchEdit=*driveWatchEditStorage;driveWatchEdit.input.fx[0].drive[0]=75;
    masterCheck(driveWatch.configure(driveWatchEdit),"input Drive watched update admitted");
    const auto driveEditBefore=operations;watching=true;
    driveWatch.begin();for(int n=0;n<block;++n)(void)driveWatch.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==driveEditBefore,"input Drive update callback zero allocation/free");
#endif
    auto fuzzMixerStorage=std::make_unique<InputMixer>();
    auto& fuzzMixer=*fuzzMixerStorage;auto fuzzSettingsStorage=std::make_unique<MixerSettings>(); auto& fuzzSettings=*fuzzSettingsStorage;
    auto& fuzzFx=fuzzSettings.input.fx[0];
    fuzzFx.backend=InputFxBackend::fuzz;fuzzFx.enabled=true;
    fuzzFx.fuzzPreset=2;fuzzFx.fuzz=drivePresets(inputFuzzKind)[1].values;
    masterCheck(validMixerSettings(fuzzSettings),"input Fuzz preset chain valid");
    auto mismatchedFuzzStorage=std::make_unique<MixerSettings>(fuzzSettings); auto& mismatchedFuzz=*mismatchedFuzzStorage;mismatchedFuzz.input.fx[0].fuzzPreset=1;
    masterCheck(!validMixerSettings(mismatchedFuzz),"input Fuzz preset/value mismatch rejected");
    auto outOfRangeFuzzStorage=std::make_unique<MixerSettings>(fuzzSettings); auto& outOfRangeFuzz=*outOfRangeFuzzStorage;outOfRangeFuzz.input.fx[0].fuzzPreset=0;
    outOfRangeFuzz.input.fx[0].fuzz[0]=51;
    masterCheck(!validMixerSettings(outOfRangeFuzz),"input Fuzz out-of-range rejected");
    auto nonFiniteFuzzStorage=std::make_unique<MixerSettings>(fuzzSettings); auto& nonFiniteFuzz=*nonFiniteFuzzStorage;nonFiniteFuzz.input.fx[0].fuzzPreset=0;
    nonFiniteFuzz.input.fx[0].fuzz[1]=std::numeric_limits<double>::infinity();
    masterCheck(!validMixerSettings(nonFiniteFuzz),"input Fuzz non-finite rejected");
    auto staleFuzzStorage=std::make_unique<MixerSettings>(settings); auto& staleFuzz=*staleFuzzStorage;staleFuzz.input.fx[0].fuzz[0]=25;
    masterCheck(!validMixerSettings(staleFuzz),"input Fuzz canonical state rejected on other backend");
    {
        auto reorderChainStorage=std::make_unique<InputFxChain>(); auto& reorderChain=*reorderChainStorage;
        reorderChain[0].backend=InputFxBackend::fuzz;reorderChain[0].enabled=true;
        reorderChain[0].fuzzPreset=2;
        reorderChain[1].backend=InputFxBackend::equalizer;reorderChain[1].parameters[4]=7;
        masterCheck(reorderInputFx(reorderChain,"QF")&&reorderChain[0].backend==InputFxBackend::equalizer
            &&reorderChain[1].backend==InputFxBackend::fuzz&&reorderChain[1].fuzzPreset==2,
            "input chain reorders Fuzz with retained settings");
        const auto preservedStorage=std::make_unique<InputFxChain>(reorderChain); auto& preserved=*preservedStorage;
        masterCheck(!reorderInputFx(reorderChain,"FX")
            &&reorderChain[0].backend==preserved[0].backend
            &&reorderChain[1].backend==preserved[1].backend,
            "invalid input chain order rejects without mutation");
    }
    masterCheck(fuzzMixer.configure(fuzzSettings),"input Fuzz configure");
    fuzzMixer.prepare(48000);
    Drive fuzzOracle;DriveSettings fuzzOracleSettings{};
    fuzzOracleSettings.values=fuzzFx.fuzz;fuzzOracleSettings.enabled=true;fuzzOracleSettings.preset=2;
    masterCheck(fuzzOracle.prepare(48000,inputFuzzKind,fuzzOracleSettings),"input Fuzz oracle prepare");
    double fuzzChanged=0;
    for(int n=0;n<8192;++n){
        if(n%block==0)fuzzMixer.begin();
        const float left=0.2f*std::sin(static_cast<float>(n)*0.13f);
        const float right=-0.15f*std::sin(static_cast<float>(n)*0.21f);
        const auto expected=fuzzOracle.tick(left,right);
        const auto taps=fuzzMixer.process(left,right);
        masterCheck(taps.dry.left==left&&taps.dry.right==right,"input Fuzz exact DRY preservation");
        masterCheck(std::abs(taps.wet.left-expected[0])<1e-6f
            &&std::abs(taps.wet.right-expected[1])<1e-6f,
            "input Fuzz existing native kernel parity");
        masterCheck(taps.performed.left==taps.wet.left&&taps.performed.right==taps.wet.right,
            "input Fuzz single processing before fader/pan");
        fuzzChanged=std::max(fuzzChanged,static_cast<double>(std::abs(taps.wet.left-left)));
    }
    masterCheck(fuzzChanged>0.01,"input Fuzz preset changes audio");
    auto fuzzNextStorage=std::make_unique<MixerSettings>(fuzzSettings); auto& fuzzNext=*fuzzNextStorage;fuzzNext.input.fx[0].fuzzPreset=0;
    fuzzNext.input.fx[0].fuzz=DriveValues{38,.2,4200,.6,.85};
    masterCheck(validMixerSettings(fuzzNext)&&fuzzMixer.configure(fuzzNext),"input Fuzz smooth parameter update");
    DriveSettings fuzzOracleNext{};
    fuzzOracleNext.values=fuzzNext.input.fx[0].fuzz;fuzzOracleNext.enabled=true;
    masterCheck(fuzzOracle.set(fuzzOracleNext),"input Fuzz oracle update");
    for(int n=0;n<4096;++n){
        if(n%block==0)fuzzMixer.begin();
        const float left=0.15f*std::sin(static_cast<float>(n)*0.17f),right=-left;
        const auto expected=fuzzOracle.tick(left,right);
        const auto taps=fuzzMixer.process(left,right);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right)
            &&std::abs(taps.wet.left-expected[0])<1e-6f
            &&std::abs(taps.wet.right-expected[1])<1e-6f,
            "input Fuzz native live edit parity");
    }
    auto fuzzBypassStorage=std::make_unique<MixerSettings>(fuzzNext); auto& fuzzBypass=*fuzzBypassStorage;fuzzBypass.input.fx[0].enabled=false;
    masterCheck(fuzzMixer.configure(fuzzBypass),"input Fuzz bypass config");
    for(int n=0;n<32768;++n){
        if(n%block==0)fuzzMixer.begin();
        const auto taps=fuzzMixer.process(0.125f,-0.0625f);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right),"input Fuzz finite bypass ramp");
        if(n>=20000)masterCheck(taps.wet.left==taps.dry.left&&taps.wet.right==taps.dry.right,
            "input Fuzz settled bypass bit identity");
    }
    {
        // T and F keep independent kernel instances: a slot can cross from one
        // backend to the other without re-preparing on the audio callback.
        auto bothMixerStorage=std::make_unique<InputMixer>();
        auto& bothMixer=*bothMixerStorage;auto bothSettingsStorage=std::make_unique<MixerSettings>(); auto& bothSettings=*bothSettingsStorage;
        bothSettings.input.fx[0].backend=InputFxBackend::drive;bothSettings.input.fx[0].enabled=true;
        bothSettings.input.fx[0].drivePreset=2;bothSettings.input.fx[0].drive=drivePresets(inputDriveKind)[1].values;
        bothSettings.input.fx[1].backend=InputFxBackend::fuzz;bothSettings.input.fx[1].enabled=true;
        bothSettings.input.fx[1].fuzzPreset=2;bothSettings.input.fx[1].fuzz=drivePresets(inputFuzzKind)[1].values;
        masterCheck(validMixerSettings(bothSettings)&&bothMixer.configure(bothSettings),
            "input Drive and Fuzz coexist in separate slots");
        bothMixer.prepare(48000);
        Drive driveCoexist, fuzzCoexist;
        DriveSettings driveCoexistSettings{};
        driveCoexistSettings.values=bothSettings.input.fx[0].drive;driveCoexistSettings.enabled=true;driveCoexistSettings.preset=2;
        DriveSettings fuzzCoexistSettings{};
        fuzzCoexistSettings.values=bothSettings.input.fx[1].fuzz;fuzzCoexistSettings.enabled=true;fuzzCoexistSettings.preset=2;
        masterCheck(driveCoexist.prepare(48000,inputDriveKind,driveCoexistSettings)
            &&fuzzCoexist.prepare(48000,inputFuzzKind,fuzzCoexistSettings),
            "input Drive/Fuzz coexistence oracles prepare");
        for(int n=0;n<4096;++n){
            if(n%block==0)bothMixer.begin();
            const float left=0.13f*std::sin(static_cast<float>(n)*0.11f);
            const float right=-0.09f*std::sin(static_cast<float>(n)*0.19f);
            const auto afterDrive=driveCoexist.tick(left,right);
            const auto expected=fuzzCoexist.tick(afterDrive[0],afterDrive[1]);
            const auto taps=bothMixer.process(left,right);
            masterCheck(std::abs(taps.wet.left-expected[0])<1e-6f
                &&std::abs(taps.wet.right-expected[1])<1e-6f,
                "input Drive then Fuzz matches the serial native kernels");
        }
    }
#ifdef AION_MASTER_RECORD_TESTS_EMBEDDED
    auto fuzzWatchStorage=std::make_unique<InputMixer>();
    auto& fuzzWatch=*fuzzWatchStorage;auto fuzzWatchSettingsStorage=std::make_unique<MixerSettings>(); auto& fuzzWatchSettings=*fuzzWatchSettingsStorage;
    fuzzWatchSettings.input.fx[0].backend=InputFxBackend::fuzz;
    masterCheck(validMixerSettings(fuzzWatchSettings)&&fuzzWatch.configure(fuzzWatchSettings),
        "input Fuzz watched setup");
    fuzzWatch.prepare(48000);fuzzWatch.begin();
    auto fuzzWatchNextStorage=std::make_unique<MixerSettings>(fuzzWatchSettings); auto& fuzzWatchNext=*fuzzWatchNextStorage;fuzzWatchNext.input.fx[0].enabled=true;
    masterCheck(fuzzWatch.configure(fuzzWatchNext),"input Fuzz watched enable admitted");
    const auto fuzzBefore=operations;watching=true;
    fuzzWatch.begin();for(int n=0;n<block;++n)(void)fuzzWatch.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==fuzzBefore,"input Fuzz callback zero allocation/free");
    auto fuzzWatchEditStorage=std::make_unique<MixerSettings>(fuzzWatchNext); auto& fuzzWatchEdit=*fuzzWatchEditStorage;fuzzWatchEdit.input.fx[0].fuzz[0]=40;
    masterCheck(fuzzWatch.configure(fuzzWatchEdit),"input Fuzz watched update admitted");
    const auto fuzzEditBefore=operations;watching=true;
    fuzzWatch.begin();for(int n=0;n<block;++n)(void)fuzzWatch.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==fuzzEditBefore,"input Fuzz update callback zero allocation/free");
#endif
    auto reverbMixerStorage=std::make_unique<InputMixer>();
    auto& reverbMixer=*reverbMixerStorage;auto reverbSettingsStorage=std::make_unique<MixerSettings>(); auto& reverbSettings=*reverbSettingsStorage;
    auto& reverbFx=reverbSettings.input.fx[0];
    reverbFx.backend=InputFxBackend::reverb;reverbFx.enabled=true;
    reverbFx.reverbPreset=5;
    {
        ReverbSettings presetState{};
        masterCheck(applyReverbPreset(presetState,5),"input Reverb preset available");
        reverbFx.reverb=presetState.values;
    }
    masterCheck(validMixerSettings(reverbSettings),"input Reverb preset chain valid");
    auto mismatchedReverbStorage=std::make_unique<MixerSettings>(reverbSettings); auto& mismatchedReverb=*mismatchedReverbStorage;mismatchedReverb.input.fx[0].reverbPreset=4;
    masterCheck(!validMixerSettings(mismatchedReverb),"input Reverb preset/value mismatch rejected");
    auto machineReverbStorage=std::make_unique<MixerSettings>(reverbSettings); auto& machineReverb=*machineReverbStorage;machineReverb.input.fx[0].reverbPreset=18;
    masterCheck(!validMixerSettings(machineReverb),"input Reverb rejects machine preset index");
    auto outOfRangeReverbStorage=std::make_unique<MixerSettings>(reverbSettings); auto& outOfRangeReverb=*outOfRangeReverbStorage;outOfRangeReverb.input.fx[0].reverbPreset=0;
    outOfRangeReverb.input.fx[0].reverb[0]=3.1;
    masterCheck(!validMixerSettings(outOfRangeReverb),"input Reverb out-of-range rejected");
    auto nonFiniteReverbStorage=std::make_unique<MixerSettings>(reverbSettings); auto& nonFiniteReverb=*nonFiniteReverbStorage;nonFiniteReverb.input.fx[0].reverbPreset=0;
    nonFiniteReverb.input.fx[0].reverb[5]=std::numeric_limits<double>::infinity();
    masterCheck(!validMixerSettings(nonFiniteReverb),"input Reverb non-finite rejected");
    auto staleReverbStorage=std::make_unique<MixerSettings>(settings); auto& staleReverb=*staleReverbStorage;staleReverb.input.fx[0].reverb[0]=1.5;
    masterCheck(!validMixerSettings(staleReverb),"input Reverb canonical state rejected on other backend");
    masterCheck(reverbMixer.configure(reverbSettings),"input Reverb configure");
    reverbMixer.prepare(48000);
    const auto reverbTarget=inputReverbSettings(reverbSettings.input.fx[0]);
    ReverbImpulse reverbImpulse;Reverb reverbOracle;
    masterCheck(reverbImpulse.prepare(48000,reverbTarget,inputReverbSeed(0)),"input Reverb oracle impulse prepare");
    masterCheck(reverbOracle.prepare(48000,reverbTarget,reverbImpulse.channel(0),reverbImpulse.channel(1)),
        "input Reverb oracle prepare");
    double reverbChanged=0;
    for(int n=0;n<8192;++n){
        if(n%block==0)reverbMixer.begin();
        const float left=0.2f*std::sin(static_cast<float>(n)*0.13f);
        const float right=-0.15f*std::sin(static_cast<float>(n)*0.21f);
        float expectedLeft=0,expectedRight=0;
        reverbOracle.tick(left,right,expectedLeft,expectedRight);
        const auto taps=reverbMixer.process(left,right);
        masterCheck(taps.dry.left==left&&taps.dry.right==right,"input Reverb exact DRY preservation");
        masterCheck(std::abs(taps.wet.left-expectedLeft)<1e-6f
            &&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input Reverb existing native kernel parity");
        masterCheck(taps.performed.left==taps.wet.left&&taps.performed.right==taps.wet.right,
            "input Reverb single processing before fader/pan");
        reverbChanged=std::max(reverbChanged,static_cast<double>(std::abs(taps.wet.left-left)));
    }
    masterCheck(reverbChanged>0.01,"input Reverb preset changes audio");
    auto reverbNextStorage=std::make_unique<MixerSettings>(reverbSettings); auto& reverbNext=*reverbNextStorage;reverbNext.input.fx[0].reverbPreset=0;
    reverbNext.input.fx[0].reverb[0]=1.2;reverbNext.input.fx[0].reverb[1]=.8;
    masterCheck(validMixerSettings(reverbNext)&&reverbMixer.configure(reverbNext),
        "input Reverb live control update accepted");
    masterCheck(reverbOracle.set(inputReverbSettings(reverbNext.input.fx[0])),
        "input Reverb oracle live control update");
    for(int n=0;n<4096;++n){
        if(n%block==0)reverbMixer.begin();
        const float left=0.15f*std::sin(static_cast<float>(n)*0.17f),right=-left;
        float expectedLeft=0,expectedRight=0;
        reverbOracle.tick(left,right,expectedLeft,expectedRight);
        const auto taps=reverbMixer.process(left,right);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right)
            &&std::abs(taps.wet.left-expectedLeft)<1e-6f
            &&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input Reverb native live control smoothing parity");
    }
    auto reverbSwitchStorage=std::make_unique<MixerSettings>(reverbNext); auto& reverbSwitch=*reverbSwitchStorage;reverbSwitch.input.fx[0].reverbPreset=1;
    {
        ReverbSettings small{};
        masterCheck(applyReverbPreset(small,1),"input Reverb small preset available");
        reverbSwitch.input.fx[0].reverb=small.values;
    }
    masterCheck(validMixerSettings(reverbSwitch)&&reverbMixer.configure(reverbSwitch),
        "input Reverb live shape/preset update accepted");
    const auto switchTarget=inputReverbSettings(reverbSwitch.input.fx[0]);
    ReverbImpulse switchImpulse;Reverb switchOracle;
    masterCheck(switchImpulse.prepare(48000,switchTarget,inputReverbSeed(0))
        &&switchOracle.prepare(48000,switchTarget,switchImpulse.channel(0),switchImpulse.channel(1)),
        "input Reverb switch oracle prepare");
    const auto fadeFrames=static_cast<int>(std::ceil(48000*0.02));
    for(int n=0;n<fadeFrames+2048;++n){
        if(n%block==0)reverbMixer.begin();
        const float left=0.12f*std::sin(static_cast<float>(n)*0.19f);
        const float right=0.09f*std::sin(static_cast<float>(n)*0.23f);
        float expectedLeft=0,expectedRight=0;
        switchOracle.tick(left,right,expectedLeft,expectedRight);
        const auto taps=reverbMixer.process(left,right);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right),
            "input Reverb shape transition finite");
        if(n>=fadeFrames)
            masterCheck(std::abs(taps.wet.left-expectedLeft)<1e-6f
                &&std::abs(taps.wet.right-expectedRight)<1e-6f,
                "input Reverb shape/preset transition matches existing prepared DSP after crossfade");
    }
    auto reverbBypassStorage=std::make_unique<MixerSettings>(reverbSwitch); auto& reverbBypass=*reverbBypassStorage;reverbBypass.input.fx[0].enabled=false;
    masterCheck(validMixerSettings(reverbBypass)&&reverbMixer.configure(reverbBypass),
        "input Reverb bypass config");
    for(int n=0;n<16384;++n){
        if(n%block==0)reverbMixer.begin();
        const auto taps=reverbMixer.process(0.125f,-0.0625f);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right),
            "input Reverb finite bypass ramp");
        if(n>=15000)masterCheck(taps.wet.left==taps.dry.left&&taps.wet.right==taps.dry.right,
            "input Reverb settled bypass bit identity");
    }
#ifdef AION_MASTER_RECORD_TESTS_EMBEDDED
    auto reverbWatchStorage=std::make_unique<InputMixer>();
    auto& reverbWatch=*reverbWatchStorage;auto reverbWatchSettingsStorage=std::make_unique<MixerSettings>(); auto& reverbWatchSettings=*reverbWatchSettingsStorage;
    reverbWatchSettings.input.fx[0].backend=InputFxBackend::reverb;
    reverbWatchSettings.input.fx[0].reverbPreset=1;
    {
        ReverbSettings small{};
        if(applyReverbPreset(small,1))reverbWatchSettings.input.fx[0].reverb=small.values;
    }
    masterCheck(validMixerSettings(reverbWatchSettings)&&reverbWatch.configure(reverbWatchSettings)
        &&reverbWatch.canConfigure(),"input Reverb watched setup");
    reverbWatch.prepare(48000);reverbWatch.begin();
    auto reverbWatchNextStorage=std::make_unique<MixerSettings>(reverbWatchSettings); auto& reverbWatchNext=*reverbWatchNextStorage;reverbWatchNext.input.fx[0].enabled=true;
    masterCheck(reverbWatch.configure(reverbWatchNext),"input Reverb watched enable admitted");
    const auto reverbBefore=operations;watching=true;
    reverbWatch.begin();for(int n=0;n<block;++n)(void)reverbWatch.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==reverbBefore,"input Reverb callback zero allocation/free");
    auto reverbWatchEditStorage=std::make_unique<MixerSettings>(reverbWatchNext); auto& reverbWatchEdit=*reverbWatchEditStorage;reverbWatchEdit.input.fx[0].reverbPreset=0;
    reverbWatchEdit.input.fx[0].reverb[1]=.6;
    masterCheck(reverbWatch.configure(reverbWatchEdit),"input Reverb watched live edit admitted");
    const auto reverbEditBefore=operations;watching=true;
    reverbWatch.begin();for(int n=0;n<block;++n)(void)reverbWatch.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==reverbEditBefore,
        "input Reverb live edit callback zero allocation/free");
    auto reverbWatchShapeStorage=std::make_unique<MixerSettings>(reverbWatchEdit); auto& reverbWatchShape=*reverbWatchShapeStorage;reverbWatchShape.input.fx[0].reverbPreset=2;
    {
        ReverbSettings studio{};
        if(applyReverbPreset(studio,2))reverbWatchShape.input.fx[0].reverb=studio.values;
    }
    masterCheck(validMixerSettings(reverbWatchShape)
        &&reverbWatch.configure(reverbWatchShape),"input Reverb watched preset admitted");
    const auto reverbShapeBefore=operations;watching=true;
    reverbWatch.begin();for(int n=0;n<block*20;++n)(void)reverbWatch.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==reverbShapeBefore,
        "input Reverb preset/shape transition callback zero allocation/free");
#endif
    const auto tickDusk=[](Dusk& graph,float left,float right,float& outLeft,float& outRight) noexcept {
        const float inLeft[1]{left},inRight[1]{right};
        float resultLeft[1]{left},resultRight[1]{right};
        const bool ok=graph.process(std::span<const float>(inLeft,1),std::span<const float>(inRight,1),
            std::span<float>(resultLeft,1),std::span<float>(resultRight,1));
        outLeft=resultLeft[0];outRight=resultRight[0];
        return ok;
    };
    auto duskMixerStorage=std::make_unique<InputMixer>();
    auto& duskMixer=*duskMixerStorage;auto duskSettingsStorage=std::make_unique<MixerSettings>(); auto& duskSettings=*duskSettingsStorage;
    auto& duskFx=duskSettings.input.fx[0];
    duskFx.backend=InputFxBackend::dusk;duskFx.enabled=true;
    duskFx.duskPreset=3;duskFx.dusk=duskPresetValues[2];
    masterCheck(validMixerSettings(duskSettings),"input Dusk preset chain valid");
    auto mismatchedDuskStorage=std::make_unique<MixerSettings>(duskSettings); auto& mismatchedDusk=*mismatchedDuskStorage;mismatchedDusk.input.fx[0].duskPreset=2;
    masterCheck(!validMixerSettings(mismatchedDusk),"input Dusk preset/value mismatch rejected");
    auto outOfRangeDuskStorage=std::make_unique<MixerSettings>(duskSettings); auto& outOfRangeDusk=*outOfRangeDuskStorage;outOfRangeDusk.input.fx[0].duskPreset=0;
    outOfRangeDusk.input.fx[0].dusk[0]=5001;
    masterCheck(!validMixerSettings(outOfRangeDusk),"input Dusk out-of-range rejected");
    auto nonFiniteDuskStorage=std::make_unique<MixerSettings>(duskSettings); auto& nonFiniteDusk=*nonFiniteDuskStorage;nonFiniteDusk.input.fx[0].duskPreset=0;
    nonFiniteDusk.input.fx[0].dusk[5]=std::numeric_limits<double>::infinity();
    masterCheck(!validMixerSettings(nonFiniteDusk),"input Dusk non-finite rejected");
    auto staleDuskStorage=std::make_unique<MixerSettings>(settings); auto& staleDusk=*staleDuskStorage;staleDusk.input.fx[0].dusk[0]=1400;
    masterCheck(!validMixerSettings(staleDusk),"input Dusk canonical state rejected on other backend");
    masterCheck(duskMixer.configure(duskSettings),"input Dusk configure");
    duskMixer.prepare(48000);
    DuskSettings duskOracleSettings{};
    duskOracleSettings.values=duskFx.dusk;duskOracleSettings.enabled=true;duskOracleSettings.preset=3;
    Dusk duskOracle;
    masterCheck(duskOracle.prepare(48000,duskOracleSettings,inputDuskSeed(0)),
        "input Dusk oracle prepare with fixed per-slot seed");
    double duskChanged=0;
    for(int n=0;n<8192;++n){
        if(n%block==0)duskMixer.begin();
        const float left=0.2f*std::sin(static_cast<float>(n)*0.13f);
        const float right=-0.15f*std::sin(static_cast<float>(n)*0.21f);
        float expectedLeft=0,expectedRight=0;
        masterCheck(tickDusk(duskOracle,left,right,expectedLeft,expectedRight),"input Dusk oracle tick");
        const auto taps=duskMixer.process(left,right);
        masterCheck(taps.dry.left==left&&taps.dry.right==right,"input Dusk exact DRY preservation");
        masterCheck(std::abs(taps.wet.left-expectedLeft)<1e-6f
            &&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input Dusk existing native kernel parity");
        masterCheck(taps.performed.left==taps.wet.left&&taps.performed.right==taps.wet.right,
            "input Dusk single processing before fader/pan");
        duskChanged=std::max(duskChanged,static_cast<double>(std::abs(taps.wet.left-left)));
    }
    masterCheck(duskChanged>0.01,"input Dusk preset changes audio");
    auto duskNextStorage=std::make_unique<MixerSettings>(duskSettings); auto& duskNext=*duskNextStorage;duskNext.input.fx[0].duskPreset=0;
    duskNext.input.fx[0].dusk=DuskValues{1800,.25,.55,120,.35,.5,.2,.7};
    masterCheck(validMixerSettings(duskNext)&&duskMixer.configure(duskNext),
        "input Dusk live control update accepted");
    masterCheck(duskOracle.set(inputDuskSettings(duskNext.input.fx[0])),
        "input Dusk oracle live control update");
    for(int n=0;n<4096;++n){
        if(n%block==0)duskMixer.begin();
        const float left=0.15f*std::sin(static_cast<float>(n)*0.17f),right=-left;
        float expectedLeft=0,expectedRight=0;
        masterCheck(tickDusk(duskOracle,left,right,expectedLeft,expectedRight),"input Dusk oracle edit tick");
        const auto taps=duskMixer.process(left,right);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right)
            &&std::abs(taps.wet.left-expectedLeft)<1e-6f
            &&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input Dusk native live control smoothing parity");
    }
    auto duskSwitchStorage=std::make_unique<MixerSettings>(duskNext); auto& duskSwitch=*duskSwitchStorage;duskSwitch.input.fx[0].duskPreset=5;
    duskSwitch.input.fx[0].dusk=duskPresetValues[4];
    masterCheck(validMixerSettings(duskSwitch)&&duskMixer.configure(duskSwitch),
        "input Dusk live preset update accepted");
    masterCheck(duskOracle.set(inputDuskSettings(duskSwitch.input.fx[0])),
        "input Dusk oracle preset update");
    for(int n=0;n<8192;++n){
        if(n%block==0)duskMixer.begin();
        const float left=0.12f*std::sin(static_cast<float>(n)*0.19f);
        const float right=0.09f*std::sin(static_cast<float>(n)*0.23f);
        float expectedLeft=0,expectedRight=0;
        masterCheck(tickDusk(duskOracle,left,right,expectedLeft,expectedRight),"input Dusk oracle preset tick");
        const auto taps=duskMixer.process(left,right);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right)
            &&std::abs(taps.wet.left-expectedLeft)<1e-6f
            &&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input Dusk preset transition matches existing native DSP");
    }
    auto duskBypassStorage=std::make_unique<MixerSettings>(duskSwitch); auto& duskBypass=*duskBypassStorage;duskBypass.input.fx[0].enabled=false;
    masterCheck(validMixerSettings(duskBypass)&&duskMixer.configure(duskBypass),
        "input Dusk bypass config");
    for(int n=0;n<4096;++n){
        if(n%block==0)duskMixer.begin();
        const auto taps=duskMixer.process(0.125f,-0.0625f);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right),
            "input Dusk finite bypass ramp");
        if(n>=2048)masterCheck(taps.wet.left==taps.dry.left&&taps.wet.right==taps.dry.right,
            "input Dusk settled bypass bit identity");
    }
#ifdef AION_MASTER_RECORD_TESTS_EMBEDDED
    auto duskWatchStorage=std::make_unique<InputMixer>();
    auto& duskWatch=*duskWatchStorage;auto duskWatchSettingsStorage=std::make_unique<MixerSettings>(); auto& duskWatchSettings=*duskWatchSettingsStorage;
    duskWatchSettings.input.fx[0].backend=InputFxBackend::dusk;
    duskWatchSettings.input.fx[0].duskPreset=2;duskWatchSettings.input.fx[0].dusk=duskPresetValues[1];
    masterCheck(validMixerSettings(duskWatchSettings)&&duskWatch.configure(duskWatchSettings)
        &&duskWatch.canConfigure(),"input Dusk watched setup");
    duskWatch.prepare(48000);duskWatch.begin();
    auto duskWatchNextStorage=std::make_unique<MixerSettings>(duskWatchSettings); auto& duskWatchNext=*duskWatchNextStorage;duskWatchNext.input.fx[0].enabled=true;
    masterCheck(duskWatch.configure(duskWatchNext),"input Dusk watched enable admitted");
    const auto duskBefore=operations;watching=true;
    duskWatch.begin();for(int n=0;n<block;++n)(void)duskWatch.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==duskBefore,"input Dusk callback zero allocation/free");
    auto duskWatchEditStorage=std::make_unique<MixerSettings>(duskWatchNext); auto& duskWatchEdit=*duskWatchEditStorage;duskWatchEdit.input.fx[0].duskPreset=0;
    duskWatchEdit.input.fx[0].dusk[1]=.4;
    masterCheck(duskWatch.configure(duskWatchEdit),"input Dusk watched live edit admitted");
    const auto duskEditBefore=operations;watching=true;
    duskWatch.begin();for(int n=0;n<block;++n)(void)duskWatch.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==duskEditBefore,
        "input Dusk live edit callback zero allocation/free");
    auto duskWatchPresetStorage=std::make_unique<MixerSettings>(duskWatchEdit); auto& duskWatchPreset=*duskWatchPresetStorage;duskWatchPreset.input.fx[0].duskPreset=6;
    duskWatchPreset.input.fx[0].dusk=duskPresetValues[5];
    masterCheck(duskWatch.configure(duskWatchPreset),"input Dusk watched preset admitted");
    const auto duskPresetBefore=operations;watching=true;
    duskWatch.begin();for(int n=0;n<block*20;++n)(void)duskWatch.process(0.1f,-0.1f);
    watching=false;masterCheck(operations==duskPresetBefore,
        "input Dusk preset transition callback zero allocation/free");
#endif
#ifdef AION_MASTER_RECORD_TESTS_EMBEDDED
    // Bounded Dusk pool: queued live activations saturate atomically, recover
    // after audio consumes/retires old handles, and never allocate on callback.
    {
        auto poolMixerStorage=std::make_unique<InputMixer>();
        auto& poolMixer=*poolMixerStorage;auto poolBaseStorage=std::make_unique<MixerSettings>(); auto& poolBase=*poolBaseStorage;
        masterCheck(poolMixer.configure(poolBase)&&poolMixer.canConfigure(),"input Dusk pool base setup");
        poolMixer.prepare(48000);
        auto poolActiveStorage=std::make_unique<MixerSettings>(); auto& poolActive=*poolActiveStorage;
        poolActive.input.fx[0].backend=InputFxBackend::dusk;poolActive.input.fx[0].enabled=true;
        poolActive.input.fx[0].duskPreset=2;poolActive.input.fx[0].dusk=duskPresetValues[1];
        auto poolEmptyStorage=std::make_unique<MixerSettings>(); auto& poolEmpty=*poolEmptyStorage;
        for(std::size_t n=0;n<inputDuskPoolPerSlot;++n){
            masterCheck(poolMixer.configure(poolActive),"input Dusk pool activation admitted");
            masterCheck(poolMixer.configure(poolEmpty),"input Dusk pool deactivation admitted");
        }
        masterCheck(!poolMixer.configure(poolActive),
            "input Dusk bounded pool saturation rejects atomically");
        masterCheck(poolMixer.canConfigure(),
            "input Dusk saturated refusal leaves configuration capacity");
        poolMixer.begin();
        masterCheck(poolMixer.configure(poolActive),
            "input Dusk bounded pool recovers after audio retires handles");
        DuskSettings poolOracleSettings{};
        poolOracleSettings.values=poolActive.input.fx[0].dusk;
        poolOracleSettings.enabled=true;poolOracleSettings.preset=2;
        Dusk poolOracle;
        masterCheck(poolOracle.prepare(48000,poolOracleSettings,inputDuskSeed(0)),
            "input Dusk pool recovery oracle prepare");
        const auto poolBefore=operations;watching=true;
        poolMixer.begin();
        bool poolMatch=true;
        for(int n=0;n<4096;++n){
            const float left=0.11f*std::sin(static_cast<float>(n)*0.13f);
            const float right=-0.07f*std::sin(static_cast<float>(n)*0.17f);
            float expectedLeft=0,expectedRight=0;
            tickDusk(poolOracle,left,right,expectedLeft,expectedRight);
            const auto taps=poolMixer.process(left,right);
            if(std::abs(taps.wet.left-expectedLeft)>=1e-6f
                ||std::abs(taps.wet.right-expectedRight)>=1e-6f)poolMatch=false;
        }
        watching=false;
        masterCheck(poolMatch&&operations==poolBefore,
            "input Dusk recovered pool audio matches native DSP with zero callback allocation/free");
    }
    {
        auto adoptMixerStorage=std::make_unique<InputMixer>();
        auto& adoptMixer=*adoptMixerStorage;auto adoptBaseStorage=std::make_unique<MixerSettings>(); auto& adoptBase=*adoptBaseStorage;
        masterCheck(adoptMixer.configure(adoptBase)&&adoptMixer.canConfigure(),
            "input Dusk adopt base setup");
        adoptMixer.prepare(48000);adoptMixer.begin();
        auto adoptTargetStorage=std::make_unique<MixerSettings>(); auto& adoptTarget=*adoptTargetStorage;
        adoptTarget.input.fx[0].backend=InputFxBackend::dusk;adoptTarget.input.fx[0].enabled=true;
        adoptTarget.input.fx[0].duskPreset=6;adoptTarget.input.fx[0].dusk=duskPresetValues[5];
        masterCheck(validMixerSettings(adoptTarget)&&adoptMixer.prepareAdopt(adoptTarget,48000),
            "input Dusk project-open adoption staged off audio");
        DuskSettings adoptOracleSettings{};
        adoptOracleSettings.values=adoptTarget.input.fx[0].dusk;
        adoptOracleSettings.enabled=true;adoptOracleSettings.preset=6;
        Dusk adoptOracle;
        masterCheck(adoptOracle.prepare(48000,adoptOracleSettings,inputDuskSeed(0)),
            "input Dusk adopt oracle prepare");
        const auto adoptBefore=operations;watching=true;
        adoptMixer.adopt(adoptTarget);adoptMixer.begin();
        bool adoptMatch=true;
        for(int n=0;n<4096;++n){
            const float left=0.13f*std::sin(static_cast<float>(n)*0.11f);
            const float right=-0.09f*std::sin(static_cast<float>(n)*0.19f);
            float expectedLeft=0,expectedRight=0;
            tickDusk(adoptOracle,left,right,expectedLeft,expectedRight);
            const auto taps=adoptMixer.process(left,right);
            if(std::abs(taps.wet.left-expectedLeft)>=1e-6f
                ||std::abs(taps.wet.right-expectedRight)>=1e-6f)adoptMatch=false;
        }
        watching=false;
        masterCheck(adoptMatch&&operations==adoptBefore,
            "input Dusk project-open adoption callback zero allocation/free and native parity");
    }
    {
        auto reprepareMixerStorage=std::make_unique<InputMixer>();
        auto& reprepareMixer=*reprepareMixerStorage;auto reprepareSettingsStorage=std::make_unique<MixerSettings>(); auto& reprepareSettings=*reprepareSettingsStorage;
        auto& reprepareDusk=reprepareSettings.input.fx[0];
        reprepareDusk.backend=InputFxBackend::dusk;reprepareDusk.enabled=true;
        reprepareDusk.duskPreset=3;reprepareDusk.dusk=duskPresetValues[2];
        auto& reprepareEq=reprepareSettings.input.fx[1];
        reprepareEq.backend=InputFxBackend::equalizer;reprepareEq.enabled=true;
        reprepareEq.parameters[3]=1200;reprepareEq.parameters[4]=6;
        masterCheck(validMixerSettings(reprepareSettings)&&reprepareMixer.configure(reprepareSettings),
            "input Dusk re-prepare setup admitted");
        const auto checkReprepare=[&](double rateNow,const char* why){
            DuskSettings oracleDuskSettings{};
            oracleDuskSettings.values=reprepareDusk.dusk;oracleDuskSettings.enabled=true;
            oracleDuskSettings.preset=3;
            Dusk duskOracle;
            masterCheck(duskOracle.prepare(rateNow,oracleDuskSettings,inputDuskSeed(0)),why);
            SmoothedEqualizer eqOracle;
            masterCheck(eqOracle.prepare(rateNow,reprepareEq.parameters),why);
            const auto before=operations;watching=true;
            bool matched=true,dryExact=true;
            for(int n=0;n<4096;++n){
                if(n%block==0)reprepareMixer.begin();
                const float left=0.14f*std::sin(static_cast<float>(n)*0.13f);
                const float right=-0.1f*std::sin(static_cast<float>(n)*0.19f);
                float duskLeft=0,duskRight=0;
                masterCheck(tickDusk(duskOracle,left,right,duskLeft,duskRight),why);
                float expectedLeft=0,expectedRight=0;
                eqOracle.process(&duskLeft,&duskRight,&expectedLeft,&expectedRight,1);
                const auto taps=reprepareMixer.process(left,right);
                if(taps.dry.left!=left||taps.dry.right!=right)dryExact=false;
                if(std::abs(taps.wet.left-expectedLeft)>=1e-6f
                    ||std::abs(taps.wet.right-expectedRight)>=1e-6f)matched=false;
            }
            watching=false;
            masterCheck(dryExact&&matched&&operations==before,why);
        };
        reprepareMixer.prepare(48000);
        checkReprepare(48000.0,
            "input Dusk prepare keeps native DSP and other slots with exact DRY and zero callback allocation/free");
        reprepareMixer.prepare(48000);
        checkReprepare(48000.0,
            "input Dusk second prepare at same rate rebuilds native DSP with zero callback allocation/free");
        reprepareMixer.prepare(96000);
        checkReprepare(96000.0,
            "input Dusk prepare at changed rate rebuilds native DSP with exact DRY and zero callback allocation/free");
    }
#endif
    const auto tickZigZ=[](ZigZ& graph,float left,float right,float& outLeft,float& outRight) noexcept {
        const float inLeft[1]{left},inRight[1]{right};
        float resultLeft[1]{left},resultRight[1]{right};
        const bool ok=graph.process(std::span<const float>(inLeft,1),std::span<const float>(inRight,1),
            std::span<float>(resultLeft,1),std::span<float>(resultRight,1));
        outLeft=resultLeft[0];outRight=resultRight[0];
        return ok;
    };
    auto zigZMixerStorage=std::make_unique<InputMixer>();
    auto& zigZMixer=*zigZMixerStorage;auto zigZSettingsStorage=std::make_unique<MixerSettings>(); auto& zigZSettings=*zigZSettingsStorage;
    auto& zigZFx=zigZSettings.input.fx[0];
    zigZFx.backend=InputFxBackend::zigZ;zigZFx.enabled=true;
    zigZFx.zigZPreset=3;zigZFx.zigZ=zigZPresetValues[2];
    masterCheck(validMixerSettings(zigZSettings),"input ZigZ preset chain valid");
    auto mismatchedZigZStorage=std::make_unique<MixerSettings>(zigZSettings); auto& mismatchedZigZ=*mismatchedZigZStorage;mismatchedZigZ.input.fx[0].zigZPreset=2;
    masterCheck(!validMixerSettings(mismatchedZigZ),"input ZigZ preset/value mismatch rejected");
    auto outOfRangeZigZStorage=std::make_unique<MixerSettings>(zigZSettings); auto& outOfRangeZigZ=*outOfRangeZigZStorage;outOfRangeZigZ.input.fx[0].zigZPreset=0;
    outOfRangeZigZ.input.fx[0].zigZ[0]=32.1;
    masterCheck(!validMixerSettings(outOfRangeZigZ),"input ZigZ out-of-range rejected");
    auto nonFiniteZigZStorage=std::make_unique<MixerSettings>(zigZSettings); auto& nonFiniteZigZ=*nonFiniteZigZStorage;nonFiniteZigZ.input.fx[0].zigZPreset=0;
    nonFiniteZigZ.input.fx[0].zigZ[1]=std::numeric_limits<double>::infinity();
    masterCheck(!validMixerSettings(nonFiniteZigZ),"input ZigZ non-finite rejected");
    auto staleZigZStorage=std::make_unique<MixerSettings>(settings); auto& staleZigZ=*staleZigZStorage;staleZigZ.input.fx[0].zigZ[0]=2;
    masterCheck(!validMixerSettings(staleZigZ),"input ZigZ canonical state rejected on other backend");
    {
        auto reorderChainStorage=std::make_unique<InputFxChain>(); auto& reorderChain=*reorderChainStorage;
        reorderChain[0].backend=InputFxBackend::zigZ;reorderChain[0].enabled=true;
        reorderChain[0].zigZPreset=2;reorderChain[0].zigZ=zigZPresetValues[1];
        reorderChain[1].backend=InputFxBackend::equalizer;reorderChain[1].enabled=true;
        reorderChain[1].parameters[4]=7;
        masterCheck(reorderInputFx(reorderChain,"QZ")&&reorderChain[0].backend==InputFxBackend::equalizer
            &&reorderChain[1].backend==InputFxBackend::zigZ&&reorderChain[1].zigZPreset==2
            &&reorderChain[1].zigZ==zigZPresetValues[1],"input chain reorders ZigZ with retained settings");
        masterCheck(reorderInputFx(reorderChain,"ZQ")&&reorderChain[0].backend==InputFxBackend::zigZ
            &&reorderChain[0].zigZPreset==2&&reorderChain[1].backend==InputFxBackend::equalizer
            &&reorderChain[1].parameters[4]==7,"input chain reorders ZigZ back by stable letter");
        const auto preservedStorage=std::make_unique<InputFxChain>(reorderChain); auto& preserved=*preservedStorage;
        masterCheck(!reorderInputFx(reorderChain,"ZX")
            &&reorderChain[0].backend==preserved[0].backend&&reorderChain[0].zigZPreset==preserved[0].zigZPreset
            &&reorderChain[1].backend==preserved[1].backend&&reorderChain[1].parameters[4]==preserved[1].parameters[4],
            "invalid input chain order rejects without mutation");
    }
    masterCheck(zigZMixer.configure(zigZSettings),"input ZigZ configure");
    zigZMixer.prepare(48000);
    ZigZSettings zigZOracleSettings{};
    zigZOracleSettings.values=zigZFx.zigZ;zigZOracleSettings.enabled=true;zigZOracleSettings.preset=3;
    ZigZ zigZOracle;
    masterCheck(zigZOracle.prepare(48000,zigZOracleSettings),"input ZigZ oracle prepare");
    double zigZChanged=0;
    for(int n=0;n<8192;++n){
        if(n%block==0)zigZMixer.begin();
        const float left=0.2f*std::sin(static_cast<float>(n)*0.13f);
        const float right=-0.15f*std::sin(static_cast<float>(n)*0.21f);
        float expectedLeft=0,expectedRight=0;
        masterCheck(tickZigZ(zigZOracle,left,right,expectedLeft,expectedRight),"input ZigZ oracle tick");
        const auto taps=zigZMixer.process(left,right);
        masterCheck(taps.dry.left==left&&taps.dry.right==right,"input ZigZ exact DRY preservation");
        masterCheck(std::abs(taps.wet.left-expectedLeft)<1e-6f
            &&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input ZigZ existing native kernel parity");
        masterCheck(taps.performed.left==taps.wet.left&&taps.performed.right==taps.wet.right,
            "input ZigZ single processing before fader/pan");
        zigZChanged=std::max(zigZChanged,static_cast<double>(std::abs(taps.wet.left-left)));
    }
    masterCheck(zigZChanged>0.01,"input ZigZ preset changes audio");
    auto zigZNextStorage=std::make_unique<MixerSettings>(zigZSettings); auto& zigZNext=*zigZNextStorage;zigZNext.input.fx[0].zigZPreset=0;
    zigZNext.input.fx[0].zigZ=ZigZValues{12.5,.25,.75};
    masterCheck(validMixerSettings(zigZNext)&&zigZMixer.configure(zigZNext),
        "input ZigZ live control update accepted");
    masterCheck(zigZOracle.set(inputZigZSettings(zigZNext.input.fx[0])),
        "input ZigZ oracle live control update");
    for(int n=0;n<4096;++n){
        if(n%block==0)zigZMixer.begin();
        const float left=0.15f*std::sin(static_cast<float>(n)*0.17f),right=-left;
        float expectedLeft=0,expectedRight=0;
        masterCheck(tickZigZ(zigZOracle,left,right,expectedLeft,expectedRight),"input ZigZ oracle edit tick");
        const auto taps=zigZMixer.process(left,right);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right)
            &&std::abs(taps.wet.left-expectedLeft)<1e-6f
            &&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input ZigZ native live control smoothing parity");
    }
    auto zigZSwitchStorage=std::make_unique<MixerSettings>(zigZNext); auto& zigZSwitch=*zigZSwitchStorage;zigZSwitch.input.fx[0].zigZPreset=5;
    zigZSwitch.input.fx[0].zigZ=zigZPresetValues[4];
    masterCheck(validMixerSettings(zigZSwitch)&&zigZMixer.configure(zigZSwitch),
        "input ZigZ live preset update accepted");
    masterCheck(zigZOracle.set(inputZigZSettings(zigZSwitch.input.fx[0])),
        "input ZigZ oracle preset update");
    for(int n=0;n<8192;++n){
        if(n%block==0)zigZMixer.begin();
        const float left=0.12f*std::sin(static_cast<float>(n)*0.19f);
        const float right=0.09f*std::sin(static_cast<float>(n)*0.23f);
        float expectedLeft=0,expectedRight=0;
        masterCheck(tickZigZ(zigZOracle,left,right,expectedLeft,expectedRight),"input ZigZ oracle preset tick");
        const auto taps=zigZMixer.process(left,right);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right)
            &&std::abs(taps.wet.left-expectedLeft)<1e-6f
            &&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input ZigZ preset transition matches existing native DSP");
    }
    auto zigZBypassStorage=std::make_unique<MixerSettings>(zigZSwitch); auto& zigZBypass=*zigZBypassStorage;zigZBypass.input.fx[0].enabled=false;
    masterCheck(validMixerSettings(zigZBypass)&&zigZMixer.configure(zigZBypass),
        "input ZigZ bypass config");
    for(int n=0;n<4096;++n){
        if(n%block==0)zigZMixer.begin();
        const auto taps=zigZMixer.process(0.125f,-0.0625f);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right),
            "input ZigZ finite bypass ramp");
        if(n>=2048)masterCheck(taps.wet.left==taps.dry.left&&taps.wet.right==taps.dry.right,
            "input ZigZ settled bypass bit identity");
    }
#ifdef AION_MASTER_RECORD_TESTS_EMBEDDED
    {
        auto adoptMixerStorage=std::make_unique<InputMixer>();
        auto& adoptMixer=*adoptMixerStorage;auto adoptBaseStorage=std::make_unique<MixerSettings>(); auto& adoptBase=*adoptBaseStorage;
        masterCheck(adoptMixer.configure(adoptBase)&&adoptMixer.canConfigure(),
            "input ZigZ adopt base setup");
        adoptMixer.prepare(48000);adoptMixer.begin();
        auto adoptTargetStorage=std::make_unique<MixerSettings>(); auto& adoptTarget=*adoptTargetStorage;
        adoptTarget.input.fx[0].backend=InputFxBackend::zigZ;adoptTarget.input.fx[0].enabled=true;
        adoptTarget.input.fx[0].zigZPreset=6;adoptTarget.input.fx[0].zigZ=zigZPresetValues[5];
        masterCheck(validMixerSettings(adoptTarget)&&adoptMixer.prepareAdopt(adoptTarget,48000),
            "input ZigZ project-open adoption staged off audio");
        ZigZSettings adoptOracleSettings{};
        adoptOracleSettings.values=adoptTarget.input.fx[0].zigZ;
        adoptOracleSettings.enabled=true;adoptOracleSettings.preset=6;
        ZigZ adoptOracle;
        masterCheck(adoptOracle.prepare(48000,ZigZSettings{}),
            "input ZigZ adopt oracle prepare");
        masterCheck(adoptOracle.set(adoptOracleSettings),
            "input ZigZ adopt oracle applies target through existing set semantics");
        const auto adoptBefore=operations;watching=true;
        adoptMixer.adopt(adoptTarget);adoptMixer.begin();
        bool adoptMatch=true;
        for(int n=0;n<4096;++n){
            const float left=0.13f*std::sin(static_cast<float>(n)*0.11f);
            const float right=-0.09f*std::sin(static_cast<float>(n)*0.19f);
            float expectedLeft=0,expectedRight=0;
            tickZigZ(adoptOracle,left,right,expectedLeft,expectedRight);
            const auto taps=adoptMixer.process(left,right);
            if(std::abs(taps.wet.left-expectedLeft)>=1e-6f
                ||std::abs(taps.wet.right-expectedRight)>=1e-6f)adoptMatch=false;
        }
        watching=false;
        masterCheck(adoptMatch&&operations==adoptBefore,
            "input ZigZ project-open adoption callback zero allocation/free and native parity");
    }
#endif
    const auto tickGriz=[](Griz& graph,float left,float right,float& outLeft,float& outRight) noexcept {
        const float inLeft[1]{left},inRight[1]{right};
        float resultLeft[1]{left},resultRight[1]{right};
        const bool ok=graph.process(std::span<const float>(inLeft,1),std::span<const float>(inRight,1),
            std::span<float>(resultLeft,1),std::span<float>(resultRight,1));
        outLeft=resultLeft[0];outRight=resultRight[0];
        return ok;
    };
    auto grizMixerStorage=std::make_unique<InputMixer>();
    auto& grizMixer=*grizMixerStorage;
    // Keep the full MixerSettings copies on the heap: this test target keeps a
    // fixed 1 MiB stack reserve and the long driver already uses most of it.
    auto grizSettingsStorage=std::make_unique<MixerSettings>();
    auto& grizSettings=*grizSettingsStorage;
    auto& grizFx=grizSettings.input.fx[0];
    grizFx.backend=InputFxBackend::griz;grizFx.enabled=true;
    grizFx.grizPreset=2;grizFx.griz=grizPresetValues[1];
    masterCheck(validMixerSettings(grizSettings),"input Griz preset chain valid");
    auto grizVariant=std::make_unique<MixerSettings>(grizSettings);
    grizVariant->input.fx[0].grizPreset=1;
    masterCheck(!validMixerSettings(*grizVariant),"input Griz preset/value mismatch rejected");
    *grizVariant=grizSettings;grizVariant->input.fx[0].grizPreset=0;
    grizVariant->input.fx[0].griz[3]=1.5;
    masterCheck(!validMixerSettings(*grizVariant),"input Griz out-of-range rejected");
    *grizVariant=grizSettings;grizVariant->input.fx[0].grizPreset=0;
    grizVariant->input.fx[0].griz[0]=std::numeric_limits<double>::infinity();
    masterCheck(!validMixerSettings(*grizVariant),"input Griz non-finite rejected");
    *grizVariant=settings;grizVariant->input.fx[0].griz[0]=2;
    masterCheck(!validMixerSettings(*grizVariant),"input Griz canonical state rejected on other backend");
    {
        auto reorderChainStorage=std::make_unique<InputFxChain>(); auto& reorderChain=*reorderChainStorage;
        reorderChain[0].backend=InputFxBackend::griz;reorderChain[0].enabled=true;
        reorderChain[0].grizPreset=3;reorderChain[0].griz=grizPresetValues[2];
        reorderChain[1].backend=InputFxBackend::equalizer;reorderChain[1].enabled=true;
        reorderChain[1].parameters[4]=7;
        masterCheck(reorderInputFx(reorderChain,"QG")&&reorderChain[0].backend==InputFxBackend::equalizer
            &&reorderChain[1].backend==InputFxBackend::griz&&reorderChain[1].grizPreset==3
            &&reorderChain[1].griz==grizPresetValues[2],"input chain reorders Griz with retained settings");
        masterCheck(!reorderInputFx(reorderChain,"GX")
            &&reorderChain[0].backend==InputFxBackend::equalizer
            &&reorderChain[0].parameters[4]==7,"invalid input chain order rejects Griz without mutation");
    }
    masterCheck(grizMixer.configure(grizSettings),"input Griz configure");
    grizMixer.prepare(48000);
    GrizSettings grizOracleSettings{};
    grizOracleSettings.values=grizFx.griz;grizOracleSettings.enabled=true;grizOracleSettings.preset=2;
    Griz grizOracle;
    masterCheck(grizOracle.prepare(48000,grizOracleSettings),"input Griz oracle prepare");
    double grizChanged=0;
    for(int n=0;n<8192;++n){
        if(n%block==0)grizMixer.begin();
        const float left=0.2f*std::sin(static_cast<float>(n)*0.13f);
        const float right=-0.15f*std::sin(static_cast<float>(n)*0.21f);
        float expectedLeft=0,expectedRight=0;
        masterCheck(tickGriz(grizOracle,left,right,expectedLeft,expectedRight),"input Griz oracle tick");
        const auto taps=grizMixer.process(left,right);
        masterCheck(taps.dry.left==left&&taps.dry.right==right,"input Griz exact DRY preservation");
        masterCheck(std::abs(taps.wet.left-expectedLeft)<1e-6f
            &&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input Griz existing native kernel parity");
        grizChanged=std::max(grizChanged,static_cast<double>(std::abs(taps.wet.left-left)));
    }
    masterCheck(grizChanged>0.01,"input Griz preset changes audio");
    auto grizNext=std::make_unique<MixerSettings>(grizSettings);
    grizNext->input.fx[0].grizPreset=0;
    grizNext->input.fx[0].griz=GrizValues{8,1,.6,.4,12,1,1.1,0,.9};
    masterCheck(validMixerSettings(*grizNext)&&grizMixer.configure(*grizNext),
        "input Griz live control update accepted");
    masterCheck(grizOracle.set(inputGrizSettings(grizNext->input.fx[0])),
        "input Griz oracle live control update");
    for(int n=0;n<4096;++n){
        if(n%block==0)grizMixer.begin();
        const float left=0.15f*std::sin(static_cast<float>(n)*0.17f),right=-left;
        float expectedLeft=0,expectedRight=0;
        masterCheck(tickGriz(grizOracle,left,right,expectedLeft,expectedRight),"input Griz oracle edit tick");
        const auto taps=grizMixer.process(left,right);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right)
            &&std::abs(taps.wet.left-expectedLeft)<1e-6f
            &&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input Griz native live control smoothing parity");
    }
    auto grizBypass=std::make_unique<MixerSettings>(*grizNext);
    grizBypass->input.fx[0].enabled=false;
    masterCheck(validMixerSettings(*grizBypass)&&grizMixer.configure(*grizBypass),
        "input Griz bypass config");
    for(int n=0;n<4096;++n){
        if(n%block==0)grizMixer.begin();
        const auto taps=grizMixer.process(0.125f,-0.0625f);
        masterCheck(std::isfinite(taps.wet.left)&&std::isfinite(taps.wet.right),
            "input Griz finite bypass ramp");
        if(n>=2048)masterCheck(taps.wet.left==taps.dry.left&&taps.wet.right==taps.dry.right,
            "input Griz settled bypass bit identity");
    }
    masterCheck(grizMixer.configure(grizSettings),"input Griz re-prepare config");
    grizMixer.prepare(96000);
    Griz grizRateOracle;
    masterCheck(grizRateOracle.prepare(96000,grizOracleSettings),"input Griz 96k oracle prepare");
    for(int n=0;n<2048;++n){
        if(n%block==0)grizMixer.begin();
        const float left=0.11f*std::sin(static_cast<float>(n)*0.07f),right=0.09f*std::cos(static_cast<float>(n)*0.05f);
        float expectedLeft=0,expectedRight=0;
        masterCheck(tickGriz(grizRateOracle,left,right,expectedLeft,expectedRight),"input Griz 96k oracle tick");
        const auto taps=grizMixer.process(left,right);
        masterCheck(std::abs(taps.wet.left-expectedLeft)<1e-6f
            &&std::abs(taps.wet.right-expectedRight)<1e-6f,
            "input Griz prepare at a changed rate keeps native DSP parity");
    }
    masterCheck(validInputFxPresetName("A")&&validInputFxPresetName(std::string(inputFxPresetNameBytes,'x'))
        &&validInputFxPresetName("Guitar DI")&&validInputFxPresetName("\xC3\xA9" "tude"),
        "input FX preset name accepts bounded text and UTF-8");
    masterCheck(!validInputFxPresetName("")&&!validInputFxPresetName("   ")
        &&!validInputFxPresetName(std::string(inputFxPresetNameBytes+1,'x'))
        &&!validInputFxPresetName("bad\nname")&&!validInputFxPresetName(std::string("\xC3\x28",2))
        &&!validInputFxPresetName(std::string("\xC2\x80",2))
        &&!validInputFxPresetName(std::string("\xC2\x9F",2)),
        "input FX preset name rejects empty/overlong/control/invalid UTF-8");
    auto libraryStorage=std::make_unique<InputFxLibrary>(); auto& library=*libraryStorage;
    masterCheck(validInputFxLibrary(library)&&findInputFxPreset(library,1)==nullptr,
        "empty input FX preset library is valid");
    auto& chainFx=library.presets[0];chainFx.id=1;chainFx.name="Lead";
    chainFx.chain[0].backend=InputFxBackend::equalizer;chainFx.chain[0].enabled=true;
    chainFx.chain[0].parameters[4]=9;library.count=1;library.nextPresetId=2;
    masterCheck(validInputFxLibrary(library)&&findInputFxPreset(library,1)==&library.presets[0]
        &&findInputFxPreset(library,2)==nullptr,"input FX preset library validates stable IDs");
    auto duplicateStorage=std::make_unique<InputFxLibrary>(library); auto& duplicate=*duplicateStorage;duplicate.nextPresetId=3;duplicate.count=2;duplicate.presets[1]=library.presets[0];duplicate.presets[1].id=2;
    duplicate.presets[1].name="Lead";
    masterCheck(!validInputFxLibrary(duplicate),"input FX preset duplicate names rejected");
    duplicate.presets[1].name="Bass";
    masterCheck(validInputFxLibrary(duplicate),"unique preset names accepted");
    duplicate.presets[1].id=1;
    masterCheck(!validInputFxLibrary(duplicate),"duplicate preset IDs rejected");
    auto badChainStorage=std::make_unique<InputFxLibrary>(library); auto& badChain=*badChainStorage;badChain.presets[0].chain[0].parameters[4]=25;
    masterCheck(!validInputFxLibrary(badChain),"invalid preset FX chain rejected");
    auto futureIdStorage=std::make_unique<InputFxLibrary>(library); auto& futureId=*futureIdStorage;futureId.nextPresetId=1;
    masterCheck(!validInputFxLibrary(futureId),"preset ID anchor must exceed stored IDs");
    masterCheck(validUserChainOrder("QCD")&&validUserChainOrder("QQ")
        &&!validUserChainOrder("")&&!validUserChainOrder("qc")
        &&!validUserChainOrder(std::string(SignalChain::capacity+1,'Q')),
        "user chain order accepts bounded uppercase letters including repeats");
    {
        auto chainLibraryStorage=std::make_unique<InputFxLibrary>(); auto& chainLibrary=*chainLibraryStorage;
        chainLibrary.chainPresets[0]=aion::UserChainPreset{1,"Order A","QCD"};
        chainLibrary.chainPresetCount=1;chainLibrary.nextChainPresetId=2;
        masterCheck(validInputFxLibrary(chainLibrary)&&findUserChainPreset(chainLibrary,1)==&chainLibrary.chainPresets[0]
            &&findUserChainPreset(chainLibrary,2)==nullptr,"user chain preset library validates stable IDs");
        auto chainDuplicateStorage=std::make_unique<InputFxLibrary>(chainLibrary); auto& chainDuplicate=*chainDuplicateStorage;chainDuplicate.nextChainPresetId=3;chainDuplicate.chainPresetCount=2;
        chainDuplicate.chainPresets[1]=chainLibrary.chainPresets[0];chainDuplicate.chainPresets[1].id=2;
        masterCheck(!validInputFxLibrary(chainDuplicate),"user chain preset duplicate names rejected");
        chainDuplicate.chainPresets[1].name="Order B";
        masterCheck(validInputFxLibrary(chainDuplicate),"unique user chain preset names accepted");
        chainDuplicate.chainPresets[1].id=1;
        masterCheck(!validInputFxLibrary(chainDuplicate),"user chain preset duplicate IDs rejected");
        auto chainFutureStorage=std::make_unique<InputFxLibrary>(chainLibrary); auto& chainFuture=*chainFutureStorage;chainFuture.nextChainPresetId=1;
        masterCheck(!validInputFxLibrary(chainFuture),"user chain preset ID anchor must exceed stored IDs");
        auto chainTooManyStorage=std::make_unique<InputFxLibrary>(chainLibrary); auto& chainTooMany=*chainTooManyStorage;chainTooMany.chainPresetCount=userChainPresetCapacity+1;
        masterCheck(!validInputFxLibrary(chainTooMany),"user chain preset library capacity is bounded");
    }
    {
        auto presetChainStorage=std::make_unique<InputFxChain>(); auto& presetChain=*presetChainStorage;
        auto& presetFx=presetChain[0];
        presetFx.backend=InputFxBackend::equalizer;presetFx.enabled=true;
        presetFx.equalizerPreset=1;presetFx.parameters=eqPresetValues(1);
        masterCheck(validInputFxChain(presetChain),"input EQ stored preset matches native values");
        presetFx.parameters[4]=9;
        masterCheck(!validInputFxChain(presetChain),"input EQ stored preset parameter mismatch rejected");
        presetFx.equalizerPreset=static_cast<std::uint8_t>(eqPresetNames.size()+1);
        presetFx.parameters=eqDefaults();
        masterCheck(!validInputFxChain(presetChain),"input EQ preset ID outside catalog rejected");
        auto strayStorage=std::make_unique<InputFxChain>(); auto& stray=*strayStorage;
        stray[0].backend=InputFxBackend::drive;stray[0].equalizerPreset=1;
        masterCheck(!validInputFxChain(stray),"non-EQ input backend cannot carry an EQ preset");
    }
    std::cout<<"PASS input FX preset core: UTF-8/name bounds, stable ID/name uniqueness and valid FX-only chain\n";
    std::cout<<"PASS input EQ core "<<block<<": exact DRY, native stereo EQ/smoothing, bypass identity and bounded ownership\n";
    std::cout<<"PASS input Delay core "<<block<<": exact DRY, native Delay kernel/edit/bypass parity and bounded no-allocation ownership\n";
    std::cout<<"PASS input Drive core "<<block<<": exact DRY, native Drive kernel/edit/bypass parity and bounded no-allocation ownership\n";
    std::cout<<"PASS input Reverb core "<<block<<": exact DRY, native convolution kernel/edit/preset transition/bypass parity and bounded no-allocation ownership\n";
    std::cout<<"PASS input Dusk core "<<block<<": exact DRY, native Dusk kernel/edit/preset transition/bypass parity, bounded pool saturation/recovery, project-open adoption and zero callback allocation/free\n";
    return 0;
}

int inputFxProcessorTests(int block){
    using namespace aion;
    {
        InputFxChain chain{};
        chain[0].backend=InputFxBackend::drive;chain[0].drive[0]=23;chain[0].enabled=true;chain[0].drivePreset=2;
        chain[2].backend=InputFxBackend::drive;chain[2].drive[0]=67;
        masterCheck(reorderInputFx(chain,"TQT"),"input chain accepts repeated effect occurrences");
        masterCheck(chain[0].drive[0]==23&&chain[0].enabled&&chain[0].drivePreset==2
            &&chain[2].drive[0]==67&&!chain[2].enabled,"input chain preserves distinct settings/bypass/preset per occurrence");
        masterCheck(chain[1].backend==InputFxBackend::equalizer&&!chain[1].enabled,"new chain member starts bypassed");
        for(const auto invalid:{"QCDTBQCDTBQC","R","q","Q?"}){
            masterCheck(!reorderInputFx(chain,invalid),"input chain rejects capacity/unsupported/Reverse references");
            masterCheck(chain[0].drive[0]==23&&chain[2].drive[0]==67,"rejected input chain is atomic");
        }
        masterCheck(reorderInputFx(chain,""),"input chain supports explicit clear");
        for(const auto& fx:chain)masterCheck(fx.backend==InputFxBackend::empty,"input chain clear empties every slot");
    }
    MixerFixture f(block);f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",0.0);
    const auto set=f.mixerSet([](juce::DynamicObject& object){object.setProperty("trim",0.5);object.setProperty("fader",0.4);});
    masterCheck(static_cast<bool>(set.getProperty("ok",{})),"input FX trim/fader setup");
    const auto configure=[&](double gain){return f.mixerFx([&](juce::DynamicObject& object){
        object.setProperty("backend","native:eq");object.setProperty("enabled",true);
        auto* values=new juce::DynamicObject();values->setProperty("p1Freq",1200);values->setProperty("p1Gain",gain);
        object.setProperty("parameters",juce::var(values));
    });};
    masterCheck(static_cast<bool>(configure(12).getProperty("ok",{})),"input FX shared request accepted");
    const auto order=[&](const juce::var& letters){return f.mixerSet([&](juce::DynamicObject& object){object.setProperty("action","chain");object.setProperty("order",letters);});};
    masterCheck(static_cast<bool>(order("DQ").getProperty("ok",{})),"input chain shared native command accepted");
    const auto chainState=juce::JSON::toString(f.snapshot().getProperty("mixer",{}));
    for(const auto invalid:{juce::var("R"),juce::var("QCDTBQCDTBQC"),juce::var(123)})
        masterCheck(!static_cast<bool>(order(invalid).getProperty("ok",{})),"input chain shared command rejects invalid order");
    masterCheck(juce::JSON::toString(f.snapshot().getProperty("mixer",{}))==chainState,"input chain invalid request preserves mixer state");
    masterCheck(static_cast<bool>(order("Q").getProperty("ok",{})),"input chain restores EQ after reordering without losing values");
    masterCheck(!static_cast<bool>(f.mixerFx([](juce::DynamicObject& object){object.setProperty("expectedBackend","empty");object.setProperty("enabled",false);}).getProperty("ok",{})),"stale empty-slot edit cannot replace an occupied effect");
    masterCheck(!static_cast<bool>(f.mixerFx([](juce::DynamicObject& object){object.setProperty("expectedBackend",123);object.setProperty("enabled",false);}).getProperty("ok",{})),"placement guard rejects non-string identity");
    masterCheck(static_cast<bool>(f.mixerFx([](juce::DynamicObject& object){object.setProperty("expectedBackend","empty");object.setProperty("backend","native:eq");object.setProperty("enabled",true);}).getProperty("ok",{})),"rapid creation gestures can update the same newly-created backend");
    const auto savedOrder=f.mixerSet([](juce::DynamicObject& object){object.setProperty("action","savePreset");object.setProperty("name","Order-only regression");});
    masterCheck(static_cast<bool>(savedOrder.getProperty("ok",{})),"input order-only fixture saved");
    const auto orderId=savedOrder.getProperty("preset",{}).getProperty("id",{});
    masterCheck(static_cast<bool>(configure(6).getProperty("ok",{})),"input order-only fixture current settings differ");
    masterCheck(static_cast<bool>(order("DQ").getProperty("ok",{})),"input order-only fixture reordered");
    const auto recallOrder=f.mixerSet([&](juce::DynamicObject& object){object.setProperty("action","applyChainPreset");object.setProperty("presetId",orderId);});
    masterCheck(static_cast<bool>(recallOrder.getProperty("ok",{})),"input chain preset order command accepted");
    const auto recalledFx=f.snapshot().getProperty("mixer",{}).getProperty("inputs",{})[0].getProperty("fxSlots",{});
    masterCheck(recalledFx.size()==1&&recalledFx[0].getProperty("backend",{}).toString()=="native:eq"
        &&static_cast<double>(recalledFx[0].getProperty("parameters",{}).getProperty("p1Gain",{}))==6.0,
        "input chain preset recalls order without restoring saved effect settings");
    masterCheck(!static_cast<bool>(f.mixerSet([](juce::DynamicObject& object){object.setProperty("action","applyChainPreset");object.setProperty("presetId",0);}).getProperty("ok",{})),"input chain preset rejects unknown identity");
    masterCheck(static_cast<bool>(f.mixerSet([&](juce::DynamicObject& object){object.setProperty("action","deletePreset");object.setProperty("presetId",orderId);}).getProperty("ok",{})),"input order-only fixture cleaned");
    masterCheck(static_cast<bool>(configure(12).getProperty("ok",{})),"input EQ settings restored after order-only regression");
    {
        const auto curve=f.call([&](juce::DynamicObject& object){
            object.setProperty("operation","equalizer");object.setProperty("action","curve");
            object.setProperty("inputId",0);object.setProperty("slot",0);
        });
        masterCheck(static_cast<bool>(curve.getProperty("ok",{}))
            &&curve.getProperty("points",{}).size()==256
            &&curve.getProperty("ranges",{}).size()==6
            &&static_cast<double>(curve.getProperty("maximum",{}))>0,
            "input EQ curve shares native response calculation");
        const auto width=f.mixerFx([](juce::DynamicObject& object){
            auto* width=new juce::DynamicObject();
            width->setProperty("band",1);width->setProperty("edge",1800.0);
            object.setProperty("width",juce::var(width));
        });
        masterCheck(static_cast<bool>(width.getProperty("ok",{})),"input EQ bandwidth edit accepted");
        const auto withed=f.snapshot().getProperty("mixer",{}).getProperty("inputs",{})[0].getProperty("fxSlots",{})[0];
        const double changedQ=static_cast<double>(withed.getProperty("parameters",{}).getProperty("p1Q",{}));
        float expectedQ=0;
        masterCheck(eqPeakQ(1200.0f,1800.0,48000.0,expectedQ)
            &&std::abs(changedQ-expectedQ)<1e-6,"input EQ bandwidth uses native Q calculation");
        masterCheck(!static_cast<bool>(f.mixerFx([](juce::DynamicObject& object){
            auto* width=new juce::DynamicObject();width->setProperty("band",1);width->setProperty("edge",1800.0);
            auto* values=new juce::DynamicObject();values->setProperty("p1Gain",1.0);
            object.setProperty("width",juce::var(width));object.setProperty("parameters",juce::var(values));
        }).getProperty("ok",{})),"input EQ bandwidth rejects combined edits");
        masterCheck(static_cast<bool>(f.mixerFx([](juce::DynamicObject& object){object.setProperty("reset",true);}).getProperty("ok",{})),
            "input FX reset accepted");
        const auto reset=f.call([&](juce::DynamicObject& object){
            object.setProperty("operation","equalizer");object.setProperty("action","curve");
            object.setProperty("inputId",0);object.setProperty("slot",0);
        });
        masterCheck(static_cast<bool>(reset.getProperty("ok",{}))
            &&static_cast<double>(reset.getProperty("equalizer",{}).getProperty("values",{}).getProperty("p1Freq",{}))==1000.0
            &&static_cast<double>(reset.getProperty("equalizer",{}).getProperty("values",{}).getProperty("p1Q",{}))
                ==static_cast<double>(eqDefaults()[5]),
            "input FX reset restores native defaults");
        const auto eqSlot=[&]{
            return f.snapshot().getProperty("mixer",{}).getProperty("inputs",{})[0]
                .getProperty("fxSlots",{})[0];
        };
        const auto eqCurve=[&]{
            return f.call([&](juce::DynamicObject& object){
                object.setProperty("operation","equalizer");object.setProperty("action","curve");
                object.setProperty("inputId",0);object.setProperty("slot",0);
            });
        };
        {
            const auto applied=f.mixerFx([](juce::DynamicObject& object){object.setProperty("preset","Drums");});
            masterCheck(static_cast<bool>(applied.getProperty("ok",{})),"input EQ preset command accepted");
            const auto slot=eqSlot();
            masterCheck(slot.getProperty("preset",{}).toString()=="Drums"
                &&static_cast<double>(slot.getProperty("parameters",{}).getProperty("p1Gain",{}))
                    ==static_cast<double>(eqPresetValues(1)[4]),
                "input EQ preset stores its canonical name and native parameters");
            const auto presetCurve=eqCurve();
            masterCheck(static_cast<bool>(presetCurve.getProperty("ok",{}))
                &&presetCurve.getProperty("equalizer",{}).getProperty("preset",{}).toString()=="Drums",
                "input EQ curve settings expose the stored preset name");
            const auto combined=f.mixerFx([](juce::DynamicObject& object){
                object.setProperty("preset","Drums");
                auto* values=new juce::DynamicObject();values->setProperty("p1Gain",1.0);
                object.setProperty("parameters",juce::var(values));
            });
            masterCheck(!static_cast<bool>(combined.getProperty("ok",{}))
                &&eqSlot().getProperty("preset",{}).toString()=="Drums",
                "input EQ rejects combined preset/parameter writes atomically");
            const auto manual=f.mixerFx([](juce::DynamicObject& object){
                auto* values=new juce::DynamicObject();values->setProperty("p1Gain",5.0);
                object.setProperty("parameters",juce::var(values));
            });
            masterCheck(static_cast<bool>(manual.getProperty("ok",{}))
                &&eqSlot().getProperty("preset",{}).toString().isEmpty()
                &&static_cast<double>(eqSlot().getProperty("parameters",{}).getProperty("p1Gain",{}))==5.0,
                "manual input EQ parameter edit clears the stored preset");
            const auto width=f.mixerFx([](juce::DynamicObject& object){
                auto* width=new juce::DynamicObject();width->setProperty("band",2);width->setProperty("edge",900.0);
                object.setProperty("width",juce::var(width));
            });
            masterCheck(static_cast<bool>(width.getProperty("ok",{}))
                &&eqSlot().getProperty("preset",{}).toString().isEmpty(),
                "input EQ bandwidth edit clears the stored preset");
            masterCheck(static_cast<bool>(f.mixerFx([](juce::DynamicObject& object){object.setProperty("preset","Vocal Presence");}).getProperty("ok",{}))
                &&eqSlot().getProperty("preset",{}).toString()=="Vocal Presence",
                "input EQ preset reapplied after manual edits");
            masterCheck(!static_cast<bool>(f.mixerFx([](juce::DynamicObject& object){object.setProperty("preset","Not A Preset");}).getProperty("ok",{}))
                &&eqSlot().getProperty("preset",{}).toString()=="Vocal Presence",
                "unknown input EQ preset rejected without changing state");
            masterCheck(static_cast<bool>(f.mixerFx([](juce::DynamicObject& object){object.setProperty("reset",true);}).getProperty("ok",{}))
                &&eqSlot().getProperty("preset",{}).toString().isEmpty(),
                "input EQ reset clears the stored preset");
            masterCheck(static_cast<bool>(f.mixerFx([](juce::DynamicObject& object){object.setProperty("preset","Drums");}).getProperty("ok",{})),"input EQ preset fixture for full preset");
            const auto savedEq=f.mixerSet([](juce::DynamicObject& object){
                object.setProperty("action","savePreset");object.setProperty("name","EQ preset fixture");
            });
            const auto savedEqSlots=savedEq.getProperty("preset",{}).getProperty("fxSlots",{});
            masterCheck(static_cast<bool>(savedEq.getProperty("ok",{}))
                &&savedEqSlots.isArray()&&savedEqSlots.size()>0
                &&savedEqSlots[0].getProperty("preset",{}).toString()=="Drums",
                "input full preset captures the stored EQ preset");
            const auto eqPresetId=savedEq.getProperty("preset",{}).getProperty("id",{});
            masterCheck(static_cast<bool>(f.mixerFx([](juce::DynamicObject& object){object.setProperty("preset","Bass");}).getProperty("ok",{})),
                "input EQ preset changed before full preset recall");
            masterCheck(static_cast<bool>(f.mixerSet([&](juce::DynamicObject& object){
                object.setProperty("action","applyPreset");object.setProperty("presetId",eqPresetId);
            }).getProperty("ok",{})),"input EQ full preset apply accepted");
            masterCheck(eqSlot().getProperty("preset",{}).toString()=="Drums"
                &&static_cast<double>(eqSlot().getProperty("parameters",{}).getProperty("p1Gain",{}))
                    ==static_cast<double>(eqPresetValues(1)[4]),
                "input full preset apply restores the stored EQ preset atomically");
            masterCheck(static_cast<bool>(f.mixerSet([&](juce::DynamicObject& object){
                object.setProperty("action","deletePreset");object.setProperty("presetId",eqPresetId);
            }).getProperty("ok",{})),"input EQ preset fixture cleaned");
        }
        const auto setComp=f.mixerFx([](juce::DynamicObject& object){
            object.setProperty("backend","native:compressor");object.setProperty("enabled",true);
        });
        masterCheck(static_cast<bool>(setComp.getProperty("ok",{})),"input Compressor fixture accepted");
        const auto compCurve=f.call([&](juce::DynamicObject& object){
            object.setProperty("operation","compressor");object.setProperty("action","curve");
            object.setProperty("inputId",0);object.setProperty("slot",0);
        });
        masterCheck(static_cast<bool>(compCurve.getProperty("ok",{}))
            &&compCurve.getProperty("points",{}).size()==321,"input Compressor curve shares native response calculation");
        masterCheck(!static_cast<bool>(f.call([&](juce::DynamicObject& object){
            object.setProperty("operation","equalizer");object.setProperty("action","curve");
            object.setProperty("inputId",0);object.setProperty("slot",0);
        }).getProperty("ok",{})),"input EQ curve rejects non-EQ backend");
        masterCheck(static_cast<bool>(f.mixerFx([](juce::DynamicObject& object){object.setProperty("reset",true);}).getProperty("ok",{})),
            "input Compressor reset accepted");
        {
            struct ResetCase{const char* backend;const char* parameter;double value;};
            for(const auto& item:{ResetCase{"native:delay","time",0.375},ResetCase{"native:drive","amount",40.0},
                ResetCase{"native:reverb","volume",1.0},ResetCase{"native:dusk","time",1500.0}}){
                masterCheck(static_cast<bool>(f.mixerFx([&](juce::DynamicObject& object){
                    object.setProperty("backend",item.backend);
                    auto* values=new juce::DynamicObject();values->setProperty(item.parameter,item.value==1.0?2.0:item.value+1.0);
                    object.setProperty("parameters",juce::var(values));
                }).getProperty("ok",{})),"input reset fixture accepted");
                masterCheck(static_cast<bool>(f.mixerFx([&](juce::DynamicObject& object){object.setProperty("reset",true);}).getProperty("ok",{})),
                    "input reset accepted for all backends");
                const auto fxSlot=f.snapshot().getProperty("mixer",{}).getProperty("inputs",{})[0].getProperty("fxSlots",{})[0];
                masterCheck(fxSlot.getProperty("backend",{}).toString()==item.backend
                    &&fxSlot.getProperty("preset",{}).toString().isEmpty()
                    &&std::abs(static_cast<double>(fxSlot.getProperty("parameters",{}).getProperty(item.parameter,{}))-item.value)<1e-6,
                    "input reset restores native defaults and clears preset");
            }
        }
        masterCheck(static_cast<bool>(configure(12).getProperty("ok",{})),"input EQ fixture restored after shared curve checks");
    }
    masterCheck(!static_cast<bool>(configure(24.0000001).getProperty("ok",{})),"input FX rejects out-of-range before float rounding");
    const auto bad=f.mixerFx([](juce::DynamicObject& object){
        auto* values=new juce::DynamicObject();values->setProperty("notAParameter",1);
        object.setProperty("parameters",juce::var(values));
    });
    masterCheck(!static_cast<bool>(bad.getProperty("ok",{})),"input FX rejects unknown parameters");
    const auto badSlot=f.mixerFx([](juce::DynamicObject& object){object.setProperty("slot",static_cast<int>(inputFxCapacity));object.setProperty("enabled",true);});
    masterCheck(!static_cast<bool>(badSlot.getProperty("ok",{})),"input FX bounded slot admission");
    f.pump(2048);
    const auto take=f.historyRoot.getChildFile("fx-master.wav");
    constexpr int frames=2048;
    auto run=runProcessorMaster(f,frames,0.5f,-0.25f,take);
    auto decode=[&](const char* suffix){
        const auto bytes=readMasterFile(f.historyRoot.getChildFile(juce::String("fx-master.input0-")+suffix+".wav"));
        WavData audio;masterCheck(decodeWavProjectFloat32(bytes,48000,frames,audio)==WavDecodeStatus::ok,"input FX stem decode");
        return audio;
    };
    const auto dry=decode("dry"),wet=decode("wet");
    auto parameters=eqDefaults();parameters[3]=1200;parameters[4]=12;
    SmoothedEqualizer oracle;masterCheck(oracle.prepare(48000,parameters),"input FX recorder oracle");
    for(int n=0;n<frames;++n){
        const float left=0.25f,right=-0.125f;float expectedLeft=0,expectedRight=0;
        oracle.process(&left,&right,&expectedLeft,&expectedRight,1);
        masterCheck(dry.left[n]==0.5f&&dry.right[n]==-0.25f,"input FX recorded DRY exact");
        masterCheck(std::abs(wet.left[n]-expectedLeft)<1e-6f&&std::abs(wet.right[n]-expectedRight)<1e-6f,"input FX recorded WET kernel parity");
        masterCheck(std::abs(run.takeLeft[n]-expectedLeft*0.4f)<1e-6f&&std::abs(run.takeRight[n]-expectedRight*0.4f)<1e-6f,"input FX master gets single post-effect fader contribution");
        masterCheck(run.monitorLeft[n]==0&&run.monitorRight[n]==0,"input FX capture independent of monitor disable");
    }
    // Armed-loop capture consumes the same effected WET stream, independent
    // of performed mute/solo/monitor; the DRY selection preserves its source.
    std::array<std::pair<std::vector<float>,std::vector<float>>,2> captures;
    for(int tap=0;tap<2;++tap){
        auto engine=std::make_unique<Engine>();engine->prepare(48000,8192);
        engine->setMonitoring(false);engine->configureSync({SyncMode::off,120,1,4,4,false,false});engine->setAutoPlay(false);
        MixerSettings settings{};settings.input.trim=0.5f;settings.input.mute=true;settings.input.solo=true;
        settings.input.loopCaptureTap=tap==0?LoopCaptureTap::wet:LoopCaptureTap::dry;
        settings.input.fx[0].backend=InputFxBackend::equalizer;settings.input.fx[0].enabled=true;
        settings.input.fx[0].parameters=parameters;
        masterCheck(engine->configureMixer(settings),"input EQ armed-loop mixer setup");
        feedEngineConstant(*engine,block,2048,0,0);
        captures[tap]=recordAndExportEngineLoop(*engine,block,2048,0.4f,-0.2f,1);
    }
    SmoothedEqualizer captureOracle;masterCheck(captureOracle.prepare(48000,parameters),"input EQ loop oracle");
    std::vector<float> expectedLeft(2048),expectedRight(2048);
    for(std::size_t n=0;n<2048;++n){
        const float left=0.2f,right=-0.1f;
        captureOracle.process(&left,&right,&expectedLeft[n],&expectedRight[n],1);
    }
    // Finalization repairs the clip seam across samples. Feed the independently
    // processed PCM through that same native capture/finalization path rather
    // than assume its conditioner is a per-sample multiplicative envelope.
    auto referenceEngine=std::make_unique<Engine>();referenceEngine->prepare(48000,8192);
    referenceEngine->setMonitoring(false);referenceEngine->configureSync({SyncMode::off,120,1,4,4,false,false});referenceEngine->setAutoPlay(false);
    feedEngineConstant(*referenceEngine,block,2048,0,0);
    auto expectedCapture=recordAndExportEngineLoop(*referenceEngine,block,2048,0,0,1,&expectedLeft,&expectedRight);
    auto dryReferenceEngine=std::make_unique<Engine>();dryReferenceEngine->prepare(48000,8192);
    dryReferenceEngine->setMonitoring(false);dryReferenceEngine->configureSync({SyncMode::off,120,1,4,4,false,false});dryReferenceEngine->setAutoPlay(false);
    feedEngineConstant(*dryReferenceEngine,block,2048,0,0);
    auto expectedDry=recordAndExportEngineLoop(*dryReferenceEngine,block,2048,0.4f,-0.2f,1);
    for(std::size_t n=0;n<2048;++n){
        masterCheck(std::abs(captures[0].first[n]-expectedCapture.first[n])<1e-6f
            &&std::abs(captures[0].second[n]-expectedCapture.second[n])<1e-6f,"input EQ WET loop matches native-EQ PCM through the complete capture conditioner");
        masterCheck(captures[1].first[n]==expectedDry.first[n]&&captures[1].second[n]==expectedDry.second[n],"input EQ DRY loop is unchanged by the input effect");
    }
    juce::MemoryBlock saved;f.p->getStateInformation(saved);
    MixerFixture restored(block);restored.p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));restored.pump(2048);
    const auto mixer=restored.snapshot().getProperty("mixer",{});
    const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
    const auto effects=strip.getProperty("fxSlots",{});
    masterCheck(effects.isArray()&&effects.getArray()->size()==1,"input FX state slot roundtrip");
    const auto effect=(*effects.getArray())[0];
    masterCheck(effect.getProperty("backend",{}).toString()=="native:eq"&&static_cast<bool>(effect.getProperty("enabled",{}))
        &&static_cast<double>(effect.getProperty("parameters",{}).getProperty("p1Gain",{}))==12,"input FX restored identity/enable/parameters");
    // Malformed/unknown FX payloads must preserve the complete accepted state.
    for(int malformed=0;malformed<4;++malformed){
        auto bad=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        auto* slots=bad->getChildByName("MixerState")->getChildByName("InputStrip")->getChildByName("FxSlots");
        auto* slot=slots->getChildElement(0);
        if(malformed==0)slot->setAttribute("backend","unknown:effect");
        else if(malformed==1)slots->addChildElement(new juce::XmlElement(*slot));
        else if(malformed==2)slot->getChildByName("Parameters")->setAttribute("p1Gain","25");
        else slot->getChildByName("Parameters")->setAttribute("p1Gain","nan");
        juce::MemoryBlock invalid;f.p->copyXmlToBinary(*bad,invalid);
        restored.p->setStateInformation(invalid.getData(),static_cast<int>(invalid.getSize()));
        const auto current=restored.snapshot().getProperty("mixer",{});
        const auto currentStrip=(*current.getProperty("inputs",{}).getArray())[0];
        const auto currentFx=(*currentStrip.getProperty("fxSlots",{}).getArray())[0];
        masterCheck(currentFx.getProperty("backend",{}).toString()=="native:eq"
            &&static_cast<double>(currentFx.getProperty("parameters",{}).getProperty("p1Gain",{}))==12,
            "malformed input FX restore preserves accepted chain");
    }
    // Stored EQ preset roundtrip, mismatch rejection and legacy optional-field load.
    masterCheck(static_cast<bool>(f.mixerFx([](juce::DynamicObject& object){object.setProperty("preset","Drums");}).getProperty("ok",{})),
        "input EQ preset fixture before state roundtrip");
    juce::MemoryBlock presetSaved;f.p->getStateInformation(presetSaved);
    MixerFixture presetRestored(block);
    presetRestored.p->setStateInformation(presetSaved.getData(),static_cast<int>(presetSaved.getSize()));presetRestored.pump(2048);
    const auto presetRoundtrip=presetRestored.snapshot().getProperty("mixer",{}).getProperty("inputs",{})[0]
        .getProperty("fxSlots",{})[0];
    masterCheck(presetRoundtrip.getProperty("backend",{}).toString()=="native:eq"
        &&presetRoundtrip.getProperty("preset",{}).toString()=="Drums"
        &&static_cast<double>(presetRoundtrip.getProperty("parameters",{}).getProperty("p1Gain",{}))
            ==static_cast<double>(eqPresetValues(1)[4]),
        "input EQ stored preset persists and restores through MixerState");
    {
        auto badPreset=f.p->getXmlFromBinary(presetSaved.getData(),static_cast<int>(presetSaved.getSize()));
        auto* eqSlotXml=badPreset->getChildByName("MixerState")->getChildByName("InputStrip")
            ->getChildByName("FxSlots")->getChildElement(0);
        eqSlotXml->setAttribute("preset","2");
        juce::MemoryBlock mismatch;f.p->copyXmlToBinary(*badPreset,mismatch);
        presetRestored.p->setStateInformation(mismatch.getData(),static_cast<int>(mismatch.getSize()));
        const auto preserved=presetRestored.snapshot().getProperty("mixer",{}).getProperty("inputs",{})[0]
            .getProperty("fxSlots",{})[0];
        masterCheck(preserved.getProperty("preset",{}).toString()=="Drums",
            "mismatched input EQ preset/parameters state rejected atomically");
        auto legacyPreset=f.p->getXmlFromBinary(presetSaved.getData(),static_cast<int>(presetSaved.getSize()));
        legacyPreset->getChildByName("MixerState")->getChildByName("InputStrip")
            ->getChildByName("FxSlots")->getChildElement(0)->removeAttribute("preset");
        juce::MemoryBlock legacyField;f.p->copyXmlToBinary(*legacyPreset,legacyField);
        presetRestored.p->setStateInformation(legacyField.getData(),static_cast<int>(legacyField.getSize()));
        const auto legacyLoaded=presetRestored.snapshot().getProperty("mixer",{}).getProperty("inputs",{})[0]
            .getProperty("fxSlots",{})[0];
        masterCheck(legacyLoaded.getProperty("preset",{}).toString().isEmpty()
            &&static_cast<double>(legacyLoaded.getProperty("parameters",{}).getProperty("p1Gain",{}))
                ==static_cast<double>(eqPresetValues(1)[4]),
            "legacy input EQ state without optional preset field loads as custom");
    }
    // Existing v1 state with an empty slot container still loads and resets FX.
    auto xml=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    auto* mixerXml=xml->getChildByName("MixerState");masterCheck(mixerXml!=nullptr,"input FX state XML");
    mixerXml->setAttribute("version",1);
    mixerXml->removeChildElement(mixerXml->getChildByName("InputFxLibrary"),true);
    mixerXml->getChildByName("InputStrip")->getChildByName("FxSlots")->deleteAllChildElements();
    juce::MemoryBlock legacy;f.p->copyXmlToBinary(*xml,legacy);
    restored.p->setStateInformation(legacy.getData(),static_cast<int>(legacy.getSize()));restored.pump(2048);
    const auto legacyMixer=restored.snapshot().getProperty("mixer",{});
    const auto legacyStrip=(*legacyMixer.getProperty("inputs",{}).getArray())[0];
    masterCheck(legacyStrip.getProperty("fxSlots",{}).getArray()->isEmpty(),"legacy v1 empty chain resets native input FX");
    std::cout<<"PASS input EQ processor "<<block<<": exact aligned dry/wet/master, monitor isolation, protocol bounds and versioned state/legacy load\n";
    return 0;
}

int inputFxCompressorProcessorTests(int block){
    using namespace aion;
    MixerFixture f(block);f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",0.0);
    const auto command=[&](const char* action,const std::function<void(juce::DynamicObject&)>& build={}){
        return f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action",action);o.setProperty("inputId",0);
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
            if(build)build(o);
        });
    };
    const auto fxRequest=[&](const std::function<void(juce::DynamicObject&)>& build){
        return f.mixerFx(build);
    };
    const auto slot0=[&](){
        const auto mixer=f.snapshot().getProperty("mixer",{});
        const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
        const auto slots=strip.getProperty("fxSlots",{}).getArray();
        juce::var found;
        if(slots)for(const auto& slot: *slots)if(static_cast<int>(slot.getProperty("slot",{}))==0)found=slot;
        return found;
    };
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",1);o.setProperty("backend","native:eq");o.setProperty("enabled",true);
        auto* values=new juce::DynamicObject();values->setProperty("p1Gain",5);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Compressor fixture other slot");
    // Track compressor settings must remain independent and unchanged.
    auto trackComp=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","compressor");o.setProperty("track",0);o.setProperty("action","set");
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis())+3000);
        auto* values=new juce::DynamicObject();values->setProperty("threshold",-22);values->setProperty("ratio",6);
        values->setProperty("gain",3.5);o.setProperty("values",juce::var(values));
    });
    masterCheck(static_cast<bool>(trackComp.getProperty("ok",{})),"track Compressor fixture accepted");
    f.pump(block);
    const auto trackCompBefore=juce::JSON::toString(f.snapshot().getProperty("tracks",{}).getArray()->getUnchecked(0).getProperty("compressor",{}),false);
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){o.setProperty("backend","native:unknown");}).getProperty("ok",{})),
        "input Compressor rejects unknown backend");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:compressor");o.setProperty("preset","unknown");
    }).getProperty("ok",{})),"input Compressor rejects unknown preset");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:compressor");o.setProperty("preset","drums");
        auto* values=new juce::DynamicObject();values->setProperty("threshold",-20);o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Compressor rejects preset plus parameters");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:compressor");
        auto* values=new juce::DynamicObject();values->setProperty("release",0.009999);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Compressor rejects parameter below decimal minimum");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:compressor");
        auto* values=new juce::DynamicObject();values->setProperty("unknown",1);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Compressor rejects unknown parameter");
    masterCheck(!slot0().isObject(),"rejected input Compressor requests leave the empty slot untouched");
    auto presetReply=fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:compressor");o.setProperty("preset","drums");
    });
    masterCheck(static_cast<bool>(presetReply.getProperty("ok",{})),"input Compressor preset selected");
    const auto drums=compressorPresetValues(3);
    auto stored=slot0();
    masterCheck(stored.getProperty("backend",{}).toString()=="native:compressor"
        &&!static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="drums"
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("threshold",{}))-drums[0])<1e-6
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("ratio",{}))-drums[1])<1e-6
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("gain",{}))-drums[5])<1e-6,
        "input Compressor preset stores backend, bypass and frozen native values");
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:compressor");o.setProperty("enabled",true);
    }).getProperty("ok",{})),"input Compressor enabled through generation-bound fx request");
    stored=slot0();
    masterCheck(static_cast<bool>(stored.getProperty("enabled",{}))&&stored.getProperty("preset",{}).toString()=="drums",
        "input Compressor enable keeps the selected preset values");
    const auto presetSave=command("savePreset",[](juce::DynamicObject& o){o.setProperty("name","Comp Drums");});
    masterCheck(static_cast<bool>(presetSave.getProperty("ok",{}))
        &&presetSave.getProperty("preset",{}).getProperty("fxSlots",{}).getArray()->size()==2,
        "input FX library captures Compressor and other slots");
    const auto presetId=static_cast<juce::int64>(presetSave.getProperty("preset",{}).getProperty("id",{}));
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:compressor");
        auto* values=new juce::DynamicObject();values->setProperty("gain",4.5);values->setProperty("ratio",8);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Compressor parameter update accepted");
    stored=slot0();
    masterCheck(stored.getProperty("preset",{}).toString().isEmpty()
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("gain",{}))-4.5)<1e-6
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("ratio",{}))-8)<1e-6
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("threshold",{}))-drums[0])<1e-6,
        "input Compressor parameter edit resets preset and keeps other compressor parameters");
    const auto applied=command("applyPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",presetId);});
    masterCheck(static_cast<bool>(applied.getProperty("ok",{})),"input FX library apply restores Compressor chain");
    stored=slot0();
    const auto restoredMixer=f.snapshot().getProperty("mixer",{});
    const auto restoredSlots=(*restoredMixer.getProperty("inputs",{}).getArray())[0].getProperty("fxSlots",{}).getArray();
    masterCheck(restoredSlots&&restoredSlots->size()==2
        &&stored.getProperty("backend",{}).toString()=="native:compressor"
        &&static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="drums"
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("ratio",{}))-drums[1])<1e-6
        &&static_cast<int>((*restoredSlots)[1].getProperty("slot",{}))==1
        &&std::abs(static_cast<double>((*restoredSlots)[1].getProperty("parameters",{}).getProperty("p1Gain",{}))-5)<1e-6,
        "input FX library apply restores Compressor and EQ slots together");
    const auto trackCompAfter=juce::JSON::toString(f.snapshot().getProperty("tracks",{}).getArray()->getUnchecked(0).getProperty("compressor",{}),false);
    masterCheck(trackCompBefore==trackCompAfter,"input Compressor edits preserve Loop track Compressor settings");
    // v3 save/restore keeps Compressor backend/preset/values without a new schema version.
    juce::MemoryBlock saved;f.p->getStateInformation(saved);
    auto savedXml=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    masterCheck(savedXml!=nullptr&&savedXml->getChildByName("MixerState")->getIntAttribute("version")==3,
        "input Compressor persists in MixerState v3");
    MixerFixture restored(block);restored.p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));restored.pump(block);
    const auto restoredStrip=(*restored.snapshot().getProperty("mixer",{}).getProperty("inputs",{}).getArray())[0];
    const auto restoredFx=restoredStrip.getProperty("fxSlots",{}).getArray();
    masterCheck(restoredFx&&restoredFx->size()==2
        &&(*restoredFx)[0].getProperty("backend",{}).toString()=="native:compressor"
        &&static_cast<bool>((*restoredFx)[0].getProperty("enabled",{}))
        &&(*restoredFx)[0].getProperty("preset",{}).toString()=="drums"
        &&std::abs(static_cast<double>((*restoredFx)[0].getProperty("parameters",{}).getProperty("attack",{}))-drums[3])<1e-6,
        "MixerState v3 restores Compressor slot identity/state");
    const auto verifyPreserved=[&](const char* why){
        const auto state=restored.snapshot().getProperty("mixer",{});
        const auto strip=(*state.getProperty("inputs",{}).getArray())[0];
        const auto fx=strip.getProperty("fxSlots",{}).getArray();
        masterCheck(fx&&fx->size()==2
            &&(*fx)[0].getProperty("backend",{}).toString()=="native:compressor"
            &&(*fx)[0].getProperty("preset",{}).toString()=="drums"
            &&static_cast<bool>((*fx)[0].getProperty("enabled",{}))
            &&std::abs(static_cast<double>((*fx)[0].getProperty("parameters",{}).getProperty("ratio",{}))-drums[1])<1e-6
            &&static_cast<int>((*fx)[1].getProperty("slot",{}))==1,why);
    };
    const auto rejectVariant=[&](const char* why,const std::function<void(juce::XmlElement&)>& mutate){
        auto bad=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        masterCheck(bad!=nullptr,why);mutate(*bad);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*bad,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
        verifyPreserved(why);
    };
    rejectVariant("input Compressor state missing preset rejected",[](juce::XmlElement& xml){
        xml.getChildByName("MixerState")->getChildByName("InputStrip")->getChildByName("FxSlots")
            ->getChildElement(0)->removeAttribute("preset");
    });
    rejectVariant("input Compressor state bad preset rejected",[](juce::XmlElement& xml){
        xml.getChildByName("MixerState")->getChildByName("InputStrip")->getChildByName("FxSlots")
            ->getChildElement(0)->setAttribute("preset","12");
    });
    rejectVariant("input Compressor state preset mismatch rejected",[](juce::XmlElement& xml){
        xml.getChildByName("MixerState")->getChildByName("InputStrip")->getChildByName("FxSlots")
            ->getChildElement(0)->getChildByName("Parameters")->setAttribute("ratio","3");
    });
    rejectVariant("input Compressor state out-of-range parameter rejected",[](juce::XmlElement& xml){
        auto* slot=xml.getChildByName("MixerState")->getChildByName("InputStrip")->getChildByName("FxSlots")->getChildElement(0);
        slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("threshold","1");
    });
    rejectVariant("input Compressor state missing parameter rejected",[](juce::XmlElement& xml){
        auto* slot=xml.getChildByName("MixerState")->getChildByName("InputStrip")->getChildByName("FxSlots")->getChildElement(0);
        slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->removeAttribute("mix");
    });
    std::cout<<"PASS input Compressor processor "<<block
        <<": generation-bound requests, preset/parameter validation, FX library roundtrip, v3 state restore/rejection, track Compressor isolation\n";
    return 0;
}

int inputFxDelayProcessorTests(int block){
    using namespace aion;
    MixerFixture f(block);f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",0.0);
    const auto command=[&](const char* action,const std::function<void(juce::DynamicObject&)>& build={}){
        return f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action",action);o.setProperty("inputId",0);
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
            if(build)build(o);
        });
    };
    const auto fxRequest=[&](const std::function<void(juce::DynamicObject&)>& build){
        return f.mixerFx(build);
    };
    const auto slotAt=[&](int which){
        const auto mixer=f.snapshot().getProperty("mixer",{});
        const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
        const auto slots=strip.getProperty("fxSlots",{}).getArray();
        juce::var found;
        if(slots)for(const auto& slot: *slots)if(static_cast<int>(slot.getProperty("slot",{}))==which)found=slot;
        return found;
    };
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",1);o.setProperty("backend","native:eq");o.setProperty("enabled",true);
        auto* values=new juce::DynamicObject();values->setProperty("p1Gain",5);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Delay fixture other slot");
    f.pump(block);
    const auto trackDelayBefore=juce::JSON::toString(
        f.snapshot().getProperty("tracks",{}).getArray()->getUnchecked(0).getProperty("delay",{}),false);
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){o.setProperty("backend","native:unknown");}).getProperty("ok",{})),
        "input Delay rejects unknown backend");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:delay");o.setProperty("preset","unknown");
    }).getProperty("ok",{})),"input Delay rejects unknown preset");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:delay");o.setProperty("preset","dub");
        auto* values=new juce::DynamicObject();values->setProperty("time",.2);o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Delay rejects preset plus parameters");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:delay");
        auto* values=new juce::DynamicObject();values->setProperty("time",.009999);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Delay rejects parameter below decimal minimum");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:delay");
        auto* values=new juce::DynamicObject();values->setProperty("unknown",1);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Delay rejects unknown parameter");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:delay");
        auto* values=new juce::DynamicObject();values->setProperty("sync",.5);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Delay rejects fractional sync parameter");
    masterCheck(!slotAt(0).isObject(),"rejected input Delay requests leave the empty slot untouched");
    auto presetReply=fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:delay");o.setProperty("preset","dub");
    });
    masterCheck(static_cast<bool>(presetReply.getProperty("ok",{})),"input Delay preset selected");
    const auto dub=delayPresetValues(4);
    auto stored=slotAt(0);
    masterCheck(stored.getProperty("backend",{}).toString()=="native:delay"
        &&!static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="dub"
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("time",{}))-dub[0])<1e-12
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("repetitions",{}))-dub[1])<1e-12
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("damp",{}))-dub[2])<1e-12
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("panSpeed",{}))-dub[4])<1e-12,
        "input Delay preset stores backend, bypass and frozen native values");
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:delay");o.setProperty("enabled",true);
    }).getProperty("ok",{})),"input Delay enabled through generation-bound fx request");
    stored=slotAt(0);
    masterCheck(static_cast<bool>(stored.getProperty("enabled",{}))&&stored.getProperty("preset",{}).toString()=="dub",
        "input Delay enable keeps the selected preset values");
    const auto presetSave=command("savePreset",[](juce::DynamicObject& o){o.setProperty("name","Delay Dub");});
    masterCheck(static_cast<bool>(presetSave.getProperty("ok",{}))
        &&presetSave.getProperty("preset",{}).getProperty("fxSlots",{}).getArray()->size()==2,
        "input FX library captures Delay and other slots");
    const auto presetId=static_cast<juce::int64>(presetSave.getProperty("preset",{}).getProperty("id",{}));
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:delay");
        auto* values=new juce::DynamicObject();
        values->setProperty("time",.25);values->setProperty("mix",.75);values->setProperty("sync",1);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Delay parameter update accepted");
    stored=slotAt(0);
    masterCheck(stored.getProperty("preset",{}).toString().isEmpty()
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("time",{}))-.25)<1e-12
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("mix",{}))-.75)<1e-12
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("sync",{}))-1.0)<1e-12
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("damp",{}))-dub[2])<1e-12,
        "input Delay parameter edit resets preset and keeps other Delay parameters");
    const auto applied=command("applyPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",presetId);});
    masterCheck(static_cast<bool>(applied.getProperty("ok",{})),"input FX library apply restores Delay chain");
    stored=slotAt(0);
    const auto restoredMixer=f.snapshot().getProperty("mixer",{});
    const auto restoredSlots=(*restoredMixer.getProperty("inputs",{}).getArray())[0].getProperty("fxSlots",{}).getArray();
    masterCheck(restoredSlots&&restoredSlots->size()==2
        &&stored.getProperty("backend",{}).toString()=="native:delay"
        &&static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="dub"
        &&std::abs(static_cast<double>(stored.getProperty("parameters",{}).getProperty("time",{}))-dub[0])<1e-12
        &&static_cast<int>((*restoredSlots)[1].getProperty("slot",{}))==1
        &&std::abs(static_cast<double>((*restoredSlots)[1].getProperty("parameters",{}).getProperty("p1Gain",{}))-5)<1e-6,
        "input FX library apply restores Delay and EQ slots together");
    const auto trackDelayAfter=juce::JSON::toString(
        f.snapshot().getProperty("tracks",{}).getArray()->getUnchecked(0).getProperty("delay",{}),false);
    masterCheck(trackDelayBefore==trackDelayAfter,"input Delay edits preserve Loop track Delay settings");
    // v3 save/restore keeps Delay backend/preset/values without a new schema version.
    juce::MemoryBlock saved;f.p->getStateInformation(saved);
    auto savedXml=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    masterCheck(savedXml!=nullptr&&savedXml->getChildByName("MixerState")->getIntAttribute("version")==3,
        "input Delay persists in MixerState v3");
    MixerFixture restored(block);restored.p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));restored.pump(block);
    const auto restoredStrip=(*restored.snapshot().getProperty("mixer",{}).getProperty("inputs",{}).getArray())[0];
    const auto restoredFx=restoredStrip.getProperty("fxSlots",{}).getArray();
    masterCheck(restoredFx&&restoredFx->size()==2
        &&(*restoredFx)[0].getProperty("backend",{}).toString()=="native:delay"
        &&static_cast<bool>((*restoredFx)[0].getProperty("enabled",{}))
        &&(*restoredFx)[0].getProperty("preset",{}).toString()=="dub"
        &&std::abs(static_cast<double>((*restoredFx)[0].getProperty("parameters",{}).getProperty("damp",{}))-dub[2])<1e-12,
        "MixerState v3 restores Delay slot identity/state");
    const auto verifyPreserved=[&](const char* why){
        const auto state=restored.snapshot().getProperty("mixer",{});
        const auto strip=(*state.getProperty("inputs",{}).getArray())[0];
        const auto fx=strip.getProperty("fxSlots",{}).getArray();
        masterCheck(fx&&fx->size()==2
            &&(*fx)[0].getProperty("backend",{}).toString()=="native:delay"
            &&(*fx)[0].getProperty("preset",{}).toString()=="dub"
            &&static_cast<bool>((*fx)[0].getProperty("enabled",{}))
            &&std::abs(static_cast<double>((*fx)[0].getProperty("parameters",{}).getProperty("time",{}))-dub[0])<1e-12
            &&static_cast<int>((*fx)[1].getProperty("slot",{}))==1,why);
    };
    const auto rejectVariant=[&](const char* why,const std::function<void(juce::XmlElement&)>& mutate){
        auto bad=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        masterCheck(bad!=nullptr,why);mutate(*bad);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*bad,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
        verifyPreserved(why);
    };
    auto delaySlotXml=[](juce::XmlElement& xml){
        return xml.getChildByName("MixerState")->getChildByName("InputStrip")->getChildByName("FxSlots")
            ->getChildElement(0);
    };
    rejectVariant("input Delay state missing preset rejected",[&](juce::XmlElement& xml){delaySlotXml(xml)->removeAttribute("preset");});
    rejectVariant("input Delay state bad preset rejected",[&](juce::XmlElement& xml){delaySlotXml(xml)->setAttribute("preset","10");});
    rejectVariant("input Delay state preset mismatch rejected",[&](juce::XmlElement& xml){
        delaySlotXml(xml)->getChildByName("Parameters")->setAttribute("time",".5");
    });
    rejectVariant("input Delay state out-of-range parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=delaySlotXml(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("time","4.1");
    });
    rejectVariant("input Delay state fractional sync rejected",[&](juce::XmlElement& xml){
        auto* slot=delaySlotXml(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("time",".6");
        slot->getChildByName("Parameters")->setAttribute("sync",".5");
    });
    rejectVariant("input Delay state missing parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=delaySlotXml(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->removeAttribute("panDepth");
    });
    // v2 FX-chain compatibility keeps Delay state; v1 remains an empty-chain format.
    {
        auto v2=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        v2->getChildByName("MixerState")->setAttribute("version",2);
        v2->getChildByName("MixerState")->removeChildElement(v2->getChildByName("MixerState")->getChildByName("InputFxLibrary"),true);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*v2,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));restored.pump(block);
        verifyPreserved("MixerState v2 loads the Delay FX chain");
        auto v1=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        v1->getChildByName("MixerState")->setAttribute("version",1);
        v1->getChildByName("MixerState")->removeChildElement(v1->getChildByName("MixerState")->getChildByName("InputFxLibrary"),true);
        juce::MemoryBlock v1Bytes;f.p->copyXmlToBinary(*v1,v1Bytes);
        restored.p->setStateInformation(v1Bytes.getData(),static_cast<int>(v1Bytes.getSize()));
        verifyPreserved("MixerState v1 non-empty Delay chain rejected");
    }
    std::cout<<"PASS input Delay processor "<<block
        <<": generation-bound requests, preset/parameter validation, FX library roundtrip, v3 state restore/rejection, v1/v2 compatibility and Loop Delay isolation\n";
    return 0;
}

int inputFxDriveProcessorTests(int block){
    using namespace aion;
    MixerFixture f(block);f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",0.0);
    const auto command=[&](const char* action,const std::function<void(juce::DynamicObject&)>& build={}){
        return f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action",action);o.setProperty("inputId",0);
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
            if(build)build(o);
        });
    };
    const auto fxRequest=[&](const std::function<void(juce::DynamicObject&)>& build){
        return f.mixerFx(build);
    };
    const auto slotAt=[&](int which){
        const auto mixer=f.snapshot().getProperty("mixer",{});
        const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
        const auto slots=strip.getProperty("fxSlots",{}).getArray();
        juce::var found;
        if(slots)for(const auto& slot: *slots)if(static_cast<int>(slot.getProperty("slot",{}))==which)found=slot;
        return found;
    };
    const auto controls=driveControls(inputDriveKind);
    const auto presets=drivePresets(inputDriveKind);
    const auto paramsMatch=[&](const juce::var& stored,const DriveValues& values,double tolerance=1e-12){
        const auto params=stored.getProperty("parameters",{});
        for(std::size_t n=0;n<controls.size();++n){
            const juce::Identifier name(juce::String(controls[n].name.data(),static_cast<int>(controls[n].name.size())));
            if(!params.hasProperty(name)
                ||std::abs(static_cast<double>(params.getProperty(name,{}))-values[n])>tolerance)return false;
        }
        return true;
    };
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",1);o.setProperty("backend","native:eq");o.setProperty("enabled",true);
        auto* values=new juce::DynamicObject();values->setProperty("p1Gain",5);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Drive fixture other slot");
    // Distinct Loop track distortion fixture must stay independent of input Drive.
    const auto trackDriveReply=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","drive");o.setProperty("track",0);o.setProperty("action","set");
        o.setProperty("effect","distortion");
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis())+3000);
        auto* values=new juce::DynamicObject();
        values->setProperty("amount",30);values->setProperty("shape",.4);values->setProperty("tone",5000);
        values->setProperty("volume",.7);values->setProperty("mix",.8);
        o.setProperty("values",juce::var(values));
    });
    masterCheck(static_cast<bool>(trackDriveReply.getProperty("ok",{})),"track Drive fixture accepted");
    const auto trackDriveValue=[&](){
        return f.snapshot().getProperty("tracks",{}).getArray()->getUnchecked(0)
            .getProperty("drives",{}).getProperty("distortion",{});
    };
    for(int n=0;n<20;++n){
        f.pump(block);
        if(std::abs(static_cast<double>(trackDriveValue().getProperty("values",{}).getProperty("amount",{}))-30)<1e-6)break;
    }
    const auto trackDriveFixture=juce::JSON::toString(trackDriveValue(),false);
    masterCheck(trackDriveFixture.contains("30"),"track Drive fixture committed");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){o.setProperty("backend","native:unknown");}).getProperty("ok",{})),
        "input Drive rejects unknown backend");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:drive");o.setProperty("preset","unknown");
    }).getProperty("ok",{})),"input Drive rejects unknown preset");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:drive");o.setProperty("preset","tube-warmth");
        auto* values=new juce::DynamicObject();values->setProperty("amount",30);o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Drive rejects preset plus parameters");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:drive");
        auto* values=new juce::DynamicObject();values->setProperty("amount",-.0001);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Drive rejects parameter below decimal minimum");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:drive");
        auto* values=new juce::DynamicObject();values->setProperty("tone",20000.1);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Drive rejects parameter above decimal maximum");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:drive");
        auto* values=new juce::DynamicObject();values->setProperty("unknown",1);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Drive rejects unknown parameter");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:drive");
        auto* values=new juce::DynamicObject();values->setProperty("amount","30");
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Drive rejects non-numeric parameter");
    masterCheck(!slotAt(0).isObject(),"rejected input Drive requests leave the empty slot untouched");
    const auto presetReply=fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:drive");o.setProperty("preset","tube-warmth");
    });
    masterCheck(static_cast<bool>(presetReply.getProperty("ok",{})),"input Drive preset selected");
    const auto& tube=presets[1].values;
    auto stored=slotAt(0);
    masterCheck(stored.getProperty("backend",{}).toString()=="native:drive"
        &&!static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="tube-warmth"
        &&paramsMatch(stored,tube),
        "input Drive preset stores backend, bypass and frozen native values");
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:drive");o.setProperty("enabled",true);
    }).getProperty("ok",{})),"input Drive enabled through generation-bound fx request");
    stored=slotAt(0);
    masterCheck(static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="tube-warmth"
        &&paramsMatch(stored,tube),
        "input Drive enable keeps the selected preset values");
    const auto presetSave=command("savePreset",[](juce::DynamicObject& o){o.setProperty("name","Drive Chain");});
    masterCheck(static_cast<bool>(presetSave.getProperty("ok",{}))
        &&presetSave.getProperty("preset",{}).getProperty("fxSlots",{}).getArray()->size()==2,
        "input FX library captures Drive and other slots");
    const auto capturedDrive=[&](){
        const auto slots=presetSave.getProperty("preset",{}).getProperty("fxSlots",{}).getArray();
        juce::var found;
        if(slots)for(const auto& slot: *slots)
            if(static_cast<int>(slot.getProperty("slot",{}))==0)found=slot;
        return found;
    }();
    masterCheck(capturedDrive.getProperty("backend",{}).toString()=="native:drive"
        &&static_cast<bool>(capturedDrive.getProperty("enabled",{}))
        &&capturedDrive.getProperty("preset",{}).toString()=="tube-warmth"
        &&paramsMatch(capturedDrive,tube),
        "input FX library preset captures Drive enabled state, preset and values");
    const auto presetId=static_cast<juce::int64>(presetSave.getProperty("preset",{}).getProperty("id",{}));
    const DriveValues custom{55.1234567890123,.3333333333333333,6123.456789012345,.6543210987654321,.7123456789012345};
    masterCheck(static_cast<bool>(fxRequest([&](juce::DynamicObject& o){
        o.setProperty("backend","native:drive");
        auto* values=new juce::DynamicObject();
        for(std::size_t n=0;n<controls.size();++n)
            values->setProperty(juce::Identifier(juce::String(controls[n].name.data(),static_cast<int>(controls[n].name.size()))),custom[n]);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Drive custom double parameter update accepted");
    stored=slotAt(0);
    masterCheck(stored.getProperty("preset",{}).toString().isEmpty()
        &&paramsMatch(stored,custom,0.0),
        "input Drive parameter edit resets preset and preserves exact double state");
    // Exact double XML roundtrip for custom (non-preset) Drive state.
    {
        juce::MemoryBlock customSaved;f.p->getStateInformation(customSaved);
        MixerFixture customRestored(block);
        customRestored.p->setStateInformation(customSaved.getData(),static_cast<int>(customSaved.getSize()));
        customRestored.pump(block);
        const auto mixer=customRestored.snapshot().getProperty("mixer",{});
        const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
        const auto slots=strip.getProperty("fxSlots",{}).getArray();
        juce::var customSlot;
        if(slots)for(const auto& slot: *slots)
            if(static_cast<int>(slot.getProperty("slot",{}))==0)customSlot=slot;
        masterCheck(customSlot.getProperty("backend",{}).toString()=="native:drive"
            &&customSlot.getProperty("preset",{}).toString().isEmpty()
            &&paramsMatch(customSlot,custom,0.0),
            "MixerState v3 preserves exact double Drive state without a preset");
    }
    const auto applied=command("applyPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",presetId);});
    masterCheck(static_cast<bool>(applied.getProperty("ok",{})),"input FX library apply restores Drive chain");
    stored=slotAt(0);
    const auto appliedMixer=f.snapshot();
    const auto restoredSlots=appliedMixer.getProperty("mixer",{}).getProperty("inputs",{})
        .getArray()->getUnchecked(0).getProperty("fxSlots",{}).getArray();
    masterCheck(restoredSlots&&restoredSlots->size()==2
        &&stored.getProperty("backend",{}).toString()=="native:drive"
        &&static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="tube-warmth"
        &&paramsMatch(stored,tube)
        &&static_cast<int>((*restoredSlots)[1].getProperty("slot",{}))==1
        &&std::abs(static_cast<double>((*restoredSlots)[1].getProperty("parameters",{}).getProperty("p1Gain",{}))-5)<1e-6,
        "input FX library apply restores Drive and EQ slots together");
    const auto trackDriveAfter=juce::JSON::toString(trackDriveValue(),false);
    masterCheck(trackDriveFixture==trackDriveAfter,"input Drive edits preserve Loop track Drive settings");
    // v3 save/restore keeps Drive backend/preset/values without a new schema version.
    juce::MemoryBlock saved;f.p->getStateInformation(saved);
    auto savedXml=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    masterCheck(savedXml!=nullptr&&savedXml->getChildByName("MixerState")->getIntAttribute("version")==3,
        "input Drive persists in MixerState v3");
    auto* driveSlotXml=savedXml?savedXml->getChildByName("MixerState")->getChildByName("InputStrip")
        ->getChildByName("FxSlots")->getChildElement(0):nullptr;
    masterCheck(driveSlotXml!=nullptr&&driveSlotXml->getStringAttribute("slot")=="0"
        &&driveSlotXml->getStringAttribute("backend")=="native:drive"
        &&driveSlotXml->getStringAttribute("enabled")=="1"
        &&driveSlotXml->getStringAttribute("preset")=="2"
        &&driveSlotXml->getChildByName("Parameters")!=nullptr,
        "MixerState v3 stores strict native:drive FxSlot XML");
    MixerFixture restored(block);restored.p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));restored.pump(block);
    const auto restoredStrip=(*restored.snapshot().getProperty("mixer",{}).getProperty("inputs",{}).getArray())[0];
    const auto restoredFx=restoredStrip.getProperty("fxSlots",{}).getArray();
    masterCheck(restoredFx&&restoredFx->size()==2
        &&(*restoredFx)[0].getProperty("backend",{}).toString()=="native:drive"
        &&static_cast<bool>((*restoredFx)[0].getProperty("enabled",{}))
        &&(*restoredFx)[0].getProperty("preset",{}).toString()=="tube-warmth"
        &&paramsMatch((*restoredFx)[0],tube,0.0),
        "MixerState v3 restores Drive slot identity/state");
    const auto verifyPreserved=[&](const char* why){
        const auto state=restored.snapshot().getProperty("mixer",{});
        const auto strip=(*state.getProperty("inputs",{}).getArray())[0];
        const auto fx=strip.getProperty("fxSlots",{}).getArray();
        masterCheck(fx&&fx->size()==2
            &&(*fx)[0].getProperty("backend",{}).toString()=="native:drive"
            &&(*fx)[0].getProperty("preset",{}).toString()=="tube-warmth"
            &&static_cast<bool>((*fx)[0].getProperty("enabled",{}))
            &&paramsMatch((*fx)[0],tube)
            &&static_cast<int>((*fx)[1].getProperty("slot",{}))==1,why);
    };
    const auto rejectVariant=[&](const char* why,const std::function<void(juce::XmlElement&)>& mutate){
        auto bad=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        masterCheck(bad!=nullptr,why);mutate(*bad);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*bad,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
        verifyPreserved(why);
    };
    const auto driveSlotOf=[](juce::XmlElement& xml){
        return xml.getChildByName("MixerState")->getChildByName("InputStrip")->getChildByName("FxSlots")
            ->getChildElement(0);
    };
    rejectVariant("input Drive state missing preset rejected",[&](juce::XmlElement& xml){
        driveSlotOf(xml)->removeAttribute("preset");
    });
    rejectVariant("input Drive state bad preset rejected",[&](juce::XmlElement& xml){
        driveSlotOf(xml)->setAttribute("preset","7");
    });
    rejectVariant("input Drive state preset mismatch rejected",[&](juce::XmlElement& xml){
        driveSlotOf(xml)->getChildByName("Parameters")->setAttribute("amount","21");
    });
    rejectVariant("input Drive state out-of-range parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=driveSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("amount","101");
    });
    rejectVariant("input Drive state non-finite parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=driveSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("amount","nan");
    });
    rejectVariant("input Drive state missing parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=driveSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->removeAttribute("mix");
    });
    rejectVariant("input Drive state extra parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=driveSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("extra","1");
    });
    // v2 FX-chain compatibility keeps Drive state; v1 remains an empty-chain format.
    {
        auto v2=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        v2->getChildByName("MixerState")->setAttribute("version",2);
        v2->getChildByName("MixerState")->removeChildElement(v2->getChildByName("MixerState")->getChildByName("InputFxLibrary"),true);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*v2,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
        verifyPreserved("MixerState v2 loads the Drive FX chain");
        auto v1=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        v1->getChildByName("MixerState")->setAttribute("version",1);
        v1->getChildByName("MixerState")->removeChildElement(v1->getChildByName("MixerState")->getChildByName("InputFxLibrary"),true);
        juce::MemoryBlock v1Bytes;f.p->copyXmlToBinary(*v1,v1Bytes);
        restored.p->setStateInformation(v1Bytes.getData(),static_cast<int>(v1Bytes.getSize()));
        verifyPreserved("MixerState v1 non-empty Drive chain rejected");
    }
    std::cout<<"PASS input Drive processor "<<block
        <<": generation-bound requests, preset/parameter validation, exact double v3 XML, FX library roundtrip, v1/v2 compatibility and Loop Drive isolation\n";
    return 0;
}

int inputFxFuzzProcessorTests(int block){
    using namespace aion;
    MixerFixture f(block);f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",0.0);
    const auto command=[&](const char* action,const std::function<void(juce::DynamicObject&)>& build={}){
        return f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action",action);o.setProperty("inputId",0);
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
            if(build)build(o);
        });
    };
    const auto fxRequest=[&](const std::function<void(juce::DynamicObject&)>& build){
        return f.mixerFx(build);
    };
    const auto slotAt=[&](int which){
        const auto mixer=f.snapshot().getProperty("mixer",{});
        const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
        const auto slots=strip.getProperty("fxSlots",{}).getArray();
        juce::var found;
        if(slots)for(const auto& slot: *slots)if(static_cast<int>(slot.getProperty("slot",{}))==which)found=slot;
        return found;
    };
    const auto controls=driveControls(inputFuzzKind);
    const auto presets=drivePresets(inputFuzzKind);
    const auto paramsMatch=[&](const juce::var& stored,const DriveValues& values,double tolerance=1e-12){
        const auto params=stored.getProperty("parameters",{});
        for(std::size_t n=0;n<controls.size();++n){
            const juce::Identifier name(juce::String(controls[n].name.data(),static_cast<int>(controls[n].name.size())));
            if(!params.hasProperty(name)
                ||std::abs(static_cast<double>(params.getProperty(name,{}))-values[n])>tolerance)return false;
        }
        return true;
    };
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",1);o.setProperty("backend","native:eq");o.setProperty("enabled",true);
        auto* values=new juce::DynamicObject();values->setProperty("p1Gain",5);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Fuzz fixture other slot");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){o.setProperty("backend","native:unknown");}).getProperty("ok",{})),
        "input Fuzz rejects unknown backend");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:fuzz");o.setProperty("preset","unknown");
    }).getProperty("ok",{})),"input Fuzz rejects unknown preset");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:fuzz");o.setProperty("preset","Big Muff");
        auto* values=new juce::DynamicObject();values->setProperty("gain",30);o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Fuzz rejects preset plus parameters");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:fuzz");
        auto* values=new juce::DynamicObject();values->setProperty("gain",0.5);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Fuzz rejects parameter below decimal minimum");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:fuzz");
        auto* values=new juce::DynamicObject();values->setProperty("bias",0.6);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Fuzz rejects parameter above decimal maximum");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:fuzz");
        auto* values=new juce::DynamicObject();values->setProperty("unknown",1);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Fuzz rejects unknown parameter");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:fuzz");
        auto* values=new juce::DynamicObject();values->setProperty("gain","30");
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Fuzz rejects non-numeric parameter");
    masterCheck(!slotAt(0).isObject(),"rejected input Fuzz requests leave the empty slot untouched");
    const auto presetReply=fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:fuzz");o.setProperty("preset","Big Muff");
    });
    masterCheck(static_cast<bool>(presetReply.getProperty("ok",{})),"input Fuzz preset selected");
    const auto& muff=presets[1].values;
    auto stored=slotAt(0);
    masterCheck(stored.getProperty("backend",{}).toString()=="native:fuzz"
        &&!static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="Big Muff"
        &&paramsMatch(stored,muff),
        "input Fuzz preset stores backend, bypass and frozen native values");
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:fuzz");o.setProperty("enabled",true);
    }).getProperty("ok",{})),"input Fuzz enabled through generation-bound fx request");
    stored=slotAt(0);
    masterCheck(static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="Big Muff"
        &&paramsMatch(stored,muff),
        "input Fuzz enable keeps the selected preset values");
    const auto presetSave=command("savePreset",[](juce::DynamicObject& o){o.setProperty("name","Fuzz Chain");});
    masterCheck(static_cast<bool>(presetSave.getProperty("ok",{}))
        &&presetSave.getProperty("preset",{}).getProperty("fxSlots",{}).getArray()->size()==2,
        "input FX library captures Fuzz and other slots");
    const DriveValues custom{41.1234567890123,.2345678901234567,4234.567890123456,.543210987654321,.8765432109876543};
    masterCheck(static_cast<bool>(fxRequest([&](juce::DynamicObject& o){
        o.setProperty("backend","native:fuzz");
        auto* values=new juce::DynamicObject();
        for(std::size_t n=0;n<controls.size();++n)
            values->setProperty(juce::Identifier(juce::String(controls[n].name.data(),static_cast<int>(controls[n].name.size()))),custom[n]);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Fuzz custom double parameter update accepted");
    stored=slotAt(0);
    masterCheck(stored.getProperty("preset",{}).toString().isEmpty()
        &&paramsMatch(stored,custom,0.0),
        "input Fuzz parameter edit resets preset and preserves exact double state");
    // Exact double XML roundtrip for custom (non-preset) Fuzz state.
    juce::MemoryBlock customSaved;f.p->getStateInformation(customSaved);
    MixerFixture customRestored(block);
    customRestored.p->setStateInformation(customSaved.getData(),static_cast<int>(customSaved.getSize()));
    customRestored.pump(block);
    const auto restoredCustomStrip=((*customRestored.snapshot().getProperty("mixer",{})
        .getProperty("inputs",{}).getArray())[0]);
    const auto restoredCustomSlots=restoredCustomStrip.getProperty("fxSlots",{}).getArray();
    juce::var customSlot;
    if(restoredCustomSlots)for(const auto& slot: *restoredCustomSlots)
        if(static_cast<int>(slot.getProperty("slot",{}))==0)customSlot=slot;
    masterCheck(customSlot.getProperty("backend",{}).toString()=="native:fuzz"
        &&customSlot.getProperty("preset",{}).toString().isEmpty()
        &&paramsMatch(customSlot,custom,0.0),
        "MixerState v3 preserves exact double Fuzz state without a preset");
    // v3 save/restore keeps Fuzz backend/preset/values without a new schema version.
    const auto presetId=static_cast<juce::int64>(presetSave.getProperty("preset",{}).getProperty("id",{}));
    const auto applied=command("applyPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",presetId);});
    masterCheck(static_cast<bool>(applied.getProperty("ok",{})),"input FX library apply restores Fuzz chain");
    juce::MemoryBlock saved;f.p->getStateInformation(saved);
    auto savedXml=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    masterCheck(savedXml!=nullptr&&savedXml->getChildByName("MixerState")->getIntAttribute("version")==3,
        "input Fuzz persists in MixerState v3");
    auto* fuzzSlotXml=savedXml?savedXml->getChildByName("MixerState")->getChildByName("InputStrip")
        ->getChildByName("FxSlots")->getChildElement(0):nullptr;
    masterCheck(fuzzSlotXml!=nullptr&&fuzzSlotXml->getStringAttribute("slot")=="0"
        &&fuzzSlotXml->getStringAttribute("backend")=="native:fuzz"
        &&fuzzSlotXml->getStringAttribute("enabled")=="1"
        &&fuzzSlotXml->getStringAttribute("preset")=="2"
        &&fuzzSlotXml->getChildByName("Parameters")!=nullptr,
        "MixerState v3 stores strict native:fuzz FxSlot XML");
    MixerFixture restored(block);
    restored.p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));restored.pump(block);
    const auto verifyPreserved=[&](const char* why){
        const auto state=restored.snapshot().getProperty("mixer",{});
        const auto strip=(*state.getProperty("inputs",{}).getArray())[0];
        const auto fx=strip.getProperty("fxSlots",{}).getArray();
        masterCheck(fx&&fx->size()==2
            &&(*fx)[0].getProperty("backend",{}).toString()=="native:fuzz"
            &&(*fx)[0].getProperty("preset",{}).toString()=="Big Muff"
            &&static_cast<bool>((*fx)[0].getProperty("enabled",{}))
            &&paramsMatch((*fx)[0],muff)
            &&static_cast<int>((*fx)[1].getProperty("slot",{}))==1,why);
    };
    verifyPreserved("MixerState v3 restores Fuzz slot identity/state");
    const auto rejectVariant=[&](const char* why,const std::function<void(juce::XmlElement&)>& mutate){
        auto bad=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        masterCheck(bad!=nullptr,why);mutate(*bad);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*bad,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
        verifyPreserved(why);
    };
    const auto fuzzSlotOf=[](juce::XmlElement& xml){
        return xml.getChildByName("MixerState")->getChildByName("InputStrip")->getChildByName("FxSlots")
            ->getChildElement(0);
    };
    rejectVariant("input Fuzz state missing preset rejected",[&](juce::XmlElement& xml){
        fuzzSlotOf(xml)->removeAttribute("preset");
    });
    rejectVariant("input Fuzz state bad preset rejected",[&](juce::XmlElement& xml){
        fuzzSlotOf(xml)->setAttribute("preset","6");
    });
    rejectVariant("input Fuzz state preset mismatch rejected",[&](juce::XmlElement& xml){
        fuzzSlotOf(xml)->getChildByName("Parameters")->setAttribute("gain","21");
    });
    rejectVariant("input Fuzz state out-of-range parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=fuzzSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("gain","51");
    });
    rejectVariant("input Fuzz state non-finite parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=fuzzSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("bias","nan");
    });
    rejectVariant("input Fuzz state missing parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=fuzzSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->removeAttribute("mix");
    });
    rejectVariant("input Fuzz state extra parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=fuzzSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("extra","1");
    });
    // v2 keeps the Fuzz chain; v1 remains an empty-chain format.
    {
        auto v2=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        v2->getChildByName("MixerState")->setAttribute("version",2);
        v2->getChildByName("MixerState")->removeChildElement(v2->getChildByName("MixerState")->getChildByName("InputFxLibrary"),true);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*v2,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
        verifyPreserved("MixerState v2 loads the Fuzz FX chain");
        auto v1=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        v1->getChildByName("MixerState")->setAttribute("version",1);
        v1->getChildByName("MixerState")->removeChildElement(v1->getChildByName("MixerState")->getChildByName("InputFxLibrary"),true);
        juce::MemoryBlock v1Bytes;f.p->copyXmlToBinary(*v1,v1Bytes);
        restored.p->setStateInformation(v1Bytes.getData(),static_cast<int>(v1Bytes.getSize()));
        verifyPreserved("MixerState v1 non-empty Fuzz chain rejected");
    }
    std::cout<<"PASS input Fuzz processor "<<block
        <<": generation-bound requests, preset/parameter validation, exact double v3 XML, FX library roundtrip, v1/v2 compatibility and native Drive-kind parity\n";
    return 0;
}

int inputFxReverbProcessorTests(int block){
    using namespace aion;
    MixerFixture f(block);f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",0.0);
    const auto command=[&](const char* action,const std::function<void(juce::DynamicObject&)>& build={}){
        return f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action",action);o.setProperty("inputId",0);
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
            if(build)build(o);
        });
    };
    const auto fxRequest=[&](const std::function<void(juce::DynamicObject&)>& build){
        return f.mixerFx(build);
    };
    const auto slotAt=[&](int which){
        const auto mixer=f.snapshot().getProperty("mixer",{});
        const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
        const auto slots=strip.getProperty("fxSlots",{}).getArray();
        juce::var found;
        if(slots)for(const auto& slot: *slots)if(static_cast<int>(slot.getProperty("slot",{}))==which)found=slot;
        return found;
    };
    const auto paramsMatch=[&](const juce::var& stored,const ReverbValues& values,double tolerance=1e-12){
        const auto params=stored.getProperty("parameters",{});
        for(std::size_t n=0;n<reverbControls.size();++n){
            const juce::Identifier name(juce::String(reverbControls[n].name.data(),
                static_cast<int>(reverbControls[n].name.size())));
            if(!params.hasProperty(name)
                ||std::abs(static_cast<double>(params.getProperty(name,{}))-values[n])>tolerance)return false;
        }
        return true;
    };
    const auto trackReverb=[&](){
        return f.snapshot().getProperty("tracks",{}).getArray()->getUnchecked(0).getProperty("reverb",{});
    };
    const auto trackReverbFixture=juce::JSON::toString(trackReverb(),false);
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",1);o.setProperty("backend","native:eq");o.setProperty("enabled",true);
        auto* values=new juce::DynamicObject();values->setProperty("p1Gain",5);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Reverb fixture other slot");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){o.setProperty("backend","native:unknown");}).getProperty("ok",{})),
        "input Reverb rejects unknown backend");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:reverb");o.setProperty("preset","unknown");
    }).getProperty("ok",{})),"input Reverb rejects unknown preset");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:reverb");o.setProperty("preset","smooth-plate");
    }).getProperty("ok",{})),"input Reverb rejects machine preset name");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:reverb");o.setProperty("preset","hall");
        auto* values=new juce::DynamicObject();values->setProperty("mix",.5);o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Reverb rejects preset plus parameters");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:reverb");
        auto* values=new juce::DynamicObject();values->setProperty("volume",.0999);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Reverb rejects parameter below decimal minimum");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:reverb");
        auto* values=new juce::DynamicObject();values->setProperty("duration",5.0001);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Reverb rejects parameter above decimal maximum");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:reverb");
        auto* values=new juce::DynamicObject();values->setProperty("unknown",1);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Reverb rejects unknown parameter");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:reverb");
        auto* values=new juce::DynamicObject();values->setProperty("mix","0.5");
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Reverb rejects non-numeric parameter");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:reverb");
        auto* values=new juce::DynamicObject();
        values->setProperty("mix",std::numeric_limits<double>::infinity());
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Reverb rejects non-finite parameter");
    masterCheck(!slotAt(0).isObject(),"rejected input Reverb requests leave slot0 untouched");
    auto presetReply=fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",0);o.setProperty("backend","native:reverb");o.setProperty("preset","hall");
    });
    masterCheck(static_cast<bool>(presetReply.getProperty("ok",{})),"input Reverb preset selected");
    ReverbSettings hall{};
    masterCheck(applyReverbPreset(hall,5),"input Reverb hall preset helper");
    auto stored=slotAt(0);
    masterCheck(stored.getProperty("backend",{}).toString()=="native:reverb"
        &&!static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="hall"
        &&paramsMatch(stored,hall.values),
        "input Reverb preset stores backend, bypass and frozen convolution values");
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",0);o.setProperty("backend","native:reverb");o.setProperty("enabled",true);
    }).getProperty("ok",{})),"input Reverb enabled through generation-bound fx request");
    stored=slotAt(0);
    masterCheck(static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="hall"
        &&paramsMatch(stored,hall.values),
        "input Reverb enable keeps the selected preset values");
    const auto presetSave=command("savePreset",[](juce::DynamicObject& o){o.setProperty("name","Reverb Chain");});
    masterCheck(static_cast<bool>(presetSave.getProperty("ok",{}))
        &&presetSave.getProperty("preset",{}).getProperty("fxSlots",{}).getArray()->size()==2,
        "input FX library captures Reverb and other slots");
    const auto capturedReverb=[&](){
        const auto slots=presetSave.getProperty("preset",{}).getProperty("fxSlots",{}).getArray();
        juce::var found;
        if(slots)for(const auto& slot: *slots)
            if(static_cast<int>(slot.getProperty("slot",{}))==0)found=slot;
        return found;
    }();
    masterCheck(capturedReverb.getProperty("backend",{}).toString()=="native:reverb"
        &&static_cast<bool>(capturedReverb.getProperty("enabled",{}))
        &&capturedReverb.getProperty("preset",{}).toString()=="hall"
        &&paramsMatch(capturedReverb,hall.values),
        "input FX library preset captures Reverb enabled state, preset and values");
    const auto presetId=static_cast<juce::int64>(presetSave.getProperty("preset",{}).getProperty("id",{}));
    const ReverbValues custom{1.123456789012345,.345678901234567,1.23456789012345,
        2.34567890123456,6789.123456789012,.123456789012345};
    masterCheck(static_cast<bool>(fxRequest([&](juce::DynamicObject& o){
        o.setProperty("slot",0);o.setProperty("backend","native:reverb");
        auto* values=new juce::DynamicObject();
        for(std::size_t n=0;n<reverbControls.size();++n)
            values->setProperty(juce::Identifier(juce::String(reverbControls[n].name.data(),
                static_cast<int>(reverbControls[n].name.size()))),custom[n]);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Reverb custom double parameter update accepted");
    stored=slotAt(0);
    masterCheck(stored.getProperty("preset",{}).toString().isEmpty()
        &&paramsMatch(stored,custom,0.0),
        "input Reverb parameter edit resets preset and preserves exact double state");
    {
        juce::MemoryBlock customSaved;f.p->getStateInformation(customSaved);
        MixerFixture customRestored(block);
        customRestored.p->setStateInformation(customSaved.getData(),static_cast<int>(customSaved.getSize()));
        customRestored.pump(block);
        const auto mixer=customRestored.snapshot().getProperty("mixer",{});
        const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
        const auto slots=strip.getProperty("fxSlots",{}).getArray();
        juce::var customSlot;
        if(slots)for(const auto& slot: *slots)
            if(static_cast<int>(slot.getProperty("slot",{}))==0)customSlot=slot;
        masterCheck(customSlot.getProperty("backend",{}).toString()=="native:reverb"
            &&customSlot.getProperty("preset",{}).toString().isEmpty()
            &&paramsMatch(customSlot,custom,0.0),
            "MixerState v3 preserves exact double Reverb state without a preset");
    }
    const auto applied=command("applyPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",presetId);});
    masterCheck(static_cast<bool>(applied.getProperty("ok",{})),"input FX library apply restores Reverb chain");
    stored=slotAt(0);
    const auto appliedMixer=f.snapshot();
    const auto restoredSlots=appliedMixer.getProperty("mixer",{}).getProperty("inputs",{})
        .getArray()->getUnchecked(0).getProperty("fxSlots",{}).getArray();
    masterCheck(restoredSlots&&restoredSlots->size()==2
        &&stored.getProperty("backend",{}).toString()=="native:reverb"
        &&static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="hall"
        &&paramsMatch(stored,hall.values)
        &&static_cast<int>((*restoredSlots)[1].getProperty("slot",{}))==1
        &&std::abs(static_cast<double>((*restoredSlots)[1].getProperty("parameters",{}).getProperty("p1Gain",{}))-5)<1e-6,
        "input FX library apply restores Reverb and EQ slots together");
    masterCheck(juce::JSON::toString(trackReverb(),false)==trackReverbFixture,
        "input Reverb edits preserve Loop track Reverb settings");
    juce::MemoryBlock saved;f.p->getStateInformation(saved);
    auto savedXml=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    masterCheck(savedXml!=nullptr&&savedXml->getChildByName("MixerState")->getIntAttribute("version")==3,
        "input Reverb persists in MixerState v3");
    auto* reverbSlotXml=savedXml?savedXml->getChildByName("MixerState")->getChildByName("InputStrip")
        ->getChildByName("FxSlots")->getChildElement(0):nullptr;
    masterCheck(reverbSlotXml!=nullptr&&reverbSlotXml->getStringAttribute("slot")=="0"
        &&reverbSlotXml->getStringAttribute("backend")=="native:reverb"
        &&reverbSlotXml->getStringAttribute("enabled")=="1"
        &&reverbSlotXml->getStringAttribute("preset")=="5"
        &&reverbSlotXml->getChildByName("Parameters")!=nullptr,
        "MixerState v3 stores strict native:reverb FxSlot XML");
    MixerFixture restored(block);restored.p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));restored.pump(block);
    const auto restoredStrip=(*restored.snapshot().getProperty("mixer",{}).getProperty("inputs",{}).getArray())[0];
    const auto restoredFx=restoredStrip.getProperty("fxSlots",{}).getArray();
    masterCheck(restoredFx&&restoredFx->size()==2
        &&(*restoredFx)[0].getProperty("backend",{}).toString()=="native:reverb"
        &&static_cast<bool>((*restoredFx)[0].getProperty("enabled",{}))
        &&(*restoredFx)[0].getProperty("preset",{}).toString()=="hall"
        &&paramsMatch((*restoredFx)[0],hall.values,0.0),
        "MixerState v3 restores Reverb slot identity/state");
    const auto verifyPreserved=[&](const char* why){
        const auto state=restored.snapshot().getProperty("mixer",{});
        const auto strip=(*state.getProperty("inputs",{}).getArray())[0];
        const auto fx=strip.getProperty("fxSlots",{}).getArray();
        masterCheck(fx&&fx->size()==2
            &&(*fx)[0].getProperty("backend",{}).toString()=="native:reverb"
            &&(*fx)[0].getProperty("preset",{}).toString()=="hall"
            &&static_cast<bool>((*fx)[0].getProperty("enabled",{}))
            &&paramsMatch((*fx)[0],hall.values)
            &&static_cast<int>((*fx)[1].getProperty("slot",{}))==1,why);
    };
    const auto rejectVariant=[&](const char* why,const std::function<void(juce::XmlElement&)>& mutate){
        auto bad=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        masterCheck(bad!=nullptr,why);mutate(*bad);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*bad,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
        verifyPreserved(why);
    };
    const auto reverbSlotOf=[](juce::XmlElement& xml){
        return xml.getChildByName("MixerState")->getChildByName("InputStrip")->getChildByName("FxSlots")
            ->getChildElement(0);
    };
    rejectVariant("input Reverb state missing preset rejected",[&](juce::XmlElement& xml){
        reverbSlotOf(xml)->removeAttribute("preset");
    });
    rejectVariant("input Reverb state bad preset rejected",[&](juce::XmlElement& xml){
        reverbSlotOf(xml)->setAttribute("preset","18");
    });
    rejectVariant("input Reverb state preset mismatch rejected",[&](juce::XmlElement& xml){
        reverbSlotOf(xml)->getChildByName("Parameters")->setAttribute("mix","0.6");
    });
    rejectVariant("input Reverb state out-of-range parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=reverbSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("volume","3.1");
    });
    rejectVariant("input Reverb state non-finite parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=reverbSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("predelay","nan");
    });
    rejectVariant("input Reverb state missing parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=reverbSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->removeAttribute("decay");
    });
    rejectVariant("input Reverb state extra parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=reverbSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("extra","1");
    });
    {
        auto v2=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        v2->getChildByName("MixerState")->setAttribute("version",2);
        v2->getChildByName("MixerState")->removeChildElement(v2->getChildByName("MixerState")->getChildByName("InputFxLibrary"),true);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*v2,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
        verifyPreserved("MixerState v2 loads the Reverb FX chain");
        auto v1=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        v1->getChildByName("MixerState")->setAttribute("version",1);
        v1->getChildByName("MixerState")->removeChildElement(v1->getChildByName("MixerState")->getChildByName("InputFxLibrary"),true);
        juce::MemoryBlock v1Bytes;f.p->copyXmlToBinary(*v1,v1Bytes);
        restored.p->setStateInformation(v1Bytes.getData(),static_cast<int>(v1Bytes.getSize()));
        verifyPreserved("MixerState v1 non-empty Reverb chain rejected");
    }
    std::cout<<"PASS input Reverb processor "<<block
        <<": generation-bound requests, preset/parameter validation, exact double v3 XML, FX library roundtrip, v1/v2 compatibility and Loop Reverb isolation\n";
    return 0;
}

int inputFxDuskProcessorTests(int block){
    using namespace aion;
    MixerFixture f(block);f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",0.0);
    const auto command=[&](const char* action,const std::function<void(juce::DynamicObject&)>& build={}){
        return f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action",action);o.setProperty("inputId",0);
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
            if(build)build(o);
        });
    };
    const auto fxRequest=[&](const std::function<void(juce::DynamicObject&)>& build){
        return f.mixerFx(build);
    };
    const auto slotAt=[&](int which){
        const auto mixer=f.snapshot().getProperty("mixer",{});
        const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
        const auto slots=strip.getProperty("fxSlots",{}).getArray();
        juce::var found;
        if(slots)for(const auto& slot: *slots)if(static_cast<int>(slot.getProperty("slot",{}))==which)found=slot;
        return found;
    };
    const auto paramsMatch=[&](const juce::var& stored,const DuskValues& values,double tolerance=1e-12){
        const auto params=stored.getProperty("parameters",{});
        for(std::size_t n=0;n<duskControls.size();++n){
            const juce::Identifier name(juce::String(duskControls[n].name.data(),
                static_cast<int>(duskControls[n].name.size())));
            if(!params.hasProperty(name)
                ||std::abs(static_cast<double>(params.getProperty(name,{}))-values[n])>tolerance)return false;
        }
        return true;
    };
    const auto trackDusk=[&](){
        return f.snapshot().getProperty("tracks",{}).getArray()->getUnchecked(0).getProperty("dusk",{});
    };
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",1);o.setProperty("backend","native:eq");o.setProperty("enabled",true);
        auto* values=new juce::DynamicObject();values->setProperty("p1Gain",5);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Dusk fixture other slot");
    // Distinct Loop track Dusk fixture must stay independent of input Dusk.
    const auto trackDuskReply=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","dusk");o.setProperty("track",0);o.setProperty("action","set");
        o.setProperty("parameter","haunt");o.setProperty("value",333.0);
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis())+3000);
    });
    masterCheck(static_cast<bool>(trackDuskReply.getProperty("queued",{})),"track Dusk fixture accepted");
    const auto trackDuskFixtureInit=[&](){
        return static_cast<double>(trackDusk().getProperty("values",{}).getProperty("haunt",{}));
    };
    for(int n=0;n<40;++n){
        f.pump(block);
        if(std::abs(trackDuskFixtureInit()-333.0)<1e-6)break;
    }
    const auto trackDuskFixture=juce::JSON::toString(trackDusk(),false);
    masterCheck(trackDuskFixture.contains("333"),"track Dusk fixture committed");
    const auto staleBefore=slotAt(0);
    const auto staleReply=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","mixer");o.setProperty("action","fx");o.setProperty("inputId",0);
        o.setProperty("slot",0);
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{}))-1);
        o.setProperty("backend","native:dusk");o.setProperty("preset","ghost-choir");
    });
    masterCheck(!static_cast<bool>(staleReply.getProperty("ok",{})),"input Dusk rejects stale generation");
    masterCheck(!staleBefore.isObject()&&!slotAt(0).isObject(),"stale input Dusk request leaves slot untouched");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){o.setProperty("backend","native:unknown");}).getProperty("ok",{})),
        "input Dusk rejects unknown backend");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:dusk");o.setProperty("preset","unknown");
    }).getProperty("ok",{})),"input Dusk rejects unknown preset");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:dusk");o.setProperty("preset","ghost-choir");
        auto* values=new juce::DynamicObject();values->setProperty("haunt",120);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Dusk rejects preset plus parameters");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:dusk");
        auto* values=new juce::DynamicObject();values->setProperty("time",9.999);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Dusk rejects parameter below decimal minimum");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:dusk");
        auto* values=new juce::DynamicObject();values->setProperty("grainSize",1.0001);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Dusk rejects parameter above decimal maximum");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:dusk");
        auto* values=new juce::DynamicObject();values->setProperty("unknown",1);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Dusk rejects unknown parameter");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:dusk");
        auto* values=new juce::DynamicObject();values->setProperty("haunt","120");
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Dusk rejects non-numeric parameter");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:dusk");
        auto* values=new juce::DynamicObject();
        values->setProperty("shimmer",std::numeric_limits<double>::infinity());
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Dusk rejects non-finite parameter");
    masterCheck(!slotAt(0).isObject(),"rejected input Dusk requests leave slot0 untouched");
    const auto presetReply=fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",0);o.setProperty("backend","native:dusk");o.setProperty("preset","ghost-choir");
    });
    masterCheck(static_cast<bool>(presetReply.getProperty("ok",{})),"input Dusk preset selected");
    const auto& ghost=duskPresetValues[2];
    auto stored=slotAt(0);
    masterCheck(stored.getProperty("backend",{}).toString()=="native:dusk"
        &&!static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="ghost-choir"
        &&paramsMatch(stored,ghost),
        "input Dusk preset stores backend, bypass and frozen native values");
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",0);o.setProperty("backend","native:dusk");o.setProperty("enabled",true);
    }).getProperty("ok",{})),"input Dusk enabled through generation-bound fx request");
    stored=slotAt(0);
    masterCheck(static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="ghost-choir"
        &&paramsMatch(stored,ghost),
        "input Dusk enable keeps the selected preset values");
    const auto presetSave=command("savePreset",[](juce::DynamicObject& o){o.setProperty("name","Dusk Chain");});
    masterCheck(static_cast<bool>(presetSave.getProperty("ok",{}))
        &&presetSave.getProperty("preset",{}).getProperty("fxSlots",{}).getArray()->size()==2,
        "input FX library captures Dusk and other slots");
    const auto capturedDusk=[&](){
        const auto slots=presetSave.getProperty("preset",{}).getProperty("fxSlots",{}).getArray();
        juce::var found;
        if(slots)for(const auto& slot: *slots)
            if(static_cast<int>(slot.getProperty("slot",{}))==0)found=slot;
        return found;
    }();
    masterCheck(capturedDusk.getProperty("backend",{}).toString()=="native:dusk"
        &&static_cast<bool>(capturedDusk.getProperty("enabled",{}))
        &&capturedDusk.getProperty("preset",{}).toString()=="ghost-choir"
        &&paramsMatch(capturedDusk,ghost),
        "input FX library preset captures Dusk enabled state, preset and values");
    const auto presetId=static_cast<juce::int64>(presetSave.getProperty("preset",{}).getProperty("id",{}));
    const DuskValues custom{1234.56789012345,.123456789012345,.654321098765432,
        456.789012345678,.234567890123456,.567890123456789,.123456789012345,.876543210987654};
    masterCheck(static_cast<bool>(fxRequest([&](juce::DynamicObject& o){
        o.setProperty("slot",0);o.setProperty("backend","native:dusk");
        auto* values=new juce::DynamicObject();
        for(std::size_t n=0;n<duskControls.size();++n)
            values->setProperty(juce::Identifier(juce::String(duskControls[n].name.data(),
                static_cast<int>(duskControls[n].name.size()))),custom[n]);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Dusk custom double parameter update accepted");
    stored=slotAt(0);
    masterCheck(stored.getProperty("preset",{}).toString().isEmpty()
        &&paramsMatch(stored,custom,0.0),
        "input Dusk parameter edit resets preset and preserves exact double state");
    {
        juce::MemoryBlock customSaved;f.p->getStateInformation(customSaved);
        MixerFixture customRestored(block);
        customRestored.p->setStateInformation(customSaved.getData(),static_cast<int>(customSaved.getSize()));
        customRestored.pump(block);
        const auto mixer=customRestored.snapshot().getProperty("mixer",{});
        const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
        const auto slots=strip.getProperty("fxSlots",{}).getArray();
        juce::var customSlot;
        if(slots)for(const auto& slot: *slots)
            if(static_cast<int>(slot.getProperty("slot",{}))==0)customSlot=slot;
        masterCheck(customSlot.getProperty("backend",{}).toString()=="native:dusk"
            &&customSlot.getProperty("preset",{}).toString().isEmpty()
            &&paramsMatch(customSlot,custom,0.0),
            "MixerState v3 preserves exact double Dusk state without a preset");
    }
    const auto applied=command("applyPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",presetId);});
    masterCheck(static_cast<bool>(applied.getProperty("ok",{})),"input FX library apply restores Dusk chain");
    stored=slotAt(0);
    const auto appliedMixer=f.snapshot();
    const auto restoredSlots=appliedMixer.getProperty("mixer",{}).getProperty("inputs",{})
        .getArray()->getUnchecked(0).getProperty("fxSlots",{}).getArray();
    masterCheck(restoredSlots&&restoredSlots->size()==2
        &&stored.getProperty("backend",{}).toString()=="native:dusk"
        &&static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="ghost-choir"
        &&paramsMatch(stored,ghost)
        &&static_cast<int>((*restoredSlots)[1].getProperty("slot",{}))==1
        &&std::abs(static_cast<double>((*restoredSlots)[1].getProperty("parameters",{}).getProperty("p1Gain",{}))-5)<1e-6,
        "input FX library apply restores Dusk and EQ slots together");
    masterCheck(juce::JSON::toString(trackDusk(),false)==trackDuskFixture,
        "input Dusk edits preserve Loop track Dusk settings");
    juce::MemoryBlock saved;f.p->getStateInformation(saved);
    auto savedXml=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    masterCheck(savedXml!=nullptr&&savedXml->getChildByName("MixerState")->getIntAttribute("version")==3,
        "input Dusk persists in MixerState v3");
    auto* duskSlotXml=savedXml?savedXml->getChildByName("MixerState")->getChildByName("InputStrip")
        ->getChildByName("FxSlots")->getChildElement(0):nullptr;
    masterCheck(duskSlotXml!=nullptr&&duskSlotXml->getStringAttribute("slot")=="0"
        &&duskSlotXml->getStringAttribute("backend")=="native:dusk"
        &&duskSlotXml->getStringAttribute("enabled")=="1"
        &&duskSlotXml->getStringAttribute("preset")=="3"
        &&duskSlotXml->getChildByName("Parameters")!=nullptr,
        "MixerState v3 stores strict native:dusk FxSlot XML");
    MixerFixture restored(block);restored.p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));restored.pump(block);
    const auto restoredStrip=(*restored.snapshot().getProperty("mixer",{}).getProperty("inputs",{}).getArray())[0];
    const auto restoredFx=restoredStrip.getProperty("fxSlots",{}).getArray();
    masterCheck(restoredFx&&restoredFx->size()==2
        &&(*restoredFx)[0].getProperty("backend",{}).toString()=="native:dusk"
        &&static_cast<bool>((*restoredFx)[0].getProperty("enabled",{}))
        &&(*restoredFx)[0].getProperty("preset",{}).toString()=="ghost-choir"
        &&paramsMatch((*restoredFx)[0],ghost,0.0),
        "MixerState v3 restores Dusk slot identity/state");
    const auto verifyPreserved=[&](const char* why){
        const auto state=restored.snapshot().getProperty("mixer",{});
        const auto strip=(*state.getProperty("inputs",{}).getArray())[0];
        const auto fx=strip.getProperty("fxSlots",{}).getArray();
        masterCheck(fx&&fx->size()==2
            &&(*fx)[0].getProperty("backend",{}).toString()=="native:dusk"
            &&(*fx)[0].getProperty("preset",{}).toString()=="ghost-choir"
            &&static_cast<bool>((*fx)[0].getProperty("enabled",{}))
            &&paramsMatch((*fx)[0],ghost)
            &&static_cast<int>((*fx)[1].getProperty("slot",{}))==1,why);
    };
    const auto rejectVariant=[&](const char* why,const std::function<void(juce::XmlElement&)>& mutate){
        auto bad=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        masterCheck(bad!=nullptr,why);mutate(*bad);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*bad,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
        verifyPreserved(why);
    };
    const auto duskSlotOf=[](juce::XmlElement& xml){
        return xml.getChildByName("MixerState")->getChildByName("InputStrip")->getChildByName("FxSlots")
            ->getChildElement(0);
    };
    rejectVariant("input Dusk state missing preset rejected",[&](juce::XmlElement& xml){
        duskSlotOf(xml)->removeAttribute("preset");
    });
    rejectVariant("input Dusk state bad preset rejected",[&](juce::XmlElement& xml){
        duskSlotOf(xml)->setAttribute("preset","9");
    });
    rejectVariant("input Dusk state preset mismatch rejected",[&](juce::XmlElement& xml){
        duskSlotOf(xml)->getChildByName("Parameters")->setAttribute("haunt","121");
    });
    rejectVariant("input Dusk state out-of-range parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=duskSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("time","5001");
    });
    rejectVariant("input Dusk state non-finite parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=duskSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("shimmer","nan");
    });
    rejectVariant("input Dusk state missing parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=duskSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->removeAttribute("panDepth");
    });
    rejectVariant("input Dusk state extra parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=duskSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("extra","1");
    });
    {
        auto v2=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        v2->getChildByName("MixerState")->setAttribute("version",2);
        v2->getChildByName("MixerState")->removeChildElement(v2->getChildByName("MixerState")->getChildByName("InputFxLibrary"),true);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*v2,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
        verifyPreserved("MixerState v2 loads the Dusk FX chain");
        auto v1=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        v1->getChildByName("MixerState")->setAttribute("version",1);
        v1->getChildByName("MixerState")->removeChildElement(v1->getChildByName("MixerState")->getChildByName("InputFxLibrary"),true);
        juce::MemoryBlock v1Bytes;f.p->copyXmlToBinary(*v1,v1Bytes);
        restored.p->setStateInformation(v1Bytes.getData(),static_cast<int>(v1Bytes.getSize()));
        verifyPreserved("MixerState v1 non-empty Dusk chain rejected");
    }
    {
        MixerFixture rateFixture(block);
        rateFixture.setParameter("masterGain",1.0);rateFixture.setParameter("inputMonitor",0.0);
        const auto preset=rateFixture.mixerFx([](juce::DynamicObject& o){
            o.setProperty("slot",0);o.setProperty("backend","native:dusk");o.setProperty("preset","ghost-choir");
        });
        masterCheck(static_cast<bool>(preset.getProperty("ok",{})),"processor Dusk rate-change preset admitted");
        const auto enable=rateFixture.mixerFx([](juce::DynamicObject& o){
            o.setProperty("slot",0);o.setProperty("backend","native:dusk");o.setProperty("enabled",true);
        });
        masterCheck(static_cast<bool>(enable.getProperty("ok",{})),"processor Dusk rate-change enable admitted");
        rateFixture.p->setPlayConfigDetails(2,2,96000,block);
        rateFixture.p->prepareToPlay(96000,block);
        // Publish the new audio generation without advancing Dusk DSP/grains.
        rateFixture.p->processBlock(rateFixture.flush,rateFixture.midi);
        rateFixture.midi.clear();
        constexpr int rateFrames=4096;
        auto run=runProcessorMaster(rateFixture,rateFrames,0.5f,-0.25f,
            rateFixture.historyRoot.getChildFile("dusk-rate.wav"),96000.0);
        const auto wetBytes=readMasterFile(rateFixture.historyRoot.getChildFile("dusk-rate.input0-wet.wav"));
        WavData wet;masterCheck(decodeWavProjectFloat32(wetBytes,96000,rateFrames,wet)==WavDecodeStatus::ok,
            "processor Dusk rate-change wet stem decode");
        const auto dryBytes=readMasterFile(rateFixture.historyRoot.getChildFile("dusk-rate.input0-dry.wav"));
        WavData dry;masterCheck(decodeWavProjectFloat32(dryBytes,96000,rateFrames,dry)==WavDecodeStatus::ok,
            "processor Dusk rate-change dry stem decode");
        DuskSettings oracleSettings{};
        oracleSettings.values=duskPresetValues[2];oracleSettings.enabled=true;oracleSettings.preset=3;
        Dusk oracle;masterCheck(oracle.prepare(96000.0,oracleSettings,inputDuskSeed(0)),
            "processor Dusk rate-change oracle prepare");
        bool wetMatched=true,dryExact=true,changed=false;
        for(int n=0;n<rateFrames;++n){
            const float left=0.5f,right=-0.25f;
            const float inLeft[1]{left},inRight[1]{right};
            float outLeft[1]{left},outRight[1]{right};
            masterCheck(oracle.process(std::span<const float>(inLeft,1),std::span<const float>(inRight,1),
                std::span<float>(outLeft,1),std::span<float>(outRight,1)),
                "processor Dusk rate-change oracle tick");
            if(std::abs(wet.left[static_cast<std::size_t>(n)]-outLeft[0])>=1e-6f
                ||std::abs(wet.right[static_cast<std::size_t>(n)]-outRight[0])>=1e-6f)wetMatched=false;
            if(dry.left[static_cast<std::size_t>(n)]!=left||dry.right[static_cast<std::size_t>(n)]!=right)
                dryExact=false;
            if(std::abs(outLeft[0]-left)>0.01f)changed=true;
        }
        masterCheck(dryExact,"processor Dusk rate-change dry stem exact");
        masterCheck(wetMatched,"processor prepareToPlay rate change keeps enabled input Dusk active with native DSP parity");
        masterCheck(changed,"processor Dusk rate-change oracle changes audio");
    }
    std::cout<<"PASS input Dusk processor "<<block
        <<": generation-bound requests, preset/parameter validation, exact double v3 XML, FX library roundtrip, v1/v2 compatibility, prepareToPlay rate change and Loop Dusk isolation\n";
    return 0;
}

int inputFxZigZProcessorTests(int block){
    using namespace aion;
    MixerFixture f(block);f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",0.0);
    const auto command=[&](const char* action,const std::function<void(juce::DynamicObject&)>& build={}){
        return f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action",action);o.setProperty("inputId",0);
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
            if(build)build(o);
        });
    };
    const auto fxRequest=[&](const std::function<void(juce::DynamicObject&)>& build){
        return f.mixerFx(build);
    };
    const auto slotAt=[&](int which){
        const auto mixer=f.snapshot().getProperty("mixer",{});
        const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
        const auto slots=strip.getProperty("fxSlots",{}).getArray();
        juce::var found;
        if(slots)for(const auto& slot: *slots)if(static_cast<int>(slot.getProperty("slot",{}))==which)found=slot;
        return found;
    };
    const auto paramsMatch=[&](const juce::var& stored,const ZigZValues& values,double tolerance=1e-12){
        const auto params=stored.getProperty("parameters",{});
        for(std::size_t n=0;n<zigZControls.size();++n){
            const juce::Identifier name(juce::String(zigZControls[n].name.data(),
                static_cast<int>(zigZControls[n].name.size())));
            if(!params.hasProperty(name)
                ||std::abs(static_cast<double>(params.getProperty(name,{}))-values[n])>tolerance)return false;
        }
        return true;
    };
    const auto trackZigZ=[&](){
        return f.snapshot().getProperty("tracks",{}).getArray()->getUnchecked(0).getProperty("zigZ",{});
    };
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",1);o.setProperty("backend","native:eq");o.setProperty("enabled",true);
        auto* values=new juce::DynamicObject();values->setProperty("p1Gain",5);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input ZigZ fixture other slot");
    // Distinct Loop track ZigZ fixture must stay independent of input ZigZ.
    const auto trackZigZReply=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","zigZ");o.setProperty("track",0);o.setProperty("action","set");
        o.setProperty("parameter","rate");o.setProperty("value",3.5);
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis())+3000);
    });
    masterCheck(static_cast<bool>(trackZigZReply.getProperty("queued",{})),"track ZigZ fixture accepted");
    const auto trackZigZFixtureInit=[&](){
        return static_cast<double>(trackZigZ().getProperty("values",{}).getProperty("rate",{}));
    };
    for(int n=0;n<40;++n){
        f.pump(block);
        if(std::abs(trackZigZFixtureInit()-3.5)<1e-6)break;
    }
    const auto trackZigZFixture=juce::JSON::toString(trackZigZ(),false);
    masterCheck(trackZigZFixture.contains("3.5"),"track ZigZ fixture committed");
    const auto staleBefore=slotAt(0);
    const auto staleReply=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","mixer");o.setProperty("action","fx");o.setProperty("inputId",0);
        o.setProperty("slot",0);
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{}))-1);
        o.setProperty("backend","native:zigZ");o.setProperty("preset","fast-chop");
    });
    masterCheck(!static_cast<bool>(staleReply.getProperty("ok",{})),"input ZigZ rejects stale generation");
    masterCheck(!staleBefore.isObject()&&!slotAt(0).isObject(),"stale input ZigZ request leaves slot untouched");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){o.setProperty("backend","native:unknown");}).getProperty("ok",{})),
        "input ZigZ rejects unknown backend");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:zigZ");o.setProperty("preset","unknown");
    }).getProperty("ok",{})),"input ZigZ rejects unknown preset");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:zigZ");o.setProperty("preset","fast-chop");
        auto* values=new juce::DynamicObject();values->setProperty("rate",2);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input ZigZ rejects preset plus parameters");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:zigZ");
        auto* values=new juce::DynamicObject();values->setProperty("rate",0.049);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input ZigZ rejects parameter below decimal minimum");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:zigZ");
        auto* values=new juce::DynamicObject();values->setProperty("depth",1.0001);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input ZigZ rejects parameter above decimal maximum");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:zigZ");
        auto* values=new juce::DynamicObject();values->setProperty("unknown",1);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input ZigZ rejects unknown parameter");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:zigZ");
        auto* values=new juce::DynamicObject();values->setProperty("rate","2");
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input ZigZ rejects non-numeric parameter");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:zigZ");
        auto* values=new juce::DynamicObject();
        values->setProperty("depth",std::numeric_limits<double>::infinity());
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input ZigZ rejects non-finite parameter");
    masterCheck(!slotAt(0).isObject(),"rejected input ZigZ requests leave slot0 untouched");
    const auto presetReply=fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",0);o.setProperty("backend","native:zigZ");o.setProperty("preset","fast-chop");
    });
    masterCheck(static_cast<bool>(presetReply.getProperty("ok",{})),"input ZigZ preset selected");
    const auto& fastChop=zigZPresetValues[2];
    auto stored=slotAt(0);
    masterCheck(stored.getProperty("backend",{}).toString()=="native:zigZ"
        &&!static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="fast-chop"
        &&paramsMatch(stored,fastChop),
        "input ZigZ preset stores backend, bypass and frozen native values");
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",0);o.setProperty("backend","native:zigZ");o.setProperty("enabled",true);
    }).getProperty("ok",{})),"input ZigZ enabled through generation-bound fx request");
    stored=slotAt(0);
    masterCheck(static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="fast-chop"
        &&paramsMatch(stored,fastChop),
        "input ZigZ enable keeps the selected preset values");
    const auto presetSave=command("savePreset",[](juce::DynamicObject& o){o.setProperty("name","ZigZ Chain");});
    masterCheck(static_cast<bool>(presetSave.getProperty("ok",{}))
        &&presetSave.getProperty("preset",{}).getProperty("fxSlots",{}).getArray()->size()==2,
        "input FX library captures ZigZ and other slots");
    const auto capturedZigZ=[&](){
        const auto slots=presetSave.getProperty("preset",{}).getProperty("fxSlots",{}).getArray();
        juce::var found;
        if(slots)for(const auto& slot: *slots)
            if(static_cast<int>(slot.getProperty("slot",{}))==0)found=slot;
        return found;
    }();
    masterCheck(capturedZigZ.getProperty("backend",{}).toString()=="native:zigZ"
        &&static_cast<bool>(capturedZigZ.getProperty("enabled",{}))
        &&capturedZigZ.getProperty("preset",{}).toString()=="fast-chop"
        &&paramsMatch(capturedZigZ,fastChop),
        "input FX library preset captures ZigZ enabled state, preset and values");
    const auto presetId=static_cast<juce::int64>(presetSave.getProperty("preset",{}).getProperty("id",{}));
    const ZigZValues custom{12.3456789012345,.123456789012345,.654321098765432};
    masterCheck(static_cast<bool>(fxRequest([&](juce::DynamicObject& o){
        o.setProperty("slot",0);o.setProperty("backend","native:zigZ");
        auto* values=new juce::DynamicObject();
        for(std::size_t n=0;n<zigZControls.size();++n)
            values->setProperty(juce::Identifier(juce::String(zigZControls[n].name.data(),
                static_cast<int>(zigZControls[n].name.size()))),custom[n]);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input ZigZ custom double parameter update accepted");
    stored=slotAt(0);
    masterCheck(stored.getProperty("preset",{}).toString().isEmpty()
        &&paramsMatch(stored,custom,0.0),
        "input ZigZ parameter edit resets preset and preserves exact double state");
    {
        juce::MemoryBlock customSaved;f.p->getStateInformation(customSaved);
        MixerFixture customRestored(block);
        customRestored.p->setStateInformation(customSaved.getData(),static_cast<int>(customSaved.getSize()));
        customRestored.pump(block);
        const auto mixer=customRestored.snapshot().getProperty("mixer",{});
        const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
        const auto slots=strip.getProperty("fxSlots",{}).getArray();
        juce::var customSlot;
        if(slots)for(const auto& slot: *slots)
            if(static_cast<int>(slot.getProperty("slot",{}))==0)customSlot=slot;
        masterCheck(customSlot.getProperty("backend",{}).toString()=="native:zigZ"
            &&customSlot.getProperty("preset",{}).toString().isEmpty()
            &&paramsMatch(customSlot,custom,0.0),
            "MixerState v3 preserves exact double ZigZ state without a preset");
    }
    const auto applied=command("applyPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",presetId);});
    masterCheck(static_cast<bool>(applied.getProperty("ok",{})),"input FX library apply restores ZigZ chain");
    stored=slotAt(0);
    const auto appliedMixer=f.snapshot();
    const auto restoredSlots=appliedMixer.getProperty("mixer",{}).getProperty("inputs",{})
        .getArray()->getUnchecked(0).getProperty("fxSlots",{}).getArray();
    masterCheck(restoredSlots&&restoredSlots->size()==2
        &&stored.getProperty("backend",{}).toString()=="native:zigZ"
        &&static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="fast-chop"
        &&paramsMatch(stored,fastChop)
        &&static_cast<int>((*restoredSlots)[1].getProperty("slot",{}))==1
        &&std::abs(static_cast<double>((*restoredSlots)[1].getProperty("parameters",{}).getProperty("p1Gain",{}))-5)<1e-6,
        "input FX library apply restores ZigZ and EQ slots together");
    masterCheck(juce::JSON::toString(trackZigZ(),false)==trackZigZFixture,
        "input ZigZ edits preserve Loop track ZigZ settings");
    juce::MemoryBlock saved;f.p->getStateInformation(saved);
    auto savedXml=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    masterCheck(savedXml!=nullptr&&savedXml->getChildByName("MixerState")->getIntAttribute("version")==3,
        "input ZigZ persists in MixerState v3");
    auto* zigZSlotXml=savedXml?savedXml->getChildByName("MixerState")->getChildByName("InputStrip")
        ->getChildByName("FxSlots")->getChildElement(0):nullptr;
    masterCheck(zigZSlotXml!=nullptr&&zigZSlotXml->getStringAttribute("slot")=="0"
        &&zigZSlotXml->getStringAttribute("backend")=="native:zigZ"
        &&zigZSlotXml->getStringAttribute("enabled")=="1"
        &&zigZSlotXml->getStringAttribute("preset")=="3"
        &&zigZSlotXml->getChildByName("Parameters")!=nullptr,
        "MixerState v3 stores strict native:zigZ FxSlot XML");
    MixerFixture restored(block);restored.p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));restored.pump(block);
    const auto restoredStrip=(*restored.snapshot().getProperty("mixer",{}).getProperty("inputs",{}).getArray())[0];
    const auto restoredFx=restoredStrip.getProperty("fxSlots",{}).getArray();
    masterCheck(restoredFx&&restoredFx->size()==2
        &&(*restoredFx)[0].getProperty("backend",{}).toString()=="native:zigZ"
        &&static_cast<bool>((*restoredFx)[0].getProperty("enabled",{}))
        &&(*restoredFx)[0].getProperty("preset",{}).toString()=="fast-chop"
        &&paramsMatch((*restoredFx)[0],fastChop,0.0),
        "MixerState v3 restores ZigZ slot identity/state");
    const auto verifyPreserved=[&](const char* why){
        const auto state=restored.snapshot().getProperty("mixer",{});
        const auto strip=(*state.getProperty("inputs",{}).getArray())[0];
        const auto fx=strip.getProperty("fxSlots",{}).getArray();
        masterCheck(fx&&fx->size()==2
            &&(*fx)[0].getProperty("backend",{}).toString()=="native:zigZ"
            &&(*fx)[0].getProperty("preset",{}).toString()=="fast-chop"
            &&static_cast<bool>((*fx)[0].getProperty("enabled",{}))
            &&paramsMatch((*fx)[0],fastChop)
            &&static_cast<int>((*fx)[1].getProperty("slot",{}))==1,why);
    };
    const auto rejectVariant=[&](const char* why,const std::function<void(juce::XmlElement&)>& mutate){
        auto bad=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        masterCheck(bad!=nullptr,why);mutate(*bad);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*bad,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
        verifyPreserved(why);
    };
    const auto zigZSlotOf=[](juce::XmlElement& xml){
        return xml.getChildByName("MixerState")->getChildByName("InputStrip")->getChildByName("FxSlots")
            ->getChildElement(0);
    };
    rejectVariant("input ZigZ state missing preset rejected",[&](juce::XmlElement& xml){
        zigZSlotOf(xml)->removeAttribute("preset");
    });
    rejectVariant("input ZigZ state bad preset rejected",[&](juce::XmlElement& xml){
        zigZSlotOf(xml)->setAttribute("preset","8");
    });
    rejectVariant("input ZigZ state preset mismatch rejected",[&](juce::XmlElement& xml){
        zigZSlotOf(xml)->getChildByName("Parameters")->setAttribute("rate","4.5");
    });
    rejectVariant("input ZigZ state out-of-range parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=zigZSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("rate","32.1");
    });
    rejectVariant("input ZigZ state non-finite parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=zigZSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("depth","nan");
    });
    rejectVariant("input ZigZ state missing parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=zigZSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->removeAttribute("phase");
    });
    rejectVariant("input ZigZ state extra parameter rejected",[&](juce::XmlElement& xml){
        auto* slot=zigZSlotOf(xml);slot->setAttribute("preset","0");
        slot->getChildByName("Parameters")->setAttribute("extra","1");
    });
    {
        auto v2=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        v2->getChildByName("MixerState")->setAttribute("version",2);
        v2->getChildByName("MixerState")->removeChildElement(v2->getChildByName("MixerState")->getChildByName("InputFxLibrary"),true);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*v2,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
        verifyPreserved("MixerState v2 loads the ZigZ FX chain");
        auto v1=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        v1->getChildByName("MixerState")->setAttribute("version",1);
        v1->getChildByName("MixerState")->removeChildElement(v1->getChildByName("MixerState")->getChildByName("InputFxLibrary"),true);
        juce::MemoryBlock v1Bytes;f.p->copyXmlToBinary(*v1,v1Bytes);
        restored.p->setStateInformation(v1Bytes.getData(),static_cast<int>(v1Bytes.getSize()));
        verifyPreserved("MixerState v1 non-empty ZigZ chain rejected");
    }
    {
        MixerFixture rateFixture(block);
        rateFixture.setParameter("masterGain",1.0);rateFixture.setParameter("inputMonitor",0.0);
        const auto preset=rateFixture.mixerFx([](juce::DynamicObject& o){
            o.setProperty("slot",0);o.setProperty("backend","native:zigZ");o.setProperty("preset","fast-chop");
        });
        masterCheck(static_cast<bool>(preset.getProperty("ok",{})),"processor ZigZ rate-change preset admitted");
        const auto enable=rateFixture.mixerFx([](juce::DynamicObject& o){
            o.setProperty("slot",0);o.setProperty("backend","native:zigZ");o.setProperty("enabled",true);
        });
        masterCheck(static_cast<bool>(enable.getProperty("ok",{})),"processor ZigZ rate-change enable admitted");
        rateFixture.p->setPlayConfigDetails(2,2,96000,block);
        rateFixture.p->prepareToPlay(96000,block);
        // Publish the new audio generation without advancing ZigZ DSP.
        rateFixture.p->processBlock(rateFixture.flush,rateFixture.midi);
        rateFixture.midi.clear();
        constexpr int rateFrames=4096;
        auto run=runProcessorMaster(rateFixture,rateFrames,0.5f,-0.25f,
            rateFixture.historyRoot.getChildFile("zigz-rate.wav"),96000.0);
        const auto wetBytes=readMasterFile(rateFixture.historyRoot.getChildFile("zigz-rate.input0-wet.wav"));
        WavData wet;masterCheck(decodeWavProjectFloat32(wetBytes,96000,rateFrames,wet)==WavDecodeStatus::ok,
            "processor ZigZ rate-change wet stem decode");
        const auto dryBytes=readMasterFile(rateFixture.historyRoot.getChildFile("zigz-rate.input0-dry.wav"));
        WavData dry;masterCheck(decodeWavProjectFloat32(dryBytes,96000,rateFrames,dry)==WavDecodeStatus::ok,
            "processor ZigZ rate-change dry stem decode");
        ZigZSettings oracleSettings{};
        oracleSettings.values=zigZPresetValues[2];oracleSettings.enabled=true;oracleSettings.preset=3;
        ZigZ oracle;masterCheck(oracle.prepare(96000.0,oracleSettings),
            "processor ZigZ rate-change oracle prepare");
        bool wetMatched=true,dryExact=true,changed=false;
        for(int n=0;n<rateFrames;++n){
            const float left=0.5f,right=-0.25f;
            const float inLeft[1]{left},inRight[1]{right};
            float outLeft[1]{left},outRight[1]{right};
            masterCheck(oracle.process(std::span<const float>(inLeft,1),std::span<const float>(inRight,1),
                std::span<float>(outLeft,1),std::span<float>(outRight,1)),
                "processor ZigZ rate-change oracle tick");
            if(std::abs(wet.left[static_cast<std::size_t>(n)]-outLeft[0])>=1e-6f
                ||std::abs(wet.right[static_cast<std::size_t>(n)]-outRight[0])>=1e-6f)wetMatched=false;
            if(dry.left[static_cast<std::size_t>(n)]!=left||dry.right[static_cast<std::size_t>(n)]!=right)
                dryExact=false;
            if(std::abs(outLeft[0]-left)>0.01f)changed=true;
        }
        masterCheck(dryExact,"processor ZigZ rate-change dry stem exact");
        masterCheck(wetMatched,"processor prepareToPlay rate change keeps enabled input ZigZ active with native DSP parity");
        masterCheck(changed,"processor ZigZ rate-change oracle changes audio");
    }
    std::cout<<"PASS input ZigZ processor "<<block
        <<": generation-bound requests, preset/parameter validation, exact double v3 XML, FX library roundtrip, v1/v2 compatibility, prepareToPlay rate change and Loop ZigZ isolation\n";
    return 0;
}

int inputFxGrizProcessorTests(int block){
    using namespace aion;
    MixerFixture f(block);f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",0.0);
    const auto slotAt=[&](int which){
        const auto mixer=f.snapshot().getProperty("mixer",{});
        const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
        const auto slots=strip.getProperty("fxSlots",{}).getArray();
        juce::var found;
        if(slots)for(const auto& slot: *slots)if(static_cast<int>(slot.getProperty("slot",{}))==which)found=slot;
        return found;
    };
    const auto paramsMatch=[&](const juce::var& stored,const GrizValues& values,double tolerance=1e-12){
        const auto params=stored.getProperty("parameters",{});
        for(std::size_t n=0;n<grizControls.size();++n){
            const juce::Identifier name(juce::String(grizControls[n].name.data(),
                static_cast<int>(grizControls[n].name.size())));
            if(!params.hasProperty(name)
                ||std::abs(static_cast<double>(params.getProperty(name,{}))-values[n])>tolerance)return false;
        }
        return true;
    };
    const auto fxRequest=[&](const std::function<void(juce::DynamicObject&)>& build){
        return f.mixerFx(build);
    };
    // A distinct Loop track Griz fixture must stay independent of input Griz.
    const auto trackGriz=[&](){
        return f.snapshot().getProperty("tracks",{}).getArray()->getUnchecked(0).getProperty("griz",{});
    };
    const auto trackReply=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","griz");o.setProperty("track",0);o.setProperty("action","set");
        o.setProperty("parameter","rate");o.setProperty("value",3.5);
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
        o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis())+3000);
    });
    masterCheck(static_cast<bool>(trackReply.getProperty("queued",{})),"track Griz fixture accepted");
    for(int n=0;n<40;++n){
        f.pump(block);
        if(std::abs(static_cast<double>(trackGriz().getProperty("values",{}).getProperty("rate",{}))-3.5)<1e-6)break;
    }
    const auto trackGrizFixture=juce::JSON::toString(trackGriz(),false);
    masterCheck(trackGrizFixture.contains("3.5"),"track Griz fixture committed");
    // Bounded validation rejects malformed input Griz requests atomically.
    const auto emptyBefore=juce::JSON::toString(slotAt(0),false);
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:griz");o.setProperty("preset","unknown");
    }).getProperty("ok",{})),"input Griz rejects unknown preset");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:griz");
        auto* values=new juce::DynamicObject();values->setProperty("wave",1.5);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Griz rejects fractional discrete parameter");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:griz");
        auto* values=new juce::DynamicObject();values->setProperty("bias",1.5);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Griz rejects parameter above maximum");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:griz");
        auto* values=new juce::DynamicObject();values->setProperty("unknown",1);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Griz rejects unknown parameter");
    masterCheck(!static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("backend","native:griz");
        auto* values=new juce::DynamicObject();
        values->setProperty("rate",std::numeric_limits<double>::infinity());
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Griz rejects non-finite parameter");
    masterCheck(juce::JSON::toString(slotAt(0),false)==emptyBefore,"rejected input Griz requests leave slot0 untouched");
    // Native preset, enable, exact parameter edit and library roundtrip.
    const auto presetReply=fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",0);o.setProperty("backend","native:griz");o.setProperty("preset","slow-grind");
    });
    masterCheck(static_cast<bool>(presetReply.getProperty("ok",{})),"input Griz preset selected");
    const auto& slowGrind=grizPresetValues[1];
    auto stored=slotAt(0);
    masterCheck(stored.getProperty("backend",{}).toString()=="native:griz"
        &&!static_cast<bool>(stored.getProperty("enabled",{}))
        &&stored.getProperty("preset",{}).toString()=="slow-grind"
        &&paramsMatch(stored,slowGrind),
        "input Griz preset stores backend, bypass and frozen native values");
    masterCheck(static_cast<bool>(fxRequest([](juce::DynamicObject& o){
        o.setProperty("slot",0);o.setProperty("backend","native:griz");o.setProperty("enabled",true);
    }).getProperty("ok",{})),"input Griz enabled through generation-bound fx request");
    const GrizValues custom{7.5,2,.55,.45,18,1,1.3,.25,.85};
    masterCheck(static_cast<bool>(fxRequest([&](juce::DynamicObject& o){
        o.setProperty("slot",0);o.setProperty("backend","native:griz");
        auto* values=new juce::DynamicObject();
        for(std::size_t n=0;n<grizControls.size();++n)
            values->setProperty(juce::Identifier(juce::String(grizControls[n].name.data(),
                static_cast<int>(grizControls[n].name.size()))),custom[n]);
        o.setProperty("parameters",juce::var(values));
    }).getProperty("ok",{})),"input Griz custom parameter update accepted");
    stored=slotAt(0);
    masterCheck(stored.getProperty("preset",{}).toString().isEmpty()&&paramsMatch(stored,custom,0.0),
        "input Griz parameter edit resets preset and preserves exact double state");
    const auto presetSave=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","mixer");o.setProperty("action","savePreset");o.setProperty("inputId",0);
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
        o.setProperty("name","Griz Chain");
    });
    masterCheck(static_cast<bool>(presetSave.getProperty("ok",{}))
        &&presetSave.getProperty("preset",{}).getProperty("fxSlots",{}).getArray()->size()==1,
        "input FX library captures the Griz placement");
    const auto presetId=static_cast<juce::int64>(presetSave.getProperty("preset",{}).getProperty("id",{}));
    masterCheck(static_cast<bool>(f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","mixer");o.setProperty("action","applyPreset");o.setProperty("inputId",0);
        o.setProperty("presetId",presetId);
        o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
    }).getProperty("ok",{})),"input FX library apply restores the Griz chain");
    stored=slotAt(0);
    masterCheck(stored.getProperty("backend",{}).toString()=="native:griz"
        &&static_cast<bool>(stored.getProperty("enabled",{}))&&paramsMatch(stored,custom,0.0),
        "input FX library roundtrip keeps exact Griz state");
    juce::MemoryBlock saved;f.p->getStateInformation(saved);
    MixerFixture restored(block);
    restored.p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));restored.pump(block);
    const auto restoredStrip=(*restored.snapshot().getProperty("mixer",{}).getProperty("inputs",{}).getArray())[0];
    const auto restoredFx=restoredStrip.getProperty("fxSlots",{}).getArray();
    masterCheck(restoredFx&&restoredFx->size()==1
        &&(*restoredFx)[0].getProperty("backend",{}).toString()=="native:griz"
        &&static_cast<bool>((*restoredFx)[0].getProperty("enabled",{}))
        &&paramsMatch((*restoredFx)[0],custom,0.0),
        "MixerState v3 restores Griz slot identity/state");
    masterCheck(juce::JSON::toString(trackGriz(),false)==trackGrizFixture,
        "input Griz edits preserve Loop track Griz settings");
    std::cout<<"PASS input Griz processor "<<block
        <<": bounded validation, native preset/parameter ownership, exact double v3 roundtrip and Loop Griz isolation\n";
    return 0;
}

int inputFxPresetProcessorTests(int block){
    using namespace aion;
    auto command=[&](MixerFixture& fixture,const char* action,const std::function<void(juce::DynamicObject&)>& build={}){
        return fixture.call([&](juce::DynamicObject& object){
            object.setProperty("operation","mixer");object.setProperty("action",action);
            if(juce::String(action)!="presets"&&juce::String(action)!="chainPresets"){
                object.setProperty("inputId",0);
                object.setProperty("generation",static_cast<int>(fixture.snapshot().getProperty("generation",{})));
            }
            if(build)build(object);
        });
    };
    MixerFixture f(block);
    f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",0.0);
    masterCheck(static_cast<bool>(f.mixerSet([](juce::DynamicObject& o){
        o.setProperty("trim",0.75);o.setProperty("fader",1.25);o.setProperty("pan",3.0);
        o.setProperty("mute",true);o.setProperty("solo",true);o.setProperty("loopCaptureTap","dry");
    }).getProperty("ok",{})),"preset fixture strip setup");
    masterCheck(static_cast<bool>(f.mixerMonitor(0.5).getProperty("ok",{})),"preset fixture monitor setup");
    const auto setSlot=[&](int slot,int freq,double gain,bool enabled){
        return command(f,"fx",[&](juce::DynamicObject& o){
            o.setProperty("slot",slot);o.setProperty("backend","native:eq");o.setProperty("enabled",enabled);
            auto* values=new juce::DynamicObject();values->setProperty("p1Freq",freq);values->setProperty("p1Gain",gain);
            o.setProperty("parameters",juce::var(values));
        });
    };
    masterCheck(static_cast<bool>(setSlot(0,1200,12.0,true).getProperty("ok",{})),"preset fixture slot0 setup");
    masterCheck(static_cast<bool>(setSlot(2,3000,-3.0,false).getProperty("ok",{})),"preset fixture slot2 setup");
    const auto missingName=command(f,"savePreset");
    masterCheck(!static_cast<bool>(missingName.getProperty("ok",{})),"savePreset requires a name");
    auto saveWithName=[&](const juce::String& name){
        return command(f,"savePreset",[&](juce::DynamicObject& o){o.setProperty("name",name);});
    };
    masterCheck(!static_cast<bool>(saveWithName("   ").getProperty("ok",{})),"savePreset rejects textless name");
    masterCheck(!static_cast<bool>(saveWithName(juce::String(juce::String::repeatedString("x",65))).getProperty("ok",{})),
        "savePreset rejects overlong name");
    const auto savedLead=saveWithName("Lead");
    masterCheck(static_cast<bool>(savedLead.getProperty("ok",{}))
        &&static_cast<juce::int64>(savedLead.getProperty("preset",{}).getProperty("id",{}))==1
        &&savedLead.getProperty("preset",{}).getProperty("name",{}).toString()=="Lead"
        &&savedLead.getProperty("preset",{}).getProperty("fxSlots",{}).getArray()->size()==2,
        "savePreset captures the complete FX-only chain with stable ID");
    const auto leadChain=savedLead.getProperty("preset",{}).getProperty("fxSlots",{}).getArray();
    masterCheck(static_cast<int>((*leadChain)[0].getProperty("slot",{}))==0
        &&static_cast<int>((*leadChain)[1].getProperty("slot",{}))==2
        &&std::abs(static_cast<double>((*leadChain)[0].getProperty("parameters",{}).getProperty("p1Gain",{}))-12)<1e-6
        &&std::abs(static_cast<double>((*leadChain)[1].getProperty("parameters",{}).getProperty("p1Gain",{}))+3)<1e-6
        &&static_cast<bool>((*leadChain)[0].getProperty("enabled",{}))
        &&!static_cast<bool>((*leadChain)[1].getProperty("enabled",{})),
        "saved preset keeps both slots, bypass states and EQ values");
    masterCheck(!static_cast<bool>(saveWithName("Lead").getProperty("ok",{})),"duplicate preset name rejected");
    const auto savedBass=saveWithName("Bass");
    masterCheck(static_cast<bool>(savedBass.getProperty("ok",{}))
        &&static_cast<juce::int64>(savedBass.getProperty("preset",{}).getProperty("id",{}))==2,
        "second preset gets monotonic stable ID");
    const auto beforeApply=f.snapshot();
    const auto beforeMixer=beforeApply.getProperty("mixer",{});
    const auto beforeStrip=(*beforeMixer.getProperty("inputs",{}).getArray())[0];
    masterCheck(beforeMixer.getProperty("presets",{}).getArray()->size()==2
        &&static_cast<int>((*beforeMixer.getProperty("presets",{}).getArray())[0].getProperty("id",{}))==1
        &&(*beforeMixer.getProperty("presets",{}).getArray())[1].getProperty("name",{}).toString()=="Bass",
        "snapshot exposes preset metadata without full chains");
    // Change the chain and every strip/monitor field. Applying a preset must
    // restore only the FX chain and leave mix/routing fields untouched.
    masterCheck(static_cast<bool>(command(f,"fx",[](juce::DynamicObject& o){
        o.setProperty("slot",0);o.setProperty("backend","empty");
    }).getProperty("ok",{})),"preset fixture clears slot0");
    masterCheck(static_cast<bool>(setSlot(2,3000,5.0,true).getProperty("ok",{})),"preset fixture mutates slot2");
    masterCheck(static_cast<bool>(f.mixerSet([](juce::DynamicObject& o){
        o.setProperty("trim",0.25);o.setProperty("fader",0.5);o.setProperty("pan",7.0);
        o.setProperty("mute",false);o.setProperty("solo",false);o.setProperty("loopCaptureTap","wet");
    }).getProperty("ok",{})),"preset fixture changes strip fields");
    masterCheck(static_cast<bool>(f.mixerMonitor(0.75).getProperty("ok",{})),"preset fixture changes monitor level");
    const auto applyLead=command(f,"applyPreset",[](juce::DynamicObject& o){o.setProperty("presetId",1);});
    masterCheck(static_cast<bool>(applyLead.getProperty("ok",{})),"applyPreset accepted");
    const auto appliedStrip=(*f.snapshot().getProperty("mixer",{})
        .getProperty("inputs",{}).getArray())[0];
    const auto appliedFx=appliedStrip.getProperty("fxSlots",{}).getArray();
    masterCheck(appliedFx&&appliedFx->size()==2
        &&static_cast<int>((*appliedFx)[0].getProperty("slot",{}))==0
        &&std::abs(static_cast<double>((*appliedFx)[0].getProperty("parameters",{}).getProperty("p1Gain",{}))-12)<1e-6
        &&static_cast<bool>((*appliedFx)[0].getProperty("enabled",{}))
        &&static_cast<int>((*appliedFx)[1].getProperty("slot",{}))==2
        &&std::abs(static_cast<double>((*appliedFx)[1].getProperty("parameters",{}).getProperty("p1Gain",{}))+3)<1e-6
        &&!static_cast<bool>((*appliedFx)[1].getProperty("enabled",{})),
        "applyPreset restores the complete FX chain exactly");
    masterCheck(std::abs(mixerSnapshotNumber(appliedStrip,"trim")-0.25)<1e-9
        &&std::abs(mixerSnapshotNumber(appliedStrip,"fader")-0.5)<1e-9
        &&std::abs(mixerSnapshotNumber(appliedStrip,"pan")-7.0)<1e-9
        &&!static_cast<bool>(appliedStrip.getProperty("mute",{}))
        &&!static_cast<bool>(appliedStrip.getProperty("solo",{}))
        &&appliedStrip.getProperty("loopCaptureTap",{}).toString()=="wet"
        &&std::abs(mixerSnapshotNumber(f.snapshot().getProperty("mixer",{}),"monitorLevel")-0.75)<1e-9,
        "FX-only preset application preserves strip and monitor fields");
    const auto unknownApply=command(f,"applyPreset",[](juce::DynamicObject& o){o.setProperty("presetId",99);});
    masterCheck(!static_cast<bool>(unknownApply.getProperty("ok",{})),"unknown preset apply rejected atomically");
    const auto stringApply=command(f,"applyPreset",[](juce::DynamicObject& o){o.setProperty("presetId","1");});
    masterCheck(!static_cast<bool>(stringApply.getProperty("ok",{})),"nonnumeric preset ID rejected");
    const auto wrongInput=command(f,"applyPreset",[](juce::DynamicObject& o){o.setProperty("inputId",1);o.setProperty("presetId",1);});
    masterCheck(!static_cast<bool>(wrongInput.getProperty("ok",{})),"preset wrong InputId rejected");
    const auto staleApply=f.call([&](juce::DynamicObject& o){
        o.setProperty("operation","mixer");o.setProperty("action","applyPreset");o.setProperty("inputId",0);
        o.setProperty("presetId",1);o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{}))-1);
    });
    masterCheck(!static_cast<bool>(staleApply.getProperty("ok",{})),"stale preset generation rejected");
    const auto list=command(f,"presets");
    masterCheck(static_cast<bool>(list.getProperty("ok",{}))
        &&list.getProperty("presets",{}).getArray()->size()==2
        &&(*list.getProperty("presets",{}).getArray())[0].getProperty("fxSlots",{}).getArray()->size()==2
        &&std::abs(static_cast<double>((*list.getProperty("presets",{}).getArray())[0]
            .getProperty("fxSlots",{}).getArray()->getUnchecked(0)
            .getProperty("parameters",{}).getProperty("p1Gain",{}))-12)<1e-6,
        "read-only presets action returns full stored chains");
    const auto deleteLead=command(f,"deletePreset",[](juce::DynamicObject& o){o.setProperty("presetId",1);});
    masterCheck(static_cast<bool>(deleteLead.getProperty("ok",{}))
        &&f.snapshot().getProperty("mixer",{}).getProperty("presets",{}).getArray()->size()==1,
        "deletePreset removes library entry");
    const auto afterDeleteStrip=(*f.snapshot().getProperty("mixer",{})
        .getProperty("inputs",{}).getArray())[0];
    masterCheck(afterDeleteStrip.getProperty("fxSlots",{}).getArray()->size()==2
        &&std::abs(static_cast<double>((*afterDeleteStrip.getProperty("fxSlots",{}).getArray())[0]
            .getProperty("parameters",{}).getProperty("p1Gain",{}))-12)<1e-6,
        "deletePreset leaves the current FX chain untouched");
    masterCheck(!static_cast<bool>(command(f,"deletePreset",[](juce::DynamicObject& o){o.setProperty("presetId",1);}).getProperty("ok",{})),
        "deleting unknown preset rejected");
    const auto savedAgain=saveWithName("Lead Again");
    masterCheck(static_cast<bool>(savedAgain.getProperty("ok",{}))
        &&static_cast<juce::int64>(savedAgain.getProperty("preset",{}).getProperty("id",{}))==3,
        "deleted preset IDs are never reused");
    // Version-3 state round-trip, malformed/unknown rejection and v1/v2 loading.
    juce::MemoryBlock saved;
    f.p->getStateInformation(saved);
    auto savedXml=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
    masterCheck(savedXml!=nullptr&&savedXml->getChildByName("MixerState")!=nullptr
        &&savedXml->getChildByName("MixerState")->getIntAttribute("version")==3
        &&savedXml->getChildByName("MixerState")->getChildByName("InputFxLibrary")!=nullptr,
        "v3 MixerState stores the FX preset library");
    MixerFixture restored(block);
    restored.p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    restored.pump(1,0,0);
    const auto restoredState=restored.snapshot();
    auto restoredPresets=restoredState.getProperty("mixer",{}).getProperty("presets",{}).getArray();
    masterCheck(restoredPresets&&restoredPresets->size()==2
        &&static_cast<int>((*restoredPresets)[0].getProperty("id",{}))==2
        &&(*restoredPresets)[0].getProperty("name",{}).toString()=="Bass"
        &&static_cast<int>((*restoredPresets)[1].getProperty("id",{}))==3
        &&(*restoredPresets)[1].getProperty("name",{}).toString()=="Lead Again",
        "v3 state restores stable preset IDs and names");
    const auto verifyPreserved=[&](const char* why){
        const auto state=restored.snapshot();
        const auto mixer=state.getProperty("mixer",{});
        auto* presets=mixer.getProperty("presets",{}).getArray();
        const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
        auto* fx=strip.getProperty("fxSlots",{}).getArray();
        masterCheck(static_cast<int>(mixer.getProperty("version",{}))==3
            &&presets&&presets->size()==2
            &&static_cast<int>((*presets)[0].getProperty("id",{}))==2
            &&static_cast<int>((*presets)[1].getProperty("id",{}))==3
            &&fx&&fx->size()==2
            &&std::abs(static_cast<double>((*fx)[0].getProperty("parameters",{}).getProperty("p1Gain",{}))-12)<1e-6,
            why);
    };
    const auto rejectVariant=[&](const char* why,const std::function<void(juce::XmlElement&)>& mutate){
        auto bad=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        masterCheck(bad!=nullptr,why);
        mutate(*bad);
        juce::MemoryBlock bytes;f.p->copyXmlToBinary(*bad,bytes);
        restored.p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));
        verifyPreserved(why);
    };
    rejectVariant("unknown preset library version rejected",[](juce::XmlElement& xml){
        xml.getChildByName("MixerState")->getChildByName("InputFxLibrary")->setAttribute("version","4");
    });
    rejectVariant("invalid preset ID anchor rejected",[](juce::XmlElement& xml){
        xml.getChildByName("MixerState")->getChildByName("InputFxLibrary")->setAttribute("nextPresetId","2");
    });
    rejectVariant("duplicate preset IDs rejected",[](juce::XmlElement& xml){
        auto* library=xml.getChildByName("MixerState")->getChildByName("InputFxLibrary");
        library->getChildElement(1)->setAttribute("id",library->getChildElement(0)->getStringAttribute("id"));
    });
    rejectVariant("duplicate preset names rejected",[](juce::XmlElement& xml){
        auto* library=xml.getChildByName("MixerState")->getChildByName("InputFxLibrary");
        library->getChildElement(1)->setAttribute("name",library->getChildElement(0)->getStringAttribute("name"));
    });
    rejectVariant("blank preset name rejected",[](juce::XmlElement& xml){
        xml.getChildByName("MixerState")->getChildByName("InputFxLibrary")->getChildElement(0)->setAttribute("name","   ");
    });
    rejectVariant("preset without FxSlots rejected",[](juce::XmlElement& xml){
        auto* preset=xml.getChildByName("MixerState")->getChildByName("InputFxLibrary")->getChildElement(0);
        preset->removeChildElement(preset->getChildByName("FxSlots"),true);
    });
    rejectVariant("unknown preset child rejected",[](juce::XmlElement& xml){
        auto* library=xml.getChildByName("MixerState")->getChildByName("InputFxLibrary");
        library->addChildElement(new juce::XmlElement("Bogus"));
    });
    rejectVariant("unknown preset backend rejected",[](juce::XmlElement& xml){
        auto* fx=xml.getChildByName("MixerState")->getChildByName("InputFxLibrary")
            ->getChildElement(0)->getChildByName("FxSlots")->getChildElement(0);
        fx->setAttribute("backend","unknown:effect");
    });
    rejectVariant("out-of-range preset EQ rejected",[](juce::XmlElement& xml){
        auto* values=xml.getChildByName("MixerState")->getChildByName("InputFxLibrary")
            ->getChildElement(0)->getChildByName("FxSlots")->getChildElement(0)->getChildByName("Parameters");
        values->setAttribute("p1Gain","25");
    });
    rejectVariant("v3 missing preset library rejected",[](juce::XmlElement& xml){
        auto* mixer=xml.getChildByName("MixerState");
        mixer->removeChildElement(mixer->getChildByName("InputFxLibrary"),true);
    });
    rejectVariant("v3 extra mixer child rejected",[](juce::XmlElement& xml){
        xml.getChildByName("MixerState")->addChildElement(new juce::XmlElement("Bogus"));
    });
    // v2 loaded chain and drops library; v3 save writes a fresh empty library.
    {
        auto v2Xml=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        auto* mixer=v2Xml->getChildByName("MixerState");
        mixer->setAttribute("version",2);
        mixer->removeChildElement(mixer->getChildByName("InputFxLibrary"),true);
        juce::MemoryBlock v2Bytes;f.p->copyXmlToBinary(*v2Xml,v2Bytes);
        MixerFixture v2(block);
        v2.p->setStateInformation(v2Bytes.getData(),static_cast<int>(v2Bytes.getSize()));
        v2.pump(1,0,0);
        const auto v2State=v2.snapshot();
        const auto v2Mixer=v2State.getProperty("mixer",{});
        const auto v2Strip=(*v2Mixer.getProperty("inputs",{}).getArray())[0];
        masterCheck(v2Mixer.getProperty("presets",{}).getArray()->isEmpty()
            &&std::abs(mixerSnapshotNumber(v2Mixer,"monitorLevel")-0.75)<1e-9
            &&std::abs(mixerSnapshotNumber(v2Strip,"trim")-0.25)<1e-9
            &&v2Strip.getProperty("fxSlots",{}).getArray()->size()==2
            &&std::abs(static_cast<double>((*v2Strip.getProperty("fxSlots",{}).getArray())[0]
                .getProperty("parameters",{}).getProperty("p1Gain",{}))-12)<1e-6,
            "v2 state loads chain/strip and starts with an empty preset library");
        const auto afterV2=command(v2,"savePreset",[](juce::DynamicObject& o){o.setProperty("name","From V2");});
        masterCheck(static_cast<bool>(afterV2.getProperty("ok",{}))
            &&static_cast<juce::int64>(afterV2.getProperty("preset",{}).getProperty("id",{}))==1,
            "v2-loaded session assigns the first v3 preset ID");
    }
    {
        auto v1Xml=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        auto* mixer=v1Xml->getChildByName("MixerState");
        mixer->setAttribute("version",1);
        mixer->removeChildElement(mixer->getChildByName("InputFxLibrary"),true);
        mixer->getChildByName("InputStrip")->getChildByName("FxSlots")->deleteAllChildElements();
        juce::MemoryBlock v1Bytes;f.p->copyXmlToBinary(*v1Xml,v1Bytes);
        MixerFixture v1(block);
        v1.p->setStateInformation(v1Bytes.getData(),static_cast<int>(v1Bytes.getSize()));
        v1.pump(1,0,0);
        const auto v1Mixer=v1.snapshot().getProperty("mixer",{});
        const auto v1Strip=(*v1Mixer.getProperty("inputs",{}).getArray())[0];
        masterCheck(v1Mixer.getProperty("presets",{}).getArray()->isEmpty()
            &&v1Strip.getProperty("fxSlots",{}).getArray()->isEmpty(),
            "v1 state loads bypass with an empty preset library");
    }
    {
        auto legacyXml=f.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        legacyXml->removeChildElement(legacyXml->getChildByName("MixerState"),true);
        juce::MemoryBlock legacyBytes;f.p->copyXmlToBinary(*legacyXml,legacyBytes);
        restored.p->setStateInformation(legacyBytes.getData(),static_cast<int>(legacyBytes.getSize()));
        const auto legacyMixer=restored.snapshot().getProperty("mixer",{});
        masterCheck(legacyMixer.getProperty("presets",{}).getArray()->isEmpty(),
            "legacy state without MixerState resets the preset library");
    }
    // Rename preserves IDs/chains, excludes the target itself and rejects
    // malformed/duplicate/unknown requests atomically.
    {
        auto rename=[&](const juce::var& id,const juce::var& name){
            return command(f,"renamePreset",[&](juce::DynamicObject& o){
                if(!id.isVoid())o.setProperty("presetId",id);
                if(!name.isVoid())o.setProperty("name",name);
            });
        };
        const auto beforeRename=f.snapshot();
        const auto beforeStrip=(*beforeRename.getProperty("mixer",{})
            .getProperty("inputs",{}).getArray())[0];
        auto* beforeFx=beforeStrip.getProperty("fxSlots",{}).getArray();
        const auto unchanged=[&](const char* why){
            const auto state=f.snapshot();
            const auto mixer=state.getProperty("mixer",{});
            auto* presets=mixer.getProperty("presets",{}).getArray();
            const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
            auto* fx=strip.getProperty("fxSlots",{}).getArray();
            masterCheck(presets&&presets->size()==2
                &&static_cast<int>((*presets)[0].getProperty("id",{}))==2
                &&(*presets)[0].getProperty("name",{}).toString()=="Bass"
                &&static_cast<int>((*presets)[1].getProperty("id",{}))==3
                &&(*presets)[1].getProperty("name",{}).toString()=="Lead Again"
                &&beforeFx&&beforeFx->size()==2&&fx&&fx->size()==2
                &&std::abs(static_cast<double>((*fx)[0].getProperty("parameters",{})
                    .getProperty("p1Gain",{}))-12)<1e-6
                &&std::abs(static_cast<double>((*fx)[1].getProperty("parameters",{})
                    .getProperty("p1Gain",{}))+3)<1e-6,why);
        };
        masterCheck(!static_cast<bool>(rename({},"No ID").getProperty("ok",{})),
            "renamePreset requires a preset ID");
        masterCheck(!static_cast<bool>(rename("2","Text ID").getProperty("ok",{})),
            "renamePreset rejects nonnumeric preset ID");
        masterCheck(!static_cast<bool>(rename(99,"Unknown").getProperty("ok",{})),
            "renamePreset rejects unknown preset");
        masterCheck(!static_cast<bool>(rename(2,{}).getProperty("ok",{})),
            "renamePreset requires a name");
        masterCheck(!static_cast<bool>(rename(2,7).getProperty("ok",{})),
            "renamePreset rejects non-string name");
        masterCheck(!static_cast<bool>(rename(2,"   ").getProperty("ok",{})),
            "renamePreset rejects textless name");
        masterCheck(!static_cast<bool>(rename(2,juce::String(juce::String::repeatedString("x",65))).getProperty("ok",{})),
            "renamePreset rejects overlong name");
        masterCheck(!static_cast<bool>(rename(2,juce::String::fromUTF8("\xC2\x80",2)).getProperty("ok",{})),
            "renamePreset rejects control-code name");
        masterCheck(!static_cast<bool>(rename(2,"Lead Again").getProperty("ok",{})),
            "renamePreset rejects duplicate other name");
        unchanged("rejected rename requests leave presets and FX chain untouched");
        const auto selfRename=rename(2,"Bass");
        masterCheck(static_cast<bool>(selfRename.getProperty("ok",{}))
            &&static_cast<juce::int64>(selfRename.getProperty("preset",{}).getProperty("id",{}))==2
            &&selfRename.getProperty("preset",{}).getProperty("name",{}).toString()=="Bass",
            "renamePreset accepts the unchanged name for itself");
        const auto renamedName=juce::String::fromUTF8("Bass \xC3\x91 Renamed");
        const auto renamed=rename(2,renamedName);
        masterCheck(static_cast<bool>(renamed.getProperty("ok",{}))
            &&static_cast<juce::int64>(renamed.getProperty("preset",{}).getProperty("id",{}))==2
            &&renamed.getProperty("preset",{}).getProperty("name",{}).toString()==renamedName
            &&renamed.getProperty("preset",{}).getProperty("fxSlots",{}).getArray()->size()==2
            &&renamed.getProperty("mixer",{}).getProperty("presets",{}).getArray()->size()==2,
            "renamePreset updates UTF-8 label with stable ID and unchanged chain");
        const auto afterRename=f.snapshot();
        auto* afterPresets=afterRename.getProperty("mixer",{}).getProperty("presets",{}).getArray();
        masterCheck(afterPresets&&afterPresets->size()==2
            &&static_cast<int>((*afterPresets)[0].getProperty("id",{}))==2
            &&(*afterPresets)[0].getProperty("name",{}).toString()==renamedName
            &&static_cast<int>((*afterPresets)[1].getProperty("id",{}))==3
            &&(*afterPresets)[1].getProperty("name",{}).toString()=="Lead Again",
            "renamed preset keeps stable ID order and other preset unchanged");
        const auto afterRenameStrip=(*afterRename.getProperty("mixer",{})
            .getProperty("inputs",{}).getArray())[0];
        auto* afterFx=afterRenameStrip.getProperty("fxSlots",{}).getArray();
        masterCheck(afterFx&&afterFx->size()==2
            &&std::abs(static_cast<double>((*afterFx)[0].getProperty("parameters",{})
                .getProperty("p1Gain",{}))-12)<1e-6
            &&std::abs(static_cast<double>((*afterFx)[1].getProperty("parameters",{})
                .getProperty("p1Gain",{}))+3)<1e-6,
            "renamePreset leaves the current FX chain untouched");
        const auto staleRename=f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action","renamePreset");o.setProperty("inputId",0);
            o.setProperty("presetId",2);o.setProperty("name","Stale");
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{}))-1);
        });
        masterCheck(!static_cast<bool>(staleRename.getProperty("ok",{})),"stale preset rename rejected");
        const auto wrongRenameInput=command(f,"renamePreset",[](juce::DynamicObject& o){
            o.setProperty("inputId",1);o.setProperty("presetId",2);o.setProperty("name","Wrong Input");
        });
        masterCheck(!static_cast<bool>(wrongRenameInput.getProperty("ok",{})),"preset rename wrong InputId rejected");
        const auto afterRenameSave=saveWithName("After Rename");
        masterCheck(static_cast<bool>(afterRenameSave.getProperty("ok",{}))
            &&static_cast<juce::int64>(afterRenameSave.getProperty("preset",{}).getProperty("id",{}))==4,
            "preset rename does not consume the next stable ID");
    }
    // Duplicate copies one stored chain to a fresh stable ID without editing the
    // source, other presets or the current chain, rejecting invalid requests atomically.
    {
        auto duplicate=[&](const juce::var& id,const juce::var& name){
            return command(f,"duplicatePreset",[&](juce::DynamicObject& o){
                if(!id.isVoid())o.setProperty("presetId",id);
                if(!name.isVoid())o.setProperty("name",name);
            });
        };
        const auto renamedSourceName=juce::String::fromUTF8("Bass \xC3\x91 Renamed");
        const auto beforeDuplicate=f.snapshot();
        const auto beforeStrip=(*beforeDuplicate.getProperty("mixer",{})
            .getProperty("inputs",{}).getArray())[0];
        auto* beforeFx=beforeStrip.getProperty("fxSlots",{}).getArray();
        const auto unchangedDuplicate=[&](const char* why){
            const auto state=f.snapshot();
            const auto mixer=state.getProperty("mixer",{});
            auto* presets=mixer.getProperty("presets",{}).getArray();
            const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
            auto* fx=strip.getProperty("fxSlots",{}).getArray();
            masterCheck(presets&&presets->size()==3
                &&static_cast<int>((*presets)[0].getProperty("id",{}))==2
                &&(*presets)[0].getProperty("name",{}).toString()==renamedSourceName
                &&static_cast<int>((*presets)[1].getProperty("id",{}))==3
                &&(*presets)[1].getProperty("name",{}).toString()=="Lead Again"
                &&static_cast<int>((*presets)[2].getProperty("id",{}))==4
                &&(*presets)[2].getProperty("name",{}).toString()=="After Rename"
                &&beforeFx&&beforeFx->size()==2&&fx&&fx->size()==2
                &&std::abs(static_cast<double>((*fx)[0].getProperty("parameters",{})
                    .getProperty("p1Gain",{}))-12)<1e-6
                &&std::abs(static_cast<double>((*fx)[1].getProperty("parameters",{})
                    .getProperty("p1Gain",{}))+3)<1e-6,why);
        };
        masterCheck(!static_cast<bool>(duplicate({},"No ID").getProperty("ok",{})),
            "duplicatePreset requires a preset ID");
        masterCheck(!static_cast<bool>(duplicate("2","Text ID").getProperty("ok",{})),
            "duplicatePreset rejects nonnumeric preset ID");
        masterCheck(!static_cast<bool>(duplicate(99,"Unknown").getProperty("ok",{})),
            "duplicatePreset rejects unknown preset");
        masterCheck(!static_cast<bool>(duplicate(2,{}).getProperty("ok",{})),
            "duplicatePreset requires a name");
        masterCheck(!static_cast<bool>(duplicate(2,7).getProperty("ok",{})),
            "duplicatePreset rejects non-string name");
        masterCheck(!static_cast<bool>(duplicate(2,"   ").getProperty("ok",{})),
            "duplicatePreset rejects textless name");
        masterCheck(!static_cast<bool>(duplicate(2,juce::String(juce::String::repeatedString("x",65))).getProperty("ok",{})),
            "duplicatePreset rejects overlong name");
        masterCheck(!static_cast<bool>(duplicate(2,juce::String::fromUTF8("\xC2\x80",2)).getProperty("ok",{})),
            "duplicatePreset rejects control-code name");
        masterCheck(!static_cast<bool>(duplicate(2,renamedSourceName).getProperty("ok",{})),
            "duplicatePreset rejects duplicate source name");
        masterCheck(!static_cast<bool>(duplicate(2,"Lead Again").getProperty("ok",{})),
            "duplicatePreset rejects duplicate other name");
        unchangedDuplicate("rejected duplicate requests leave presets and FX chain untouched");
        const auto staleDuplicate=f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action","duplicatePreset");o.setProperty("inputId",0);
            o.setProperty("presetId",2);o.setProperty("name","Stale Copy");
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{}))-1);
        });
        masterCheck(!static_cast<bool>(staleDuplicate.getProperty("ok",{})),"stale preset duplicate rejected");
        const auto wrongDuplicateInput=command(f,"duplicatePreset",[](juce::DynamicObject& o){
            o.setProperty("inputId",1);o.setProperty("presetId",2);o.setProperty("name","Wrong Input Copy");
        });
        masterCheck(!static_cast<bool>(wrongDuplicateInput.getProperty("ok",{})),"preset duplicate wrong InputId rejected");
        unchangedDuplicate("fenced duplicate requests leave presets and FX chain untouched");
        const auto copiedName=juce::String::fromUTF8("Bass \xC3\x91 Copy");
        const auto copied=duplicate(2,copiedName);
        auto* copiedSlots=copied.getProperty("preset",{}).getProperty("fxSlots",{}).getArray();
        masterCheck(static_cast<bool>(copied.getProperty("ok",{}))
            &&static_cast<juce::int64>(copied.getProperty("preset",{}).getProperty("id",{}))==5
            &&copied.getProperty("preset",{}).getProperty("name",{}).toString()==copiedName
            &&copiedSlots&&copiedSlots->size()==2
            &&std::abs(static_cast<double>((*copiedSlots)[0].getProperty("parameters",{})
                .getProperty("p1Gain",{}))-12)<1e-6
            &&std::abs(static_cast<double>((*copiedSlots)[1].getProperty("parameters",{})
                .getProperty("p1Gain",{}))+3)<1e-6
            &&copied.getProperty("mixer",{}).getProperty("presets",{}).getArray()->size()==4,
            "duplicatePreset allocates the next stable ID and copies the stored chain");
        const auto afterDuplicate=f.snapshot();
        auto* afterPresets=afterDuplicate.getProperty("mixer",{}).getProperty("presets",{}).getArray();
        masterCheck(afterPresets&&afterPresets->size()==4
            &&static_cast<int>((*afterPresets)[0].getProperty("id",{}))==2
            &&(*afterPresets)[0].getProperty("name",{}).toString()==renamedSourceName
            &&static_cast<int>((*afterPresets)[1].getProperty("id",{}))==3
            &&(*afterPresets)[1].getProperty("name",{}).toString()=="Lead Again"
            &&static_cast<int>((*afterPresets)[2].getProperty("id",{}))==4
            &&(*afterPresets)[2].getProperty("name",{}).toString()=="After Rename"
            &&static_cast<int>((*afterPresets)[3].getProperty("id",{}))==5
            &&(*afterPresets)[3].getProperty("name",{}).toString()==copiedName,
            "duplicatePreset preserves source/other stable IDs and appends the copy");
        const auto afterDuplicateStrip=(*afterDuplicate.getProperty("mixer",{})
            .getProperty("inputs",{}).getArray())[0];
        auto* afterDuplicateFx=afterDuplicateStrip.getProperty("fxSlots",{}).getArray();
        masterCheck(afterDuplicateFx&&afterDuplicateFx->size()==2
            &&std::abs(static_cast<double>((*afterDuplicateFx)[0].getProperty("parameters",{})
                .getProperty("p1Gain",{}))-12)<1e-6
            &&std::abs(static_cast<double>((*afterDuplicateFx)[1].getProperty("parameters",{})
                .getProperty("p1Gain",{}))+3)<1e-6,
            "duplicatePreset leaves the current FX chain untouched");
        const auto afterDuplicateSave=saveWithName("After Duplicate");
        masterCheck(static_cast<bool>(afterDuplicateSave.getProperty("ok",{}))
            &&static_cast<juce::int64>(afterDuplicateSave.getProperty("preset",{}).getProperty("id",{}))==6,
            "preset duplicate consumes exactly one stable ID");
    }
    // Move swaps only stored library entry order after validating ID, direction
    // and bounds, preserving stable IDs, names, chains, current FX and next ID.
    {
        auto move=[&](const juce::var& id,const juce::var& direction){
            return command(f,"movePreset",[&](juce::DynamicObject& o){
                if(!id.isVoid())o.setProperty("presetId",id);
                if(!direction.isVoid())o.setProperty("direction",direction);
            });
        };
        const auto beforeMove=f.snapshot();
        const auto beforeStrip=(*beforeMove.getProperty("mixer",{})
            .getProperty("inputs",{}).getArray())[0];
        auto* beforeFx=beforeStrip.getProperty("fxSlots",{}).getArray();
        const auto beforeList=command(f,"presets").getProperty("presets",{});
        const auto listJson=[&](const juce::var& value){
            return juce::JSON::toString(value,false);
        };
        const auto unchangedMove=[&](const char* why){
            const auto state=f.snapshot();
            const auto mixer=state.getProperty("mixer",{});
            auto* presets=mixer.getProperty("presets",{}).getArray();
            const auto strip=(*mixer.getProperty("inputs",{}).getArray())[0];
            auto* fx=strip.getProperty("fxSlots",{}).getArray();
            const auto list=command(f,"presets").getProperty("presets",{});
            masterCheck(presets&&presets->size()==5
                &&static_cast<int>((*presets)[0].getProperty("id",{}))==2
                &&static_cast<int>((*presets)[1].getProperty("id",{}))==3
                &&static_cast<int>((*presets)[2].getProperty("id",{}))==4
                &&static_cast<int>((*presets)[3].getProperty("id",{}))==5
                &&static_cast<int>((*presets)[4].getProperty("id",{}))==6
                &&beforeFx&&beforeFx->size()==2&&fx&&fx->size()==2
                &&std::abs(static_cast<double>((*fx)[0].getProperty("parameters",{})
                    .getProperty("p1Gain",{}))-12)<1e-6
                &&std::abs(static_cast<double>((*fx)[1].getProperty("parameters",{})
                    .getProperty("p1Gain",{}))+3)<1e-6
                &&listJson(list)==listJson(beforeList),why);
        };
        masterCheck(!static_cast<bool>(move({},"up").getProperty("ok",{})),
            "movePreset requires a preset ID");
        masterCheck(!static_cast<bool>(move("2","up").getProperty("ok",{})),
            "movePreset rejects nonnumeric preset ID");
        masterCheck(!static_cast<bool>(move(99,"up").getProperty("ok",{})),
            "movePreset rejects unknown preset");
        masterCheck(!static_cast<bool>(move(2,{}).getProperty("ok",{})),
            "movePreset requires a direction");
        masterCheck(!static_cast<bool>(move(2,7).getProperty("ok",{})),
            "movePreset rejects non-string direction");
        masterCheck(!static_cast<bool>(move(2,"left").getProperty("ok",{})),
            "movePreset rejects unsupported direction");
        masterCheck(!static_cast<bool>(move(2,"up").getProperty("ok",{})),
            "movePreset rejects moving the first preset up");
        masterCheck(!static_cast<bool>(move(6,"down").getProperty("ok",{})),
            "movePreset rejects moving the last preset down");
        unchangedMove("rejected move requests leave order, presets and FX chain untouched");
        const auto staleMove=f.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action","movePreset");o.setProperty("inputId",0);
            o.setProperty("presetId",2);o.setProperty("direction","down");
            o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{}))-1);
        });
        masterCheck(!static_cast<bool>(staleMove.getProperty("ok",{})),"stale preset move rejected");
        const auto wrongMoveInput=command(f,"movePreset",[](juce::DynamicObject& o){
            o.setProperty("inputId",1);o.setProperty("presetId",2);o.setProperty("direction","down");
        });
        masterCheck(!static_cast<bool>(wrongMoveInput.getProperty("ok",{})),"preset move wrong InputId rejected");
        unchangedMove("fenced move requests leave order, presets and FX chain untouched");
        const auto movedUp=move(4,"up");
        masterCheck(static_cast<bool>(movedUp.getProperty("ok",{}))
            &&static_cast<juce::int64>(movedUp.getProperty("preset",{}).getProperty("id",{}))==4
            &&movedUp.getProperty("preset",{}).getProperty("name",{}).toString()=="After Rename"
            &&movedUp.getProperty("preset",{}).getProperty("fxSlots",{}).getArray()->size()==2,
            "movePreset up returns the moved stable preset and chain");
        const auto afterUp=f.snapshot();
        auto* upPresets=afterUp.getProperty("mixer",{}).getProperty("presets",{}).getArray();
        masterCheck(upPresets&&upPresets->size()==5
            &&static_cast<int>((*upPresets)[0].getProperty("id",{}))==2
            &&static_cast<int>((*upPresets)[1].getProperty("id",{}))==4
            &&(*upPresets)[1].getProperty("name",{}).toString()=="After Rename"
            &&static_cast<int>((*upPresets)[2].getProperty("id",{}))==3
            &&static_cast<int>((*upPresets)[3].getProperty("id",{}))==5
            &&static_cast<int>((*upPresets)[4].getProperty("id",{}))==6,
            "movePreset up swaps only adjacent library entries");
        const auto afterUpList=command(f,"presets").getProperty("presets",{});
        auto* upEntries=afterUpList.getArray();
        masterCheck(upEntries&&upEntries->size()==5
            &&static_cast<int>((*upEntries)[0].getProperty("id",{}))==2
            &&static_cast<int>((*upEntries)[1].getProperty("id",{}))==4
            &&static_cast<int>((*upEntries)[2].getProperty("id",{}))==3
            &&static_cast<int>((*upEntries)[3].getProperty("id",{}))==5
            &&static_cast<int>((*upEntries)[4].getProperty("id",{}))==6,
            "presets action reports the reordered library");
        for(const int id:{2,3,4,5,6}){
            const juce::var* beforeEntry=nullptr;const juce::var* afterEntry=nullptr;
            for(const auto& entry:*beforeList.getArray())
                if(static_cast<int>(entry.getProperty("id",{}))==id)beforeEntry=&entry;
            for(const auto& entry:*upEntries)
                if(static_cast<int>(entry.getProperty("id",{}))==id)afterEntry=&entry;
            masterCheck(beforeEntry&&afterEntry&&listJson(*beforeEntry)==listJson(*afterEntry),
                "movePreset preserves each preset stable ID/name/chain exactly");
        }
        const auto afterUpStrip=(*afterUp.getProperty("mixer",{})
            .getProperty("inputs",{}).getArray())[0];
        auto* afterUpFx=afterUpStrip.getProperty("fxSlots",{}).getArray();
        masterCheck(afterUpFx&&afterUpFx->size()==2
            &&std::abs(static_cast<double>((*afterUpFx)[0].getProperty("parameters",{})
                .getProperty("p1Gain",{}))-12)<1e-6
            &&std::abs(static_cast<double>((*afterUpFx)[1].getProperty("parameters",{})
                .getProperty("p1Gain",{}))+3)<1e-6,
            "movePreset leaves the current FX chain untouched");
        const auto movedDown=move(4,"down");
        masterCheck(static_cast<bool>(movedDown.getProperty("ok",{}))
            &&static_cast<juce::int64>(movedDown.getProperty("preset",{}).getProperty("id",{}))==4
            &&static_cast<int>((*f.snapshot().getProperty("mixer",{}).getProperty("presets",{})
                .getArray())[2].getProperty("id",{}))==4,
            "movePreset down swaps the entry back to the next slot");
        const auto movedSecondDown=move(2,"down");
        const auto afterDown=f.snapshot();
        auto* downPresets=afterDown.getProperty("mixer",{}).getProperty("presets",{}).getArray();
        masterCheck(static_cast<bool>(movedSecondDown.getProperty("ok",{}))
            &&downPresets&&downPresets->size()==5
            &&static_cast<int>((*downPresets)[0].getProperty("id",{}))==3
            &&static_cast<int>((*downPresets)[1].getProperty("id",{}))==2
            &&static_cast<int>((*downPresets)[2].getProperty("id",{}))==4
            &&static_cast<int>((*downPresets)[3].getProperty("id",{}))==5
            &&static_cast<int>((*downPresets)[4].getProperty("id",{}))==6,
            "movePreset down swaps only adjacent library entries");
        const auto afterDownStrip=(*afterDown.getProperty("mixer",{})
            .getProperty("inputs",{}).getArray())[0];
        auto* afterDownFx=afterDownStrip.getProperty("fxSlots",{}).getArray();
        masterCheck(afterDownFx&&afterDownFx->size()==2
            &&std::abs(static_cast<double>((*afterDownFx)[0].getProperty("parameters",{})
                .getProperty("p1Gain",{}))-12)<1e-6
            &&std::abs(static_cast<double>((*afterDownFx)[1].getProperty("parameters",{})
                .getProperty("p1Gain",{}))+3)<1e-6,
            "movePreset down leaves the current FX chain untouched");
        const auto afterMoveSave=saveWithName("After Move");
        masterCheck(static_cast<bool>(afterMoveSave.getProperty("ok",{}))
            &&static_cast<juce::int64>(afterMoveSave.getProperty("preset",{}).getProperty("id",{}))==7,
            "preset move does not consume or alter the stable ID anchor");
    }
    // Bounded library capacity, deletions and stable ID continuation.
    {
        MixerFixture library(block);
        for(int i=0;i<32;++i){
            const auto name=juce::String("P")+juce::String(i);
            const auto reply=command(library,"savePreset",[&](juce::DynamicObject& o){o.setProperty("name",name);});
            masterCheck(static_cast<bool>(reply.getProperty("ok",{}))
                &&static_cast<juce::int64>(reply.getProperty("preset",{}).getProperty("id",{}))==i+1,
                "bounded preset library fills sequentially");
        }
        masterCheck(!static_cast<bool>(command(library,"savePreset",[](juce::DynamicObject& o){
            o.setProperty("name","Overflow");
        }).getProperty("ok",{})),"preset library capacity enforced");
        const auto fullBefore=library.snapshot();
        masterCheck(!static_cast<bool>(command(library,"duplicatePreset",[](juce::DynamicObject& o){
            o.setProperty("presetId",1);o.setProperty("name","Duplicate Overflow");
        }).getProperty("ok",{})),"preset duplicate capacity enforced");
        const auto fullAfter=library.snapshot();
        auto* fullPresets=fullAfter.getProperty("mixer",{}).getProperty("presets",{}).getArray();
        const auto plainPresets=[&](const juce::var& state){
            return juce::JSON::toString(state.getProperty("mixer",{}).getProperty("presets",{}),false);
        };
        masterCheck(fullPresets&&fullPresets->size()==32
            &&plainPresets(fullAfter)==plainPresets(fullBefore),
            "full-library duplicate rejection is atomic");
        masterCheck(static_cast<bool>(command(library,"deletePreset",[](juce::DynamicObject& o){
            o.setProperty("presetId",5);
        }).getProperty("ok",{})),"preset delete frees one library slot");
        const auto afterDelete=command(library,"savePreset",[](juce::DynamicObject& o){
            o.setProperty("name","AfterDelete");
        });
        masterCheck(static_cast<bool>(afterDelete.getProperty("ok",{}))
            &&static_cast<juce::int64>(afterDelete.getProperty("preset",{}).getProperty("id",{}))==33,
            "preset deletion does not reuse IDs");
        const auto listed=command(library,"presets");
        auto* entries=listed.getProperty("presets",{}).getArray();
        masterCheck(entries&&entries->size()==32&&listed.getProperty("presets",{}).getArray()->size()==32,
            "preset library remains bounded after delete/save");
        bool found5=false,found33=false;
        for(const auto& entry:*listed.getProperty("presets",{}).getArray()){
            const auto id=static_cast<int>(entry.getProperty("id",{}));
            if(id==5)found5=true;
            if(id==33&&entry.getProperty("name",{}).toString()=="AfterDelete")found33=true;
        }
        masterCheck(!found5&&found33,"deleted preset ID stays retired while new ID persists");
        const auto staleDelete=library.call([&](juce::DynamicObject& o){
            o.setProperty("operation","mixer");o.setProperty("action","deletePreset");o.setProperty("inputId",0);
            o.setProperty("presetId",1);o.setProperty("generation",static_cast<int>(library.snapshot().getProperty("generation",{}))-1);
        });
        masterCheck(!static_cast<bool>(staleDelete.getProperty("ok",{})),"stale preset delete rejected");
        masterCheck(!static_cast<bool>(command(library,"savePreset",[](juce::DynamicObject& o){
            o.setProperty("inputId",1);o.setProperty("name","Wrong Input");
        }).getProperty("ok",{})),"preset save wrong InputId rejected");
    }
    // Shared order-only chain presets: stable IDs, complete CRUD, versioned
    // persistence, loop/input isolation and actual PCM order recall.
    {
        const auto chainPreset=[&](const char* action,const std::function<void(juce::DynamicObject&)>& build={}){
            return command(f,action,build);
        };
        const auto listChains=[&](MixerFixture& fixture){
            const auto reply=fixture.call([](juce::DynamicObject& o){o.setProperty("operation","mixer");o.setProperty("action","chainPresets");});
            const auto value=reply.getProperty("chainPresets",{});
            if(const auto* array=value.getArray())return *array;
            return juce::Array<juce::var>{};
        };
        const auto setLoopChain=[&](unsigned track,const char* order){
            return f.call([&](juce::DynamicObject& o){
                o.setProperty("operation","signalChain");o.setProperty("action","set");
                o.setProperty("track",static_cast<int>(track));o.setProperty("order",order);
                o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
                o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            });
        };
        const auto recallLoopChain=[&](unsigned track,int id){
            return f.call([&](juce::DynamicObject& o){
                o.setProperty("operation","signalChain");o.setProperty("action","presetById");
                o.setProperty("track",static_cast<int>(track));o.setProperty("presetId",id);
                o.setProperty("generation",static_cast<int>(f.snapshot().getProperty("generation",{})));
                o.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            });
        };
        const auto setInputChain=[&](const char* order){
            return command(f,"chain",[&](juce::DynamicObject& o){o.setProperty("order",order);});
        };
        const auto recallInputChain=[&](int id){
            return command(f,"applyUserChainPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",id);});
        };
        masterCheck(static_cast<bool>(command(f,"fx",[&](juce::DynamicObject& o){o.setProperty("slot",2);o.setProperty("backend","empty");}).getProperty("ok",{})),
            "chain preset fixture clears slot 2");
        masterCheck(static_cast<bool>(setSlot(0,1200,12.0,true).getProperty("ok",{})),"chain preset fixture Q");
        masterCheck(static_cast<bool>(command(f,"fx",[&](juce::DynamicObject& o){
            o.setProperty("slot",1);o.setProperty("backend","native:delay");o.setProperty("enabled",true);
        }).getProperty("ok",{})),"chain preset fixture D");
        masterCheck(static_cast<bool>(setLoopChain(0,"CQ").getProperty("ok",{})),"chain preset loop fixture");
        const auto savedInput=chainPreset("saveChainPreset",[&](juce::DynamicObject& o){o.setProperty("name","Input QD");});
        masterCheck(static_cast<bool>(savedInput.getProperty("ok",{}))
            &&static_cast<juce::int64>(savedInput.getProperty("chainPreset",{}).getProperty("id",{}))==1
            &&savedInput.getProperty("chainPreset",{}).getProperty("order",{}).toString()=="QD",
            "chain preset saves the current input order with a stable ID");
        const auto savedLoop=chainPreset("saveChainPreset",[&](juce::DynamicObject& o){
            o.setProperty("target","loop");o.setProperty("track",0);o.setProperty("name","Loop CQ");});
        masterCheck(static_cast<bool>(savedLoop.getProperty("ok",{}))
            &&static_cast<juce::int64>(savedLoop.getProperty("chainPreset",{}).getProperty("id",{}))==2
            &&savedLoop.getProperty("chainPreset",{}).getProperty("order",{}).toString()=="CQ",
            "chain preset saves a loop order in the same shared library");
        const auto listed=listChains(f);
        masterCheck(listed.size()==2
            &&listed[0].getProperty("name",{}).toString()=="Input QD"
            &&listed[1].getProperty("name",{}).toString()=="Loop CQ","chain preset list is shared and ordered");
        juce::MemoryBlock chainState;f.p->getStateInformation(chainState);
        const int fullPresetsBefore=f.snapshot().getProperty("mixer",{}).getProperty("presets",{}).getArray()->size();
        {
            auto xml=f.p->getXmlFromBinary(chainState.getData(),static_cast<int>(chainState.getSize()));
            auto* libraryXml=xml?xml->getChildByName("MixerState")->getChildByName("InputFxLibrary"):nullptr;
            masterCheck(libraryXml!=nullptr&&libraryXml->getIntAttribute("version")==3
                &&libraryXml->getStringAttribute("nextChainPresetId")=="3"
                &&libraryXml->getChildByName("ChainPreset")!=nullptr,
                "chain preset library persists in versioned state");
        }
        {
            MixerFixture restoredChains(block);
            restoredChains.p->setStateInformation(chainState.getData(),static_cast<int>(chainState.getSize()));
            restoredChains.pump(1,0,0);
            const auto restoredList=listChains(restoredChains);
            masterCheck(restoredList.size()==2
                &&restoredList[0].getProperty("order",{}).toString()=="QD"
                &&restoredList[1].getProperty("order",{}).toString()=="CQ",
                "chain preset library round-trips exactly");
        }
        {
            auto oldXml=f.p->getXmlFromBinary(chainState.getData(),static_cast<int>(chainState.getSize()));
            auto* oldLibrary=oldXml->getChildByName("MixerState")->getChildByName("InputFxLibrary");
            oldLibrary->setAttribute("version",1);
            oldLibrary->removeAttribute("nextChainPresetId");
            while(auto* child=oldLibrary->getChildByName("ChainPreset"))oldLibrary->removeChildElement(child,true);
            juce::MemoryBlock oldBytes;f.p->copyXmlToBinary(*oldXml,oldBytes);
            MixerFixture oldChains(block);
            oldChains.p->setStateInformation(oldBytes.getData(),static_cast<int>(oldBytes.getSize()));
            oldChains.pump(1,0,0);
            const auto oldList=listChains(oldChains);
            masterCheck(oldList.isEmpty()
                &&oldChains.snapshot().getProperty("mixer",{}).getProperty("presets",{}).getArray()->size()==fullPresetsBefore,
                "version-1 preset library loads chain slots empty and keeps full presets");
        }
        const auto rejectChainState=[&](const char* why,const std::function<void(juce::XmlElement&)>& mutate){
            MixerFixture rejected(block);
            rejected.p->setStateInformation(chainState.getData(),static_cast<int>(chainState.getSize()));
            rejected.pump(1,0,0);
            auto bad=rejected.p->getXmlFromBinary(chainState.getData(),static_cast<int>(chainState.getSize()));
            mutate(*bad);
            juce::MemoryBlock badBytes;rejected.p->copyXmlToBinary(*bad,badBytes);
            rejected.p->setStateInformation(badBytes.getData(),static_cast<int>(badBytes.getSize()));
            rejected.pump(1,0,0);
            const auto list=listChains(rejected);
            masterCheck(list.size()==2
                &&list[0].getProperty("name",{}).toString()=="Input QD"
                &&list[1].getProperty("name",{}).toString()=="Loop CQ",why);
        };
        rejectChainState("unknown chain preset library version rejected",[](juce::XmlElement& xml){
            xml.getChildByName("MixerState")->getChildByName("InputFxLibrary")->setAttribute("version",4);
        });
        rejectChainState("duplicate chain preset IDs rejected",[](juce::XmlElement& xml){
            auto* library=xml.getChildByName("MixerState")->getChildByName("InputFxLibrary");
            library->getChildByName("ChainPreset")->getNextElement()->setAttribute("id",library->getChildByName("ChainPreset")->getStringAttribute("id"));
        });
        rejectChainState("duplicate chain preset names rejected",[](juce::XmlElement& xml){
            auto* library=xml.getChildByName("MixerState")->getChildByName("InputFxLibrary");
            library->getChildByName("ChainPreset")->getNextElement()->setAttribute("name",library->getChildByName("ChainPreset")->getStringAttribute("name"));
        });
        rejectChainState("invalid chain preset order rejected",[](juce::XmlElement& xml){
            xml.getChildByName("MixerState")->getChildByName("InputFxLibrary")->getChildByName("ChainPreset")->setAttribute("order","q1");
        });
        rejectChainState("chain preset ID anchor must exceed stored IDs",[](juce::XmlElement& xml){
            xml.getChildByName("MixerState")->getChildByName("InputFxLibrary")->setAttribute("nextChainPresetId","2");
        });
        rejectChainState("chain preset entry with extra state rejected",[](juce::XmlElement& xml){
            xml.getChildByName("MixerState")->getChildByName("InputFxLibrary")->getChildByName("ChainPreset")
                ->addChildElement(new juce::XmlElement("FxSlots"));
        });
        const auto renamed=chainPreset("renameChainPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",1);o.setProperty("name","Input Renamed");});
        masterCheck(static_cast<bool>(renamed.getProperty("ok",{}))
            &&renamed.getProperty("chainPreset",{}).getProperty("name",{}).toString()=="Input Renamed"
            &&renamed.getProperty("chainPreset",{}).getProperty("order",{}).toString()=="QD","chain preset rename keeps ID/order");
        masterCheck(!static_cast<bool>(chainPreset("renameChainPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",1);o.setProperty("name","Loop CQ");}).getProperty("ok",{})),
            "chain preset duplicate name rejected atomically");
        const auto copied=chainPreset("duplicateChainPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",1);o.setProperty("name","Input Copy");});
        masterCheck(static_cast<bool>(copied.getProperty("ok",{}))
            &&static_cast<juce::int64>(copied.getProperty("chainPreset",{}).getProperty("id",{}))==3
            &&copied.getProperty("chainPreset",{}).getProperty("order",{}).toString()=="QD","chain preset duplicate gets a fresh stable ID");
        masterCheck(static_cast<bool>(chainPreset("moveChainPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",3);o.setProperty("direction","up");}).getProperty("ok",{})),
            "chain preset move accepted");
        masterCheck(static_cast<bool>(chainPreset("moveChainPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",3);o.setProperty("direction","up");}).getProperty("ok",{})),
            "chain preset move reaches the first position");
        masterCheck(!static_cast<bool>(chainPreset("moveChainPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",3);o.setProperty("direction","up");}).getProperty("ok",{})),
            "chain preset move at the first position rejected");
        masterCheck(!static_cast<bool>(chainPreset("deleteChainPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",99);}).getProperty("ok",{})),
            "unknown chain preset delete rejected");
        masterCheck(static_cast<bool>(chainPreset("deleteChainPreset",[&](juce::DynamicObject& o){o.setProperty("presetId",1);}).getProperty("ok",{})),
            "chain preset delete accepted");
        masterCheck(listChains(f).size()==2,"chain preset delete leaves the library bounded and ordered");
        // Order-only recall: matching placement settings are kept, unsupported
        // orders reject without truncation, and loop/input stay isolated.
        masterCheck(static_cast<bool>(setInputChain("DQ").getProperty("ok",{})),"input chain set for recall");
        masterCheck(static_cast<bool>(recallInputChain(3).getProperty("ok",{})),"input user chain preset recalled");
        {
            const auto strip=(*f.snapshot().getProperty("mixer",{}).getProperty("inputs",{}).getArray())[0];
            auto* slots=strip.getProperty("fxSlots",{}).getArray();
            masterCheck(slots->size()==2
                &&(*slots)[0].getProperty("backend",{}).toString()=="native:eq"
                &&std::abs(static_cast<double>((*slots)[0].getProperty("parameters",{}).getProperty("p1Gain",{}))-12)<1e-6
                &&(*slots)[1].getProperty("backend",{}).toString()=="native:delay",
                "input chain recall is order-only and preserves matching settings");
        }
        masterCheck(static_cast<bool>(setLoopChain(1,"QV").getProperty("ok",{})),"loop-only chain fixture");
        const auto savedLoopOnly=chainPreset("saveChainPreset",[&](juce::DynamicObject& o){
            o.setProperty("target","loop");o.setProperty("track",1);o.setProperty("name","Loop QV");});
        masterCheck(static_cast<bool>(savedLoopOnly.getProperty("ok",{})),"loop-only chain preset saved");
        masterCheck(!static_cast<bool>(recallInputChain(static_cast<int>(savedLoopOnly.getProperty("chainPreset",{}).getProperty("id",{}))).getProperty("ok",{})),
            "input recall rejects unsupported loop letters");
        masterCheck((*f.snapshot().getProperty("mixer",{}).getProperty("inputs",{}).getArray())[0]
            .getProperty("fxSlots",{}).getArray()->size()==2,"rejected input recall preserves chain order");
        masterCheck(static_cast<bool>(recallLoopChain(19,2).getProperty("ok",{})),"loop user chain preset recalled");
        f.pump(4,0,0);
        masterCheck(f.snapshot().getProperty("tracks",{})[19].getProperty("signalChain",{}).toString()=="CQ"
            &&f.p->inspectAudioThread(19).track.signalChain.text()=="CQ","loop chain recall reaches the audio owner");
        masterCheck(f.snapshot().getProperty("tracks",{})[0].getProperty("signalChain",{}).toString()=="CQ",
            "loop chain recall leaves other loops unchanged");
        masterCheck((*f.snapshot().getProperty("mixer",{}).getProperty("inputs",{}).getArray())[0]
            .getProperty("fxSlots",{}).getArray()->getUnchecked(0).getProperty("backend",{}).toString()=="native:eq",
            "loop chain recall leaves the input chain unchanged");
        masterCheck(static_cast<bool>(command(f,"fx",[&](juce::DynamicObject& o){o.setProperty("slot",1);o.setProperty("backend","native:eq");}).getProperty("ok",{})),
            "duplicate input backend fixture");
        const auto duplicatedOrder=chainPreset("saveChainPreset",[&](juce::DynamicObject& o){o.setProperty("name","Input QQ");});
        masterCheck(static_cast<bool>(duplicatedOrder.getProperty("ok",{})),
            "repeated input letters can be saved");
        masterCheck(!static_cast<bool>(recallLoopChain(19,static_cast<int>(duplicatedOrder.getProperty("chainPreset",{}).getProperty("id",{}))).getProperty("ok",{})),
            "loop recall rejects a repeated-letter chain preset instead of truncating");
        f.pump(4,0,0);
        masterCheck(f.p->inspectAudioThread(19).track.signalChain.text()=="CQ","rejected loop recall preserves order");
        // Actual 64/128 PCM: recalling QT after TQ must reproduce the QT chain
        // output and differ from the TQ chain output, not merely relabel order.
        masterCheck(static_cast<bool>(f.mixerSet([](juce::DynamicObject& o){o.setProperty("mute",false);o.setProperty("solo",false);}).getProperty("ok",{})),
            "chain PCM strip audible");
        f.setParameter("inputMonitor",1.0);
        masterCheck(static_cast<bool>(setSlot(0,80,18.0,true).getProperty("ok",{}))
            &&static_cast<bool>(command(f,"fx",[&](juce::DynamicObject& o){o.setProperty("slot",1);o.setProperty("backend","native:drive");o.setProperty("enabled",true);}).getProperty("ok",{})),
            "chain PCM Q/T fixture");
        // One-block-periodic stereo excitation: after settling, every block is
        // identical, so captures taken at different absolute times remain
        // directly comparable sample by sample.
        auto excite=[&](int blocks){
            for(int n=0;n<blocks;++n)for(int i=0;i<block;++i){
                const double phase=2.0*3.141592653589793*static_cast<double>(i)/static_cast<double>(block);
                const float alternating=i%2==0?0.35f:-0.35f;
                f.process(alternating+static_cast<float>(0.1*std::sin(phase)),
                          -alternating+static_cast<float>(0.1*std::cos(phase)));
            }
        };
        auto steady=[&](const char* order){
            masterCheck(static_cast<bool>(setInputChain(order).getProperty("ok",{})),"chain PCM order admitted");
            excite(240);
            std::vector<float> out(static_cast<std::size_t>(block));
            for(int i=0;i<block;++i)out[static_cast<std::size_t>(i)]=f.audio.getSample(0,i);
            return out;
        };
        const auto qt=steady("QT");const auto tq=steady("TQ");
        masterCheck(static_cast<bool>(setInputChain("QT").getProperty("ok",{})),"chain PCM restore QT for save");
        const auto savedQt=chainPreset("saveChainPreset",[&](juce::DynamicObject& o){o.setProperty("name","QT order");});
        masterCheck(static_cast<bool>(savedQt.getProperty("ok",{})),"chain PCM preset saved");
        const auto tqAgain=steady("TQ");
        masterCheck(static_cast<bool>(recallInputChain(static_cast<int>(savedQt.getProperty("chainPreset",{}).getProperty("id",{}))).getProperty("ok",{})),
            "chain PCM preset recalled");
        excite(240);
        std::vector<float> recalled(static_cast<std::size_t>(block));
        for(int i=0;i<block;++i)recalled[static_cast<std::size_t>(i)]=f.audio.getSample(0,i);
        double toQt=0,toTq=0;
        for(int i=0;i<block;++i){
            toQt=std::max(toQt,std::abs(static_cast<double>(recalled[static_cast<std::size_t>(i)]-qt[static_cast<std::size_t>(i)])));
            toTq=std::max(toTq,std::abs(static_cast<double>(recalled[static_cast<std::size_t>(i)]-tqAgain[static_cast<std::size_t>(i)])));
        }
        masterCheck(toQt<=1e-5&&toTq>1e-3,"chain recall changes only the intended order in actual PCM");
    }
    std::cout<<"PASS input FX preset processor "<<block
        <<": FX-only capture/apply, stable IDs, bounded library, shared order-only chain presets with CRUD/persistence/PCM and v1/v2/v3 state loading\n";
    return 0;
}

int inputMixerProcessorTests(int block){
    if(const auto result=inputFxCoreTests(block))return result;
    if(const auto result=inputFxProcessorTests(block))return result;
    if(const auto result=inputFxCompressorProcessorTests(block))return result;
    if(const auto result=inputFxDelayProcessorTests(block))return result;
    if(const auto result=inputFxDriveProcessorTests(block))return result;
    if(const auto result=inputFxFuzzProcessorTests(block))return result;
    if(const auto result=inputFxReverbProcessorTests(block))return result;
    if(const auto result=inputFxDuskProcessorTests(block))return result;
    if(const auto result=inputFxZigZProcessorTests(block))return result;
    if(const auto result=inputFxGrizProcessorTests(block))return result;
    if(const auto result=inputFxPresetProcessorTests(block))return result;
    using namespace aion;
    masterCheck(block==64||block==128,"mixer block");
    // Direct Engine: default strip identity, DRY/WET/meter/performed taps and
    // source/channel selection before trim/FX/fader/pan/mute/solo.
    {
        auto e=std::make_unique<Engine>();
        e->prepare(48000,16384);e->setTarget(1);e->setMonitoring(true);
        MixerSettings def{};
        masterCheck(e->configureMixer(def),"engine default mixer config");
        feedEngineConstant(*e,block,2048,0,0);
        auto run=runEngine(*e,block,block,0.5f,-0.25f,true);
        auto info=e->inspectAudioThread();
        masterCheck(info.inputStrip.inputId==0&&info.inputStrip.sourceMode==InputSourceMode::stereo
            &&info.inputStrip.trim==1&&info.inputStrip.fader==1&&info.inputStrip.pan==5
            &&!info.inputStrip.mute&&!info.inputStrip.solo
            &&info.inputStrip.loopCaptureTap==LoopCaptureTap::wet,"engine default strip identity");
        masterCheck(info.inputTaps.dry.left==0.5f&&info.inputTaps.dry.right==-0.25f
            &&info.inputTaps.wet.left==0.5f&&info.inputTaps.wet.right==-0.25f
            &&info.inputTaps.metered.left==0.5f&&info.inputTaps.metered.right==-0.25f
            &&info.inputTaps.performed.left==0.5f&&info.inputTaps.performed.right==-0.25f,
            "engine default DRY/WET/meter/performed taps");
        masterCheck(info.inputMeter.peakLeft==0.5f&&info.inputMeter.peakRight==0.25f
            &&!info.inputMeter.clipped&&info.recordMeter.peakLeft==0.5f
            &&info.recordMeter.peakRight==0.25f&&!info.recordMeter.clipped,
            "engine default input/REC meters");
        masterCheck(run.masterLeft[0]==0.5f&&run.masterRight[0]==-0.25f
            &&run.monitorLeft[0]==0.5f&&run.monitorRight[0]==-0.25f,"engine default M/MON PCM");
        MixerSettings s=def;s.input.sourceMode=InputSourceMode::monoLeft;
        masterCheck(e->configureMixer(s),"engine mono-left config");
        runEngine(*e,block,block,0.5f,-0.25f,false);
        info=e->inspectAudioThread();
        masterCheck(info.inputTaps.dry.left==0.5f&&info.inputTaps.dry.right==0.5f,
            "engine mono-left duplicates left to both channels");
        s.input.sourceMode=InputSourceMode::monoRight;
        masterCheck(e->configureMixer(s),"engine mono-right config");
        runEngine(*e,block,block,0.5f,-0.25f,false);
        info=e->inspectAudioThread();
        masterCheck(info.inputTaps.dry.left==-0.25f&&info.inputTaps.dry.right==-0.25f,
            "engine mono-right duplicates right to both channels");
        s=def;s.input.trim=0.5f;s.input.fader=0.25f;s.input.pan=0.0f;
        s.input.mute=true;s.input.solo=true;
        masterCheck(e->configureMixer(s),"engine strip trim/fader/pan/mute/solo config");
        feedEngineConstant(*e,block,2048,0,0);
        runEngine(*e,block,block,0.5f,-0.25f,true);
        info=e->inspectAudioThread();
        masterCheck(info.inputTaps.dry.left==0.5f&&info.inputTaps.dry.right==-0.25f
            &&info.inputTaps.wet.left==0.25f&&info.inputTaps.wet.right==-0.125f
            &&info.inputTaps.metered.left==0.0625f&&info.inputTaps.metered.right==0.0f
            &&info.inputTaps.performed.left==0.0f&&info.inputTaps.performed.right==0.0f,
            "engine WET pre-fader/pan/mute and meter pre-mute/solo");
    }
    // Direct Engine fresh mute/pan: M and MON silent, REC meter zero, input
    // meter remains post-fader/pan and pre-mute.
    {
        auto e=std::make_unique<Engine>();
        e->prepare(48000,8192);e->setTarget(1);e->setMonitoring(true);
        MixerSettings s{};s.input.trim=0.5f;s.input.fader=0.5f;s.input.pan=0.0f;s.input.mute=true;
        masterCheck(e->configureMixer(s),"engine mute meter config");
        feedEngineConstant(*e,block,2048,0,0);
        auto run=runEngine(*e,block,block,0.4f,-0.2f,true);
        auto info=e->inspectAudioThread();
        masterCheck(run.masterLeft[0]==0&&run.masterRight[0]==0
            &&run.monitorLeft[0]==0&&run.monitorRight[0]==0,
            "engine input mute silences M and MON");
        masterCheck(info.recordMeter.peakLeft==0&&info.recordMeter.peakRight==0
            &&!info.recordMeter.clipped,"engine REC meter zero under input mute");
        masterCheck(info.inputMeter.peakLeft==0.1f
            &&info.inputMeter.peakRight==0.0f,
            "engine input meter post-fader/pan before mute/solo");
    }
    // Direct Engine with a playing loop: input solo is monitor-only (mutes loops
    // in MON), inputMonitor off disables solo and gates only MON, input mute
    // affects both M and MON, and unmonitored input is still in the take.
    {
        auto e=std::make_unique<Engine>();
        e->prepare(48000,65536);e->setTarget(1);e->setMonitoring(true);
        e->configureSync({SyncMode::off,120,1,4,4,false,false});e->setAutoPlay(false);
        MixerSettings s{};
        masterCheck(e->configureMixer(s),"engine solo fixture mixer");
        feedEngineConstant(*e,block,2048,0,0);
        e->enqueueLoop({LoopAction::record,0,1,e->generation(),0,0});
        feedEngineConstant(*e,block,2048,0.2f,0.3f);
        e->enqueueLoop({LoopAction::finish,0,2,e->generation(),0,0});
        feedEngineConstant(*e,block,1,0,0);
        waitEngineLoopReady(*e);
        auto restartLoop=[&]{
            e->enqueueLoop({LoopAction::stopImmediate,0,7,e->generation(),0,0});
            feedEngineConstant(*e,block,1,0,0);
            e->enqueueLoop({LoopAction::play,0,8,e->generation(),0,0});
            feedEngineConstant(*e,block,1,0,0);
            // The finalized clip's interior is constant after the reference
            // edge crossfade/DC removal; 1024 > gain/mute/gate ramps and 0.8*fade.
            feedEngineConstant(*e,block,1024,0,0);
        };
        restartLoop();
        masterCheck(e->inspectAudioThread(0).track.state==LoopState::playing,"engine solo loop plays");
        auto both=runEngine(*e,block,block,0.1f,0.1f,true);
        const float loopLevel=both.monitorLeft[0]-0.1f;
        masterCheck(std::abs(loopLevel)>0.01f
            &&std::abs((both.monitorRight[0]-0.1f)-loopLevel)<1e-5f,
            "engine loop fixture audible in both channels");
        s.input.solo=true;
        masterCheck(e->configureMixer(s),"engine solo config");
        restartLoop();
        auto soloRun=runEngine(*e,block,block,0.1f,0.1f,true);
        masterCheck(std::abs(soloRun.monitorLeft[0]-0.1f)<1e-6f
            &&std::abs(soloRun.monitorRight[0]-0.1f)<1e-6f,
            "engine input solo mutes loop bus in MON only");
        masterCheck(soloRun.masterLeft==both.masterLeft&&soloRun.masterRight==both.masterRight,
            "engine input solo ignored by REC master tap");
        e->setMonitoring(false);
        restartLoop();
        auto unmonitoredSolo=runEngine(*e,block,block,0.1f,0.1f,true);
        masterCheck(std::abs(unmonitoredSolo.monitorLeft[0]-loopLevel)<1e-5f
            &&std::abs(unmonitoredSolo.monitorRight[0]-loopLevel)<1e-5f,
            "engine inputMonitor off disables solo and gates input only in MON");
        masterCheck(unmonitoredSolo.masterLeft==both.masterLeft
            &&unmonitoredSolo.masterRight==both.masterRight,
            "engine unmonitored input still captured in REC master");
        s.input.solo=false;s.input.mute=true;e->setMonitoring(true);
        masterCheck(e->configureMixer(s),"engine mute loop config");
        restartLoop();
        auto muted=runEngine(*e,block,block,0.1f,0.1f,true);
        masterCheck(std::abs(muted.monitorLeft[0]-loopLevel)<1e-5f
            &&std::abs(muted.monitorRight[0]-loopLevel)<1e-5f,
            "engine input mute leaves loop in MON");
        for(std::size_t i=0;i<both.masterLeft.size();++i)
            masterCheck(std::abs(muted.masterLeft[i]-(both.masterLeft[i]-0.1f))<1e-5f
                &&std::abs(muted.masterRight[i]-(both.masterRight[i]-0.1f))<1e-5f,
                "engine input mute removes input from REC master retaining loop");
    }
    // Direct Engine: armed-loop capture WET ignores mute/solo/monitor and equals
    // trim-applied DRY; the explicit DRY tap stores the pre-trim source.
    {
        std::vector<float> wetLeft,wetRight,dryLeft,dryRight;
        for(int tapCase=0;tapCase<2;++tapCase){
            auto e=std::make_unique<Engine>();
            e->prepare(48000,8192);e->setMonitoring(false);
            e->configureSync({SyncMode::off,120,1,4,4,false,false});e->setAutoPlay(false);
            MixerSettings s{};s.input.trim=0.5f;s.input.mute=true;s.input.solo=true;
            s.input.loopCaptureTap=tapCase==0?LoopCaptureTap::wet:LoopCaptureTap::dry;
            masterCheck(e->configureMixer(s),"engine armed capture config");
            feedEngineConstant(*e,block,2048,0,0);
            auto captured=recordAndExportEngineLoop(*e,block,2048,0.4f,-0.2f,1);
            if(tapCase==0){wetLeft=std::move(captured.first);wetRight=std::move(captured.second);}
            else {dryLeft=std::move(captured.first);dryRight=std::move(captured.second);}
        }
        bool audible=false;
        for(int i=0;i<2048;++i){
            const auto index=static_cast<std::size_t>(i);
            masterCheck(std::abs(wetLeft[index]-0.5f*dryLeft[index])<1e-6f
                &&std::abs(wetRight[index]-0.5f*dryRight[index])<1e-6f,
                "armed loop captures WET=trim*DRY ignoring mute/solo/monitor");
            audible|=std::abs(dryLeft[index])>1e-4f||std::abs(dryRight[index])>1e-4f;
        }
        masterCheck(audible,"armed loop capture fixture is non-silent");
    }
    // Production processor: native mixer 'set' loopCaptureTap selects the
    // armed-loop committed PCM. With non-unity trim, WET prints trim exactly
    // (WET=trim*DRY) while DRY keeps the pre-trim source; mute, solo,
    // inputMonitor and monitor level never gate capture, and input/REC meters
    // are unchanged by the tap selection.
    {
        const int frames=2048;
        const float inputLeft=0.4f,inputRight=-0.2f,trim=0.5f,fader=0.5f;
        std::vector<float> wetLeft,wetRight,dryLeft,dryRight;
        float wetInputPeakLeft=0,wetInputPeakRight=0,wetRecordPeakLeft=0,wetRecordPeakRight=0;
        for(int tapCase=0;tapCase<2;++tapCase){
            MixerFixture f(block);
            f.setParameter("masterGain",1.0);
            f.setParameter("inputMonitor",0.0);
            f.setParameter("syncMode",0.0);
            f.setParameter("autoPlayAfterRecord",0.0);
            const auto tapReply=f.mixerSet([&](juce::DynamicObject& object){
                object.setProperty("sourceMode","stereo");
                object.setProperty("trim",trim);
                object.setProperty("fader",fader);
                object.setProperty("pan",5.0);
                object.setProperty("mute",true);
                object.setProperty("solo",true);
                object.setProperty("loopCaptureTap",tapCase==0?"wet":"dry");
            });
            masterCheck(static_cast<bool>(tapReply.getProperty("ok",{})),
                "processor loop capture tap mixer set");
            masterCheck(static_cast<bool>(f.mixerMonitor(0.25).getProperty("ok",{})),
                "processor loop capture tap monitor level");
            f.pump(2048,0,0);
            const auto loopCommand=[&](const char* action){
                const auto reply=f.call([&](juce::DynamicObject& object){
                    object.setProperty("operation","loop");object.setProperty("action",action);
                    object.setProperty("track",0);object.setProperty("value",0);
                    object.setProperty("generation",
                        static_cast<int>(f.snapshot().getProperty("generation",{})));
                    object.setProperty("expiresAt",
                        static_cast<double>(juce::Time::currentTimeMillis()+4000));
                });
                masterCheck(static_cast<bool>(reply.getProperty("ok",{})),
                    reply.getProperty("error",{}).toString().toRawUTF8());
            };
            loopCommand("record");
            for(int n=0;n<frames;n+=block)f.process(inputLeft,inputRight);
            const auto during=f.snapshot();
            const auto duringMixer=during.getProperty("mixer",{});
            const auto* duringInputs=duringMixer.getProperty("inputs",{}).getArray();
            masterCheck(duringInputs&&duringInputs->size()==1,
                "processor loop capture tap strip snapshot");
            const auto duringStrip=(*duringInputs)[0];
            masterCheck(duringStrip.getProperty("loopCaptureTap",{}).toString()
                    ==(tapCase==0?"wet":"dry"),
                "processor native mixer set selects loop capture tap");
            const float inputPeakLeft=static_cast<float>(mixerSnapshotNumber(during["inputMeter"],"peakLeft"));
            const float inputPeakRight=static_cast<float>(mixerSnapshotNumber(during["inputMeter"],"peakRight"));
            const float recordPeakLeft=static_cast<float>(mixerSnapshotNumber(during["recordMeter"],"peakLeft"));
            const float recordPeakRight=static_cast<float>(mixerSnapshotNumber(during["recordMeter"],"peakRight"));
            masterCheck(std::abs(inputPeakLeft-trim*fader*inputLeft)<1e-6f
                &&std::abs(inputPeakRight-trim*fader*std::abs(inputRight))<1e-6f
                &&!static_cast<bool>(during["inputMeter"].getProperty("clipped",{})),
                "processor loop capture tap leaves input meter pre-mute/solo");
            masterCheck(recordPeakLeft==0&&recordPeakRight==0
                &&!static_cast<bool>(during["recordMeter"].getProperty("clipped",{})),
                "processor loop capture tap leaves REC meter silent under input mute");
            if(tapCase==0){
                wetInputPeakLeft=inputPeakLeft;wetInputPeakRight=inputPeakRight;
                wetRecordPeakLeft=recordPeakLeft;wetRecordPeakRight=recordPeakRight;
            }else{
                masterCheck(inputPeakLeft==wetInputPeakLeft&&inputPeakRight==wetInputPeakRight
                    &&recordPeakLeft==wetRecordPeakLeft&&recordPeakRight==wetRecordPeakRight,
                    "processor loop capture tap selection leaves meters unchanged");
            }
            loopCommand("finish");
            juce::String loopState;
            for(unsigned n=0;n<20000;++n){
                f.pump(1,0,0);
                const auto stateSnapshot=f.snapshot();
                auto* list=stateSnapshot.getProperty("tracks",{}).getArray();
                loopState=list&&list->size()
                    ?list->getUnchecked(0).getProperty("state",{}).toString():juce::String{};
                if(loopState=="stopped"||loopState=="playing")break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            masterCheck(loopState=="stopped"||loopState=="playing",
                "processor loop capture tap loop commits");
            masterCheck(f.p->exportClipFloatForTest(0),
                "processor loop capture tap float export admitted");
            aion::WavExport exported;
            bool ready=false;
            for(unsigned n=0;n<20000&&!ready;++n){
                f.pump(1,0,0);
                if(f.p->takeClipFloatForTest(0,exported))ready=true;
                else std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            masterCheck(ready&&exported.floatLeft.size()==static_cast<std::size_t>(frames)
                &&exported.floatRight.size()==static_cast<std::size_t>(frames),
                "processor loop capture tap exact captured length");
            if(tapCase==0){
                wetLeft=std::move(exported.floatLeft);wetRight=std::move(exported.floatRight);
            }else{
                dryLeft=std::move(exported.floatLeft);dryRight=std::move(exported.floatRight);
            }
        }
        bool audible=false;
        for(int i=0;i<frames;++i){
            const auto index=static_cast<std::size_t>(i);
            masterCheck(std::abs(wetLeft[index]-trim*dryLeft[index])<1e-6f
                &&std::abs(wetRight[index]-trim*dryRight[index])<1e-6f,
                "processor native mixer tap switches committed PCM from trim-printed WET to unprinted DRY");
            audible|=std::abs(dryLeft[index])>1e-4f||std::abs(dryRight[index])>1e-4f;
        }
        masterCheck(audible,
            "processor armed-loop capture ignores input mute/solo/inputMonitor/monitor level for both taps");
    }
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-mixer-"+juce::Uuid().toString());
    masterCheck(root.createDirectory().wasOk(),"mixer temp directory");
    // Production processor: protocol validation, snapshot/state round-trip and
    // applied audio-owned strip settings.
    {
        MixerFixture f(block);
        f.setParameter("masterGain",1.0);f.pump(2048);
        const auto initial=f.snapshot();
        const auto mixer=initial.getProperty("mixer",{});
        masterCheck(static_cast<int>(mixer.getProperty("version",{}))==3
            &&static_cast<int>(mixer.getProperty("nextInputId",{}))==1
            &&std::abs(mixerSnapshotNumber(mixer,"monitorLevel")-1.0)<1e-9,
            "processor mixer version and globals");
        auto* inputs=mixer.getProperty("inputs",{}).getArray();
        masterCheck(inputs!=nullptr&&inputs->size()==1,"processor mixer one strip");
        const auto strip=(*inputs)[0];
        masterCheck(static_cast<int>(strip.getProperty("inputId",{}))==0
            &&strip.getProperty("sourceMode",{}).toString()=="stereo"
            &&std::abs(mixerSnapshotNumber(strip,"trim")-1.0)<1e-9
            &&std::abs(mixerSnapshotNumber(strip,"fader")-1.0)<1e-9
            &&std::abs(mixerSnapshotNumber(strip,"pan")-5.0)<1e-9
            &&!static_cast<bool>(strip.getProperty("mute",{}))
            &&!static_cast<bool>(strip.getProperty("solo",{}))
            &&strip.getProperty("loopCaptureTap",{}).toString()=="wet"
            &&strip.getProperty("fxSlot",{}).toString()=="empty","processor mixer default strip");
        masterCheck(initial.hasProperty("inputMeter")&&initial.hasProperty("recordMeter"),
            "processor mixer meter snapshot fields");
        const int generation=static_cast<int>(initial.getProperty("generation",{}));
        const auto reject=[&](const char* why,const std::function<void(juce::DynamicObject&)>& build){
            auto reply=f.call([&](juce::DynamicObject& object){
                object.setProperty("operation","mixer");object.setProperty("action","set");
                object.setProperty("inputId",0);object.setProperty("generation",generation);
                build(object);
            });
            masterCheck(!static_cast<bool>(reply.getProperty("ok",{})),why);
        };
        reject("stale mixer generation rejected",[&](juce::DynamicObject& o){o.setProperty("generation",generation-1);o.setProperty("trim",0.5);});
        reject("wrong mixer InputId rejected",[&](juce::DynamicObject& o){o.setProperty("inputId",1);});
        reject("unknown mixer source mode rejected",[&](juce::DynamicObject& o){o.setProperty("sourceMode","left");});
        reject("mixer trim range rejected",[&](juce::DynamicObject& o){o.setProperty("trim",2.1);});
        reject("mixer fader range rejected",[&](juce::DynamicObject& o){o.setProperty("fader",-0.1);});
        reject("mixer pan range rejected",[&](juce::DynamicObject& o){o.setProperty("pan",10.1);});
        reject("mixer mute type rejected",[&](juce::DynamicObject& o){o.setProperty("mute",1);});
        reject("mixer solo type rejected",[&](juce::DynamicObject& o){o.setProperty("solo","true");});
        reject("unknown loop capture tap rejected",[&](juce::DynamicObject& o){o.setProperty("loopCaptureTap","post");});
        auto badMonitor=f.mixerMonitor(3.0);
        masterCheck(!static_cast<bool>(badMonitor.getProperty("ok",{})),"mixer monitor level range rejected");
        auto badAction=f.call([&](juce::DynamicObject& object){
            object.setProperty("operation","mixer");object.setProperty("action","bogus");
            object.setProperty("generation",generation);
        });
        masterCheck(!static_cast<bool>(badAction.getProperty("ok",{})),"unknown mixer action rejected");
        const auto afterReject=f.snapshot();
        const auto rejectedStrip=(*afterReject.getProperty("mixer",{}).getProperty("inputs",{}).getArray())[0];
        masterCheck(rejectedStrip.getProperty("sourceMode",{}).toString()=="stereo"
            &&std::abs(mixerSnapshotNumber(rejectedStrip,"trim")-1.0)<1e-9,
            "rejected mixer edits leave accepted state unchanged");
    }
    {
        MixerFixture source(block);
        const auto setReply=source.mixerSet([&](juce::DynamicObject& object){
            object.setProperty("sourceMode","mono-right");
            object.setProperty("trim",0.75);object.setProperty("fader",1.25);
            object.setProperty("pan",3.0);object.setProperty("mute",true);
            object.setProperty("solo",true);object.setProperty("loopCaptureTap","dry");
        });
        masterCheck(static_cast<bool>(setReply.getProperty("ok",{})),"processor custom mixer edit");
        masterCheck(static_cast<bool>(source.mixerMonitor(0.5).getProperty("ok",{})),"processor monitor level edit");
        source.pump(1,0,0);
        const auto applied=source.p->inspectAudioThread().inputStrip;
        masterCheck(applied.inputId==0&&applied.sourceMode==InputSourceMode::monoRight
            &&applied.trim==0.75f&&applied.fader==1.25f&&applied.pan==3.0f
            &&applied.mute&&applied.solo&&applied.loopCaptureTap==LoopCaptureTap::dry,
            "custom mixer targets reach audio owner");
        juce::MemoryBlock saved;
        source.p->getStateInformation(saved);
        auto xml=source.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        masterCheck(xml!=nullptr,"mixer state XML created");
        auto* mixerNode=xml->getChildByName("MixerState");
        masterCheck(mixerNode!=nullptr&&mixerNode->getIntAttribute("version")==3,
            "versioned MixerState section written");
        MixerFixture restored(block);
        restored.p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
        const auto restoredSnapshot=restored.snapshot();
        const auto restoredMixer=restoredSnapshot.getProperty("mixer",{});
        const auto restoredStrip=(*restoredMixer.getProperty("inputs",{}).getArray())[0];
        masterCheck(std::abs(mixerSnapshotNumber(restoredMixer,"monitorLevel")-0.5)<1e-9
            &&restoredStrip.getProperty("sourceMode",{}).toString()=="mono-right"
            &&std::abs(mixerSnapshotNumber(restoredStrip,"trim")-0.75)<1e-9
            &&std::abs(mixerSnapshotNumber(restoredStrip,"fader")-1.25)<1e-9
            &&std::abs(mixerSnapshotNumber(restoredStrip,"pan")-3.0)<1e-9
            &&static_cast<bool>(restoredStrip.getProperty("mute",{}))
            &&static_cast<bool>(restoredStrip.getProperty("solo",{}))
            &&restoredStrip.getProperty("loopCaptureTap",{}).toString()=="dry",
            "host state restores custom mixer values");
        restored.pump(1,0,0);
        const auto restoredApplied=restored.p->inspectAudioThread().inputStrip;
        masterCheck(restoredApplied.sourceMode==InputSourceMode::monoRight
            &&restoredApplied.trim==0.75f&&restoredApplied.fader==1.25f
            &&restoredApplied.pan==3.0f&&restoredApplied.mute&&restoredApplied.solo
            &&restoredApplied.loopCaptureTap==LoopCaptureTap::dry,
            "restored mixer values reach audio owner");
        auto legacyXml=source.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        masterCheck(legacyXml!=nullptr&&legacyXml->getChildByName("MixerState")!=nullptr,
            "mixer state fixture has section");
        legacyXml->removeChildElement(legacyXml->getChildByName("MixerState"),true);
        juce::MemoryBlock legacyBytes;
        source.p->copyXmlToBinary(*legacyXml,legacyBytes);
        MixerFixture legacy(block);
        legacy.p->setStateInformation(legacyBytes.getData(),static_cast<int>(legacyBytes.getSize()));
        const auto legacyStrip=(*legacy.snapshot().getProperty("mixer",{})
            .getProperty("inputs",{}).getArray())[0];
        masterCheck(legacyStrip.getProperty("sourceMode",{}).toString()=="stereo"
            &&std::abs(mixerSnapshotNumber(legacyStrip,"trim")-1.0)<1e-9
            &&!static_cast<bool>(legacyStrip.getProperty("mute",{})),
            "legacy state without MixerState loads single-input defaults");
        auto badXml=source.p->getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
        masterCheck(badXml!=nullptr&&badXml->getChildByName("MixerState")!=nullptr,
            "mixer invalid state fixture has section");
        badXml->getChildByName("MixerState")->setAttribute("version","99");
        juce::MemoryBlock badBytes;
        source.p->copyXmlToBinary(*badXml,badBytes);
        restored.p->setStateInformation(badBytes.getData(),static_cast<int>(badBytes.getSize()));
        const auto stillStrip=(*restored.snapshot().getProperty("mixer",{})
            .getProperty("inputs",{}).getArray())[0];
        masterCheck(stillStrip.getProperty("sourceMode",{}).toString()=="mono-right"
            &&std::abs(mixerSnapshotNumber(stillStrip,"trim")-0.75)<1e-9,
            "invalid mixer state preserves complete previous state");
    }
    // A rejected host restore must not publish rejected mixer state or rely on
    // an ignored rollback push. Fill the MIDI queue so the restore fails while
    // the mixer queue is one slot below capacity: a partial publish plus dropped
    // rollback would leave the restored strip on the audio owner permanently.
    {
        MixerFixture target(block);
        for(unsigned i=0;i<62;++i){
            const auto queued=target.mixerSet([&](juce::DynamicObject& object){
                object.setProperty("sourceMode","stereo");
                object.setProperty("trim",0.875);object.setProperty("fader",1.125);
                object.setProperty("pan",4.0);object.setProperty("mute",false);
                object.setProperty("solo",false);object.setProperty("loopCaptureTap","wet");
            });
            masterCheck(static_cast<bool>(queued.getProperty("ok",{})),
                "rejected-restore fixture queues accepted mixer config");
        }
        bool midiFull=false;unsigned midiAccepted=0;
        for(int i=0;i<40&&!midiFull;++i){
            auto mode=juce::JSON::parse(R"({"operation":"midiConfig","action":"mode"})");
            mode.getDynamicObject()->setProperty("mode",i%3);
            const auto reply=target.p->request({mode});
            if(static_cast<bool>(reply.getProperty("ok",{})))++midiAccepted;
            else {
                masterCheck(reply.getProperty("error",{}).toString().containsIgnoreCase("queue"),
                    "rejected-restore MIDI queue saturation refusal");
                midiFull=true;
            }
        }
        masterCheck(midiFull&&midiAccepted>0,"rejected-restore MIDI queue is saturated");
        const auto before=target.snapshot();
        const auto beforeStrip=(*before.getProperty("mixer",{}).getProperty("inputs",{}).getArray())[0];
        masterCheck(beforeStrip.getProperty("sourceMode",{}).toString()=="stereo"
            &&std::abs(mixerSnapshotNumber(beforeStrip,"trim")-0.875)<1e-9,
            "rejected-restore fixture has accepted baseline mixer state");
        MixerFixture restoredSource(block);
        const auto restoredSet=restoredSource.mixerSet([&](juce::DynamicObject& object){
            object.setProperty("sourceMode","mono-left");
            object.setProperty("trim",0.25);object.setProperty("fader",0.5);
            object.setProperty("pan",8.0);object.setProperty("mute",true);
            object.setProperty("solo",true);object.setProperty("loopCaptureTap","dry");
        });
        masterCheck(static_cast<bool>(restoredSet.getProperty("ok",{})),
            "rejected-restore fixture prepares non-default mixer state");
        masterCheck(static_cast<bool>(restoredSource.mixerMonitor(0.25).getProperty("ok",{})),
            "rejected-restore fixture prepares monitor level");
        juce::MemoryBlock saved;
        restoredSource.p->getStateInformation(saved);
        target.p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
        const auto afterReject=target.snapshot();
        const auto afterStrip=(*afterReject.getProperty("mixer",{}).getProperty("inputs",{}).getArray())[0];
        masterCheck(afterStrip.getProperty("sourceMode",{}).toString()=="stereo"
            &&std::abs(mixerSnapshotNumber(afterStrip,"trim")-0.875)<1e-9,
            "rejected host restore preserves accepted mixer message state");
        target.process(0,0);
        const auto applied=target.p->inspectAudioThread().inputStrip;
        masterCheck(applied.sourceMode==InputSourceMode::stereo
            &&applied.trim==0.875f&&applied.fader==1.125f&&applied.pan==4.0f
            &&!applied.mute&&!applied.solo
            &&applied.loopCaptureTap==LoopCaptureTap::wet,
            "rejected host restore never applies restored mixer state to audio");
        const auto recovered=target.mixerSet([&](juce::DynamicObject& object){
            object.setProperty("trim",0.4);
        });
        masterCheck(static_cast<bool>(recovered.getProperty("ok",{})),
            "mixer edit admitted after rejected restore");
        target.pump(block,0,0);
        const auto recoveredStrip=target.p->inspectAudioThread().inputStrip;
        masterCheck(recoveredStrip.trim==0.4f
            &&recoveredStrip.sourceMode==InputSourceMode::stereo,
            "mixer edit applies after rejected restore");
    }
    // Production processor routing/meters/master separation.
    {
        MixerFixture f(block);
        f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",0.0);f.pump(2048);
        auto run=runProcessorMaster(f,block*2,0.25f,-0.125f,root.getChildFile("mixer-unmonitored.wav"));
        for(float value:run.monitorLeft)masterCheck(value==0.0f,"unmonitored input absent from MON output");
        for(float value:run.monitorRight)masterCheck(value==0.0f,"unmonitored input absent from MON right");
        for(int i=0;i<block*2;++i)
            masterCheck(run.takeLeft[static_cast<std::size_t>(i)]==0.25f
                &&run.takeRight[static_cast<std::size_t>(i)]==-0.125f,
                "unmonitored input captured exactly in performed master");
        const auto s=f.snapshot();
        masterCheck(std::abs(mixerSnapshotNumber(s["inputMeter"],"peakLeft")-0.25)<1e-6
            &&std::abs(mixerSnapshotNumber(s["inputMeter"],"peakRight")-0.125)<1e-6
            &&std::abs(mixerSnapshotNumber(s["recordMeter"],"peakLeft")-0.25)<1e-6
            &&std::abs(mixerSnapshotNumber(s["recordMeter"],"peakRight")-0.125)<1e-6,
            "unmonitored input input/REC meters");
    }
    {
        MixerFixture f(block);
        f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",1.0);
        const auto reply=f.mixerSet([&](juce::DynamicObject& object){
            object.setProperty("sourceMode","mono-left");object.setProperty("trim",0.5);
            object.setProperty("fader",0.5);object.setProperty("pan",0.0);
            object.setProperty("mute",false);object.setProperty("solo",false);
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"processor route config");
        f.pump(2048);
        auto run=runProcessorMaster(f,block,0.4f,-0.2f,root.getChildFile("mixer-route.wav"));
        for(int i=0;i<block;++i){
            masterCheck(std::abs(run.monitorLeft[static_cast<std::size_t>(i)]-0.1f)<1e-6
                &&std::abs(run.monitorRight[static_cast<std::size_t>(i)])<1e-6,
                "processor MON post trim/fader/pan");
            masterCheck(std::abs(run.takeLeft[static_cast<std::size_t>(i)]-0.1f)<1e-6
                &&std::abs(run.takeRight[static_cast<std::size_t>(i)])<1e-6,
                "processor REC post trim/fader/pan");
        }
        const auto s=f.snapshot();
        masterCheck(std::abs(mixerSnapshotNumber(s["inputMeter"],"peakLeft")-0.1)<1e-6
            &&std::abs(mixerSnapshotNumber(s["inputMeter"],"peakRight"))<1e-6
            &&std::abs(mixerSnapshotNumber(s["recordMeter"],"peakLeft")-0.1)<1e-6
            &&std::abs(mixerSnapshotNumber(s["recordMeter"],"peakRight"))<1e-6,
            "processor route input/REC meters");
    }
    {
        MixerFixture f(block);
        f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",1.0);
        const auto reply=f.mixerSet([&](juce::DynamicObject& object){
            object.setProperty("sourceMode","stereo");object.setProperty("trim",1.0);
            object.setProperty("fader",1.0);object.setProperty("pan",5.0);
            object.setProperty("mute",true);object.setProperty("solo",false);
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"processor mute config");
        f.pump(2048);
        auto run=runProcessorMaster(f,block,0.3f,-0.2f,root.getChildFile("mixer-mute.wav"));
        for(int i=0;i<block;++i){
            masterCheck(run.monitorLeft[static_cast<std::size_t>(i)]==0
                &&run.monitorRight[static_cast<std::size_t>(i)]==0,
                "processor input mute silences MON");
            masterCheck(run.takeLeft[static_cast<std::size_t>(i)]==0
                &&run.takeRight[static_cast<std::size_t>(i)]==0,
                "processor input mute silences REC master");
        }
        const auto s=f.snapshot();
        masterCheck(std::abs(mixerSnapshotNumber(s["inputMeter"],"peakLeft")-0.3)<1e-6
            &&std::abs(mixerSnapshotNumber(s["inputMeter"],"peakRight")-0.2)<1e-6
            &&mixerSnapshotNumber(s["recordMeter"],"peakLeft")==0
            &&mixerSnapshotNumber(s["recordMeter"],"peakRight")==0
            &&!static_cast<bool>(s["recordMeter"].getProperty("clipped",{})),
            "processor mute keeps input meter pre-mute and REC meter silent");
    }
    {
        MixerFixture f(block);
        f.setParameter("masterGain",1.0);f.setParameter("inputMonitor",1.0);
        f.setParameter("syncMode",0.0);f.setParameter("autoPlayAfterRecord",0.0);f.pump(2048);
        const auto loopCommand=[&](const char* action,int track){
            const auto reply=f.call([&](juce::DynamicObject& object){
                object.setProperty("operation","loop");object.setProperty("action",action);
                object.setProperty("track",track);object.setProperty("value",0);
                object.setProperty("generation",
                    static_cast<int>(f.snapshot().getProperty("generation",{})));
                object.setProperty("expiresAt",
                    static_cast<double>(juce::Time::currentTimeMillis()+4000));
            });
            masterCheck(static_cast<bool>(reply.getProperty("ok",{})),
                reply.getProperty("error",{}).toString().toRawUTF8());
        };
        loopCommand("record",0);
        for(int n=0;n<2048;n+=block)f.process(0.2f,0.3f);
        loopCommand("finish",0);
        juce::String loopState;
        for(unsigned n=0;n<20000;++n){
            f.pump(1,0,0);
            const auto stateSnapshot=f.snapshot();
            auto* list=stateSnapshot.getProperty("tracks",{}).getArray();
            loopState=list&&list->size()
                ?list->getUnchecked(0).getProperty("state",{}).toString():juce::String{};
            if(loopState=="stopped"||loopState=="playing")break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(loopState=="stopped"||loopState=="playing","processor mixer loop commits");
        if(loopState!="playing"){
            loopCommand("play",0);
            for(unsigned n=0;n<20000;++n){
                f.pump(1,0,0);
                const auto stateSnapshot=f.snapshot();
                auto* list=stateSnapshot.getProperty("tracks",{}).getArray();
                loopState=list&&list->size()
                    ?list->getUnchecked(0).getProperty("state",{}).toString():juce::String{};
                if(loopState=="playing")break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            masterCheck(loopState=="playing","processor mixer loop plays");
        }
        auto restartLoop=[&]{
            loopCommand("stopImmediate",0);
            f.pump(block,0,0);
            loopCommand("play",0);
            f.pump(block,0,0);
            f.pump(1024,0,0);
        };
        restartLoop();
        const auto both=runProcessorMaster(f,block,0.1f,0.1f,root.getChildFile("mixer-solo-both.wav"));
        const float loopMonitor=both.monitorLeft[0]-0.1f;
        masterCheck(std::abs(loopMonitor)>0.01f,"processor solo fixture loop audible");
        const auto soloReply=f.mixerSet([&](juce::DynamicObject& object){
            object.setProperty("mute",false);object.setProperty("solo",true);
        });
        masterCheck(static_cast<bool>(soloReply.getProperty("ok",{})),"processor solo config");
        restartLoop();
        const auto soloRun=runProcessorMaster(f,block,0.1f,0.1f,root.getChildFile("mixer-solo.wav"));
        for(int i=0;i<block;++i){
            masterCheck(std::abs(soloRun.monitorLeft[static_cast<std::size_t>(i)]-0.1f)<1e-6
                &&std::abs(soloRun.monitorRight[static_cast<std::size_t>(i)]-0.1f)<1e-6,
                "processor solo MON carries input only");
            masterCheck(std::abs(soloRun.takeLeft[static_cast<std::size_t>(i)]
                    -both.takeLeft[static_cast<std::size_t>(i)])<1e-6
                &&std::abs(soloRun.takeRight[static_cast<std::size_t>(i)]
                    -both.takeRight[static_cast<std::size_t>(i)])<1e-6,
                "processor solo ignored by REC master");
        }
        f.setParameter("inputMonitor",0.0);restartLoop();
        const auto unmonitored=runProcessorMaster(f,block,0.1f,0.1f,
            root.getChildFile("mixer-solo-unmonitored.wav"));
        for(int i=0;i<block;++i){
            masterCheck(std::abs(unmonitored.monitorLeft[static_cast<std::size_t>(i)]-loopMonitor)<1e-5
                &&std::abs(unmonitored.monitorRight[static_cast<std::size_t>(i)]-loopMonitor)<1e-5,
                "processor unmonitored MON has loop only despite solo");
            masterCheck(std::abs(unmonitored.takeLeft[static_cast<std::size_t>(i)]
                    -both.takeLeft[static_cast<std::size_t>(i)])<1e-5
                &&std::abs(unmonitored.takeRight[static_cast<std::size_t>(i)]
                    -both.takeRight[static_cast<std::size_t>(i)])<1e-5,
                "processor unmonitored input still captured in REC master");
        }
        f.setParameter("inputMonitor",1.0);
        const auto mutedReply=f.mixerSet([&](juce::DynamicObject& object){
            object.setProperty("mute",true);object.setProperty("solo",false);
        });
        masterCheck(static_cast<bool>(mutedReply.getProperty("ok",{})),"processor loop mute config");
        restartLoop();
        const auto mutedRun=runProcessorMaster(f,block,0.1f,0.1f,
            root.getChildFile("mixer-muted-loop.wav"));
        for(int i=0;i<block;++i){
            masterCheck(std::abs(mutedRun.monitorLeft[static_cast<std::size_t>(i)]-loopMonitor)<1e-5
                &&std::abs(mutedRun.monitorRight[static_cast<std::size_t>(i)]-loopMonitor)<1e-5,
                "processor input mute leaves loop in MON");
            masterCheck(std::abs(mutedRun.takeLeft[static_cast<std::size_t>(i)]
                    -(both.takeLeft[static_cast<std::size_t>(i)]-0.1f))<1e-5
                &&std::abs(mutedRun.takeRight[static_cast<std::size_t>(i)]
                    -(both.takeRight[static_cast<std::size_t>(i)]-0.1f))<1e-5,
                "processor input mute removes input from REC master retaining loop");
        }
    }
    root.deleteRecursively();
    std::cout<<"PASS: one-strip InputId 0 routing/meter taps at "<<block
        <<" frames: source modes, trim/fader/pan/mute/solo, native mixer WET/DRY armed-loop capture,"
        " monitor independence, M vs MON separation, input/REC meters and versioned state\n";
    return 0;
}
static void droneMasterStemProcessorTests(int block){
    using namespace aion;
    masterCheck(block==64||block==128,"drone master stem block size");
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-drone-master-stems-"+juce::Uuid().toString());
    masterCheck(root.createDirectory().wasOk(),"drone master stem temp directory");
    auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},
        root.getChildFile("recovery"));
    p->setPlayConfigDetails(2,2,8000,block);
    p->prepareToPlay(8000,block);
    juce::AudioBuffer<float> audio(2,block);
    juce::AudioBuffer<float> flush(2,0);
    juce::MidiBuffer midi;
    p->processBlock(flush,midi);midi.clear();
    auto snapshot=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto call=[&](const std::function<void(juce::DynamicObject&)>& build){
        auto* object=new juce::DynamicObject();
        juce::var value(object);
        build(*object);
        return p->request({value});
    };
    auto setParameter=[&](const char* id,double value){
        auto reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","setParameter");
            object.setProperty("id",id);
            object.setProperty("value",value);
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"drone master stem parameter");
        return reply;
    };
    setParameter("syncMode",0.0);
    auto s=snapshot();
    const auto generation=s.getProperty("generation",{});
    auto command=[&](const char* json){
        auto r=juce::JSON::parse(json);
        r.getDynamicObject()->setProperty("generation",generation);
        r.getDynamicObject()->setProperty("expiresAt",
            static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({r});
    };
    auto chainEq=[&](int id,double gain){
        juce::Array<juce::var> values;
        for(const float value:eqDefaults())values.add(value);
        values.set(2,juce::var(gain));
        auto* edit=new juce::DynamicObject();
        edit->setProperty("operation","drone");edit->setProperty("action","chainSet");
        edit->setProperty("id",id);edit->setProperty("order","Q");
        edit->setProperty("effect","equalizer");edit->setProperty("enabled",true);
        edit->setProperty("values",juce::var(values));
        edit->setProperty("generation",generation);
        edit->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({juce::var(edit)});
    };
    auto waitState=[&](const char* wanted,const char* why,bool audioFlush=false){
        juce::var observed;
        for(unsigned n=0;n<20000;++n){
            if(audioFlush){p->processBlock(flush,midi);midi.clear();}
            observed=snapshot();
            const auto state=observed.getProperty("masterRecordState",{}).toString();
            if(state==wanted)return observed;
            if(state=="failed"&&juce::String(wanted)!="failed")
                masterCheck(false,(juce::String(why)+": state failed").toRawUTF8());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(false,why);
        return observed;
    };
    auto startTake=[&](const juce::File& target,bool overwrite=false){
        auto reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","start");
            object.setProperty("output",target.getFullPathName());
            if(overwrite)object.setProperty("overwrite",true);
            object.setProperty("generation",generation);
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),
            reply.getProperty("error",{}).toString().toRawUTF8());
        return reply;
    };
    auto stopTakeRequest=[&]{
        auto reply=call([](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","stop");
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"drone master take stop accepted");
        return reply;
    };
    auto stopTake=[&]{
        (void)stopTakeRequest();
        p->processBlock(flush,midi);midi.clear();
        return waitState("saved","drone master take finalizes");
    };
    int renderedFrames=0;
    auto processBlocks=[&](int frames,bool watchAllocation){
        for(int n=0;n<frames;n+=block){
            audio.clear();
           #ifdef AION_MASTER_RECORD_TESTS_EMBEDDED
            if(watchAllocation){
                const auto before=operations;watching=true;
                p->processBlock(audio,midi);watching=false;midi.clear();
                masterCheck(operations==before,"drone master stems zero callback allocation/free");
            }else{p->processBlock(audio,midi);midi.clear();}
           #else
            (void)watchAllocation;p->processBlock(audio,midi);midi.clear();
           #endif
        }
        renderedFrames+=frames;
    };
    // Drone0's four 1000-frame steps gate on for steps 0/1/3 and gate off for
    // step2. Keep each energy-checked take inside a gate-on step at either block.
    constexpr int droneStepFrames=1000; // (60/120)*(4/16)*8000 frames at rate 16.
    constexpr int droneLoopFrames=4*droneStepFrames;
    auto advanceToGateOnDroneWindow=[&](int frames){
        for(unsigned guard=0;guard<1000;++guard){
            const int phase=renderedFrames%droneLoopFrames;
            if((phase<2*droneStepFrames&&phase+frames<=2*droneStepFrames)
                ||(phase>=3*droneStepFrames&&phase+frames<=droneLoopFrames))
                return true;
            processBlocks(block,false);
        }
        return false;
    };
    auto decodeStem=[&](const juce::File& file,int frames,const char* why){
        const auto bytes=readMasterFile(file);
        WavData decoded;
        masterCheck(decodeWavProjectFloat32(std::span<const std::uint8_t>(bytes.data(),bytes.size()),
            8000.0,static_cast<std::uint32_t>(frames),decoded)==WavDecodeStatus::ok,why);
        masterCheck(decoded.channels==2&&decoded.left.size()==static_cast<std::size_t>(frames)
            &&decoded.right.size()==static_cast<std::size_t>(frames),why);
        return decoded;
    };
    auto stemFile=[&](const juce::var& observed,const char* key,int id,const char* tap){
        auto* list=observed.getProperty("masterRecordStems",{}).getArray();
        if(!list)return juce::File{};
        for(const auto& entry:*list){
            const auto value=entry.getProperty(key,{});
            if(!value.isVoid()&&static_cast<int>(value)==id
                &&entry.getProperty("tap",{}).toString()==tap)
                return juce::File(entry.getProperty("path",{}).toString());
        }
        return juce::File{};
    };
    auto energy=[&](const WavData& data){
        double total=0;
        for(std::size_t i=0;i<data.left.size();++i)
            total+=std::abs(static_cast<double>(data.left[i]))+std::abs(static_cast<double>(data.right[i]));
        return total;
    };
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"stepsCount","value":4})")["ok"]),"drone0 stems stepsCount");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"rate","value":16})")["ok"]),"drone0 stems rate");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"volume","value":0.4})")["ok"]),"drone0 stems volume");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"pan","value":0.25})")["ok"]),"drone0 stems pan");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"cutoff","value":900})")["ok"]),"drone0 stems cutoff");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"attack","value":0.01})")["ok"]),"drone0 stems attack");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":0,"key":"release","value":0.05})")["ok"]),"drone0 stems release");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":0,"field":"pitch","value":0.75})")["ok"]),"drone0 stems step0");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":1,"field":"pitch","value":0.25})")["ok"]),"drone0 stems step1 pitch");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":1,"field":"velocity","value":0.8})")["ok"]),"drone0 stems step1 velocity");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":2,"field":"gate","value":0})")["ok"]),"drone0 stems step2 gate");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":3,"field":"pitch","value":0.6})")["ok"]),"drone0 stems step3 pitch");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"step","id":0,"index":3,"field":"velocity","value":0.5})")["ok"]),"drone0 stems step3 velocity");
    masterCheck(static_cast<bool>(chainEq(0,18.0)["ok"]),"drone0 stems EQ chain accepted");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"play","id":0})")["ok"]),"drone0 stems play accepted");
    const auto exactTarget=root.getChildFile("drone-exact.wav");
    startTake(exactTarget,false);
    const auto exactActive=waitState("recording","drone exact take records",true);
    auto* exactActiveStems=exactActive.getProperty("masterRecordStems",{}).getArray();
    masterCheck(exactActiveStems&&exactActiveStems->size()==4,
        "active drone snapshot exposes input and one drone stem pair");
    masterCheck(stemFile(exactActive,"droneId",0,"dry")==root.getChildFile("drone-exact.drone0-dry.wav")
        &&stemFile(exactActive,"droneId",0,"wet")==root.getChildFile("drone-exact.drone0-wet.wav"),
        "drone stem stable droneId/tap identities and derived sibling paths");
    masterCheck(!root.getChildFile("drone-exact.drone1-dry.wav").existsAsFile(),
        "inactive drone gets no derived stem file");
    const int exactFrames=20*block;
    processBlocks(exactFrames,true);
    const auto exactSaved=stopTake();
    masterCheck(stemFile(exactSaved,"droneId",0,"dry").existsAsFile()
        &&stemFile(exactSaved,"droneId",0,"wet").existsAsFile(),
        "saved snapshot retains drone stem paths");
    masterCheck(exactSaved.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase(
        "drone DRY/WET stem pairs"),"saved status reports drone stem pairs");
    DroneRenderSettings expected;
    expected.stepsCount=4;expected.rate=16.0f;expected.volume=0.4f;expected.pan=0.25f;
    expected.cutoff=900.0f;expected.attack=0.01f;expected.release=0.05f;
    expected.steps[0]=0.75f;expected.steps[1]=0.25f;expected.vels[1]=0.8f;
    expected.gates[2]=0.0f;expected.steps[3]=0.6f;expected.vels[3]=0.5f;
    expected.fx.chain=normalizedSignalChain("Q");expected.fx.equalizer.enabled=true;
    expected.fx.equalizer.values=eqDefaults();expected.fx.equalizer.values[2]=18.0f;
    expected.fx.revision=1;expected.playing=true;
    auto bank=std::make_unique<DroneBank>();
    DroneBank::Settings baseline{};
    auto& baselinePending=bank->messageSettings();baselinePending=baseline;bank->publishMessageSettings();
    bank->prepare(8000.0);
    DroneBank::Settings isolated{};
    isolated[0]=expected;
    auto& isolatedPending=bank->messageSettings();isolatedPending=isolated;bank->publishMessageSettings();
    bank->setClock(120.0,0.0,false,0.0);
    std::vector<float> expectedDryLeft(static_cast<std::size_t>(exactFrames)),
        expectedDryRight(static_cast<std::size_t>(exactFrames)),
        expectedWetLeft(static_cast<std::size_t>(exactFrames)),
        expectedWetRight(static_cast<std::size_t>(exactFrames));
    for(int n=0;n<exactFrames;n+=block){
        bank->beginBlock();
        for(int i=0;i<block;++i){
            const auto frame=static_cast<std::uint64_t>(n+i);
            DroneBank::Sample dry{};
            const auto wet=bank->renderWithDry(frame,0,dry);
            const auto index=static_cast<std::size_t>(n+i);
            expectedDryLeft[index]=dry.left;expectedDryRight[index]=dry.right;
            expectedWetLeft[index]=wet.left;expectedWetRight[index]=wet.right;
        }
    }
    const auto exactMaster=decodeStem(exactTarget,exactFrames,"drone exact master decodes");
    const auto exactDry=decodeStem(root.getChildFile("drone-exact.drone0-dry.wav"),exactFrames,
        "drone exact dry stem decodes");
    const auto exactWet=decodeStem(root.getChildFile("drone-exact.drone0-wet.wav"),exactFrames,
        "drone exact wet stem decodes");
    bool dryWetDiffer=false;
    for(int i=0;i<exactFrames;++i){
        const auto index=static_cast<std::size_t>(i);
        masterCheck(exactDry.left[index]==expectedDryLeft[index]
            &&exactDry.right[index]==expectedDryRight[index],
            "drone dry stem exactly matches isolated pre-FX native oracle");
        masterCheck(exactWet.left[index]==expectedWetLeft[index]
            &&exactWet.right[index]==expectedWetRight[index],
            "drone wet stem exactly matches isolated post-FX native oracle");
        if(exactDry.left[index]!=exactWet.left[index]
            ||exactDry.right[index]!=exactWet.right[index])dryWetDiffer=true;
    }
    masterCheck(energy(exactDry)>0&&energy(exactWet)>0&&dryWetDiffer,
        "drone dry/wet stems are audible and FX-dependent");
    masterCheck(energy(exactMaster)>0&&exactMaster.left.size()==static_cast<std::size_t>(exactFrames),
        "drone master take remains aligned and audible");
    // Two active drones: independent stems, no-FX dry==wet, FX dry!=wet and
    // settled master equals the post-fader/pan original sum of wet stems.
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":1,"key":"stepsCount","value":4})")["ok"]),"drone1 stems steps");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":1,"key":"volume","value":0.3})")["ok"]),"drone1 stems volume");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"param","id":1,"key":"pan","value":0.75})")["ok"]),"drone1 stems pan");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"play","id":1})")["ok"]),"drone1 stems play");
    const auto pairTarget=root.getChildFile("drone-pair.wav");
    startTake(pairTarget,false);
    const auto pairActive=waitState("recording","drone pair take records",true);
    auto* pairActiveStems=pairActive.getProperty("masterRecordStems",{}).getArray();
    masterCheck(pairActiveStems&&pairActiveStems->size()==6,
        "two active drones expose both independent stem pairs beside input stems");
    masterCheck(stemFile(pairActive,"droneId",0,"wet")==root.getChildFile("drone-pair.drone0-wet.wav")
        &&stemFile(pairActive,"droneId",1,"dry")==root.getChildFile("drone-pair.drone1-dry.wav")
        &&stemFile(pairActive,"droneId",1,"wet")==root.getChildFile("drone-pair.drone1-wet.wav"),
        "per-drone stable stem names remain isolated");
    processBlocks(exactFrames,true);
    const auto pairSaved=stopTake();
    const auto pairMaster=decodeStem(pairTarget,exactFrames,"drone pair master decodes");
    const auto pairDry0=decodeStem(stemFile(pairSaved,"droneId",0,"dry"),exactFrames,"pair drone0 dry decodes");
    const auto pairWet0=decodeStem(stemFile(pairSaved,"droneId",0,"wet"),exactFrames,"pair drone0 wet decodes");
    const auto pairDry1=decodeStem(stemFile(pairSaved,"droneId",1,"dry"),exactFrames,"pair drone1 dry decodes");
    const auto pairWet1=decodeStem(stemFile(pairSaved,"droneId",1,"wet"),exactFrames,"pair drone1 wet decodes");
    masterCheck(energy(pairDry0)>0&&energy(pairWet0)>0&&energy(pairDry1)>0&&energy(pairWet1)>0,
        "both active drone stem pairs carry isolated audio");
    bool pairFxDiff=false;
    for(int i=0;i<exactFrames;++i){
        const auto index=static_cast<std::size_t>(i);
        masterCheck(pairDry1.left[index]==pairWet1.left[index]
            &&pairDry1.right[index]==pairWet1.right[index],
            "dry and wet match sample-exactly for an active drone with no FX chain");
        if(pairDry0.left[index]!=pairWet0.left[index]
            ||pairDry0.right[index]!=pairWet0.right[index])pairFxDiff=true;
        if(i>=256){
            const double sumLeft=static_cast<double>(pairWet0.left[index])
                +static_cast<double>(pairWet1.left[index]);
            const double sumRight=static_cast<double>(pairWet0.right[index])
                +static_cast<double>(pairWet1.right[index]);
            const float droneLeft=static_cast<float>(sumLeft);
            const float droneRight=static_cast<float>(sumRight);
            const float expectedLeft=static_cast<float>(static_cast<double>(droneLeft)*0.5f);
            const float expectedRight=static_cast<float>(static_cast<double>(droneRight)*0.5f);
            masterCheck(pairMaster.left[index]==expectedLeft&&pairMaster.right[index]==expectedRight,
                "performed master equals the original settled sum of isolated wet drone stems");
        }
    }
    masterCheck(pairFxDiff,"FX-processed drone dry/wet differ beside an unfiltered active drone");
    // Existing drone mute remains part of the native pre-FX bus: a muted active
    // drone still gets full-length aligned stems, but they are silent.
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"mute","id":1,"value":true})")["ok"]),"drone1 mute active");
    const int shortFrames=4*block;
    masterCheck(advanceToGateOnDroneWindow(shortFrames),
        "drone mute take advances to a deterministic gate-on window");
    const int mutePhase=renderedFrames%droneLoopFrames;
    masterCheck((mutePhase<2*droneStepFrames&&mutePhase+shortFrames<=2*droneStepFrames)
        ||(mutePhase>=3*droneStepFrames&&mutePhase+shortFrames<=droneLoopFrames),
        "drone mute take window is gate-on for drone0 independent of block size");
    const auto muteTarget=root.getChildFile("drone-mute.wav");
    startTake(muteTarget,false);
    waitState("recording","drone mute take records",true);
    processBlocks(shortFrames,false);
    const auto muteSaved=stopTake();
    const auto muteDry0=decodeStem(stemFile(muteSaved,"droneId",0,"dry"),shortFrames,"mute drone0 dry decodes");
    const auto muteWet1=decodeStem(stemFile(muteSaved,"droneId",1,"wet"),shortFrames,"mute drone1 wet decodes");
    masterCheck(energy(muteDry0)>0&&energy(muteWet1)==0,
        "existing drone mute silences its own aligned stems without affecting another drone");
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"mute","id":1,"value":false})")["ok"]),"drone1 unmute active");
    // A stopped drone is excluded from admission like a stopped loop; no stem
    // identity or file is created for it.
    masterCheck(static_cast<bool>(command(R"({"operation":"drone","action":"stop","id":1})")["ok"]),"drone1 stop accepted");
    bool drone1Stopped=false;
    for(unsigned n=0;n<20000&&!drone1Stopped;++n){
        audio.clear();p->processBlock(audio,midi);midi.clear();
        renderedFrames+=block;
        const auto observed=snapshot();
        const auto drones=observed.getProperty("drones",{});
        if(drones.isArray()&&drones.size()>1
            &&drones[1].getProperty("state",{}).toString()=="stopped"){
            const auto rawState=drones[1].getProperty("state",{}).toString();
            if(rawState=="stopped")drone1Stopped=true;
        }
        if(!drone1Stopped)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    masterCheck(drone1Stopped,"stopped drone leaves the active stage");
    const auto stoppedTarget=root.getChildFile("drone-stopped.wav");
    startTake(stoppedTarget,false);
    const auto stoppedActive=waitState("recording","drone stopped-exclusion take records",true);
    auto* stoppedStems=stoppedActive.getProperty("masterRecordStems",{}).getArray();
    masterCheck(stoppedStems&&stoppedStems->size()==4
        &&stemFile(stoppedActive,"droneId",1,"dry")==juce::File{},
        "stopped drone is excluded from stem entries");
    processBlocks(shortFrames,true);
    const auto stoppedSaved=stopTake();
    masterCheck(!root.getChildFile("drone-stopped.drone1-dry.wav").existsAsFile()
        &&!root.getChildFile("drone-stopped.drone1-wet.wav").existsAsFile(),
        "stopped drone gets no derived stem files");
    // Transaction admission: existing derived drone stem requires explicit
    // overwrite and joins the same temp/publish/cleanup set.
    const auto txDir=root.getChildFile("tx");
    masterCheck(txDir.createDirectory().wasOk(),"drone stem transaction directory");
    const auto conflictTarget=txDir.getChildFile("conflict.wav");
    const auto conflictDroneDry=txDir.getChildFile("conflict.drone0-dry.wav");
    masterCheck(conflictDroneDry.replaceWithText("previous-drone-dry"),"drone stem conflict fixture");
    auto conflictReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",conflictTarget.getFullPathName());
        object.setProperty("generation",generation);
    });
    masterCheck(!static_cast<bool>(conflictReply.getProperty("ok",{}))
        &&conflictReply.getProperty("error",{}).toString().containsIgnoreCase(
            "drone stem destination exists; authorize overwrite"),
        "existing derived drone stem requires overwrite authorization");
    masterCheck(!conflictTarget.existsAsFile()
        &&!txDir.getChildFile("conflict.input0-dry.wav").existsAsFile()
        &&!txDir.getChildFile("conflict.input0-wet.wav").existsAsFile()
        &&!txDir.getChildFile("conflict.drone0-wet.wav").existsAsFile()
        &&conflictDroneDry.loadFileAsString()=="previous-drone-dry"
        &&txDir.getNumberOfChildFiles(juce::File::findFiles)==1,
        "refused drone stem conflict leaves previous files and no temporaries");
    masterCheck(advanceToGateOnDroneWindow(shortFrames),
        "drone overwrite take advances to a deterministic gate-on window");
    startTake(conflictTarget,true);
    waitState("recording","drone overwrite take records",true);
    processBlocks(shortFrames,true);
    const auto overwriteSaved=stopTake();
    masterCheck(conflictTarget.existsAsFile()
        &&txDir.getChildFile("conflict.input0-dry.wav").existsAsFile()
        &&txDir.getChildFile("conflict.input0-wet.wav").existsAsFile()
        &&conflictDroneDry.existsAsFile()
        &&txDir.getChildFile("conflict.drone0-wet.wav").existsAsFile()
        &&txDir.getNumberOfChildFiles(juce::File::findFiles)==5,
        "authorized overwrite publishes the complete drone stem transaction set");
    const auto overwrittenDroneDry=decodeStem(stemFile(overwriteSaved,"droneId",0,"dry"),shortFrames,
        "overwritten drone dry stem decodes");
    masterCheck(overwrittenDroneDry.left.size()==static_cast<std::size_t>(shortFrames)
        &&energy(overwrittenDroneDry)>0,"authorized overwrite replaces derived drone stem with real audio");
    // Drone header finalize failure removes every temporary and publishes no
    // partial destination.
    const auto failDir=root.getChildFile("fail");
    masterCheck(failDir.createDirectory().wasOk(),"drone stem finalize failure directory");
    const auto finalizeTarget=failDir.getChildFile("finalize.wav");
    startTake(finalizeTarget,false);
    waitState("recording","drone finalize failure take records",true);
    processBlocks(block,false);
    (void)stopTakeRequest();
    p->processBlock(flush,midi);midi.clear();
    p->injectMasterRecordFailureForTest(9);
    const auto finalizeFailed=waitState("failed","drone stem finalize failure reported",true);
    masterCheck(finalizeFailed.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase(
        "could not finalize the drone stem WAV header"),
        "drone stem finalize failure status");
    masterCheck(!finalizeTarget.existsAsFile()
        &&failDir.getNumberOfChildFiles(juce::File::findFiles)==0,
        "failed drone stem finalize removes master, input and drone temporaries");
    // Explicit cancel and device release with active drone stems publish nothing.
    const auto cancelDir=root.getChildFile("cancel");
    masterCheck(cancelDir.createDirectory().wasOk(),"drone stem cancel directory");
    const auto cancelTarget=cancelDir.getChildFile("cancel.wav");
    startTake(cancelTarget,false);
    waitState("recording","drone cancel take records",true);
    processBlocks(block,false);
    auto cancelReply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","cancel");
    });
    masterCheck(static_cast<bool>(cancelReply.getProperty("ok",{})),"drone stem cancel accepted");
    waitState("cancelled","drone stem cancel terminal",true);
    masterCheck(!cancelTarget.existsAsFile()
        &&cancelDir.getNumberOfChildFiles(juce::File::findFiles)==0,
        "cancelled drone stem take publishes no files and leaves no temporaries");
    const auto releaseDir=root.getChildFile("release");
    masterCheck(releaseDir.createDirectory().wasOk(),"drone stem release directory");
    const auto releaseTarget=releaseDir.getChildFile("release.wav");
    startTake(releaseTarget,false);
    waitState("recording","drone release take records",true);
    processBlocks(block,false);
    p->releaseResources();
    const auto released=snapshot();
    masterCheck(released.getProperty("masterRecordState",{}).toString()=="cancelled"
        &&!releaseTarget.existsAsFile()
        &&releaseDir.getNumberOfChildFiles(juce::File::findFiles)==0
        &&!static_cast<bool>(released.getProperty("masterRecordBusy",true)),
        "device release cancels active drone stem take and cleans temporaries");
    p.reset();
    masterCheck(root.deleteRecursively(),"drone stem temp cleanup");
}
static void samplerMasterStemProcessorTests(int block){
    using namespace aion;
    masterCheck(block==64||block==128,"sampler master stem block size");
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-sampler-master-stems-"+juce::Uuid().toString());
    masterCheck(root.createDirectory().wasOk(),"sampler master stem temp directory");
    auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,juce::File{},
        root.getChildFile("recovery"));
    p->setPlayConfigDetails(2,2,8000,block);
    p->prepareToPlay(8000,block);
    juce::AudioBuffer<float> audio(2,block);
    juce::AudioBuffer<float> flush(2,0);
    juce::MidiBuffer midi;
    p->processBlock(flush,midi);midi.clear();
    auto snapshot=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto call=[&](const std::function<void(juce::DynamicObject&)>& build){
        auto* object=new juce::DynamicObject();
        juce::var value(object);
        build(*object);
        return p->request({value});
    };
    const auto initial=snapshot();
    const auto generation=initial.getProperty("generation",{});
    auto stamp=[&](juce::DynamicObject& object){
        object.setProperty("generation",generation);
        object.setProperty("expiresAt",
            static_cast<double>(juce::Time::currentTimeMillis()+4000));
    };
    auto setParameter=[&](const char* id,double value){
        auto reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","setParameter");
            object.setProperty("id",id);
            object.setProperty("value",value);
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"sampler master stem parameter");
        return reply;
    };
    auto samplerCommand=[&](const char* action,unsigned id,juce::var value={}){
        return call([&](juce::DynamicObject& object){
            object.setProperty("operation","sampler");
            object.setProperty("action",action);
            object.setProperty("id",static_cast<int>(id));
            if(!value.isVoid())object.setProperty("value",std::move(value));
            stamp(object);
        });
    };
    auto loadClip=[&](unsigned id,const juce::File& file){
        auto reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","sampler");
            object.setProperty("action","load");
            object.setProperty("id",static_cast<int>(id));
            object.setProperty("path",file.getFullPathName());
            stamp(object);
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),
            reply.getProperty("error",{}).toString().toRawUTF8());
        return reply;
    };
    auto droneCommand=[&](const char* action,unsigned id){
        return call([&](juce::DynamicObject& object){
            object.setProperty("operation","drone");
            object.setProperty("action",action);
            object.setProperty("id",static_cast<int>(id));
            stamp(object);
        });
    };
    auto waitState=[&](const char* wanted,const char* why,bool audioFlush=false){
        juce::var observed;
        for(unsigned n=0;n<20000;++n){
            if(audioFlush){p->processBlock(flush,midi);midi.clear();}
            observed=snapshot();
            const auto state=observed.getProperty("masterRecordState",{}).toString();
            if(state==wanted)return observed;
            if(state=="failed"&&juce::String(wanted)!="failed")
                masterCheck(false,(juce::String(why)+": state failed").toRawUTF8());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(false,why);
        return observed;
    };
    auto startTake=[&](const juce::File& target,bool overwrite=false){
        auto reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","start");
            object.setProperty("output",target.getFullPathName());
            if(overwrite)object.setProperty("overwrite",true);
            object.setProperty("generation",generation);
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),
            reply.getProperty("error",{}).toString().toRawUTF8());
        return reply;
    };
    auto stopTakeRequest=[&]{
        auto reply=call([](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","stop");
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"sampler master take stop accepted");
        return reply;
    };
    auto stopTake=[&]{
        (void)stopTakeRequest();
        p->processBlock(flush,midi);midi.clear();
        return waitState("saved","sampler master take finalizes");
    };
    auto processBlocks=[&](int frames,bool watchAllocation){
        for(int n=0;n<frames;n+=block){
            audio.clear();
           #ifdef AION_MASTER_RECORD_TESTS_EMBEDDED
            if(watchAllocation){
                const auto before=operations;watching=true;
                p->processBlock(audio,midi);watching=false;midi.clear();
                masterCheck(operations==before,"sampler master stems zero callback allocation/free");
            }else{p->processBlock(audio,midi);midi.clear();}
           #else
            (void)watchAllocation;p->processBlock(audio,midi);midi.clear();
           #endif
        }
    };
    auto pumpUnwatched=[&](int frames){
        for(int n=0;n<frames;n+=block){
            audio.clear();p->processBlock(audio,midi);midi.clear();
        }
    };
    auto decodeStem=[&](const juce::File& file,int frames,const char* why){
        const auto bytes=readMasterFile(file);
        WavData decoded;
        masterCheck(decodeWavProjectFloat32(std::span<const std::uint8_t>(bytes.data(),bytes.size()),
            8000.0,static_cast<std::uint32_t>(frames),decoded)==WavDecodeStatus::ok,why);
        masterCheck(decoded.channels==2&&decoded.left.size()==static_cast<std::size_t>(frames)
            &&decoded.right.size()==static_cast<std::size_t>(frames),why);
        return decoded;
    };
    auto stemFile=[&](const juce::var& observed,const char* key,unsigned id,const char* tap){
        auto* list=observed.getProperty("masterRecordStems",{}).getArray();
        if(!list)return juce::File{};
        for(const auto& entry:*list){
            const auto value=entry.getProperty(key,{});
            if(!value.isVoid()&&static_cast<unsigned>(static_cast<int>(value))==id
                &&entry.getProperty("tap",{}).toString()==tap)
                return juce::File(entry.getProperty("path",{}).toString());
        }
        return juce::File{};
    };
    auto energy=[&](const WavData& data){
        double total=0;
        for(std::size_t i=0;i<data.left.size();++i)
            total+=std::abs(static_cast<double>(data.left[i]))
                +std::abs(static_cast<double>(data.right[i]));
        return total;
    };
    auto makeClip=[&](std::size_t frames,float start,float step){
        std::vector<float> left(frames),right(frames);
        for(std::size_t i=0;i<frames;++i){
            left[i]=start+step*std::sin(static_cast<float>(i)*0.19f);
            right[i]=-start*0.7f+step*std::cos(static_cast<float>(i)*0.13f);
        }
        return std::pair<std::vector<float>,std::vector<float>>{std::move(left),std::move(right)};
    };
    const auto clipA=makeClip(73,0.23f,0.17f);
    const auto clipB=makeClip(53,-0.31f,0.11f);
    const auto clipAFile=root.getChildFile("clip-a.wav");
    const auto clipBFile=root.getChildFile("clip-b.wav");
    {
        const auto wavA=encodeWav(clipA.first,clipA.second,8000.0,2,WavEncoding::float32);
        masterCheck(clipAFile.replaceWithData(wavA.data(),wavA.size()),"sampler clip A written");
        const auto wavB=encodeWav(clipB.first,clipB.second,8000.0,2,WavEncoding::float32);
        masterCheck(clipBFile.replaceWithData(wavB.data(),wavB.size()),"sampler clip B written");
    }
    setParameter("syncMode",0.0);
    setParameter("masterGain",1.0);
    pumpUnwatched(8*block); // Drain the initial sampler control publication.
    // Take 1: one active committed sampler. DRY/WET are the identical native
    // per-track source bus before gain/pan/mute/solo; master is its performed
    // hard-left monophonic fold at volume 1.0.
    masterCheck(static_cast<bool>(loadClip(0,clipAFile).getProperty("ok",{})),"sampler0 clip A loads");
    masterCheck(static_cast<bool>(samplerCommand("volume",0,1.0).getProperty("ok",{})),"sampler0 volume");
    masterCheck(static_cast<bool>(samplerCommand("pan",0,0.0).getProperty("ok",{})),"sampler0 pan");
    pumpUnwatched(16*block);
    masterCheck(static_cast<bool>(samplerCommand("play",0).getProperty("ok",{})),"sampler0 play");
    const auto exactTarget=root.getChildFile("sampler-exact.wav");
    startTake(exactTarget,false);
    const auto exactActive=waitState("recording","sampler exact take records",true);
    auto* exactActiveStems=exactActive.getProperty("masterRecordStems",{}).getArray();
    masterCheck(exactActiveStems&&exactActiveStems->size()==4,
        "active sampler snapshot exposes input and one sampler stem pair");
    masterCheck(stemFile(exactActive,"samplerId",0,"dry")==root.getChildFile("sampler-exact.sampler0-dry.wav")
        &&stemFile(exactActive,"samplerId",0,"wet")==root.getChildFile("sampler-exact.sampler0-wet.wav"),
        "sampler stem stable samplerId/tap identities and derived sibling paths");
    masterCheck(stemFile(exactActive,"samplerId",1,"dry")==juce::File{},
        "inactive sampler is excluded from stem entries");
    const int exactFrames=20*block;
    processBlocks(exactFrames,true);
    const auto exactSaved=stopTake();
    masterCheck(stemFile(exactSaved,"samplerId",0,"dry").existsAsFile()
        &&stemFile(exactSaved,"samplerId",0,"wet").existsAsFile(),
        "saved snapshot retains sampler stem paths");
    masterCheck(exactSaved.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase(
        "sampler DRY/WET stem pairs"),"saved status reports sampler stem pairs");
    const auto exactMaster=decodeStem(exactTarget,exactFrames,"sampler exact master decodes");
    const auto exactDry=decodeStem(root.getChildFile("sampler-exact.sampler0-dry.wav"),exactFrames,
        "sampler exact dry stem decodes");
    const auto exactWet=decodeStem(root.getChildFile("sampler-exact.sampler0-wet.wav"),exactFrames,
        "sampler exact wet stem decodes");
    for(int i=0;i<exactFrames;++i){
        const auto sourceIndex=static_cast<std::size_t>(i)%clipA.first.size();
        const auto index=static_cast<std::size_t>(i);
        masterCheck(exactDry.left[index]==clipA.first[sourceIndex]
            &&exactDry.right[index]==clipA.second[sourceIndex]
            &&exactWet.left[index]==clipA.first[sourceIndex]
            &&exactWet.right[index]==clipA.second[sourceIndex],
            "sampler dry/wet stems exactly match the native source-bus oracle");
        const auto expectedLeft=static_cast<float>(
            static_cast<double>(clipA.first[sourceIndex])+static_cast<double>(clipA.second[sourceIndex]));
        masterCheck(exactMaster.left[index]==expectedLeft&&exactMaster.right[index]==0.0f,
            "sampler master equals the aligned performed hard-left output");
    }
    masterCheck(energy(exactDry)>0&&energy(exactWet)>0&&exactDry.left==exactWet.left
        &&exactDry.right==exactWet.right,"sampler dry/wet pair is audible and source-identical");
    // Combined existing drone strip + sampler strip: stable array order after
    // input/loop/drone groups and exact sampler oracle beside a live drone bus.
    masterCheck(static_cast<bool>(samplerCommand("stop",0).getProperty("ok",{})),"sampler0 stops for combined take");
    pumpUnwatched(16*block);
    masterCheck(static_cast<bool>(call([&](juce::DynamicObject& object){
        object.setProperty("operation","drone");
        object.setProperty("action","param");
        object.setProperty("id",0);
        object.setProperty("key","release");
        object.setProperty("value",0.01);
        stamp(object);
    }).getProperty("ok",{})),"combined drone short release");
    masterCheck(static_cast<bool>(droneCommand("play",0).getProperty("ok",{})),"combined drone play");
    bool dronePlaying=false;
    for(unsigned n=0;n<20000&&!dronePlaying;++n){
        pumpUnwatched(block);
        const auto observed=snapshot();
        const auto drones=observed.getProperty("drones",{});
        if(drones.isArray()&&drones.size()>0
            &&drones[0].getProperty("state",{}).toString()=="playing")dronePlaying=true;
        if(!dronePlaying)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    masterCheck(dronePlaying,"combined drone reaches playing");
    masterCheck(static_cast<bool>(samplerCommand("play",0).getProperty("ok",{})),"combined sampler0 play");
    const auto combinedTarget=root.getChildFile("sampler-combined.wav");
    startTake(combinedTarget,false);
    const auto combinedActive=waitState("recording","combined sampler/drone take records",true);
    auto* combinedStems=combinedActive.getProperty("masterRecordStems",{}).getArray();
    masterCheck(combinedStems&&combinedStems->size()==6
        &&stemFile(combinedActive,"droneId",0,"dry")==root.getChildFile("sampler-combined.drone0-dry.wav")
        &&stemFile(combinedActive,"samplerId",0,"dry")==root.getChildFile("sampler-combined.sampler0-dry.wav")
        &&stemFile(combinedActive,"samplerId",0,"wet")==root.getChildFile("sampler-combined.sampler0-wet.wav"),
        "combined input/drone/sampler stems retain stable names and identities");
    masterCheck((*combinedStems)[2].getProperty("path",{}).toString()
            ==root.getChildFile("sampler-combined.drone0-dry.wav").getFullPathName()
        &&(*combinedStems)[4].getProperty("path",{}).toString()
            ==root.getChildFile("sampler-combined.sampler0-dry.wav").getFullPathName()
        &&(*combinedStems)[5].getProperty("path",{}).toString()
            ==root.getChildFile("sampler-combined.sampler0-wet.wav").getFullPathName(),
        "drone stems precede sampler stems in the stable snapshot order");
    const int combinedFrames=4*block;
    processBlocks(combinedFrames,true);
    const auto combinedSaved=stopTake();
    masterCheck(combinedSaved.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase(
        "drone DRY/WET stem pairs")&&combinedSaved.getProperty("masterRecordStatus",{})
            .toString().containsIgnoreCase("sampler DRY/WET stem pairs"),
        "combined saved status reports drone and sampler stem counts");
    const auto combinedDry=decodeStem(stemFile(combinedSaved,"samplerId",0,"dry"),combinedFrames,
        "combined sampler dry decodes");
    const auto combinedWet=decodeStem(stemFile(combinedSaved,"samplerId",0,"wet"),combinedFrames,
        "combined sampler wet decodes");
    for(int i=0;i<combinedFrames;++i){
        const auto sourceIndex=static_cast<std::size_t>(i)%clipA.first.size();
        masterCheck(combinedDry.left[static_cast<std::size_t>(i)]==clipA.first[sourceIndex]
            &&combinedDry.right[static_cast<std::size_t>(i)]==clipA.second[sourceIndex]
            &&combinedWet.left[static_cast<std::size_t>(i)]==clipA.first[sourceIndex]
            &&combinedWet.right[static_cast<std::size_t>(i)]==clipA.second[sourceIndex],
            "combined sampler stems retain exact source oracle beside the drone");
    }
    masterCheck(stemFile(combinedSaved,"droneId",0,"dry").existsAsFile()
        &&stemFile(combinedSaved,"droneId",0,"wet").existsAsFile(),
        "combined drone stems publish alongside sampler stems");
    masterCheck(static_cast<bool>(droneCommand("stop",0).getProperty("ok",{})),"combined drone stop");
    bool droneStopped=false;
    for(unsigned n=0;n<20000&&!droneStopped;++n){
        pumpUnwatched(block);
        const auto observed=snapshot();
        const auto drones=observed.getProperty("drones",{});
        if(drones.isArray()&&drones.size()>0
            &&drones[0].getProperty("state",{}).toString()=="stopped")droneStopped=true;
        if(!droneStopped)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    masterCheck(droneStopped,"combined drone returns to stopped");
    // Take 2: two active samplers with distinct pans/volumes. Stems remain the
    // independent raw source buses; the performed master equals their existing
    // gain/pan contribution.
    masterCheck(static_cast<bool>(samplerCommand("stop",0).getProperty("ok",{})),"sampler0 stops for pair");
    masterCheck(static_cast<bool>(loadClip(1,clipBFile).getProperty("ok",{})),"sampler1 clip B loads");
    masterCheck(static_cast<bool>(samplerCommand("volume",0,0.5).getProperty("ok",{})),"sampler0 pair volume");
    masterCheck(static_cast<bool>(samplerCommand("pan",0,0.0).getProperty("ok",{})),"sampler0 pair pan");
    masterCheck(static_cast<bool>(samplerCommand("volume",1,2.0).getProperty("ok",{})),"sampler1 pair volume");
    masterCheck(static_cast<bool>(samplerCommand("pan",1,0.0).getProperty("ok",{})),"sampler1 pair pan");
    pumpUnwatched(16*block);
    masterCheck(static_cast<bool>(samplerCommand("play",0).getProperty("ok",{}))
        &&static_cast<bool>(samplerCommand("play",1).getProperty("ok",{})),"pair plays");
    const auto pairTarget=root.getChildFile("sampler-pair.wav");
    startTake(pairTarget,false);
    const auto pairActive=waitState("recording","sampler pair take records",true);
    auto* pairActiveStems=pairActive.getProperty("masterRecordStems",{}).getArray();
    masterCheck(pairActiveStems&&pairActiveStems->size()==6,
        "two active samplers expose both independent stem pairs beside input stems");
    masterCheck(stemFile(pairActive,"samplerId",0,"dry")==root.getChildFile("sampler-pair.sampler0-dry.wav")
        &&stemFile(pairActive,"samplerId",1,"wet")==root.getChildFile("sampler-pair.sampler1-wet.wav"),
        "per-sampler stable stem names remain isolated");
    const int pairFrames=8*block;
    processBlocks(pairFrames,true);
    const auto pairSaved=stopTake();
    const auto pairMaster=decodeStem(pairTarget,pairFrames,"sampler pair master decodes");
    const auto pairDry0=decodeStem(stemFile(pairSaved,"samplerId",0,"dry"),pairFrames,"pair sampler0 dry");
    const auto pairWet0=decodeStem(stemFile(pairSaved,"samplerId",0,"wet"),pairFrames,"pair sampler0 wet");
    const auto pairDry1=decodeStem(stemFile(pairSaved,"samplerId",1,"dry"),pairFrames,"pair sampler1 dry");
    const auto pairWet1=decodeStem(stemFile(pairSaved,"samplerId",1,"wet"),pairFrames,"pair sampler1 wet");
    for(int i=0;i<pairFrames;++i){
        const auto index=static_cast<std::size_t>(i);
        const auto a=index%clipA.first.size();
        const auto b=index%clipB.first.size();
        masterCheck(pairDry0.left[index]==clipA.first[a]&&pairDry0.right[index]==clipA.second[a]
            &&pairWet0.left[index]==clipA.first[a]&&pairWet0.right[index]==clipA.second[a]
            &&pairDry1.left[index]==clipB.first[b]&&pairDry1.right[index]==clipB.second[b]
            &&pairWet1.left[index]==clipB.first[b]&&pairWet1.right[index]==clipB.second[b],
            "two sampler stem pairs exactly match independent native source oracles");
        const auto track0=static_cast<double>(clipA.first[a])+static_cast<double>(clipA.second[a]);
        const auto track1=static_cast<double>(clipB.first[b])+static_cast<double>(clipB.second[b]);
        const auto expectedLeft=static_cast<float>(track0*0.5+track1*2.0);
        masterCheck(pairMaster.left[index]==expectedLeft&&pairMaster.right[index]==0.0f,
            "performed master equals the aligned post-volume sampler mix");
    }
    masterCheck(energy(pairDry0)>0&&energy(pairDry1)>0,"both sampler stem pairs carry audible source");
    // Existing sampler mute/solo stay on the live output only: an active
    // muted/solo-excluded track still writes nonzero raw stems while the
    // performed master is exact silence.
    masterCheck(static_cast<bool>(samplerCommand("stop",0).getProperty("ok",{}))
        &&static_cast<bool>(samplerCommand("stop",1).getProperty("ok",{})),"pair stops for mute/solo");
    masterCheck(static_cast<bool>(samplerCommand("mute",1,true).getProperty("ok",{})),"sampler1 mute");
    masterCheck(static_cast<bool>(samplerCommand("solo",1).getProperty("ok",{})),"sampler1 solo");
    pumpUnwatched(16*block);
    masterCheck(static_cast<bool>(samplerCommand("play",0).getProperty("ok",{}))
        &&static_cast<bool>(samplerCommand("play",1).getProperty("ok",{})),"mute/solo pair plays");
    const auto mutedTarget=root.getChildFile("sampler-muted.wav");
    startTake(mutedTarget,false);
    waitState("recording","sampler mute/solo take records",true);
    const int mutedFrames=4*block;
    processBlocks(mutedFrames,true);
    const auto mutedSaved=stopTake();
    const auto mutedMaster=decodeStem(mutedTarget,mutedFrames,"muted sampler master decodes");
    const auto mutedDry0=decodeStem(stemFile(mutedSaved,"samplerId",0,"dry"),mutedFrames,"muted sampler0 dry");
    const auto mutedWet1=decodeStem(stemFile(mutedSaved,"samplerId",1,"wet"),mutedFrames,"muted sampler1 wet");
    masterCheck(energy(mutedDry0)>0&&energy(mutedWet1)>0,
        "sampler mute/solo does not gate the raw DRY/WET stems");
    masterCheck(energy(mutedMaster)==0,"sampler mute/solo gates only the performed master");
    for(int i=0;i<mutedFrames;++i){
        const auto index=static_cast<std::size_t>(i);
        masterCheck(mutedDry0.left[index]==clipA.first[index%clipA.first.size()]
            &&mutedDry0.right[index]==clipA.second[index%clipA.second.size()]
            &&mutedWet1.left[index]==clipB.first[index%clipB.first.size()]
            &&mutedWet1.right[index]==clipB.second[index%clipB.second.size()],
            "muted/solo-excluded sampler stems remain exact raw source taps");
    }
    // Stopped/empty sampler exclusion at admission.
    masterCheck(static_cast<bool>(samplerCommand("solo",1).getProperty("ok",{})),"solo clears");
    masterCheck(static_cast<bool>(samplerCommand("mute",1,false).getProperty("ok",{})),"sampler1 unmutes");
    masterCheck(static_cast<bool>(samplerCommand("stop",0).getProperty("ok",{}))
        &&static_cast<bool>(samplerCommand("stop",1).getProperty("ok",{})),"samplers stop for exclusion");
    pumpUnwatched(16*block);
    masterCheck(static_cast<bool>(samplerCommand("play",0).getProperty("ok",{})),"sampler0 only plays");
    const auto stoppedTarget=root.getChildFile("sampler-stopped.wav");
    startTake(stoppedTarget,false);
    const auto stoppedActive=waitState("recording","sampler stopped-exclusion take records",true);
    auto* stoppedStems=stoppedActive.getProperty("masterRecordStems",{}).getArray();
    masterCheck(stoppedStems&&stoppedStems->size()==4
        &&stemFile(stoppedActive,"samplerId",1,"dry")==juce::File{}
        &&stemFile(stoppedActive,"samplerId",2,"dry")==juce::File{},
        "stopped and empty samplers are excluded from stem entries");
    processBlocks(block,true);
    const auto stoppedSaved=stopTake();
    masterCheck(!root.getChildFile("sampler-stopped.sampler1-dry.wav").existsAsFile()
        &&!root.getChildFile("sampler-stopped.sampler1-wet.wav").existsAsFile(),
        "stopped/empty samplers get no derived stem files");
    // Transaction admission, explicit overwrite, rollback, header finalize,
    // cancel and device-release cleanup include the complete sampler stem set.
    const auto txDir=root.getChildFile("tx");
    masterCheck(txDir.createDirectory().wasOk(),"sampler stem transaction directory");
    const auto conflictTarget=txDir.getChildFile("conflict.wav");
    const auto conflictSamplerDry=txDir.getChildFile("conflict.sampler0-dry.wav");
    masterCheck(conflictSamplerDry.replaceWithText("previous-sampler-dry"),"sampler stem conflict fixture");
    auto conflictReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",conflictTarget.getFullPathName());
        object.setProperty("generation",generation);
    });
    masterCheck(!static_cast<bool>(conflictReply.getProperty("ok",{}))
        &&conflictReply.getProperty("error",{}).toString().containsIgnoreCase(
            "sampler stem destination exists; authorize overwrite"),
        "existing derived sampler stem requires overwrite authorization");
    masterCheck(!conflictTarget.existsAsFile()
        &&!txDir.getChildFile("conflict.input0-dry.wav").existsAsFile()
        &&!txDir.getChildFile("conflict.input0-wet.wav").existsAsFile()
        &&!txDir.getChildFile("conflict.sampler0-wet.wav").existsAsFile()
        &&conflictSamplerDry.loadFileAsString()=="previous-sampler-dry"
        &&txDir.getNumberOfChildFiles(juce::File::findFiles)==1,
        "refused sampler stem conflict leaves previous files and no temporaries");
    startTake(conflictTarget,true);
    waitState("recording","sampler overwrite take records",true);
    const int txFrames=4*block;
    processBlocks(txFrames,true);
    const auto overwriteSaved=stopTake();
    masterCheck(conflictTarget.existsAsFile()
        &&txDir.getChildFile("conflict.input0-dry.wav").existsAsFile()
        &&txDir.getChildFile("conflict.input0-wet.wav").existsAsFile()
        &&conflictSamplerDry.existsAsFile()
        &&txDir.getChildFile("conflict.sampler0-wet.wav").existsAsFile()
        &&txDir.getNumberOfChildFiles(juce::File::findFiles)==5,
        "authorized overwrite publishes the complete sampler stem transaction set");
    const auto overwrittenSamplerDry=decodeStem(stemFile(overwriteSaved,"samplerId",0,"dry"),txFrames,
        "overwritten sampler dry stem decodes");
    masterCheck(overwrittenSamplerDry.left.size()==static_cast<std::size_t>(txFrames)
        &&energy(overwrittenSamplerDry)>0,
        "authorized overwrite replaces derived sampler stem with real audio");
    const auto rollbackDir=root.getChildFile("rollback");
    masterCheck(rollbackDir.createDirectory().wasOk(),"sampler stem rollback directory");
    const auto rollbackTarget=rollbackDir.getChildFile("rollback.wav");
    const std::array<juce::File,5> rollbackFiles{
        rollbackTarget,
        rollbackDir.getChildFile("rollback.input0-dry.wav"),
        rollbackDir.getChildFile("rollback.input0-wet.wav"),
        rollbackDir.getChildFile("rollback.sampler0-dry.wav"),
        rollbackDir.getChildFile("rollback.sampler0-wet.wav")};
    const std::array<const char*,5> rollbackMarkers{
        "previous-master","previous-input-dry","previous-input-wet",
        "previous-sampler-dry","previous-sampler-wet"};
    for(std::size_t i=0;i<rollbackFiles.size();++i)
        masterCheck(rollbackFiles[i].replaceWithText(rollbackMarkers[i]),"sampler rollback fixture");
    startTake(rollbackTarget,true);
    waitState("recording","sampler rollback take records",true);
    processBlocks(block,false);
    (void)stopTakeRequest();
    p->processBlock(flush,midi);midi.clear();
    p->injectMasterRecordFailureForTest(12);
    const auto rollbackFailed=waitState("failed","sampler stem publish failure reported",true);
    masterCheck(rollbackFailed.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase(
        "could not publish the sampler stem WAV file"),
        "sampler stem mid-publish failure status");
    for(std::size_t i=0;i<rollbackFiles.size();++i)
        masterCheck(rollbackFiles[i].existsAsFile()
            &&rollbackFiles[i].loadFileAsString()==rollbackMarkers[i],
            "sampler stem publish failure rolls back the complete previous set");
    masterCheck(rollbackDir.getNumberOfChildFiles(juce::File::findFiles)==5,
        "sampler stem rollback removes temporary and backup files");
    startTake(rollbackTarget,true);
    waitState("recording","sampler rollback overwrite publishes",true);
    processBlocks(block,true);
    const auto rollbackSaved=stopTake();
    for(const auto& file:rollbackFiles)
        masterCheck(file.existsAsFile(),"authorized sampler overwrite publishes complete rollback set");
    const auto rollbackSamplerDry=decodeStem(stemFile(rollbackSaved,"samplerId",0,"dry"),block,
        "overwritten rollback sampler dry decodes");
    masterCheck(rollbackSamplerDry.left.size()==static_cast<std::size_t>(block)
        &&energy(rollbackSamplerDry)>0,
        "authorized sampler overwrite publishes real aligned stem audio");
    const auto failDir=root.getChildFile("fail");
    masterCheck(failDir.createDirectory().wasOk(),"sampler stem finalize failure directory");
    const auto finalizeTarget=failDir.getChildFile("finalize.wav");
    startTake(finalizeTarget,false);
    waitState("recording","sampler finalize failure take records",true);
    processBlocks(block,false);
    (void)stopTakeRequest();
    p->processBlock(flush,midi);midi.clear();
    p->injectMasterRecordFailureForTest(11);
    const auto finalizeFailed=waitState("failed","sampler stem finalize failure reported",true);
    masterCheck(finalizeFailed.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase(
        "could not finalize the sampler stem WAV header"),
        "sampler stem finalize failure status");
    masterCheck(!finalizeTarget.existsAsFile()
        &&failDir.getNumberOfChildFiles(juce::File::findFiles)==0,
        "failed sampler stem finalize removes master, input and sampler temporaries");
    const auto cancelDir=root.getChildFile("cancel");
    masterCheck(cancelDir.createDirectory().wasOk(),"sampler stem cancel directory");
    const auto cancelTarget=cancelDir.getChildFile("cancel.wav");
    startTake(cancelTarget,false);
    waitState("recording","sampler cancel take records",true);
    processBlocks(block,false);
    auto cancelReply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","cancel");
    });
    masterCheck(static_cast<bool>(cancelReply.getProperty("ok",{})),"sampler stem cancel accepted");
    waitState("cancelled","sampler stem cancel terminal",true);
    masterCheck(!cancelTarget.existsAsFile()
        &&cancelDir.getNumberOfChildFiles(juce::File::findFiles)==0,
        "cancelled sampler stem take publishes no files and leaves no temporaries");
    const auto releaseDir=root.getChildFile("release");
    masterCheck(releaseDir.createDirectory().wasOk(),"sampler stem release directory");
    const auto releaseTarget=releaseDir.getChildFile("release.wav");
    startTake(releaseTarget,false);
    waitState("recording","sampler release take records",true);
    processBlocks(block,false);
    p->releaseResources();
    const auto released=snapshot();
    masterCheck(released.getProperty("masterRecordState",{}).toString()=="cancelled"
        &&!releaseTarget.existsAsFile()
        &&releaseDir.getNumberOfChildFiles(juce::File::findFiles)==0
        &&!static_cast<bool>(released.getProperty("masterRecordBusy",true)),
        "device release cancels active sampler stem take and cleans temporaries");
    p.reset();
    masterCheck(root.deleteRecursively(),"sampler stem temp cleanup");
}
static void localMasterRecordProcessorTests(int block){
    using namespace aion;
    masterCheck(block==64||block==128,"local master record block size");
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-master-local-"+juce::Uuid().toString());
    masterCheck(root.createDirectory().wasOk(),"local master temp directory");
    auto p=std::make_unique<AionProcessor>();
    p->setPlayConfigDetails(2,2,48000,block);
    p->prepareToPlay(48000,block);
    const auto localRoot=root.getChildFile("takes");
    p->setMasterRecordLocalStorageForTest(localRoot);
    juce::AudioBuffer<float> audio(2,block),flush(2,0);
    juce::MidiBuffer midi;
    auto snapshot=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto call=[&](const std::function<void(juce::DynamicObject&)>& build){
        auto* object=new juce::DynamicObject();
        juce::var value(object);
        build(*object);
        return p->request({value});
    };
    auto setParameter=[&](const char* id,double value){
        auto reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","setParameter");
            object.setProperty("id",id);
            object.setProperty("value",value);
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"local master parameter");
    };
    auto stateOf=[&](const juce::var& value){return value.getProperty("masterRecordState",{}).toString();};
    auto waitState=[&](const char* wanted,const char* why,bool audioFlush=false){
        juce::var observed;
        for(unsigned n=0;n<20000;++n){
            if(audioFlush){p->processBlock(flush,midi);midi.clear();}
            observed=snapshot();
            const auto state=stateOf(observed);
            if(state==wanted)return observed;
            if(state=="failed"&&juce::String(wanted)!="failed")
                masterCheck(false,(juce::String(why)+": ").toRawUTF8());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(false,why);
        return observed;
    };
    auto waitSave=[&](juce::int64 wanted){
        juce::var observed;
        for(unsigned n=0;n<20000;++n){
            observed=snapshot();
            if(wanted>0&&static_cast<juce::int64>(observed.getProperty("masterRecordSaveId",0))!=wanted){
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            if(static_cast<int>(observed.getProperty("masterRecordSaveOutcome",0))!=1
                &&!static_cast<bool>(observed.getProperty("masterRecordSaveBusy",true)))
                return observed;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(false,"local master save settles");
        return observed;
    };
    auto decode=[&](const juce::File& file,int frames,const char* why){
        const auto bytes=readMasterFile(file);
        WavData decoded;
        masterCheck(decodeWavProjectFloat32(std::span<const std::uint8_t>(bytes.data(),bytes.size()),
            48000,static_cast<std::uint32_t>(frames),decoded)==WavDecodeStatus::ok,why);
        masterCheck(decoded.channels==2&&decoded.left.size()==static_cast<std::size_t>(frames)
            &&decoded.right.size()==static_cast<std::size_t>(frames),why);
        return decoded;
    };
    setParameter("masterGain",1.0);
    setParameter("inputMonitor",1.0);
    setParameter("syncMode",1.0);
    setParameter("syncBpm",999.0);
    setParameter("syncBars",1.0);
    setParameter("syncNum",1.0);
    setParameter("syncDen",16.0);
    for(int n=0;n<2048;n+=block){
        audio.clear();
        p->processBlock(audio,midi);midi.clear();
    }
    const auto initial=snapshot();
    const double gridSeconds=static_cast<double>(initial.getProperty("gridLength",0.0));
    const int frames=4096;
    masterCheck(gridSeconds>0.0&&static_cast<double>(frames)>gridSeconds*48000.0,
        "local take test records beyond a compact loop boundary without playing loops");
    auto chooserCalls=std::make_shared<int>(0);
    p->setMasterRecordDestinationForTest([chooserCalls](const juce::String&,std::function<void(juce::File)> complete){
        ++*chooserCalls;
        if(complete)complete(juce::File{});
    });
    auto startLocal=[&]{
        const auto reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","start");
            object.setProperty("local",true);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),
            reply.getProperty("error",{}).toString().toRawUTF8());
        return reply;
    };
    auto stopTake=[&]{
        auto reply=call([](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","stop");
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"local take stop accepted");
        p->processBlock(flush,midi);midi.clear();
        return waitState("saved","local take finalizes");
    };
    startLocal();
    masterCheck(*chooserCalls==0,"local take start never invokes the native destination chooser");
    const auto started=snapshot();
    masterCheck(stateOf(started)=="starting"||stateOf(started)=="recording",
        "local take starts immediately without choosing state");
    waitState("recording","local take starts recording",true);
    std::vector<float> expectedLeft(static_cast<std::size_t>(frames)),expectedRight(static_cast<std::size_t>(frames));
    for(int n=0;n<frames;n+=block){
        for(int i=0;i<block;++i){
            const auto index=n+i;
            const float t=static_cast<float>(index);
            const float left=0.25f*std::sin(t*0.07f)+0.1f;
            const float right=-0.2f*std::cos(t*0.05f);
            expectedLeft[static_cast<std::size_t>(index)]=left;
            expectedRight[static_cast<std::size_t>(index)]=right;
            audio.setSample(0,i,left);audio.setSample(1,i,right);
        }
        p->processBlock(audio,midi);midi.clear();
    }
    const auto during=snapshot();
    masterCheck(stateOf(during)=="recording","local take keeps recording beyond the loop boundary");
    masterCheck(static_cast<bool>(during.getProperty("masterRecordLocal",false)),"local take is identified in the snapshot");
    const double duringSeconds=static_cast<double>(during.getProperty("masterRecordSeconds",0.0));
    const auto duringFrames=static_cast<juce::int64>(during.getProperty("masterRecordFrames",0));
    masterCheck(duringFrames>0&&duringSeconds>0.0
        &&std::abs(duringSeconds-static_cast<double>(duringFrames)/48000.0)<1e-9,
        "local recording timer follows rendered frames while running");
    auto saved=stopTake();
    masterCheck(static_cast<bool>(saved.getProperty("masterRecordLocal",false))
        &&static_cast<bool>(saved.getProperty("masterRecordLocalFinalized",false)),
        "local take is marked finalized");
    const auto firstMaster=juce::File(saved.getProperty("masterRecordPath",{}).toString());
    masterCheck(firstMaster.existsAsFile()&&firstMaster.getFileName()=="master.wav"
        &&firstMaster.isAChildOf(localRoot),"local master is finalized in unique local storage");
    const auto firstDirectory=firstMaster.getParentDirectory();
    masterCheck(firstDirectory.isAChildOf(localRoot),"local take has its own unique directory");
    masterCheck(static_cast<juce::int64>(saved.getProperty("masterRecordFrames",0))==frames,
        "local take exact frame duration");
    masterCheck(std::abs(static_cast<double>(saved.getProperty("masterRecordSeconds",0.0))
        -static_cast<double>(frames)/48000.0)<1e-9,"local saved timer keeps exact duration");
    masterCheck(saved.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("saved locally")
        &&saved.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("kept in local storage"),
        "saved local take reports recoverable local storage");
    const auto decodedFirst=decode(firstMaster,frames,"local master WAV decodes");
    double peak=0.0,rms=0.0;
    for(int i=0;i<frames;++i){
        const auto index=static_cast<std::size_t>(i);
        masterCheck(std::abs(decodedFirst.left[index]-expectedLeft[index])<1e-4f
            &&std::abs(decodedFirst.right[index]-expectedRight[index])<1e-4f,
            "local master captures the performed signal beyond the loop boundary");
        peak=std::max(peak,static_cast<double>(std::abs(decodedFirst.left[index])));
        rms+=static_cast<double>(decodedFirst.left[index])*static_cast<double>(decodedFirst.left[index]);
    }
    rms=std::sqrt(rms/static_cast<double>(frames));
    masterCheck(peak>0.1&&rms>0.05,"local master is non-silent PCM with signal");
    auto* stems=saved.getProperty("masterRecordStems",{}).getArray();
    masterCheck(stems&&stems->size()==2,"local take writes aligned input dry/wet stems");
    for(const auto& entry:*stems){
        const auto stemFile=juce::File(entry.getProperty("path",{}).toString());
        masterCheck(stemFile.existsAsFile()&&stemFile.getParentDirectory()==firstDirectory,
            "local stem is finalized beside the local master");
        const auto decodedStem=decode(stemFile,frames,"local stem WAV decodes");
        double stemPeak=0.0;
        for(int i=0;i<frames;++i)stemPeak=std::max(stemPeak,static_cast<double>(
            std::abs(decodedStem.left[static_cast<std::size_t>(i)])));
        masterCheck(stemPeak>0.01,"local aligned stem carries signal");
    }
    const auto firstBytes=readMasterFile(firstMaster);
    // Repeated take: a new unique local directory never overwrites the prior take.
    startLocal();
    waitState("recording","second local take starts recording",true);
    const int secondFrames=block*5;
    for(int n=0;n<secondFrames;n+=block){
        for(int i=0;i<block;++i){audio.setSample(0,i,0.3f);audio.setSample(1,i,-0.25f);}
        p->processBlock(audio,midi);midi.clear();
    }
    auto secondSaved=stopTake();
    const auto secondMaster=juce::File(secondSaved.getProperty("masterRecordPath",{}).toString());
    masterCheck(secondMaster.existsAsFile()&&secondMaster!=firstMaster
        &&secondMaster.getParentDirectory()!=firstDirectory,"second local take gets a new unique directory");
    masterCheck(firstMaster.existsAsFile()&&readMasterFile(firstMaster)==firstBytes,
        "repeated local take leaves the earlier completed take untouched");
    masterCheck(static_cast<juce::int64>(secondSaved.getProperty("masterRecordFrames",0))==secondFrames,
        "second local take has its exact distinct duration");
    auto* secondStems=secondSaved.getProperty("masterRecordStems",{}).getArray();
    masterCheck(secondStems&&secondStems->size()==2,"second local take has aligned stems");
    const auto localDryStem=juce::File((*secondStems)[0].getProperty("path",{}).toString());
    const auto localWetStem=juce::File((*secondStems)[1].getProperty("path",{}).toString());
    // Explicit save/export after stop: copies the complete set transactionally and
    // leaves the completed local take available for recovery/retry.
    const auto exportTarget=root.getChildFile("exported-master.wav");
    const auto exportDry=root.getChildFile("exported-master.input0-dry.wav");
    const auto exportWet=root.getChildFile("exported-master.input0-wet.wav");
    auto saveReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("output",exportTarget.getFullPathName());
    });
    masterCheck(static_cast<bool>(saveReply.getProperty("ok",{})),
        saveReply.getProperty("error",{}).toString().toRawUTF8());
    const auto saveId=static_cast<juce::int64>(saveReply.getProperty("saveId",0));
    masterCheck(static_cast<bool>(saveReply.getProperty("saveBusy",false))&&saveId>0,"explicit save is admitted asynchronously");
    auto saveSettled=waitSave(saveId);
    masterCheck(static_cast<int>(saveSettled.getProperty("masterRecordSaveOutcome",0))==2
        &&!static_cast<bool>(saveSettled.getProperty("masterRecordSaveBusy",true)),
        "explicit save succeeds");
    masterCheck(exportTarget.existsAsFile()&&exportDry.existsAsFile()&&exportWet.existsAsFile(),
        "explicit save publishes destination master and aligned stems");
    masterCheck(readMasterFile(exportTarget)==readMasterFile(secondMaster),
        "explicit save master bytes match the completed local take");
    masterCheck(saveSettled.getProperty("masterRecordExportPath",{}).toString()==exportTarget.getFullPathName(),
        "explicit save reports export destination path");
    masterCheck(secondMaster.existsAsFile(),"completed local take remains after explicit save");
    // Existing destination and derived stem conflicts are refused without overwrite.
    auto conflictReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("output",exportTarget.getFullPathName());
    });
    masterCheck(!static_cast<bool>(conflictReply.getProperty("ok",true))
        &&conflictReply.getProperty("error",{}).toString().containsIgnoreCase("save destination exists"),
        "explicit save refuses to overwrite without authorization");
    masterCheck(secondMaster.existsAsFile(),"refused overwrite keeps completed local take");
    const auto stemConflict=root.getChildFile("save-stem-conflict.wav");
    const auto stemConflictDry=root.getChildFile("save-stem-conflict.input0-dry.wav");
    masterCheck(stemConflictDry.replaceWithText("keep-save-dry"),"save stem conflict fixture");
    conflictReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("output",stemConflict.getFullPathName());
    });
    masterCheck(!static_cast<bool>(conflictReply.getProperty("ok",true))
        &&conflictReply.getProperty("error",{}).toString().containsIgnoreCase("input stem destination exists"),
        "explicit save refuses an existing derived stem without authorization");
    masterCheck(!stemConflict.existsAsFile()&&stemConflictDry.loadFileAsString()=="keep-save-dry",
        "rejected save stem conflict leaves files untouched");
    masterCheck(exportTarget.replaceWithText("old-export")&&exportDry.replaceWithText("old-dry"),
        "save overwrite fixture");
    auto overwriteReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("output",exportTarget.getFullPathName());
        object.setProperty("overwrite",true);
    });
    masterCheck(static_cast<bool>(overwriteReply.getProperty("ok",{})),
        overwriteReply.getProperty("error",{}).toString().toRawUTF8());
    saveSettled=waitSave(static_cast<juce::int64>(overwriteReply.getProperty("saveId",0)));
    masterCheck(static_cast<int>(saveSettled.getProperty("masterRecordSaveOutcome",0))==2
        &&readMasterFile(exportTarget)==readMasterFile(secondMaster)
        &&readMasterFile(exportDry)==readMasterFile(localDryStem),
        "authorized save overwrite publishes the complete replacement set");
    // Read-only pre-existing save destinations are fully replaced with exact
    // bytes and leave no temporary or backup files.
    const auto readOnlySaveDir=root.getChildFile("readonly-save");
    masterCheck(readOnlySaveDir.createDirectory().wasOk(),"readonly save directory");
    const auto roSaveTarget=readOnlySaveDir.getChildFile("readonly-save.wav");
    const auto roSaveDry=readOnlySaveDir.getChildFile("readonly-save.input0-dry.wav");
    const auto roSaveWet=readOnlySaveDir.getChildFile("readonly-save.input0-wet.wav");
    masterCheck(roSaveTarget.replaceWithText("old-ro-master")
        &&roSaveDry.replaceWithText("old-ro-dry")&&roSaveWet.replaceWithText("old-ro-wet")
        &&roSaveTarget.setReadOnly(true)&&roSaveDry.setReadOnly(true)&&roSaveWet.setReadOnly(true),
        "readonly save fixtures");
    auto roSaveReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("output",roSaveTarget.getFullPathName());
        object.setProperty("overwrite",true);
    });
    masterCheck(static_cast<bool>(roSaveReply.getProperty("ok",{})),
        roSaveReply.getProperty("error",{}).toString().toRawUTF8());
    const auto roSettled=waitSave(static_cast<juce::int64>(roSaveReply.getProperty("saveId",0)));
    masterCheck(static_cast<int>(roSettled.getProperty("masterRecordSaveOutcome",0))==2
        &&roSettled.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("saved")
        &&!roSettled.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("cleanup recovery"),
        "readonly save overwrite saved cleanly");
    masterCheck(readMasterFile(roSaveTarget)==readMasterFile(secondMaster)
        &&readMasterFile(roSaveDry)==readMasterFile(localDryStem)
        &&readMasterFile(roSaveWet)==readMasterFile(localWetStem),
        "readonly save overwrite publishes exact master and stems");
    masterCheck(readOnlySaveDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty()
        &&readOnlySaveDir.findChildFiles(juce::File::findFiles,false,"*aion-backup*").isEmpty()
        &&readOnlySaveDir.getNumberOfChildFiles(juce::File::findFiles)==3,
        "readonly save overwrite leaves only exact published files");
    // An injected post-publication backup deletion failure keeps the exact
    // published set and reports recovery instead of an unqualified save.
    const auto cleanupSaveDir=root.getChildFile("cleanup-save");
    masterCheck(cleanupSaveDir.createDirectory().wasOk(),"save backup cleanup directory");
    const auto csTarget=cleanupSaveDir.getChildFile("cleanup-save.wav");
    const auto csDry=cleanupSaveDir.getChildFile("cleanup-save.input0-dry.wav");
    const auto csWet=cleanupSaveDir.getChildFile("cleanup-save.input0-wet.wav");
    masterCheck(csTarget.replaceWithText("old-cs-master")
        &&csDry.replaceWithText("old-cs-dry")&&csWet.replaceWithText("old-cs-wet"),
        "save backup cleanup fixtures");
    p->injectMasterRecordSaveFailureForTest(3);
    auto csReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("output",csTarget.getFullPathName());
        object.setProperty("overwrite",true);
    });
    masterCheck(static_cast<bool>(csReply.getProperty("ok",{})),
        csReply.getProperty("error",{}).toString().toRawUTF8());
    const auto csSettled=waitSave(static_cast<juce::int64>(csReply.getProperty("saveId",0)));
    const auto csStatus=csSettled.getProperty("masterRecordStatus",{}).toString();
    const auto csLeftovers=cleanupSaveDir.findChildFiles(
        juce::File::findFiles,false,"*aion-backup*");
    masterCheck(static_cast<int>(csSettled.getProperty("masterRecordSaveOutcome",0))==2
        &&csStatus.containsIgnoreCase("cleanup recovery")
        &&csStatus.containsIgnoreCase("backup")
        &&csLeftovers.size()==1&&csStatus.contains(csLeftovers[0].getFileName()),
        "save backup cleanup failure reports explicit recovery status naming backup");
    masterCheck(readMasterFile(csTarget)==readMasterFile(secondMaster)
        &&readMasterFile(csDry)==readMasterFile(localDryStem)
        &&readMasterFile(csWet)==readMasterFile(localWetStem),
        "save backup cleanup failure keeps exact published master and stems");
    if(csLeftovers.size()==1){
        masterCheck(csLeftovers[0].loadFileAsString()=="old-cs-master",
            "save backup cleanup failure leaves injected staged backup");
        masterCheck(csLeftovers[0].deleteFile()
            &&cleanupSaveDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty()
            &&cleanupSaveDir.getNumberOfChildFiles(juce::File::findFiles)==3,
            "save backup cleanup fixture cleanup");
    }
    // Save chooser cancel/failure keeps the completed local take recoverable.
    auto chooserCb=std::make_shared<std::function<void(juce::File)>>();
    p->setMasterRecordDestinationForTest([chooserCb](const juce::String&,std::function<void(juce::File)> complete){
        *chooserCb=std::move(complete);
    });
    auto chooseSave=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("choose",true);
    });
    masterCheck(static_cast<bool>(chooseSave.getProperty("ok",{}))
        &&stateOf(snapshot())=="choosing","explicit save chooser opens only on request");
    masterCheck(chooserCb&&*chooserCb,"save chooser callback captured");
    (*chooserCb)(juce::File{});
    const auto chooserCancelled=snapshot();
    masterCheck(stateOf(chooserCancelled)=="saved"
        &&chooserCancelled.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("save cancelled")
        &&chooserCancelled.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("kept in local storage"),
        "cancelled save chooser returns to saved with the local take kept");
    masterCheck(secondMaster.existsAsFile(),"local take survives save chooser cancellation");
    const auto chooserTarget=root.getChildFile("chooser-saved.wav");
    chooseSave=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("choose",true);
    });
    masterCheck(static_cast<bool>(chooseSave.getProperty("ok",{}))&&chooserCb&&*chooserCb,
        "save chooser reopens after cancellation");
    (*chooserCb)(chooserTarget);
    auto chooserStarted=snapshot();
    const auto chooserSaveId=static_cast<juce::int64>(chooserStarted.getProperty("masterRecordSaveId",0));
    saveSettled=waitSave(chooserSaveId);
    masterCheck(static_cast<int>(saveSettled.getProperty("masterRecordSaveOutcome",0))==2
        &&chooserTarget.existsAsFile()&&readMasterFile(chooserTarget)==readMasterFile(secondMaster),
        "save chooser saves the completed local take");
    // Disk write/publish failure during save cleans destination temporaries and
    // keeps the completed local take; an authorized replacement rolls back.
    const auto failedSaveTarget=root.getChildFile("failed-save.wav");
    p->injectMasterRecordSaveFailureForTest(1);
    auto failedSaveReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("output",failedSaveTarget.getFullPathName());
    });
    masterCheck(static_cast<bool>(failedSaveReply.getProperty("ok",{})),"save write failure admission");
    saveSettled=waitSave(static_cast<juce::int64>(failedSaveReply.getProperty("saveId",0)));
    masterCheck(static_cast<int>(saveSettled.getProperty("masterRecordSaveOutcome",0))==3
        &&saveSettled.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("could not write")
        &&saveSettled.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("kept in local storage"),
        "save write failure reports clearly and keeps the local take");
    masterCheck(!failedSaveTarget.existsAsFile()&&secondMaster.existsAsFile(),
        "failed save publishes no partial destination and keeps local take");
    const auto rollbackTarget=root.getChildFile("save-rollback.wav");
    const auto rollbackDry=root.getChildFile("save-rollback.input0-dry.wav");
    const auto rollbackWet=root.getChildFile("save-rollback.input0-wet.wav");
    masterCheck(rollbackTarget.replaceWithText("previous-master")
        &&rollbackDry.replaceWithText("previous-dry")&&rollbackWet.replaceWithText("previous-wet"),
        "save rollback fixture");
    p->injectMasterRecordSaveFailureForTest(2);
    auto rollbackReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("output",rollbackTarget.getFullPathName());
        object.setProperty("overwrite",true);
    });
    masterCheck(static_cast<bool>(rollbackReply.getProperty("ok",{})),"save rollback admission");
    saveSettled=waitSave(static_cast<juce::int64>(rollbackReply.getProperty("saveId",0)));
    masterCheck(static_cast<int>(saveSettled.getProperty("masterRecordSaveOutcome",0))==3
        &&saveSettled.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("could not publish"),
        "save publish failure reports clearly");
    masterCheck(rollbackTarget.loadFileAsString()=="previous-master"
        &&rollbackDry.loadFileAsString()=="previous-dry"
        &&rollbackWet.loadFileAsString()=="previous-wet"
        &&secondMaster.existsAsFile(),"save publish failure restores prior set and keeps local take");
    // Explicit cancel of a new local take cleans only that unfinished take.
    const auto completedDirectories=localRoot.getNumberOfChildFiles(juce::File::findDirectories);
    masterCheck(completedDirectories==2,"two completed local takes remain in storage");
    startLocal();
    waitState("recording","cancelled local take starts",true);
    for(int i=0;i<block;++i){audio.setSample(0,i,0.2f);audio.setSample(1,i,0.2f);}
    p->processBlock(audio,midi);midi.clear();
    auto cancelReply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","cancel");
    });
    masterCheck(static_cast<bool>(cancelReply.getProperty("ok",{})),"local take cancel accepted");
    auto cancelledTake=snapshot();
    masterCheck(stateOf(cancelledTake)=="saved"
        &&cancelledTake.getProperty("masterRecordPath",{}).toString()==secondMaster.getFullPathName()
        &&cancelledTake.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("cancelled")
        &&cancelledTake.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("kept in local storage")
        &&localRoot.getNumberOfChildFiles(juce::File::findDirectories)==completedDirectories,
        "cancelled local take removes its unfinished directory and restores the completed take");
    masterCheck(firstMaster.existsAsFile()&&secondMaster.existsAsFile(),
        "completed local takes survive subsequent cancellation");
    // Device release cleans an unfinished local take and reports clearly;
    // resolution of the completed local take is not destroyed by the release.
    p->releaseResources();
    p->prepareToPlay(48000,block);
    for(int n=0;n<2048;n+=block){audio.clear();p->processBlock(audio,midi);midi.clear();}
    startLocal();
    waitState("recording","release local take starts",true);
    for(int i=0;i<block;++i){audio.setSample(0,i,0.15f);audio.setSample(1,i,-0.15f);}
    p->processBlock(audio,midi);midi.clear();
    p->releaseResources();
    auto releasedTake=snapshot();
    masterCheck(stateOf(releasedTake)=="saved"
        &&releasedTake.getProperty("masterRecordPath",{}).toString()==secondMaster.getFullPathName()
        &&releasedTake.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("audio device released")
        &&releasedTake.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("kept in local storage")
        &&localRoot.getNumberOfChildFiles(juce::File::findDirectories)==completedDirectories,
        "device release cancels unfinished local take and restores the completed take");
    masterCheck(firstMaster.existsAsFile()&&secondMaster.existsAsFile(),
        "completed local takes survive device release of a later take");
    // A failing local storage root is refused before recording with a clear error.
    p->prepareToPlay(48000,block);
    for(int n=0;n<2048;n+=block){audio.clear();p->processBlock(audio,midi);midi.clear();}
    const auto badRoot=root.getChildFile("not-a-directory");
    masterCheck(badRoot.replaceWithText("occupied"),"local storage failure fixture");
    p->setMasterRecordLocalStorageForTest(badRoot);
    const auto badReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("local",true);
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(!static_cast<bool>(badReply.getProperty("ok",true))
        &&badReply.getProperty("error",{}).toString().containsIgnoreCase("local take storage"),
        "unavailable local take storage is refused clearly");
    const auto afterBadRoot=snapshot();
    masterCheck(stateOf(afterBadRoot)=="saved"
        &&afterBadRoot.getProperty("masterRecordPath",{}).toString()==secondMaster.getFullPathName()
        &&afterBadRoot.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("kept in local storage"),
        "failed local storage start preserves the completed take for recovery");
    p->setMasterRecordDestinationForTest({});
    p->setMasterRecordLocalStorageForTest({});
    p.reset();
    masterCheck(root.deleteRecursively(),"local master temp cleanup");
    std::cout<<"PASS: immediate local RECORD MASTER at "<<block<<" frames: no pre-capture chooser, signal beyond loop "
        "boundary without loops, exact duration/timer, unique repeated takes, explicit transactional save/export, "
        "cancel/failure recovery and disk/device failure cleanup\n";
}
static void masterRecordRepairProcessorTests(int block){
    using namespace aion;
    masterCheck(block==64||block==128,"master record repair block size");
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-master-repair-"+juce::Uuid().toString());
    masterCheck(root.createDirectory().wasOk(),"master repair temp directory");
    auto p=std::make_unique<AionProcessor>();
    p->setPlayConfigDetails(2,2,48000,block);
    p->prepareToPlay(48000,block);
    const auto localRoot=root.getChildFile("takes");
    p->setMasterRecordLocalStorageForTest(localRoot);
    juce::AudioBuffer<float> audio(2,block),flush(2,0);
    juce::MidiBuffer midi;
    for(int n=0;n<2048;n+=block){audio.clear();p->processBlock(audio,midi);midi.clear();}
    auto snapshot=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto call=[&](const std::function<void(juce::DynamicObject&)>& build){
        auto* object=new juce::DynamicObject();
        juce::var value(object);
        build(*object);
        return p->request({value});
    };
    auto stateOf=[&](const juce::var& value){return value.getProperty("masterRecordState",{}).toString();};
    auto arraySize=[&](const juce::var& value,const char* key){
        const auto* array=value.getProperty(key,{}).getArray();
        return array?array->size():0;
    };
    auto waitState=[&](const char* wanted,const char* why,bool audioFlush=false){
        juce::var observed;
        for(unsigned n=0;n<40000;++n){
            if(audioFlush){p->processBlock(flush,midi);midi.clear();}
            observed=snapshot();
            const auto state=stateOf(observed);
            if(state==wanted)return observed;
            if(state=="failed"&&juce::String(wanted)!="failed")
                masterCheck(false,(juce::String(why)+" got failed: "+observed.getProperty("masterRecordStatus",{}).toString()).toRawUTF8());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(false,why);
        return observed;
    };
    auto waitSave=[&](juce::int64 wanted){
        juce::var observed;
        for(unsigned n=0;n<40000;++n){
            observed=snapshot();
            if(wanted>0&&static_cast<juce::int64>(observed.getProperty("masterRecordSaveId",0))!=wanted){
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            if(static_cast<int>(observed.getProperty("masterRecordSaveOutcome",0))!=1
                &&!static_cast<bool>(observed.getProperty("masterRecordSaveBusy",true)))
                return observed;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(false,"master repair save settles");
        return observed;
    };
    auto startLocal=[&]{
        const auto reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","start");
            object.setProperty("local",true);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),reply.getProperty("error",{}).toString().toRawUTF8());
        return reply;
    };
    auto startDirect=[&](const juce::File& target,int generationOverride=-1){
        return call([&](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","start");
            object.setProperty("output",target.getFullPathName());
            object.setProperty("generation",generationOverride>=0
                ?generationOverride
                :static_cast<int>(snapshot().getProperty("generation",{})));
        });
    };
    auto stopTake=[&]{
        auto reply=call([](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","stop");
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master repair take stop accepted");
        p->processBlock(flush,midi);midi.clear();
        return waitState("saved","master repair take finalizes");
    };
    auto recordFrames=[&](int frames,bool varying){
        for(int n=0;n<frames;n+=block){
            for(int i=0;i<block;++i){
                const auto index=static_cast<float>(n+i);
                const float value=varying?0.22f*std::sin(index*0.031f):(n+i)%2?0.2f:-0.2f;
                audio.setSample(0,i,value);audio.setSample(1,i,-value*0.5f);
            }
            p->processBlock(audio,midi);midi.clear();
        }
    };
    p->setMasterRecordDestinationForTest({});
    // Cancelled/failed unfinished takes without a completed take clear paths,
    // stem metadata, local directory and save/export outcome.
    startLocal();
    waitState("recording","repair first unfinished take records",true);
    recordFrames(block*2,true);
    auto cancelReply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","cancel");
    });
    masterCheck(static_cast<bool>(cancelReply.getProperty("ok",{})),"repair cancel accepted");
    auto cancelledFresh=snapshot();
    masterCheck(stateOf(cancelledFresh)=="cancelled"
        &&cancelledFresh.getProperty("masterRecordPath",{}).toString().isEmpty()
        &&arraySize(cancelledFresh,"masterRecordStems")==0
        &&cancelledFresh.getProperty("masterRecordLocalDirectory",{}).toString().isEmpty()
        &&!static_cast<bool>(cancelledFresh.getProperty("masterRecordLocal",true))
        &&!static_cast<bool>(cancelledFresh.getProperty("masterRecordLocalFinalized",true))
        &&cancelledFresh.getProperty("masterRecordExportPath",{}).toString().isEmpty()
        &&arraySize(cancelledFresh,"masterRecordExportStems")==0
        &&static_cast<int>(cancelledFresh.getProperty("masterRecordSaveOutcome",-1))==0
        &&localRoot.getNumberOfChildFiles(juce::File::findDirectories)==0,
        "cancelled unfinished local take clears deleted paths and save/export fields");
    startLocal();
    waitState("recording","repair failed unfinished take records",true);
    recordFrames(block,true);
    (void)call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","stop");
    });
    p->processBlock(flush,midi);midi.clear();
    p->injectMasterRecordFailureForTest(2);
    const auto failedFresh=waitState("failed","repair finalize failure reported",true);
    masterCheck(failedFresh.getProperty("masterRecordPath",{}).toString().isEmpty()
        &&arraySize(failedFresh,"masterRecordStems")==0
        &&failedFresh.getProperty("masterRecordLocalDirectory",{}).toString().isEmpty()
        &&static_cast<int>(failedFresh.getProperty("masterRecordSaveOutcome",-1))==0
        &&failedFresh.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("finalize")
        &&localRoot.getNumberOfChildFiles(juce::File::findDirectories)==0,
        "failed unfinished local take clears deleted paths and status keeps failure");
    // Duplicate/stale starts during an active take preserve state, status and path.
    startLocal();
    waitState("recording","repair active take records",true);
    const auto activeBefore=snapshot();
    const auto activeStatus=activeBefore.getProperty("masterRecordStatus",{}).toString();
    const auto activePath=activeBefore.getProperty("masterRecordPath",{}).toString();
    const auto generationNow=static_cast<int>(activeBefore.getProperty("generation",0));
    const auto duplicateLocal=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("local",true);
        object.setProperty("generation",generationNow);
    });
    masterCheck(!static_cast<bool>(duplicateLocal.getProperty("ok",true))
        &&duplicateLocal.getProperty("error",{}).toString().containsIgnoreCase("already in progress"),
        "duplicate local start during active recording is rejected");
    const auto duplicateDirect=startDirect(root.getChildFile("duplicate-active.wav"));
    masterCheck(!static_cast<bool>(duplicateDirect.getProperty("ok",true))
        &&!root.getChildFile("duplicate-active.wav").existsAsFile(),
        "duplicate direct start during active recording is rejected");
    const auto staleLocal=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("local",true);
        object.setProperty("generation",generationNow-1);
    });
    masterCheck(!static_cast<bool>(staleLocal.getProperty("ok",true)),
        "stale generation start during active recording is rejected");
    const auto invalidSaveMissing=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
    });
    masterCheck(!static_cast<bool>(invalidSaveMissing.getProperty("ok",true)),
        "malformed save request during active recording is rejected");
    const auto invalidSaveOverwrite=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("output",root.getChildFile("invalid-save.wav").getFullPathName());
        object.setProperty("overwrite","yes");
    });
    masterCheck(!static_cast<bool>(invalidSaveOverwrite.getProperty("ok",true)),
        "invalid overwrite flag save request during active recording is rejected");
    const auto saveChooseDuringTake=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("choose",true);
    });
    masterCheck(!static_cast<bool>(saveChooseDuringTake.getProperty("ok",true))
        &&saveChooseDuringTake.getProperty("error",{}).toString().containsIgnoreCase("take is already in progress"),
        "save chooser request during active recording is rejected");
    const auto stillActive=snapshot();
    masterCheck(stateOf(stillActive)=="recording"
        &&stillActive.getProperty("masterRecordStatus",{}).toString()==activeStatus
        &&stillActive.getProperty("masterRecordPath",{}).toString()==activePath
        &&static_cast<bool>(stillActive.getProperty("masterRecordActive",false))
        &&!static_cast<bool>(stillActive.getProperty("masterRecordSaveBusy",true))
        &&static_cast<int>(stillActive.getProperty("masterRecordSaveOutcome",-1))==0,
        "rejected duplicate/stale starts and invalid save requests keep the active recording state and status");
    recordFrames(block*3,true);
    const auto savedTake=stopTake();
    const auto savedPath=savedTake.getProperty("masterRecordPath",{}).toString();
    const auto savedStems=savedTake.getProperty("masterRecordStems",{});
    const auto savedFrames=static_cast<juce::int64>(savedTake.getProperty("masterRecordFrames",0));
    const auto* savedStemsArray=savedStems.getArray();
    masterCheck(juce::File(savedPath).existsAsFile()&&savedStemsArray&&savedStemsArray->size()==2&&savedFrames>0,
        "active take still records and finalizes after duplicate/stale starts");
    // Completed local take survives a cancelled next take and a failed storage start.
    startLocal();
    waitState("recording","repair second take records",true);
    const auto secondActiveBefore=snapshot();
    const auto invalidSaveWithCompleted=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("overwrite","yes");
    });
    masterCheck(!static_cast<bool>(invalidSaveWithCompleted.getProperty("ok",true))
        &&invalidSaveWithCompleted.getProperty("error",{}).toString().containsIgnoreCase("overwrite flag"),
        "malformed save request during a take with a completed prior take is rejected");
    const auto secondActiveAfter=snapshot();
    masterCheck(stateOf(secondActiveAfter)=="recording"
        &&secondActiveAfter.getProperty("masterRecordStatus",{}).toString()
            ==secondActiveBefore.getProperty("masterRecordStatus",{}).toString()
        &&secondActiveAfter.getProperty("masterRecordPath",{}).toString()
            ==secondActiveBefore.getProperty("masterRecordPath",{}).toString()
        &&static_cast<int>(secondActiveAfter.getProperty("masterRecordSaveOutcome",-1))
            ==static_cast<int>(secondActiveBefore.getProperty("masterRecordSaveOutcome",-2)),
        "rejected save request cannot replace an active take with the prior completed take");
    recordFrames(block,true);
    const auto cancelNext=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","cancel");
    });
    masterCheck(static_cast<bool>(cancelNext.getProperty("ok",{})),"repair cancel next take accepted");
    const auto afterCancelNext=snapshot();
    const auto* afterCancelStems=afterCancelNext.getProperty("masterRecordStems",{}).getArray();
    masterCheck(stateOf(afterCancelNext)=="saved"
        &&afterCancelNext.getProperty("masterRecordPath",{}).toString()==savedPath
        &&afterCancelStems&&afterCancelStems->size()==2
        &&savedStemsArray&&(*afterCancelStems)[0].getProperty("path",{}).toString()
            ==(*savedStemsArray)[0].getProperty("path",{}).toString()
        &&static_cast<bool>(afterCancelNext.getProperty("masterRecordLocal",false))
        &&static_cast<bool>(afterCancelNext.getProperty("masterRecordLocalFinalized",false))
        &&afterCancelNext.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("cancelled")
        &&afterCancelNext.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("kept in local storage")
        &&static_cast<int>(afterCancelNext.getProperty("masterRecordSaveOutcome",-1))==0
        &&afterCancelNext.getProperty("masterRecordExportPath",{}).toString().isEmpty(),
        "cancelled new take restores the completed local take metadata and saved state");
    const auto badRoot=root.getChildFile("not-a-directory");
    masterCheck(badRoot.replaceWithText("occupied"),"repair bad local root fixture");
    p->setMasterRecordLocalStorageForTest(badRoot);
    const auto failedStorage=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("local",true);
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(!static_cast<bool>(failedStorage.getProperty("ok",true))
        &&failedStorage.getProperty("error",{}).toString().containsIgnoreCase("local take storage"),
        "failed local storage start is rejected clearly");
    const auto afterStorageFailure=snapshot();
    masterCheck(stateOf(afterStorageFailure)=="saved"
        &&afterStorageFailure.getProperty("masterRecordPath",{}).toString()==savedPath
        &&arraySize(afterStorageFailure,"masterRecordStems")==2
        &&static_cast<bool>(afterStorageFailure.getProperty("masterRecordLocal",false))
        &&static_cast<bool>(afterStorageFailure.getProperty("masterRecordLocalFinalized",false)),
        "failed storage start keeps the previous completed local take available");
    p->setMasterRecordLocalStorageForTest(localRoot);
    const auto recoveredTarget=root.getChildFile("recovered-local-save.wav");
    auto recoveredSave=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("output",recoveredTarget.getFullPathName());
    });
    masterCheck(static_cast<bool>(recoveredSave.getProperty("ok",{})),
        recoveredSave.getProperty("error",{}).toString().toRawUTF8());
    auto recoveredSettled=waitSave(static_cast<juce::int64>(recoveredSave.getProperty("saveId",0)));
    masterCheck(static_cast<int>(recoveredSettled.getProperty("masterRecordSaveOutcome",0))==2
        &&recoveredTarget.existsAsFile()
        &&root.getChildFile("recovered-local-save.input0-dry.wav").existsAsFile()
        &&root.getChildFile("recovered-local-save.input0-wet.wav").existsAsFile(),
        "prior completed local take saves successfully after cancelled/failed next starts");
    // Save chooser authorizes replacing the complete existing master+stem set.
    masterCheck(recoveredTarget.replaceWithText("stale-master")
        &&root.getChildFile("recovered-local-save.input0-dry.wav").replaceWithText("stale-dry")
        &&root.getChildFile("recovered-local-save.input0-wet.wav").replaceWithText("stale-wet"),
        "repair chooser overwrite fixtures");
    auto chooser=std::make_shared<std::function<void(juce::File)>>();
    p->setMasterRecordDestinationForTest([chooser](const juce::String&,std::function<void(juce::File)> complete){
        *chooser=std::move(complete);
    });
    auto chooseSave=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("choose",true);
    });
    masterCheck(static_cast<bool>(chooseSave.getProperty("ok",{}))&&chooser&&*chooser,
        "repair save chooser opens for overwrite regression");
    const auto chooserBefore=snapshot();
    const auto invalidSaveDuringChooser=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("overwrite","yes");
    });
    masterCheck(!static_cast<bool>(invalidSaveDuringChooser.getProperty("ok",true))
        &&invalidSaveDuringChooser.getProperty("error",{}).toString().containsIgnoreCase("overwrite flag"),
        "malformed save request during open save chooser is rejected");
    const auto chooserStillOpen=snapshot();
    masterCheck(stateOf(chooserStillOpen)=="choosing"
        &&chooserStillOpen.getProperty("masterRecordStatus",{}).toString()
            ==chooserBefore.getProperty("masterRecordStatus",{}).toString()
        &&chooserStillOpen.getProperty("masterRecordExportPath",{}).toString()
            ==chooserBefore.getProperty("masterRecordExportPath",{}).toString()
        &&static_cast<int>(chooserStillOpen.getProperty("masterRecordSaveOutcome",-1))
            ==static_cast<int>(chooserBefore.getProperty("masterRecordSaveOutcome",-2)),
        "rejected save request leaves an open save chooser and metadata unchanged");
    (*chooser)(recoveredTarget);
    const auto chooserState=snapshot();
    const auto chooserSaveId=static_cast<juce::int64>(chooserState.getProperty("masterRecordSaveId",0));
    auto chooserSettled=waitSave(chooserSaveId);
    masterCheck(static_cast<int>(chooserSettled.getProperty("masterRecordSaveOutcome",0))==2
        &&readMasterFile(recoveredTarget)==readMasterFile(juce::File(savedPath))
        &&root.getChildFile("recovered-local-save.input0-dry.wav").existsAsFile()
        &&root.getChildFile("recovered-local-save.input0-wet.wav").existsAsFile(),
        "save chooser overwrites existing master and derived stem set consistently");
    masterCheck(root.getChildFile("recovered-local-save.input0-dry.wav").loadFileAsString()!="stale-dry"
        &&root.getChildFile("recovered-local-save.input0-wet.wav").loadFileAsString()!="stale-wet"
        &&root.getChildFile("recovered-local-save.input0-dry.wav").getSize()>44,
        "chooser overwrite replaces existing derived stems");
    // Cancelled/failed save chooser clears stale save outcome/export while keeping the take.
    const auto exportBeforeCancel=snapshot();
    masterCheck(exportBeforeCancel.getProperty("masterRecordExportPath",{}).toString()==recoveredTarget.getFullPathName(),
        "chooser save published export metadata");
    chooseSave=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("choose",true);
    });
    masterCheck(static_cast<bool>(chooseSave.getProperty("ok",{}))&&chooser&&*chooser,"save chooser reopens");
    (*chooser)(juce::File{});
    const auto saveCancelled=snapshot();
    masterCheck(static_cast<int>(saveCancelled.getProperty("masterRecordSaveOutcome",0))==4
        &&saveCancelled.getProperty("masterRecordExportPath",{}).toString().isEmpty()
        &&arraySize(saveCancelled,"masterRecordExportStems")==0
        &&saveCancelled.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("save cancelled")
        &&saveCancelled.getProperty("masterRecordPath",{}).toString()==savedPath,
        "cancelled save chooser clears stale export/outcome and keeps completed take");
    const auto conflictSave=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("output",recoveredTarget.getFullPathName());
    });
    masterCheck(!static_cast<bool>(conflictSave.getProperty("ok",true))
        &&conflictSave.getProperty("error",{}).toString().containsIgnoreCase("destination exists"),
        "repair no-overwrite save refusal regression");
    const auto saveRefused=snapshot();
    masterCheck(static_cast<int>(saveRefused.getProperty("masterRecordSaveOutcome",0))==3
        &&saveRefused.getProperty("masterRecordExportPath",{}).toString().isEmpty()
        &&arraySize(saveRefused,"masterRecordExportStems")==0
        &&saveRefused.getProperty("masterRecordPath",{}).toString()==savedPath
        &&static_cast<bool>(saveRefused.getProperty("masterRecordLocalFinalized",false)),
        "failed save admission clears stale export/outcome and keeps completed take");
    // A long local take exercises busy save rejection and prepare-during-save.
    p->setMasterRecordDestinationForTest({});
    startLocal();
    waitState("recording","repair long take records",true);
    constexpr int longFrames=199680;
    recordFrames(longFrames,false);
    const auto longSaved=stopTake();
    const auto longPath=longSaved.getProperty("masterRecordPath",{}).toString();
    masterCheck(static_cast<juce::int64>(longSaved.getProperty("masterRecordFrames",0))==longFrames
        &&juce::File(longPath).getSize()>1500000,
        "long local take is large enough for multi-chunk save");
    const auto longSaveTarget=root.getChildFile("long-save.wav");
    const auto longGenerate=static_cast<int>(snapshot().getProperty("generation",0));
    auto longSaveReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("output",longSaveTarget.getFullPathName());
    });
    masterCheck(static_cast<bool>(longSaveReply.getProperty("ok",{}))
        &&static_cast<bool>(longSaveReply.getProperty("saveBusy",false)),
        "long multi-chunk save is admitted");
    const auto savingStatus=longSaveReply.getProperty("status",{}).toString();
    const auto dupDuringSaveLocal=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("local",true);
        object.setProperty("generation",longGenerate);
    });
    masterCheck(!static_cast<bool>(dupDuringSaveLocal.getProperty("ok",true))
        &&dupDuringSaveLocal.getProperty("error",{}).toString().containsIgnoreCase("save is in progress"),
        "duplicate local start during active save is rejected");
    const auto dupDuringSaveDirect=startDirect(root.getChildFile("duplicate-save.wav"),longGenerate);
    masterCheck(!static_cast<bool>(dupDuringSaveDirect.getProperty("ok",true))
        &&!root.getChildFile("duplicate-save.wav").existsAsFile(),
        "duplicate direct start during active save is rejected");
    const auto stillSaving=snapshot();
    masterCheck(static_cast<bool>(stillSaving.getProperty("masterRecordSaveBusy",false))
        &&static_cast<int>(stillSaving.getProperty("masterRecordSaveOutcome",0))==1
        &&stillSaving.getProperty("masterRecordStatus",{}).toString()==savingStatus
        &&stateOf(stillSaving)=="saved"
        &&stillSaving.getProperty("masterRecordPath",{}).toString()==longPath,
        "duplicate starts during active save preserve save state and status");
    const auto longSettled=waitSave(static_cast<juce::int64>(longSaveReply.getProperty("saveId",0)));
    masterCheck(static_cast<int>(longSettled.getProperty("masterRecordSaveOutcome",0))==2
        &&longSaveTarget.existsAsFile(),
        "admitted long save completes after rejected duplicate starts");
    // Prepare/reconfigure during an active chunked save is routed to the message
    // owner: the save is cancelled safely, no destination publishes, and the
    // completed local take remains intact.
    const auto prepareCancelTarget=root.getChildFile("prepare-cancel.wav");
    auto prepareSaveReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","save");
        object.setProperty("output",prepareCancelTarget.getFullPathName());
    });
    masterCheck(static_cast<bool>(prepareSaveReply.getProperty("ok",{}))
        &&static_cast<bool>(prepareSaveReply.getProperty("saveBusy",false)),
        "prepare-cancel multi-chunk save is admitted");
    const auto chunked=snapshot();
    masterCheck(static_cast<bool>(chunked.getProperty("masterRecordSaveBusy",false)),
        "prepare-cancel save remains active after one chunk");
    std::thread prepareWorker([&]{
        p->prepareToPlay(48000,block);
    });
    prepareWorker.join();
    const auto afterPrepare=snapshot();
    masterCheck(static_cast<int>(afterPrepare.getProperty("masterRecordSaveOutcome",0))==4
        &&!static_cast<bool>(afterPrepare.getProperty("masterRecordSaveBusy",true))
        &&afterPrepare.getProperty("masterRecordExportPath",{}).toString().isEmpty()
        &&!prepareCancelTarget.existsAsFile()
        &&afterPrepare.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("audio configuration changed")
        &&afterPrepare.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("kept in local storage"),
        "prepare during chunked save cancels save on the message owner and publishes no destination");
    masterCheck(stateOf(afterPrepare)=="saved"
        &&afterPrepare.getProperty("masterRecordPath",{}).toString()==longPath
        &&juce::File(longPath).existsAsFile()
        &&static_cast<bool>(afterPrepare.getProperty("masterRecordLocalFinalized",false)),
        "prepare during save preserves completed local take metadata and files");
    for(int n=0;n<2048;n+=block){audio.clear();p->processBlock(audio,midi);midi.clear();}
    const auto playable=snapshot();
    masterCheck(stateOf(playable)=="saved"&&juce::File(longPath).existsAsFile(),
        "recorded local take remains available after prepare recovery");
    // Direct export overwrite: read-only destinations are fully replaced with
    // exact bytes and leave no temporary or backup files; an injected backup
    // deletion failure still publishes the exact set while reporting recovery.
    {
        auto directTake=[&](const juce::File& target){
            auto reply=call([&](juce::DynamicObject& object){
                object.setProperty("operation","masterRecord");
                object.setProperty("action","start");
                object.setProperty("output",target.getFullPathName());
                object.setProperty("overwrite",true);
                object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            });
            masterCheck(static_cast<bool>(reply.getProperty("ok",{})),
                reply.getProperty("error",{}).toString().toRawUTF8());
            waitState("recording","direct overwrite take records",true);
            recordFrames(block*2,true);
            return stopTake();
        };
        const auto directDir=root.getChildFile("direct-overwrite");
        masterCheck(directDir.createDirectory().wasOk(),"direct overwrite directory");
        const auto plainTarget=directDir.getChildFile("plain.wav");
        const auto plainDry=directDir.getChildFile("plain.input0-dry.wav");
        const auto plainWet=directDir.getChildFile("plain.input0-wet.wav");
        const auto plainSaved=directTake(plainTarget);
        masterCheck(stateOf(plainSaved)=="saved"&&plainTarget.existsAsFile()
            &&plainDry.existsAsFile()&&plainWet.existsAsFile(),
            "plain direct export publishes complete set");
        const auto plainMasterBytes=readMasterFile(plainTarget);
        const auto plainDryBytes=readMasterFile(plainDry);
        const auto plainWetBytes=readMasterFile(plainWet);
        masterCheck(plainMasterBytes.size()>44&&plainDryBytes.size()>44&&plainWetBytes.size()>44,
            "plain direct export publishes nonempty WAV files");
        const auto roDir=root.getChildFile("direct-readonly");
        masterCheck(roDir.createDirectory().wasOk(),"direct readonly directory");
        const auto roTarget=roDir.getChildFile("direct-ro.wav");
        const auto roDry=roDir.getChildFile("direct-ro.input0-dry.wav");
        const auto roWet=roDir.getChildFile("direct-ro.input0-wet.wav");
        masterCheck(roTarget.replaceWithText("old-direct-master")
            &&roDry.replaceWithText("old-direct-dry")&&roWet.replaceWithText("old-direct-wet")
            &&roTarget.setReadOnly(true)&&roDry.setReadOnly(true)&&roWet.setReadOnly(true),
            "direct readonly overwrite fixtures");
        const auto roSaved=directTake(roTarget);
        const auto roStatus=roSaved.getProperty("masterRecordStatus",{}).toString();
        masterCheck(stateOf(roSaved)=="saved"&&roStatus.containsIgnoreCase("saved")
            &&!roStatus.containsIgnoreCase("cleanup recovery"),
            "direct readonly overwrite saved cleanly");
        masterCheck(readMasterFile(roTarget)==plainMasterBytes
            &&readMasterFile(roDry)==plainDryBytes&&readMasterFile(roWet)==plainWetBytes,
            "direct readonly overwrite publishes exact take and stems");
        masterCheck(roDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty()
            &&roDir.findChildFiles(juce::File::findFiles,false,"*aion-backup*").isEmpty()
            &&roDir.getNumberOfChildFiles(juce::File::findFiles)==3,
            "direct readonly overwrite leaves only exact published files");
        const auto failDir=root.getChildFile("direct-cleanup-failure");
        masterCheck(failDir.createDirectory().wasOk(),"direct backup cleanup directory");
        const auto failTarget=failDir.getChildFile("direct-fail.wav");
        const auto failDry=failDir.getChildFile("direct-fail.input0-dry.wav");
        const auto failWet=failDir.getChildFile("direct-fail.input0-wet.wav");
        masterCheck(failTarget.replaceWithText("old-direct-master")
            &&failDry.replaceWithText("old-direct-dry")&&failWet.replaceWithText("old-direct-wet"),
            "direct backup cleanup fixtures");
        p->injectMasterRecordFailureForTest(13);
        const auto failSaved=directTake(failTarget);
        const auto failStatus=failSaved.getProperty("masterRecordStatus",{}).toString();
        const auto failLeftovers=failDir.findChildFiles(
            juce::File::findFiles,false,"*aion-backup*");
        masterCheck(stateOf(failSaved)=="saved"
            &&failStatus.containsIgnoreCase("cleanup recovery")
            &&failStatus.containsIgnoreCase("backup")
            &&failLeftovers.size()==1&&failStatus.contains(failLeftovers[0].getFileName()),
            "direct export backup cleanup failure reports explicit recovery status naming backup");
        masterCheck(readMasterFile(failTarget)==plainMasterBytes
            &&readMasterFile(failDry)==plainDryBytes&&readMasterFile(failWet)==plainWetBytes,
            "direct export backup cleanup failure keeps exact published take and stems");
        if(failLeftovers.size()==1){
            masterCheck(failLeftovers[0].loadFileAsString()=="old-direct-master",
                "direct export backup cleanup leaves injected staged backup");
            masterCheck(failLeftovers[0].deleteFile()
                &&failDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty()
                &&failDir.getNumberOfChildFiles(juce::File::findFiles)==3,
                "direct export backup cleanup fixture cleanup");
        }
    }
    p->setMasterRecordDestinationForTest({});
    p->setMasterRecordLocalStorageForTest({});
    p.reset();
    masterCheck(root.deleteRecursively(),"master repair temp cleanup");
    std::cout<<"PASS: RECORD MASTER repair at "<<block<<" frames: duplicate/stale starts preserve active state/status, "
        "completed take survives cancelled/failed starts and saves, chooser full-set overwrite, stale export/outcome clear, "
        "prepare-during-save message-owned cancellation\n";
}
int masterRecordProcessorTests(int block){
    const auto mixerResult=inputMixerProcessorTests(block);
    if(mixerResult)return mixerResult;
    using namespace aion;
    masterCheck(block==64||block==128,"master block");
    // R3: the per-take cap is the shorter of 30 minutes and the exact float32
    // WAV frame ceiling. No take-sized allocation is needed to validate it.
    masterCheck(wavFloat32MaxFrames==(std::uint64_t{0xffffffffu}-48u)/8u,"master WAV frame ceiling");
    masterCheck(Engine::masterRecordMaxFramesForRate(44100.0)==79380000ull,"master 44.1k cap");
    masterCheck(Engine::masterRecordMaxFramesForRate(48000.0)==86400000ull,"master 48k cap");
    masterCheck(Engine::masterRecordMaxFramesForRate(96000.0)==172800000ull,"master 96k cap");
    masterCheck(Engine::masterRecordMaxFramesForRate(192000.0)==345600000ull,"master 192k cap");
    masterCheck(Engine::masterRecordMaxFramesForRate(352800.0)==wavFloat32MaxFrames,"master 352.8k WAV cap");
    masterCheck(Engine::masterRecordMaxFramesForRate(384000.0)==wavFloat32MaxFrames,"master 384k WAV cap");
    masterCheck(Engine::masterRecordMaxFramesForRate(384000.0)<static_cast<std::uint64_t>(384000.0*1800.0),
        "master 384k does not inherit the unrepresentable 30-minute frame count");
    masterCheck(Engine::masterRecordMaxFramesForRate(0.0)==0,"master invalid rate cap");
    // Direct MasterRecorder loop-stem ring coverage: the ring uses the same
    // masked frame index as the performed-frame ring across wraparound and
    // cumulative read/write counters from two takes. Stop keeps the final
    // buffered block drainable with stems while clearing active write ownership.
    {
        constexpr std::uint32_t ringFrames=256;
        MasterRecorder recorder;
        recorder.prepare(48000.0,ringFrames,100000);
        const LoopTrackMask maskA=singleLoopTrack(0)|singleLoopTrack(2);
        const unsigned tracksA[2]{0,2};
        const LoopTrackMask maskB=singleLoopTrack(5);
        const unsigned tracksB[1]{5};
        const std::uint64_t tokenA=101,tokenB=102,generation=7;
        auto writeFrames=[&](std::uint64_t valueStart,int count,std::uint64_t frameStart){
            for(int i=0;i<count;++i){
                const auto v=valueStart+static_cast<std::uint64_t>(i);
                const auto base=static_cast<float>(v*1000ULL);
                float loopDryLeft[loopTrackMaskCount],loopDryRight[loopTrackMaskCount],
                    loopWetLeft[loopTrackMaskCount],loopWetRight[loopTrackMaskCount];
                for(unsigned track=0;track<loopTrackMaskCount;++track){
                    const auto trackBase=base+static_cast<float>(track*20);
                    loopDryLeft[track]=trackBase;
                    loopDryRight[track]=trackBase+1.0f;
                    loopWetLeft[track]=trackBase+2.0f;
                    loopWetRight[track]=trackBase+3.0f;
                }
                recorder.write(base+900.0f,-(base+901.0f),base+902.0f,-(base+903.0f),
                    base+904.0f,-(base+905.0f),loopDryLeft,loopDryRight,loopWetLeft,loopWetRight,
                    frameStart+static_cast<std::uint64_t>(i));
            }
        };
        auto drainAndVerify=[&](std::uint64_t valueStart,int count,unsigned trackCount,
                const unsigned* tracks,const char* why){
            std::array<float,128> left{},right{},dryLeft{},dryRight{},wetLeft{},wetRight{};
            std::array<std::array<float,128>,2> loopDryLeft{},loopDryRight{},loopWetLeft{},loopWetRight{};
            std::array<float*,2> loopDryLeftPtr{},loopDryRightPtr{},loopWetLeftPtr{},loopWetRightPtr{};
            for(unsigned slot=0;slot<trackCount;++slot){
                loopDryLeftPtr[slot]=loopDryLeft[slot].data();
                loopDryRightPtr[slot]=loopDryRight[slot].data();
                loopWetLeftPtr[slot]=loopWetLeft[slot].data();
                loopWetRightPtr[slot]=loopWetRight[slot].data();
            }
            unsigned frames=0;
            masterCheck(recorder.drainAll(left.data(),right.data(),dryLeft.data(),dryRight.data(),
                wetLeft.data(),wetRight.data(),loopDryLeftPtr.data(),loopDryRightPtr.data(),
                loopWetLeftPtr.data(),loopWetRightPtr.data(),trackCount,
                static_cast<unsigned>(count),frames),why);
            masterCheck(frames==static_cast<unsigned>(count),why);
            for(int i=0;i<count;++i){
                const auto v=valueStart+static_cast<std::uint64_t>(i);
                const auto base=static_cast<float>(v*1000ULL);
                const auto index=static_cast<std::size_t>(i);
                masterCheck(left[index]==base+900.0f&&right[index]==-(base+901.0f)
                    &&dryLeft[index]==base+902.0f&&dryRight[index]==-(base+903.0f)
                    &&wetLeft[index]==base+904.0f&&wetRight[index]==-(base+905.0f),why);
                for(unsigned slot=0;slot<trackCount;++slot){
                    const auto trackBase=base+static_cast<float>(tracks[slot]*20);
                    masterCheck(loopDryLeft[slot][index]==trackBase
                        &&loopDryRight[slot][index]==trackBase+1.0f
                        &&loopWetLeft[slot][index]==trackBase+2.0f
                        &&loopWetRight[slot][index]==trackBase+3.0f,why);
                }
            }
        };
        auto nextEvent=[&](MasterRecordEventKind expected,std::uint64_t token,const char* why){
            MasterRecordEvent event{};
            masterCheck(recorder.popEvent(event),why);
            masterCheck(event.kind==expected&&event.token==token,why);
            recorder.noteEvent(event);
        };
        masterCheck(recorder.prepareLoopStems(maskA),"direct loop stem take A prepare");
        masterCheck(recorder.enqueueStart(tokenA,generation,maskA),"direct loop stem take A start");
        recorder.applyRequests(0,generation);
        nextEvent(MasterRecordEventKind::started,tokenA,"direct loop stem take A started event");
        masterCheck(recorder.activeLoopStemMask()==maskA,"direct loop stem take A active mask");
        const int totalFrames=static_cast<int>(ringFrames)+5*block;
        std::uint64_t value=0;
        for(int offset=0;offset<totalFrames-block;offset+=block){
            writeFrames(value,block,static_cast<std::uint64_t>(offset));
            drainAndVerify(value,block,2,tracksA,
                "wrapped loop-stem take A aligns exact masked dry/wet stems");
            value+=static_cast<std::uint64_t>(block);
        }
        writeFrames(value,block,static_cast<std::uint64_t>(totalFrames-block));
        masterCheck(recorder.available()==static_cast<std::uint64_t>(block),
            "direct loop stem final block buffered before stop");
        masterCheck(recorder.enqueueStop(tokenA,generation),"direct loop stem take A stop queued");
        recorder.applyRequests(static_cast<std::uint64_t>(totalFrames),generation);
        nextEvent(MasterRecordEventKind::stopped,tokenA,"direct loop stem take A stopped event");
        masterCheck(recorder.activeLoopStemMask()==0,
            "accepted stop clears active loop stem write ownership");
        drainAndVerify(value,block,2,tracksA,
            "final drain after stop preserves exact masked loop stems");
        value+=static_cast<std::uint64_t>(block);
        masterCheck(recorder.available()==0,"direct loop stem take A drains every frame");
        recorder.retireLoopStems(tokenA);
        masterCheck(recorder.prepareLoopStems(maskB),"direct loop stem take B prepare");
        masterCheck(recorder.enqueueStart(tokenB,generation,maskB),"direct loop stem take B start");
        recorder.applyRequests(static_cast<std::uint64_t>(totalFrames),generation);
        nextEvent(MasterRecordEventKind::started,tokenB,"direct loop stem take B started event");
        masterCheck(recorder.activeLoopStemMask()==maskB,"direct loop stem take B active mask");
        writeFrames(value,block,static_cast<std::uint64_t>(totalFrames));
        masterCheck(recorder.enqueueStop(tokenB,generation),"direct loop stem take B stop queued");
        recorder.applyRequests(static_cast<std::uint64_t>(totalFrames+block),generation);
        nextEvent(MasterRecordEventKind::stopped,tokenB,"direct loop stem take B stopped event");
        masterCheck(recorder.activeLoopStemMask()==0,
            "take B stop clears active loop stem write ownership");
        drainAndVerify(value,block,1,tracksB,
            "cumulative take B after wrapped read/write counters uses masked ring index");
        value+=static_cast<std::uint64_t>(block);
        masterCheck(recorder.available()==0,"direct loop stem take B drains every frame");
        recorder.retireLoopStems(tokenB);
    }
    // Direct MasterRecorder drone-stem ring coverage: selected drone mask,
    // isolated per-drone dry/wet fields, masked ring wrap and cumulative take
    // read/write counters (including high stable drone id 19).
    {
        constexpr std::uint32_t ringFrames=256;
        MasterRecorder recorder;
        recorder.prepare(48000.0,ringFrames,100000);
        const DroneStemMask maskA=(DroneStemMask{1}<<0)|(DroneStemMask{1}<<19);
        const unsigned tracksA[2]{0,19};
        const DroneStemMask maskB=DroneStemMask{1}<<3;
        const unsigned tracksB[1]{3};
        const std::uint64_t tokenA=201,tokenB=202,generation=9;
        masterCheck(recorder.prepareDroneStems(0),"zero drone stem mask prepare accepted");
        for(unsigned bit=droneCapacity;bit<droneStemTrackCapacity;++bit){
            const DroneStemMask invalid=DroneStemMask{1}<<bit;
            masterCheck(!recorder.prepareDroneStems(invalid),
                "out-of-inventory drone stem prepare rejected");
            masterCheck(!recorder.prepareDroneStems(invalid|(DroneStemMask{1}<<0)),
                "mixed out-of-inventory drone stem prepare rejected");
            masterCheck(!recorder.enqueueStart(203,generation,0,invalid),
                "out-of-inventory drone stem start rejected");
        }
        masterCheck(recorder.activeDroneStemMask()==0&&recorder.available()==0,
            "rejected drone stem masks leave active and ring state untouched");
        masterCheck(!recorder.enqueueStart(203,generation,0,maskB),
            "rejected drone stem masks stage no ring");
        auto writeFrames=[&](std::uint64_t valueStart,int count,std::uint64_t frameStart){
            for(int i=0;i<count;++i){
                const auto v=valueStart+static_cast<std::uint64_t>(i);
                const auto base=static_cast<float>(v*1000ULL);
                std::array<float,droneStemTrackCapacity> droneDryLeft{},droneDryRight{},
                    droneWetLeft{},droneWetRight{};
                for(unsigned track=0;track<droneStemTrackCapacity;++track){
                    const auto trackBase=base+static_cast<float>(track*17);
                    droneDryLeft[track]=trackBase;
                    droneDryRight[track]=trackBase+1.0f;
                    droneWetLeft[track]=trackBase+2.0f;
                    droneWetRight[track]=trackBase+3.0f;
                }
                recorder.write(base+900.0f,-(base+901.0f),base+902.0f,-(base+903.0f),
                    base+904.0f,-(base+905.0f),
                    static_cast<const float*>(nullptr),static_cast<const float*>(nullptr),
                    static_cast<const float*>(nullptr),static_cast<const float*>(nullptr),
                    droneDryLeft.data(),droneDryRight.data(),
                    droneWetLeft.data(),droneWetRight.data(),
                    frameStart+static_cast<std::uint64_t>(i));
            }
        };
        auto drainAndVerify=[&](std::uint64_t valueStart,int count,unsigned trackCount,
                const unsigned* tracks,const char* why){
            std::array<float,128> left{},right{},dryLeft{},dryRight{},wetLeft{},wetRight{};
            std::array<std::array<float,128>,2> droneDryLeft{},droneDryRight{},
                droneWetLeft{},droneWetRight{};
            std::array<float*,2> droneDryLeftPtr{},droneDryRightPtr{},
                droneWetLeftPtr{},droneWetRightPtr{};
            for(unsigned slot=0;slot<trackCount;++slot){
                droneDryLeftPtr[slot]=droneDryLeft[slot].data();
                droneDryRightPtr[slot]=droneDryRight[slot].data();
                droneWetLeftPtr[slot]=droneWetLeft[slot].data();
                droneWetRightPtr[slot]=droneWetRight[slot].data();
            }
            unsigned frames=0;
            masterCheck(recorder.drainAllWithDroneStems(left.data(),right.data(),
                dryLeft.data(),dryRight.data(),wetLeft.data(),wetRight.data(),
                nullptr,nullptr,nullptr,nullptr,0,
                droneDryLeftPtr.data(),droneDryRightPtr.data(),
                droneWetLeftPtr.data(),droneWetRightPtr.data(),trackCount,
                static_cast<unsigned>(count),frames),why);
            masterCheck(frames==static_cast<unsigned>(count),why);
            for(int i=0;i<count;++i){
                const auto v=valueStart+static_cast<std::uint64_t>(i);
                const auto base=static_cast<float>(v*1000ULL);
                const auto index=static_cast<std::size_t>(i);
                masterCheck(left[index]==base+900.0f&&right[index]==-(base+901.0f)
                    &&dryLeft[index]==base+902.0f&&dryRight[index]==-(base+903.0f)
                    &&wetLeft[index]==base+904.0f&&wetRight[index]==-(base+905.0f),why);
                for(unsigned slot=0;slot<trackCount;++slot){
                    const auto trackBase=base+static_cast<float>(tracks[slot]*17);
                    masterCheck(droneDryLeft[slot][index]==trackBase
                        &&droneDryRight[slot][index]==trackBase+1.0f
                        &&droneWetLeft[slot][index]==trackBase+2.0f
                        &&droneWetRight[slot][index]==trackBase+3.0f,why);
                }
            }
        };
        auto nextEvent=[&](MasterRecordEventKind expected,std::uint64_t token,const char* why){
            MasterRecordEvent event{};
            masterCheck(recorder.popEvent(event),why);
            masterCheck(event.kind==expected&&event.token==token,why);
            recorder.noteEvent(event);
        };
        masterCheck(recorder.prepareDroneStems(maskA),"direct drone stem take A prepare");
        masterCheck(recorder.enqueueStart(tokenA,generation,0,maskA),"direct drone stem take A start");
        recorder.applyRequests(0,generation);
        nextEvent(MasterRecordEventKind::started,tokenA,"direct drone stem take A started event");
        masterCheck(recorder.activeDroneStemMask()==maskA,"direct drone stem take A active mask");
        const int totalFrames=static_cast<int>(ringFrames)+5*block;
        std::uint64_t value=0;
        for(int offset=0;offset<totalFrames-block;offset+=block){
            writeFrames(value,block,static_cast<std::uint64_t>(offset));
            drainAndVerify(value,block,2,tracksA,
                "wrapped drone-stem take A aligns exact masked dry/wet stems");
            value+=static_cast<std::uint64_t>(block);
        }
        writeFrames(value,block,static_cast<std::uint64_t>(totalFrames-block));
        masterCheck(recorder.enqueueStop(tokenA,generation),"direct drone stem take A stop queued");
        recorder.applyRequests(static_cast<std::uint64_t>(totalFrames),generation);
        nextEvent(MasterRecordEventKind::stopped,tokenA,"direct drone stem take A stopped event");
        masterCheck(recorder.activeDroneStemMask()==0,
            "accepted stop clears active drone stem write ownership");
        drainAndVerify(value,block,2,tracksA,
            "final drain after stop preserves exact masked drone stems");
        value+=static_cast<std::uint64_t>(block);
        masterCheck(recorder.available()==0,"direct drone stem take A drains every frame");
        recorder.retireDroneStems(tokenA);
        masterCheck(recorder.prepareDroneStems(maskB),"direct drone stem take B prepare");
        masterCheck(!recorder.prepareDroneStems(DroneStemMask{1}<<20),
            "invalid drone stem prepare leaves staged valid ring unchanged");
        masterCheck(!recorder.enqueueStart(203,generation,0,DroneStemMask{1}<<20),
            "invalid drone stem start rejected while valid ring staged");
        masterCheck(recorder.enqueueStart(tokenB,generation,0,maskB),
            "valid staged drone stem ring remains startable after invalid requests");
        recorder.applyRequests(static_cast<std::uint64_t>(totalFrames),generation);
        nextEvent(MasterRecordEventKind::started,tokenB,"direct drone stem take B started event");
        masterCheck(recorder.activeDroneStemMask()==maskB,"direct drone stem take B active mask");
        writeFrames(value,block,static_cast<std::uint64_t>(totalFrames));
        masterCheck(recorder.enqueueStop(tokenB,generation),"direct drone stem take B stop queued");
        recorder.applyRequests(static_cast<std::uint64_t>(totalFrames+block),generation);
        nextEvent(MasterRecordEventKind::stopped,tokenB,"direct drone stem take B stopped event");
        drainAndVerify(value,block,1,tracksB,
            "cumulative drone take B after wrapped counters uses masked ring index");
        value+=static_cast<std::uint64_t>(block);
        masterCheck(recorder.available()==0,"direct drone stem take B drains every frame");
        recorder.retireDroneStems(tokenB);
    }
    // Public Engine master-record admission rejects out-of-inventory drone
    // masks before staging or queueing, while valid masks remain accepted.
    {
        auto e=std::make_unique<Engine>();
        e->prepare(48000,4096);
        const auto token=e->generation();
        for(unsigned bit=droneCapacity;bit<droneStemTrackCapacity;++bit){
            const DroneStemMask invalid=DroneStemMask{1}<<bit;
            masterCheck(!e->prepareMasterRecordDroneStems(invalid),
                "engine prepare rejects out-of-inventory drone stem mask");
            masterCheck(!e->prepareMasterRecordDroneStems(invalid|(DroneStemMask{1}<<0)),
                "engine prepare rejects mixed out-of-inventory drone stem mask");
        }
        masterCheck(!e->startMasterRecord(token,0,DroneStemMask{1}<<20),
            "engine start rejects out-of-inventory drone stem mask");
        masterCheck(!e->startMasterRecord(token,0,DroneStemMask{1}<<31),
            "engine start rejects high out-of-inventory drone stem mask");
        masterCheck(e->prepareMasterRecordDroneStems(DroneStemMask{1}<<3),
            "engine accepts valid in-inventory drone stem mask");
        masterCheck(!e->startMasterRecord(token,0,DroneStemMask{1}<<20),
            "engine invalid start leaves valid staged ring untouched");
        masterCheck(!e->startMasterRecord(token,0,(DroneStemMask{1}<<3)|(DroneStemMask{1}<<20)),
            "engine start rejects mixed out-of-inventory drone mask");
        masterCheck(e->startMasterRecord(token,0,DroneStemMask{1}<<3),
            "engine valid staged drone stem mask still starts");
        const DroneStemMask combined=(DroneStemMask{1}<<0)|(DroneStemMask{1}<<19);
        masterCheck(e->prepareMasterRecordDroneStems(combined),
            "engine accepts combined valid drone stem mask");
        masterCheck(e->startMasterRecord(token+1,0,combined),
            "engine combined valid drone stem mask starts");
        masterCheck(e->startMasterRecord(token+2,0,0),
            "engine accepts zero drone stem mask when no ring staged");
    }
    // Direct MasterRecorder sampler-stem ring coverage: selected bounded mask,
    // isolated per-sampler fields, ring wrap and cumulative take counters.
    {
        constexpr std::uint32_t ringFrames=256;
        MasterRecorder recorder;
        recorder.prepare(48000.0,ringFrames,100000);
        const SamplerStemMask maskA=(SamplerStemMask{1}<<0)|(SamplerStemMask{1}<<9);
        const unsigned tracksA[2]{0,9};
        const SamplerStemMask maskB=SamplerStemMask{1}<<3;
        const unsigned tracksB[1]{3};
        const std::uint64_t tokenA=301,tokenB=302,generation=11;
        masterCheck(recorder.prepareSamplerStems(0),"zero sampler stem mask prepare accepted");
        for(unsigned bit=samplerCapacity;bit<samplerStemTrackCapacity;++bit){
            const SamplerStemMask invalid=SamplerStemMask{1}<<bit;
            masterCheck(!recorder.prepareSamplerStems(invalid),
                "out-of-inventory sampler stem prepare rejected");
            masterCheck(!recorder.prepareSamplerStems(invalid|(SamplerStemMask{1}<<0)),
                "mixed out-of-inventory sampler stem prepare rejected");
            masterCheck(!recorder.enqueueStart(303,generation,0,0,invalid),
                "out-of-inventory sampler stem start rejected");
        }
        masterCheck(recorder.activeSamplerStemMask()==0&&recorder.available()==0,
            "rejected sampler stem masks leave active and ring state untouched");
        masterCheck(!recorder.enqueueStart(303,generation,0,0,maskB),
            "rejected sampler stem masks stage no ring");
        auto writeFrames=[&](std::uint64_t valueStart,int count,std::uint64_t frameStart){
            for(int i=0;i<count;++i){
                const auto v=valueStart+static_cast<std::uint64_t>(i);
                const auto base=static_cast<float>(v*1000ULL);
                std::array<float,samplerStemTrackCapacity> samplerDryLeft{},samplerDryRight{},
                    samplerWetLeft{},samplerWetRight{};
                for(unsigned track=0;track<samplerStemTrackCapacity;++track){
                    const auto trackBase=base+static_cast<float>(track*13);
                    samplerDryLeft[track]=trackBase;
                    samplerDryRight[track]=trackBase+1.0f;
                    samplerWetLeft[track]=trackBase+2.0f;
                    samplerWetRight[track]=trackBase+3.0f;
                }
                recorder.write(base+900.0f,-(base+901.0f),base+902.0f,-(base+903.0f),
                    base+904.0f,-(base+905.0f),
                    static_cast<const float*>(nullptr),static_cast<const float*>(nullptr),
                    static_cast<const float*>(nullptr),static_cast<const float*>(nullptr),
                    static_cast<const float*>(nullptr),static_cast<const float*>(nullptr),
                    static_cast<const float*>(nullptr),static_cast<const float*>(nullptr),
                    samplerDryLeft.data(),samplerDryRight.data(),
                    samplerWetLeft.data(),samplerWetRight.data(),
                    frameStart+static_cast<std::uint64_t>(i));
            }
        };
        auto drainAndVerify=[&](std::uint64_t valueStart,int count,unsigned trackCount,
                const unsigned* tracks,const char* why){
            std::array<float,128> left{},right{},dryLeft{},dryRight{},wetLeft{},wetRight{};
            std::array<std::array<float,128>,2> samplerDryLeft{},samplerDryRight{},
                samplerWetLeft{},samplerWetRight{};
            std::array<float*,2> samplerDryLeftPtr{},samplerDryRightPtr{},
                samplerWetLeftPtr{},samplerWetRightPtr{};
            for(unsigned slot=0;slot<trackCount;++slot){
                samplerDryLeftPtr[slot]=samplerDryLeft[slot].data();
                samplerDryRightPtr[slot]=samplerDryRight[slot].data();
                samplerWetLeftPtr[slot]=samplerWetLeft[slot].data();
                samplerWetRightPtr[slot]=samplerWetRight[slot].data();
            }
            unsigned frames=0;
            masterCheck(recorder.drainAllWithDroneAndSamplerStems(left.data(),right.data(),
                dryLeft.data(),dryRight.data(),wetLeft.data(),wetRight.data(),
                nullptr,nullptr,nullptr,nullptr,0,
                nullptr,nullptr,nullptr,nullptr,0,
                samplerDryLeftPtr.data(),samplerDryRightPtr.data(),
                samplerWetLeftPtr.data(),samplerWetRightPtr.data(),trackCount,
                static_cast<unsigned>(count),frames),why);
            masterCheck(frames==static_cast<unsigned>(count),why);
            for(int i=0;i<count;++i){
                const auto v=valueStart+static_cast<std::uint64_t>(i);
                const auto base=static_cast<float>(v*1000ULL);
                const auto index=static_cast<std::size_t>(i);
                masterCheck(left[index]==base+900.0f&&right[index]==-(base+901.0f)
                    &&dryLeft[index]==base+902.0f&&dryRight[index]==-(base+903.0f)
                    &&wetLeft[index]==base+904.0f&&wetRight[index]==-(base+905.0f),why);
                for(unsigned slot=0;slot<trackCount;++slot){
                    const auto trackBase=base+static_cast<float>(tracks[slot]*13);
                    masterCheck(samplerDryLeft[slot][index]==trackBase
                        &&samplerDryRight[slot][index]==trackBase+1.0f
                        &&samplerWetLeft[slot][index]==trackBase+2.0f
                        &&samplerWetRight[slot][index]==trackBase+3.0f,why);
                }
            }
        };
        auto nextEvent=[&](MasterRecordEventKind expected,std::uint64_t token,const char* why){
            MasterRecordEvent event{};
            masterCheck(recorder.popEvent(event),why);
            masterCheck(event.kind==expected&&event.token==token,why);
            recorder.noteEvent(event);
        };
        masterCheck(recorder.prepareSamplerStems(maskA),"direct sampler stem take A prepare");
        masterCheck(recorder.enqueueStart(tokenA,generation,0,0,maskA),"direct sampler stem take A start");
        recorder.applyRequests(0,generation);
        nextEvent(MasterRecordEventKind::started,tokenA,"direct sampler stem take A started event");
        masterCheck(recorder.activeSamplerStemMask()==maskA,"direct sampler stem take A active mask");
        const int totalFrames=static_cast<int>(ringFrames)+5*block;
        std::uint64_t value=0;
        for(int offset=0;offset<totalFrames-block;offset+=block){
            writeFrames(value,block,static_cast<std::uint64_t>(offset));
            drainAndVerify(value,block,2,tracksA,
                "wrapped sampler-stem take A aligns exact masked dry/wet stems");
            value+=static_cast<std::uint64_t>(block);
        }
        writeFrames(value,block,static_cast<std::uint64_t>(totalFrames-block));
        masterCheck(recorder.enqueueStop(tokenA,generation),"direct sampler stem take A stop queued");
        recorder.applyRequests(static_cast<std::uint64_t>(totalFrames),generation);
        nextEvent(MasterRecordEventKind::stopped,tokenA,"direct sampler stem take A stopped event");
        masterCheck(recorder.activeSamplerStemMask()==0,
            "accepted stop clears active sampler stem write ownership");
        drainAndVerify(value,block,2,tracksA,
            "final drain after stop preserves exact masked sampler stems");
        value+=static_cast<std::uint64_t>(block);
        masterCheck(recorder.available()==0,"direct sampler stem take A drains every frame");
        recorder.retireSamplerStems(tokenA);
        masterCheck(recorder.prepareSamplerStems(maskB),"direct sampler stem take B prepare");
        masterCheck(!recorder.prepareSamplerStems(SamplerStemMask{1}<<10),
            "invalid sampler stem prepare leaves staged valid ring unchanged");
        masterCheck(!recorder.enqueueStart(303,generation,0,0,SamplerStemMask{1}<<10),
            "invalid sampler stem start rejected while valid ring staged");
        masterCheck(recorder.enqueueStart(tokenB,generation,0,0,maskB),
            "valid staged sampler stem ring remains startable after invalid requests");
        recorder.applyRequests(static_cast<std::uint64_t>(totalFrames),generation);
        nextEvent(MasterRecordEventKind::started,tokenB,"direct sampler stem take B started event");
        masterCheck(recorder.activeSamplerStemMask()==maskB,"direct sampler stem take B active mask");
        writeFrames(value,block,static_cast<std::uint64_t>(totalFrames));
        masterCheck(recorder.enqueueStop(tokenB,generation),"direct sampler stem take B stop queued");
        recorder.applyRequests(static_cast<std::uint64_t>(totalFrames+block),generation);
        nextEvent(MasterRecordEventKind::stopped,tokenB,"direct sampler stem take B stopped event");
        drainAndVerify(value,block,1,tracksB,
            "cumulative sampler take B after wrapped counters uses masked ring index");
        value+=static_cast<std::uint64_t>(block);
        masterCheck(recorder.available()==0,"direct sampler stem take B drains every frame");
        recorder.retireSamplerStems(tokenB);
    }
    // Public Engine master-record admission rejects out-of-inventory sampler
    // masks before staging or queueing, while valid masks remain accepted.
    {
        auto e=std::make_unique<Engine>();
        e->prepare(48000,4096);
        const auto token=e->generation();
        masterCheck(e->prepareMasterRecordSamplerStems(0),"engine zero sampler mask prepare accepted");
        for(unsigned bit=samplerCapacity;bit<samplerStemTrackCapacity;++bit){
            const SamplerStemMask invalid=SamplerStemMask{1}<<bit;
            masterCheck(!e->prepareMasterRecordSamplerStems(invalid),
                "engine prepare rejects out-of-inventory sampler stem mask");
            masterCheck(!e->prepareMasterRecordSamplerStems(invalid|(SamplerStemMask{1}<<0)),
                "engine prepare rejects mixed out-of-inventory sampler stem mask");
        }
        masterCheck(!e->startMasterRecord(token,0,0,SamplerStemMask{1}<<10),
            "engine start rejects out-of-inventory sampler stem mask");
        masterCheck(!e->startMasterRecord(token,0,0,SamplerStemMask{1}<<31),
            "engine start rejects high out-of-inventory sampler stem mask");
        masterCheck(e->prepareMasterRecordSamplerStems(SamplerStemMask{1}<<3),
            "engine accepts valid in-inventory sampler stem mask");
        masterCheck(!e->startMasterRecord(token,0,0,SamplerStemMask{1}<<10),
            "engine invalid start leaves valid staged ring untouched");
        masterCheck(!e->startMasterRecord(token,0,0,(SamplerStemMask{1}<<3)|(SamplerStemMask{1}<<10)),
            "engine start rejects mixed out-of-inventory sampler stem mask");
        masterCheck(e->startMasterRecord(token,0,0,SamplerStemMask{1}<<3),
            "engine valid staged sampler stem mask still starts");
        const SamplerStemMask combined=(SamplerStemMask{1}<<0)|(SamplerStemMask{1}<<9);
        masterCheck(e->prepareMasterRecordSamplerStems(combined),
            "engine accepts combined valid sampler stem mask");
        masterCheck(e->startMasterRecord(token+1,0,0,combined),
            "engine combined valid sampler stem mask starts");
        masterCheck(e->startMasterRecord(token+2,0,0,0),
            "engine accepts zero sampler stem mask when no ring staged");
    }
    MasterRecorder bounded;
    bounded.prepare(384000.0,4096,Engine::masterRecordMaxFramesForRate(384000.0));
    masterCheck(bounded.maxFrames()==wavFloat32MaxFrames,"master recorder keeps the rate-aware WAV cap");
    bounded.prepare(48000.0,4096,Engine::masterRecordMaxFramesForRate(48000.0));
    masterCheck(bounded.maxFrames()==86400000ull,"master recorder keeps the 48k time cap");
    const auto rateRoot=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-master-rate-"+juce::Uuid().toString());
    masterCheck(rateRoot.createDirectory().wasOk(),"master rate temp directory");
    const auto rateFile=rateRoot.getChildFile("master-384k-format.wav");
    {
        WavFloat32StreamWriter writer;
        masterCheck(writer.open(rateFile.getFullPathName().toStdString(),384000.0),
            "master WAV writer opens at 384 kHz");
        const float left[2]{0.25f,-0.5f},right[2]{-0.125f,1.5f};
        masterCheck(writer.append(left,right,2),"master WAV writer appends at 384 kHz");
        masterCheck(writer.finalize(),"master WAV writer finalizes at 384 kHz");
    }
    const auto rateBytes=readMasterFile(rateFile);
    WavData rateDecoded;
    masterCheck(decodeWavProjectFloat32(std::span<const std::uint8_t>(rateBytes.data(),rateBytes.size()),
        384000.0,2,rateDecoded)==WavDecodeStatus::ok,"master 384 kHz WAV decodes as float32");
    masterCheck(rateDecoded.left==std::vector<float>({0.25f,-0.5f}),"master 384 kHz exact left bits");
    masterCheck(rateDecoded.right==std::vector<float>({-0.125f,1.5f}),"master 384 kHz exact right bits");
    rateRoot.deleteRecursively();
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-master-record-"+juce::Uuid().toString());
    masterCheck(root.createDirectory().wasOk(),"master temp directory");
    auto cleanup=[&]{root.deleteRecursively();};
    auto p=std::make_unique<AionProcessor>();
    p->setPlayConfigDetails(2,2,48000,block);
    p->prepareToPlay(48000,block);
    juce::AudioBuffer<float> audio(2,block);
    juce::AudioBuffer<float> flush(2,0);
    juce::MidiBuffer midi;
    auto pump=[&]{
        audio.clear();
        p->processBlock(audio,midi);
        midi.clear();
    };
    auto snapshot=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto call=[&](const std::function<void(juce::DynamicObject&)>& build){
        auto* object=new juce::DynamicObject();
        juce::var value(object);
        build(*object);
        return p->request({value});
    };
    auto setParameter=[&](const char* id,double value){
        auto reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","setParameter");
            object.setProperty("id",id);
            object.setProperty("value",value);
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master parameter");
    };
    auto stateOf=[&](const juce::var& value){return value.getProperty("masterRecordState",{}).toString();};
    auto waitState=[&](const char* wanted,const char* why,bool audioFlush=false){
        juce::var observed;
        for(unsigned n=0;n<20000;++n){
            if(audioFlush){p->processBlock(flush,midi);midi.clear();}
            observed=snapshot();
            const auto state=stateOf(observed);
            if(state==wanted)return observed;
            if(state=="failed"&&juce::String(wanted)!="failed")
                masterCheck(false,(juce::String(why)+": ").toRawUTF8());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(false,why);
        return observed;
    };
    setParameter("inputMonitor",1.0);
    setParameter("masterGain",1.0);
    for(int n=0;n<2048;n+=block)pump();
    // Direct path: explicit destination, sample-accurate start/stop and a
    // finalized unmastered float32 file containing the performed input+loop mix.
    const auto first=root.getChildFile("master-first.wav");
    auto reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",first.getFullPathName());
        object.setProperty("generation",static_cast<int>(p->request({juce::JSON::parse(R"({"operation":"snapshot"})")}).getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),reply.getProperty("error",{}).toString().toRawUTF8());
    waitState("recording","master reaches recording",true);
    constexpr int blocks=2;
    for(int n=0;n<blocks*block;n+=block){
        for(int i=0;i<block;++i){
            const auto index=static_cast<float>(n+i);
            audio.setSample(0,i,0.1f+0.001f*index);
            audio.setSample(1,i,-0.2f-0.001f*index);
        }
        p->processBlock(audio,midi);
        midi.clear();
    }
    reply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","stop");
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),reply.getProperty("error",{}).toString().toRawUTF8());
    p->processBlock(flush,midi);midi.clear(); // Apply the queued stop at the next sample boundary.
    auto saved=waitState("saved","master finalizes");
    masterCheck(first.existsAsFile(),"master destination published only after finalize");
    masterCheck(static_cast<juce::int64>(saved.getProperty("masterRecordFrames",0))==blocks*block,"master exact frame count");
    masterCheck(saved.getProperty("masterRecordPath",{}).toString()==first.getFullPathName(),"master path identity");
    const auto bytes=readMasterFile(first);
    WavData decoded;
    const auto decodeStatus=decodeWavProjectFloat32(std::span<const std::uint8_t>(bytes.data(),bytes.size()),
        48000,static_cast<std::uint32_t>(blocks*block),decoded);
    masterCheck(decodeStatus==WavDecodeStatus::ok,"master WAV decodes as float32");
    masterCheck(decoded.channels==2&&decoded.left.size()==static_cast<std::size_t>(blocks*block),"master stereo length");
    for(int i=0;i<blocks*block;++i){
        const auto index=static_cast<float>(i);
        masterCheck(decoded.left[static_cast<std::size_t>(i)]==0.1f+0.001f*index,"master exact left performed mix");
        masterCheck(decoded.right[static_cast<std::size_t>(i)]==-0.2f-0.001f*index,"master exact right performed mix");
    }
    // EXP INPUT: every master take writes sample-aligned InputId 0 DRY/WET stems
    // beside the master destination. DRY is after source/channel select and
    // before trim/FX/fader/pan/mute/solo/monitor; WET is trim * DRY here (empty
    // FX slot). Mute/solo/unmonitored input still produce full-length stems.
    {
        const auto stemMixer=call([&](juce::DynamicObject& object){
            object.setProperty("operation","mixer");
            object.setProperty("action","set");
            object.setProperty("inputId",0);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            object.setProperty("sourceMode","mono-left");
            object.setProperty("trim",0.5);
            object.setProperty("fader",0.25);
            object.setProperty("pan",0.0);
            object.setProperty("mute",true);
            object.setProperty("solo",true);
        });
        masterCheck(static_cast<bool>(stemMixer.getProperty("ok",{})),"stem mixer config accepted");
        const auto stemMonitor=call([&](juce::DynamicObject& object){
            object.setProperty("operation","mixer");
            object.setProperty("action","monitor");
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            object.setProperty("monitorLevel",0.1);
        });
        masterCheck(static_cast<bool>(stemMonitor.getProperty("ok",{})),"stem monitor config accepted");
        setParameter("inputMonitor",0.0);
        for(int n=0;n<2048;n+=block)pump();
        const auto stemTarget=root.getChildFile("master-stems.wav");
        const auto dryFile=root.getChildFile("master-stems.input0-dry.wav");
        const auto wetFile=root.getChildFile("master-stems.input0-wet.wav");
        reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","start");
            object.setProperty("output",stemTarget.getFullPathName());
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),reply.getProperty("error",{}).toString().toRawUTF8());
        waitState("recording","stem take records",true);
        const auto stemsActive=snapshot();
        auto* activeStems=stemsActive.getProperty("masterRecordStems",{}).getArray();
        masterCheck(activeStems&&activeStems->size()==2,"stem snapshot exposes two entries");
        const auto activeDry=(*activeStems)[0],activeWet=(*activeStems)[1];
        masterCheck(static_cast<int>(activeDry.getProperty("inputId",-1))==0
            &&activeDry.getProperty("tap",{}).toString()=="dry"
            &&static_cast<juce::File>(activeDry.getProperty("path",{}).toString())==dryFile,
            "dry stem stable identity and derived path");
        masterCheck(static_cast<int>(activeWet.getProperty("inputId",-1))==0
            &&activeWet.getProperty("tap",{}).toString()=="wet"
            &&static_cast<juce::File>(activeWet.getProperty("path",{}).toString())==wetFile,
            "wet stem stable identity and derived path");
        const int stemFrames=blocks*block;
        std::vector<float> sourceLeft(static_cast<std::size_t>(stemFrames));
        for(int n=0;n<stemFrames;n+=block){
            for(int i=0;i<block;++i){
                const auto index=static_cast<float>(n+i);
                sourceLeft[static_cast<std::size_t>(n+i)]=0.4f+0.001f*index;
                audio.setSample(0,i,sourceLeft[static_cast<std::size_t>(n+i)]);
                audio.setSample(1,i,-0.2f-0.001f*index);
            }
            p->processBlock(audio,midi);midi.clear();
        }
        reply=call([](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","stop");
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"stem take stops");
        p->processBlock(flush,midi);midi.clear();
        const auto stemsSaved=waitState("saved","stem take finalizes");
        masterCheck(stemTarget.existsAsFile()&&dryFile.existsAsFile()&&wetFile.existsAsFile(),
            "master and both input stems publish together");
        auto* savedStems=stemsSaved.getProperty("masterRecordStems",{}).getArray();
        masterCheck(savedStems&&savedStems->size()==2
            &&static_cast<juce::File>((*savedStems)[0].getProperty("path",{}).toString())==dryFile
            &&static_cast<juce::File>((*savedStems)[1].getProperty("path",{}).toString())==wetFile,
            "saved snapshot retains stem paths");
        const auto decodeStem=[&](const juce::File& file,const char* why,int expectedFrames){
            const auto bytes=readMasterFile(file);
            WavData decoded;
            masterCheck(decodeWavProjectFloat32(std::span<const std::uint8_t>(bytes.data(),bytes.size()),
                48000,static_cast<std::uint32_t>(expectedFrames),decoded)==WavDecodeStatus::ok,why);
            masterCheck(decoded.channels==2&&decoded.left.size()==static_cast<std::size_t>(expectedFrames)
                &&decoded.right.size()==static_cast<std::size_t>(expectedFrames),why);
            return decoded;
        };
        const auto masterDecoded=decodeStem(stemTarget,"stem master WAV decodes",stemFrames);
        const auto dryDecoded=decodeStem(dryFile,"dry stem WAV decodes",stemFrames);
        const auto wetDecoded=decodeStem(wetFile,"wet stem WAV decodes",stemFrames);
        for(int i=0;i<stemFrames;++i){
            const auto index=static_cast<std::size_t>(i);
            const auto dry=sourceLeft[index];
            masterCheck(masterDecoded.left[index]==0.0f&&masterDecoded.right[index]==0.0f,
                "muted input leaves master stem silent");
            masterCheck(dryDecoded.left[index]==dry&&dryDecoded.right[index]==dry,
                "dry stem is mono-left source before trim/fader/pan/mute/solo/monitor");
            masterCheck(wetDecoded.left[index]==dry*0.5f&&wetDecoded.right[index]==dry*0.5f,
                "wet stem is trim-applied source ignoring mute/solo/monitor");
        }
        // A conflicting derived stem requires explicit overwrite and is never
        // replaced by a rejected admission.
        const auto conflictTarget=root.getChildFile("master-stem-conflict.wav");
        const auto conflictDry=root.getChildFile("master-stem-conflict.input0-dry.wav");
        const auto conflictWet=root.getChildFile("master-stem-conflict.input0-wet.wav");
        masterCheck(conflictDry.replaceWithText("old-dry"),"stem conflict fixture");
        reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","start");
            object.setProperty("output",conflictTarget.getFullPathName());
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
        });
        masterCheck(!static_cast<bool>(reply.getProperty("ok",{}))
            &&reply.getProperty("error",{}).toString().containsIgnoreCase("input stem destination exists"),
            "existing derived stem requires overwrite authorization");
        masterCheck(!conflictTarget.existsAsFile()&&!conflictWet.existsAsFile()
            &&conflictDry.loadFileAsString()=="old-dry","rejected stem conflict leaves files untouched");
        reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","start");
            object.setProperty("output",conflictTarget.getFullPathName());
            object.setProperty("overwrite",true);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"stem overwrite take admitted");
        waitState("recording","stem overwrite take records",true);
        for(int i=0;i<block;++i){audio.setSample(0,i,0.2f);audio.setSample(1,i,0.2f);}
        p->processBlock(audio,midi);midi.clear();
        reply=call([](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","stop");
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"stem overwrite take stops");
        p->processBlock(flush,midi);midi.clear();
        waitState("saved","stem overwrite take finalizes");
        masterCheck(conflictTarget.existsAsFile()&&conflictDry.existsAsFile()&&conflictWet.existsAsFile(),
            "authorized overwrite publishes the complete replacement set");
        const auto overwrittenDry=decodeStem(conflictDry,"overwritten dry stem decodes",block);
        masterCheck(overwrittenDry.left.size()==static_cast<std::size_t>(block)
            &&overwrittenDry.left[0]==0.2f,"authorized overwrite replaces derived dry stem");
        // Native chooser confirmation covers the selected master path only; an
        // existing derived stem is rejected rather than silently replaced.
        {
            auto chooser=std::make_shared<std::function<void(juce::File)>>();
            p->setMasterRecordDestinationForTest([chooser](const juce::String&,std::function<void(juce::File)> complete){
                *chooser=std::move(complete);
            });
            const auto guiTarget=root.getChildFile("master-gui-stem.wav");
            const auto guiDry=root.getChildFile("master-gui-stem.input0-dry.wav");
            const auto guiWet=root.getChildFile("master-gui-stem.input0-wet.wav");
            masterCheck(guiDry.replaceWithText("keep-gui-dry"),"gui stem conflict fixture");
            reply=call([&](juce::DynamicObject& object){
                object.setProperty("operation","masterRecord");
                object.setProperty("action","start");
                object.setProperty("choose",true);
                object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            });
            masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"gui stem chooser opens");
            masterCheck(chooser&&*chooser,"gui stem chooser callback captured");
            (*chooser)(guiTarget);
            const auto guiState=snapshot();
            masterCheck(stateOf(guiState)=="failed"
                &&guiState.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("input stem destination exists"),
                "gui chooser rejects existing derived stem without overwrite authorization");
            masterCheck(!guiTarget.existsAsFile()&&!guiWet.existsAsFile()
                &&guiDry.loadFileAsString()=="keep-gui-dry",
                "gui stem conflict leaves files untouched");
            p->setMasterRecordDestinationForTest({});
        }
        // Stem write, finalize and mid-publish failures discard the whole take
        // and leave no destinations or temporary files behind.
        const auto failureDir=root.getChildFile("stem-failures");
        masterCheck(failureDir.createDirectory().wasOk(),"stem failure directory");
        const auto runFailedStemTake=[&](const char* name,int injection,const char* expected){
            const auto target=failureDir.getChildFile(name);
            const auto dry=failureDir.getChildFile(juce::String(name).dropLastCharacters(4)+".input0-dry.wav");
            const auto wet=failureDir.getChildFile(juce::String(name).dropLastCharacters(4)+".input0-wet.wav");
            auto startReply=call([&](juce::DynamicObject& object){
                object.setProperty("operation","masterRecord");
                object.setProperty("action","start");
                object.setProperty("output",target.getFullPathName());
                object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            });
            masterCheck(static_cast<bool>(startReply.getProperty("ok",{})),expected);
            waitState("recording",expected,true);
            for(int i=0;i<block;++i){audio.setSample(0,i,0.3f);audio.setSample(1,i,-0.3f);}
            p->processBlock(audio,midi);midi.clear();
            auto stopReply=call([](juce::DynamicObject& object){
                object.setProperty("operation","masterRecord");
                object.setProperty("action","stop");
            });
            masterCheck(static_cast<bool>(stopReply.getProperty("ok",{})),expected);
            p->processBlock(flush,midi);midi.clear();
            p->injectMasterRecordFailureForTest(injection);
            const auto failedSnapshot=waitState("failed",expected,true);
            masterCheck(failedSnapshot.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase(expected),
                expected);
            masterCheck(!target.existsAsFile()&&!dry.existsAsFile()&&!wet.existsAsFile(),
                "failed stem take publishes no partial destination");
            masterCheck(failureDir.getNumberOfChildFiles(juce::File::findFiles)==0,
                "failed stem take removes all temporaries");
        };
        runFailedStemTake("stem-write-fail.wav",4,"could not write");
        runFailedStemTake("stem-finalize-fail.wav",5,"could not finalize");
        runFailedStemTake("stem-publish-fail.wav",6,"could not publish");
        // A mid-publish failure during an authorized overwrite restores the
        // complete previous master+stems set and removes all backups/temporaries.
        const auto rollbackDir=root.getChildFile("stem-rollback");
        masterCheck(rollbackDir.createDirectory().wasOk(),"stem rollback directory");
        const auto rollbackTarget=rollbackDir.getChildFile("stem-rollback.wav");
        const auto rollbackDry=rollbackDir.getChildFile("stem-rollback.input0-dry.wav");
        const auto rollbackWet=rollbackDir.getChildFile("stem-rollback.input0-wet.wav");
        masterCheck(rollbackTarget.replaceWithText("previous-master")
            &&rollbackDry.replaceWithText("previous-dry")
            &&rollbackWet.replaceWithText("previous-wet"),"stem rollback fixture");
        reply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","start");
            object.setProperty("output",rollbackTarget.getFullPathName());
            object.setProperty("overwrite",true);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"stem rollback take admitted");
        waitState("recording","stem rollback take records",true);
        for(int i=0;i<block;++i){audio.setSample(0,i,0.3f);audio.setSample(1,i,-0.3f);}
        p->processBlock(audio,midi);midi.clear();
        reply=call([](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","stop");
        });
        masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"stem rollback take stops");
        p->processBlock(flush,midi);midi.clear();
        p->injectMasterRecordFailureForTest(6);
        const auto rollbackSnapshot=waitState("failed","stem rollback mid-publish failure",true);
        masterCheck(rollbackSnapshot.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase(
            "could not publish the input stem WAV file"),
            "stem rollback reports the mid-publish stem failure");
        masterCheck(rollbackTarget.existsAsFile()&&rollbackDry.existsAsFile()&&rollbackWet.existsAsFile()
            &&rollbackTarget.loadFileAsString()=="previous-master"
            &&rollbackDry.loadFileAsString()=="previous-dry"
            &&rollbackWet.loadFileAsString()=="previous-wet",
            "stem rollback restores the previous master and stems");
        masterCheck(rollbackDir.getNumberOfChildFiles(juce::File::findFiles)==3,
            "stem rollback removes temporary and backup files");
        const auto resetMixer=call([&](juce::DynamicObject& object){
            object.setProperty("operation","mixer");
            object.setProperty("action","set");
            object.setProperty("inputId",0);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            object.setProperty("sourceMode","stereo");
            object.setProperty("trim",1.0);
            object.setProperty("fader",1.0);
            object.setProperty("pan",5.0);
            object.setProperty("mute",false);
            object.setProperty("solo",false);
        });
        masterCheck(static_cast<bool>(resetMixer.getProperty("ok",{})),"stem mixer reset");
        const auto resetMonitor=call([&](juce::DynamicObject& object){
            object.setProperty("operation","mixer");
            object.setProperty("action","monitor");
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            object.setProperty("monitorLevel",1.0);
        });
        masterCheck(static_cast<bool>(resetMonitor.getProperty("ok",{})),"stem monitor reset");
        setParameter("inputMonitor",1.0);
        for(int n=0;n<2048;n+=block)pump();
    }
    // The same tap captures a playing loop, not just live input. Compare the
    // decoded take with the actual stereo output rendered in the same frames.
    setParameter("autoPlayAfterRecord",1.0);
    setParameter("syncMode",0.0);
    auto loopReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","loop");
        object.setProperty("action","record");
        object.setProperty("track",0);
        object.setProperty("value",0);
        object.setProperty("generation",static_cast<int>(p->request({juce::JSON::parse(R"({"operation":"snapshot"})")}).getProperty("generation",{})));
        object.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
    });
    masterCheck(static_cast<bool>(loopReply.getProperty("ok",{})),loopReply.getProperty("error",{}).toString().toRawUTF8());
    for(int n=0;n<blocks*block;n+=block){
        for(int i=0;i<block;++i){
            const auto phase=static_cast<float>(n+i)*0.05f;
            audio.setSample(0,i,0.1f*std::sin(phase));
            audio.setSample(1,i,0.08f*std::cos(phase));
        }
        p->processBlock(audio,midi);midi.clear();
    }
    loopReply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","loop");
        object.setProperty("action","finish");
        object.setProperty("track",0);
        object.setProperty("value",0);
        object.setProperty("generation",static_cast<int>(p->request({juce::JSON::parse(R"({"operation":"snapshot"})")}).getProperty("generation",{})));
        object.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
    });
    masterCheck(static_cast<bool>(loopReply.getProperty("ok",{})),"master loop fixture finishes");
    juce::String fixtureState;
    for(unsigned n=0;n<20000;++n){
        pump();
        auto stateSnapshot=snapshot();
        auto* list=stateSnapshot.getProperty("tracks",{}).getArray();
        fixtureState=list&&list->size()?list->getUnchecked(0).getProperty("state",{}).toString():juce::String{};
        if(fixtureState=="stopped"||fixtureState=="playing")break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    masterCheck(fixtureState=="stopped"||fixtureState=="playing","master loop fixture commits");
    if(fixtureState!="playing"){
        loopReply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","loop");
            object.setProperty("action","play");
            object.setProperty("track",0);
            object.setProperty("value",0);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            object.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        });
        masterCheck(static_cast<bool>(loopReply.getProperty("ok",{})),"master loop fixture plays");
        for(unsigned n=0;n<20000;++n){
            pump();
            auto stateSnapshot=snapshot();
            auto* list=stateSnapshot.getProperty("tracks",{}).getArray();
            fixtureState=list&&list->size()?list->getUnchecked(0).getProperty("state",{}).toString():juce::String{};
            if(fixtureState=="playing")break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(fixtureState=="playing","master loop fixture reaches playing");
    }
    const auto loopPath=root.getChildFile("master-loop.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",loopPath.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master loop take admitted");
    waitState("recording","master loop take records",true);
    std::vector<float> renderedLeft(static_cast<std::size_t>(blocks*block)),renderedRight(static_cast<std::size_t>(blocks*block));
    for(int n=0;n<blocks*block;n+=block){
        audio.clear();
        p->processBlock(audio,midi);midi.clear();
        for(int i=0;i<block;++i){
            renderedLeft[static_cast<std::size_t>(n+i)]=audio.getSample(0,i);
            renderedRight[static_cast<std::size_t>(n+i)]=audio.getSample(1,i);
        }
    }
    reply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","stop");
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master loop take stops");
    p->processBlock(flush,midi);midi.clear();
    waitState("saved","master loop take finalizes");
    const auto loopBytes=readMasterFile(loopPath);
    WavData loopDecoded;
    masterCheck(decodeWavProjectFloat32(std::span<const std::uint8_t>(loopBytes.data(),loopBytes.size()),
        48000,static_cast<std::uint32_t>(blocks*block),loopDecoded)==WavDecodeStatus::ok,"master loop WAV decodes");
    for(int i=0;i<blocks*block;++i){
        masterCheck(loopDecoded.left[static_cast<std::size_t>(i)]==renderedLeft[static_cast<std::size_t>(i)],"master includes exact left loop output");
        masterCheck(loopDecoded.right[static_cast<std::size_t>(i)]==renderedRight[static_cast<std::size_t>(i)],"master includes exact right loop output");
    }
    // EXP ALL loop slice: explicit master takes also capture sample-aligned
    // pre-FX dry and post-FX wet stems for each committed loop that is audible
    // at admission. Taps ignore loop fader/pan/mute/solo and non-playing tracks
    // are excluded; stems share the transactional overwrite/publish set.
    auto loopRequest=[&](const char* action,unsigned track,double value=0.0){
        return call([&](juce::DynamicObject& object){
            object.setProperty("operation","loop");
            object.setProperty("action",action);
            object.setProperty("track",static_cast<int>(track));
            object.setProperty("value",value);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            object.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        });
    };
    auto trackSnapshot=[&](const juce::var& observed,unsigned track){
        auto* list=observed.getProperty("tracks",{}).getArray();
        if(!list||list->size()<=static_cast<int>(track))return juce::var{};
        return (*list)[static_cast<int>(track)];
    };
    auto waitTrackState=[&](unsigned track,const char* wanted,const char* why){
        for(unsigned n=0;n<20000;++n){
            pump();
            const auto observed=snapshot();
            const auto row=trackSnapshot(observed,track);
            if(row.getProperty("state",{}).toString()==wanted)return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(false,why);
    };
    constexpr int loopLength=32768;
    std::vector<float> sourceAL(loopLength),sourceAR(loopLength),sourceBL(loopLength),sourceBR(loopLength);
    for(int i=0;i<loopLength;++i){
        const auto x=static_cast<float>(i)/static_cast<float>(loopLength);
        sourceAL[static_cast<std::size_t>(i)]=0.125f+0.5f*x;
        sourceAR[static_cast<std::size_t>(i)]=-0.25f+0.375f*x;
        sourceBL[static_cast<std::size_t>(i)]=-0.375f+0.625f*x;
        sourceBR[static_cast<std::size_t>(i)]=0.5f-0.75f*x;
    }
    auto writeLoopSource=[&](const juce::File& file,const std::vector<float>& left,
                             const std::vector<float>& right){
        WavFloat32StreamWriter writer;
        masterCheck(writer.open(file.getFullPathName().toStdString(),48000.0),"loop stem source opens");
        masterCheck(writer.append(left.data(),right.data(),static_cast<std::uint32_t>(left.size())),
            "loop stem source appends");
        masterCheck(writer.finalize(),"loop stem source finalizes");
    };
    const auto sourceA=root.getChildFile("loop-stem-source-a.wav");
    const auto sourceB=root.getChildFile("loop-stem-source-b.wav");
    writeLoopSource(sourceA,sourceAL,sourceAR);
    writeLoopSource(sourceB,sourceBL,sourceBR);
    auto loadLoopSource=[&](unsigned track,const juce::File& file){
        const auto epochRow=trackSnapshot(snapshot(),track);
        const auto epoch=static_cast<double>(epochRow.getProperty("clearEpoch",0));
        auto loadReply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","loadLoop");
            object.setProperty("track",static_cast<int>(track));
            object.setProperty("path",file.getFullPathName());
            object.setProperty("clearEpoch",epoch);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            object.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        });
        masterCheck(static_cast<bool>(loadReply.getProperty("ok",{})),
            loadReply.getProperty("error",{}).toString().toRawUTF8());
        for(unsigned n=0;n<20000;++n){
            pump();
            const auto row=trackSnapshot(snapshot(),track);
            if(row.getProperty("state",{}).toString()=="stopped"
                &&static_cast<int>(row.getProperty("length",0))==loopLength
                &&static_cast<juce::int64>(row.getProperty("waveformId",0))!=0)return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(false,"loop stem source load commits");
    };
    // Track 0 is the existing recorded fixture; stop it so only loaded loops
    // 1 and 2 are audible and track 0 proves non-playing exclusion.
    masterCheck(static_cast<bool>(loopRequest("stop",0).getProperty("ok",{})),"fixture loop0 stops");
    waitTrackState(0,"stopped","fixture loop0 reaches stopped");
    for(int n=0;n<4096;n+=block)pump();
    loadLoopSource(1,sourceA);
    loadLoopSource(2,sourceB);
    masterCheck(static_cast<bool>(loopRequest("play",1).getProperty("ok",{})),"loop1 plays");
    masterCheck(static_cast<bool>(loopRequest("play",2).getProperty("ok",{})),"loop2 plays");
    waitTrackState(1,"playing","loop1 reaches playing");
    waitTrackState(2,"playing","loop2 reaches playing");
    for(int n=0;n<1024;n+=block)pump(); // Let play blend-in settle before observing raw stems.
    auto stemFile=[&](const juce::var& observed,unsigned trackId,const char* tap){
        auto* list=observed.getProperty("masterRecordStems",{}).getArray();
        if(!list)return juce::File{};
        for(const auto& entry:*list){
            const auto id=entry.getProperty("trackId",{});
            if(!id.isVoid()&&static_cast<int>(id)==static_cast<int>(trackId)
                &&entry.getProperty("tap",{}).toString()==tap)
                return juce::File(entry.getProperty("path",{}).toString());
        }
        return juce::File{};
    };
    auto decodeStem=[&](const juce::File& file,int expectedFrames,const char* why){
        const auto bytes=readMasterFile(file);
        WavData decoded;
        masterCheck(decodeWavProjectFloat32(std::span<const std::uint8_t>(bytes.data(),bytes.size()),
            48000,static_cast<std::uint32_t>(expectedFrames),decoded)==WavDecodeStatus::ok,why);
        masterCheck(decoded.channels==2&&decoded.left.size()==static_cast<std::size_t>(expectedFrames)
            &&decoded.right.size()==static_cast<std::size_t>(expectedFrames),why);
        return decoded;
    };
    auto matchesCyclic=[&](const WavData& decoded,const std::vector<float>& left,
                           const std::vector<float>& right){
        if(decoded.left.empty())return false;
        for(int offset=0;offset<loopLength;++offset){
            if(left[static_cast<std::size_t>(offset)]!=decoded.left[0]
                ||right[static_cast<std::size_t>(offset)]!=decoded.right[0])continue;
            bool ok=true;
            for(std::size_t i=0;i<decoded.left.size()&&ok;++i){
                const auto index=static_cast<std::size_t>((offset+static_cast<int>(i))%loopLength);
                if(decoded.left[i]!=left[index]||decoded.right[i]!=right[index])ok=false;
            }
            if(ok)return true;
        }
        return false;
    };
    auto manualPan=[&](const WavData& wet,std::size_t i){
        const float mono=(wet.left[i]+wet.right[i])*0.5f;
        return std::array<float,2>{mono*0.7071067811865475f,mono*0.7071067811865475f};
    };
    auto recordSilence=[&](int frames,bool watchAllocation){
       #ifdef AION_MASTER_RECORD_TESTS_EMBEDDED
        if(watchAllocation){
            for(int n=0;n<frames;n+=block){
                audio.clear();
                const auto before=operations;
                watching=true;p->processBlock(audio,midi);watching=false;midi.clear();
                masterCheck(operations==before,"loop stems zero audio-thread allocation/free");
            }
            return;
        }
       #endif
        (void)watchAllocation;
        for(int n=0;n<frames;n+=block){audio.clear();p->processBlock(audio,midi);midi.clear();}
    };
    auto startTake=[&](const juce::File& target,bool overwrite){
        auto startReply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","start");
            object.setProperty("output",target.getFullPathName());
            if(overwrite)object.setProperty("overwrite",true);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
        });
        masterCheck(static_cast<bool>(startReply.getProperty("ok",{})),
            startReply.getProperty("error",{}).toString().toRawUTF8());
        waitState("recording","loop stem take records",true);
    };
    auto stopTake=[&]{
        auto stopReply=call([](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","stop");
        });
        masterCheck(static_cast<bool>(stopReply.getProperty("ok",{})),"loop stem take stops");
        p->processBlock(flush,midi);midi.clear();
        return waitState("saved","loop stem take finalizes");
    };
    {
        const auto target=root.getChildFile("loop-stems-no-fx.wav");
        startTake(target,false);
        const auto active=snapshot();
        auto* activeStems=active.getProperty("masterRecordStems",{}).getArray();
        masterCheck(activeStems&&activeStems->size()==6,
            "snapshot exposes two input and four loop stem entries");
        masterCheck(stemFile(active,1,"dry")==root.getChildFile("loop-stems-no-fx.loop1-dry.wav")
            &&stemFile(active,1,"wet")==root.getChildFile("loop-stems-no-fx.loop1-wet.wav")
            &&stemFile(active,2,"dry")==root.getChildFile("loop-stems-no-fx.loop2-dry.wav")
            &&stemFile(active,2,"wet")==root.getChildFile("loop-stems-no-fx.loop2-wet.wav"),
            "loop stem stable track identities and derived sibling paths");
        masterCheck(!stemFile(active,0,"dry").existsAsFile()&&stemFile(active,0,"dry")==juce::File{},
            "stopped loop track is excluded from loop stems");
        const int frames=3*block;
        recordSilence(frames,true);
        const auto saved=stopTake();
        auto* savedStems=saved.getProperty("masterRecordStems",{}).getArray();
        masterCheck(savedStems&&savedStems->size()==6,"saved snapshot retains loop stem identities");
        masterCheck(saved.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("loop track"),
            "saved status reports loop track stems");
        const auto master=decodeStem(target,frames,"no-FX master decodes");
        const auto dry1=decodeStem(stemFile(saved,1,"dry"),frames,"loop1 dry decodes");
        const auto dry2=decodeStem(stemFile(saved,2,"dry"),frames,"loop2 dry decodes");
        const auto wet1=decodeStem(stemFile(saved,1,"wet"),frames,"loop1 wet decodes");
        const auto wet2=decodeStem(stemFile(saved,2,"wet"),frames,"loop2 wet decodes");
        masterCheck(matchesCyclic(dry1,sourceAL,sourceAR)&&matchesCyclic(dry2,sourceBL,sourceBR),
            "loop dry stems are exact pre-FX source playback");
        masterCheck(wet1.left==dry1.left&&wet1.right==dry1.right
            &&wet2.left==dry2.left&&wet2.right==dry2.right,
            "disabled FX chain keeps wet equal to dry sample-exactly");
        for(int i=0;i<frames;++i){
            const auto index=static_cast<std::size_t>(i);
            const auto p1=manualPan(wet1,index),p2=manualPan(wet2,index);
            masterCheck(master.left[index]==p1[0]+p2[0]
                &&master.right[index]==p1[1]+p2[1],
                "pre-fader/pan loop stems align sample-exactly with the post-pan master");
        }
        masterCheck(static_cast<bool>(loopRequest("mute",1,1.0).getProperty("ok",{})),"loop1 muted");
        masterCheck(static_cast<bool>(loopRequest("solo",2,0.0).getProperty("ok",{})),"loop2 solo on");
        for(int n=0;n<4096;n+=block)pump();
        const auto mutedRow=trackSnapshot(snapshot(),1);
        const auto soloRow=trackSnapshot(snapshot(),2);
        masterCheck(static_cast<bool>(mutedRow.getProperty("muted",false))
            &&static_cast<bool>(soloRow.getProperty("solo",false)),"loop mute/solo fixture applied");
        const auto mutedTarget=root.getChildFile("loop-stems-mute-solo.wav");
        startTake(mutedTarget,false);
        const int mutedFrames=2*block;
        recordSilence(mutedFrames,false);
        const auto mutedSaved=stopTake();
        const auto mutedMaster=decodeStem(mutedTarget,mutedFrames,"mute/solo master decodes");
        const auto mutedDry1=decodeStem(stemFile(mutedSaved,1,"dry"),mutedFrames,"muted dry1 decodes");
        const auto mutedWet1=decodeStem(stemFile(mutedSaved,1,"wet"),mutedFrames,"muted wet1 decodes");
        const auto mutedDry2=decodeStem(stemFile(mutedSaved,2,"dry"),mutedFrames,"solo dry2 decodes");
        const auto mutedWet2=decodeStem(stemFile(mutedSaved,2,"wet"),mutedFrames,"solo wet2 decodes");
        masterCheck(matchesCyclic(mutedDry1,sourceAL,sourceAR)
            &&matchesCyclic(mutedWet1,sourceAL,sourceAR)
            &&matchesCyclic(mutedDry2,sourceBL,sourceBR)
            &&matchesCyclic(mutedWet2,sourceBL,sourceBR),
            "loop dry/wet stems ignore mute and solo");
        for(int i=0;i<mutedFrames;++i){
            const auto index=static_cast<std::size_t>(i);
            const auto p2=manualPan(mutedWet2,index);
            masterCheck(mutedMaster.left[index]==p2[0]&&mutedMaster.right[index]==p2[1],
                "performed master follows loop mute and solo while stems remain remixable");
        }
        masterCheck(static_cast<bool>(loopRequest("mute",1,0.0).getProperty("ok",{})),"loop1 unmuted");
        masterCheck(static_cast<bool>(loopRequest("solo",2,0.0).getProperty("ok",{})),"loop2 solo off");
        for(int n=0;n<2048;n+=block)pump();
        auto eqPreset=call([&](juce::DynamicObject& object){
            object.setProperty("operation","equalizer");
            object.setProperty("action","preset");
            object.setProperty("track",1);
            object.setProperty("preset","Radio");
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            object.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        });
        masterCheck(static_cast<bool>(eqPreset.getProperty("ok",{})),"loop1 EQ preset admitted");
        auto eqEnable=call([&](juce::DynamicObject& object){
            object.setProperty("operation","equalizer");
            object.setProperty("action","enable");
            object.setProperty("track",1);
            object.setProperty("enabled",true);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            object.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        });
        masterCheck(static_cast<bool>(eqEnable.getProperty("ok",{})),"loop1 EQ enable admitted");
        for(unsigned n=0;n<1000;++n){
            pump();
            const auto row=trackSnapshot(snapshot(),1);
            if(static_cast<bool>(row.getProperty("equalizer",{}).getProperty("enabled",false)))break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(static_cast<bool>(trackSnapshot(snapshot(),1).getProperty("equalizer",{})
            .getProperty("enabled",false)),"loop1 EQ active in audio");
        for(int n=0;n<2048;n+=block)pump();
        const auto fxTarget=root.getChildFile("loop-stems-fx.wav");
        startTake(fxTarget,false);
        const int fxFrames=4*block;
        recordSilence(fxFrames,true);
        const auto fxSaved=stopTake();
        const auto fxMaster=decodeStem(fxTarget,fxFrames,"FX master decodes");
        const auto fxDry1=decodeStem(stemFile(fxSaved,1,"dry"),fxFrames,"FX dry1 decodes");
        const auto fxWet1=decodeStem(stemFile(fxSaved,1,"wet"),fxFrames,"FX wet1 decodes");
        const auto fxDry2=decodeStem(stemFile(fxSaved,2,"dry"),fxFrames,"FX dry2 decodes");
        const auto fxWet2=decodeStem(stemFile(fxSaved,2,"wet"),fxFrames,"FX wet2 decodes");
        masterCheck(matchesCyclic(fxDry1,sourceAL,sourceAR)&&matchesCyclic(fxDry2,sourceBL,sourceBR),
            "FX take dry stems remain pre-chain exact source");
        masterCheck(fxWet2.left==fxDry2.left&&fxWet2.right==fxDry2.right,
            "unprocessed loop wet matches dry beside an FX-processed loop");
        bool fxChanged=false;
        for(int i=0;i<fxFrames&&!fxChanged;++i){
            const auto index=static_cast<std::size_t>(i);
            if(fxWet1.left[index]!=fxDry1.left[index]||fxWet1.right[index]!=fxDry1.right[index])
                fxChanged=true;
        }
        masterCheck(fxChanged,"loop wet stem is tapped after the loop FX chain");
        for(int i=0;i<fxFrames;++i){
            const auto index=static_cast<std::size_t>(i);
            const auto p1=manualPan(fxWet1,index),p2=manualPan(fxWet2,index);
            masterCheck(fxMaster.left[index]==p1[0]+p2[0]
                &&fxMaster.right[index]==p1[1]+p2[1],
                "FX-processed loop wet output aligns with the performed master");
        }
        masterCheck(static_cast<bool>(loopRequest("stop",2).getProperty("ok",{})),"loop2 stops");
        waitTrackState(2,"stopped","loop2 reaches stopped");
        for(int n=0;n<4096;n+=block)pump();
        const auto oneTarget=root.getChildFile("loop-stems-one-playing.wav");
        startTake(oneTarget,false);
        const auto oneActive=snapshot();
        auto* oneStems=oneActive.getProperty("masterRecordStems",{}).getArray();
        masterCheck(oneStems&&oneStems->size()==4,
            "only currently audible committed loops receive stem entries");
        const int oneFrames=block;
        recordSilence(oneFrames,true);
        const auto oneSaved=stopTake();
        const auto oneMaster=decodeStem(oneTarget,oneFrames,"one-loop master decodes");
        const auto oneWet=decodeStem(stemFile(oneSaved,1,"wet"),oneFrames,"one-loop wet decodes");
        masterCheck(stemFile(oneSaved,2,"dry")==juce::File{}
            &&!root.getChildFile("loop-stems-one-playing.loop2-dry.wav").existsAsFile(),
            "stopped non-playing loop has no derived stem");
        for(int i=0;i<oneFrames;++i){
            const auto index=static_cast<std::size_t>(i);
            const auto p1=manualPan(oneWet,index);
            masterCheck(oneMaster.left[index]==p1[0]&&oneMaster.right[index]==p1[1],
                "one-loop master equals the aligned post-pan wet stem");
        }
    }
    {
        const auto rollbackDir=root.getChildFile("loop-stem-rollback");
        masterCheck(rollbackDir.createDirectory().wasOk(),"loop stem rollback directory");
        const auto target=rollbackDir.getChildFile("loop-rollback.wav");
        const auto files=std::array<juce::File,5>{
            target,
            rollbackDir.getChildFile("loop-rollback.input0-dry.wav"),
            rollbackDir.getChildFile("loop-rollback.input0-wet.wav"),
            rollbackDir.getChildFile("loop-rollback.loop1-dry.wav"),
            rollbackDir.getChildFile("loop-rollback.loop1-wet.wav")};
        const std::array<const char*,5> markers{
            "previous-master","previous-input-dry","previous-input-wet",
            "previous-loop-dry","previous-loop-wet"};
        masterCheck(files[3].replaceWithText("existing-loop-dry"),"loop stem conflict fixture");
        auto conflictReply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","start");
            object.setProperty("output",target.getFullPathName());
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
        });
        masterCheck(!static_cast<bool>(conflictReply.getProperty("ok",{}))
            &&conflictReply.getProperty("error",{}).toString().containsIgnoreCase(
                "loop stem destination exists"),
            "existing derived loop stem requires overwrite authorization");
        masterCheck(!target.existsAsFile()&&!files[1].existsAsFile()
            &&!files[2].existsAsFile()&&!files[4].existsAsFile()
            &&files[3].loadFileAsString()=="existing-loop-dry",
            "refused loop stem conflict leaves every previous file untouched");
        masterCheck(rollbackDir.getNumberOfChildFiles(juce::File::findFiles)==1,
            "refused loop stem conflict leaves no temporary files");
        for(std::size_t i=0;i<files.size();++i)
            masterCheck(files[i].replaceWithText(markers[i]),"loop stem rollback fixture");
        startTake(target,true);
        const int frames=block;
        recordSilence(frames,false);
        auto stopReply=call([](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","stop");
        });
        masterCheck(static_cast<bool>(stopReply.getProperty("ok",{})),"loop rollback take stops");
        p->processBlock(flush,midi);midi.clear();
        p->injectMasterRecordFailureForTest(8);
        const auto failedTake=waitState("failed","loop stem publish failure reported",true);
        masterCheck(failedTake.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase(
            "could not publish the loop stem WAV file"),
            "loop stem mid-publish failure status");
        for(std::size_t i=0;i<files.size();++i)
            masterCheck(files[i].existsAsFile()&&files[i].loadFileAsString()==markers[i],
                "loop stem publish failure rolls back the complete previous set");
        masterCheck(rollbackDir.getNumberOfChildFiles(juce::File::findFiles)==5,
            "loop stem rollback removes temporary and backup files");
        startTake(target,true);
        recordSilence(frames,false);
        const auto overwritten=stopTake();
        for(const auto& file:files)masterCheck(file.existsAsFile(),"authorized overwrite publishes complete set");
        masterCheck(rollbackDir.getNumberOfChildFiles(juce::File::findFiles)==5,
            "authorized loop stem overwrite leaves only the published set");
        const auto overwrittenMaster=decodeStem(target,frames,"overwritten loop master decodes");
        const auto overwrittenDry=decodeStem(stemFile(overwritten,1,"dry"),frames,
            "overwritten loop dry stem decodes");
        masterCheck(overwrittenMaster.left.size()==static_cast<std::size_t>(frames)
            &&overwrittenDry.left.size()==static_cast<std::size_t>(frames)
            &&matchesCyclic(overwrittenDry,sourceAL,sourceAR),
            "authorized overwrite publishes real aligned loop stems");
    }
    // Full-set atomic rollback across master, InputId 0, loop and drone stems:
    // an active drone joins the existing loop stem set; a mid-publish drone
    // failure restores every previous file and authorized overwrite replaces
    // the complete seven-file transaction.
    {
        auto dronePlayReply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","drone");
            object.setProperty("action","play");
            object.setProperty("id",0);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            object.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        });
        masterCheck(static_cast<bool>(dronePlayReply.getProperty("ok",{})),"all-stem drone play accepted");
        bool dronePlaying=false;
        for(unsigned n=0;n<20000&&!dronePlaying;++n){
            pump();
            const auto observed=snapshot();
            const auto drones=observed.getProperty("drones",{});
            if(drones.isArray()&&drones.size()>0
                &&drones[0].getProperty("state",{}).toString()=="playing")dronePlaying=true;
            if(!dronePlaying)std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(dronePlaying,"all-stem drone reaches playing");
        const auto allDir=root.getChildFile("all-stem-rollback");
        masterCheck(allDir.createDirectory().wasOk(),"all-stem rollback directory");
        const auto target=allDir.getChildFile("all-rollback.wav");
        const std::array<juce::File,7> files{
            target,
            allDir.getChildFile("all-rollback.input0-dry.wav"),
            allDir.getChildFile("all-rollback.input0-wet.wav"),
            allDir.getChildFile("all-rollback.loop1-dry.wav"),
            allDir.getChildFile("all-rollback.loop1-wet.wav"),
            allDir.getChildFile("all-rollback.drone0-dry.wav"),
            allDir.getChildFile("all-rollback.drone0-wet.wav")};
        const std::array<const char*,7> markers{
            "previous-master","previous-input-dry","previous-input-wet",
            "previous-loop-dry","previous-loop-wet","previous-drone-dry","previous-drone-wet"};
        auto droneStemFile=[&](const juce::var& observed,unsigned id,const char* tap){
            auto* list=observed.getProperty("masterRecordStems",{}).getArray();
            if(!list)return juce::File{};
            for(const auto& entry:*list){
                const auto value=entry.getProperty("droneId",{});
                if(!value.isVoid()&&static_cast<unsigned>(static_cast<int>(value))==id
                    &&entry.getProperty("tap",{}).toString()==tap)
                    return juce::File(entry.getProperty("path",{}).toString());
            }
            return juce::File{};
        };
        for(std::size_t i=0;i<files.size();++i)
            masterCheck(files[i].replaceWithText(markers[i]),"all-stem rollback fixture");
        startTake(target,true);
        const int frames=block;
        recordSilence(frames,true);
        auto stopReply=call([](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","stop");
        });
        masterCheck(static_cast<bool>(stopReply.getProperty("ok",{})),"all-stem rollback take stops");
        p->processBlock(flush,midi);midi.clear();
        p->injectMasterRecordFailureForTest(10);
        const auto failedTake=waitState("failed","all-stem publish failure reported",true);
        masterCheck(failedTake.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase(
            "could not publish the drone stem WAV file"),
            "all-stem rollback reports the drone publish failure");
        for(std::size_t i=0;i<files.size();++i)
            masterCheck(files[i].existsAsFile()&&files[i].loadFileAsString()==markers[i],
                "drone stem publish failure rolls back master, input, loop and drone previous files");
        masterCheck(allDir.getNumberOfChildFiles(juce::File::findFiles)==7,
            "all-stem rollback removes temporary and backup files");
        startTake(target,true);
        recordSilence(frames,false);
        const auto overwritten=stopTake();
        for(const auto& file:files)
            masterCheck(file.existsAsFile(),"authorized overwrite publishes complete mixed stem set");
        masterCheck(allDir.getNumberOfChildFiles(juce::File::findFiles)==7,
            "authorized mixed stem overwrite leaves only the published set");
        const auto overwrittenDroneDry=decodeStem(droneStemFile(overwritten,0,"dry"),frames,
            "overwritten mixed drone dry stem decodes");
        const auto overwrittenDroneWet=decodeStem(droneStemFile(overwritten,0,"wet"),frames,
            "overwritten mixed drone wet stem decodes");
        double droneEnergy=0;
        for(int i=0;i<frames;++i)
            droneEnergy+=std::abs(static_cast<double>(overwrittenDroneDry.left[static_cast<std::size_t>(i)]))
                +std::abs(static_cast<double>(overwrittenDroneWet.right[static_cast<std::size_t>(i)]));
        masterCheck(overwrittenDroneDry.left.size()==static_cast<std::size_t>(frames)
            &&overwrittenDroneWet.left.size()==static_cast<std::size_t>(frames)
            &&droneEnergy>0,
            "authorized overwrite publishes real aligned drone stems beside loop stems");
        auto droneStopReply=call([&](juce::DynamicObject& object){
            object.setProperty("operation","drone");
            object.setProperty("action","stop");
            object.setProperty("id",0);
            object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
            object.setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        });
        masterCheck(static_cast<bool>(droneStopReply.getProperty("ok",{})),"all-stem drone stop accepted");
        bool allDroneStopped=false;
        for(unsigned n=0;n<20000&&!allDroneStopped;++n){
            pump();
            const auto observed=snapshot();
            const auto drones=observed.getProperty("drones",{});
            if(drones.isArray()&&drones.size()>0
                &&drones[0].getProperty("state",{}).toString()=="stopped")allDroneStopped=true;
            if(!allDroneStopped)std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        masterCheck(allDroneStopped,"all-stem mixed fixture drone returns to stopped");
    }
    {
        const auto failureDir=root.getChildFile("loop-stem-failures");
        masterCheck(failureDir.createDirectory().wasOk(),"loop stem failure directory");
        const auto target=failureDir.getChildFile("loop-finalize-fail.wav");
        startTake(target,false);
        recordSilence(block,false);
        auto stopReply=call([](juce::DynamicObject& object){
            object.setProperty("operation","masterRecord");
            object.setProperty("action","stop");
        });
        masterCheck(static_cast<bool>(stopReply.getProperty("ok",{})),"loop finalize failure take stops");
        p->processBlock(flush,midi);midi.clear();
        p->injectMasterRecordFailureForTest(7);
        const auto failed=waitState("failed","loop stem finalize failure reported",true);
        masterCheck(failed.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase(
            "could not finalize the loop stem WAV header"),
            "loop stem finalize failure status");
        masterCheck(!target.existsAsFile()
            &&failureDir.getNumberOfChildFiles(juce::File::findFiles)==0,
            "failed loop stem take removes master, input and loop temporaries");
    }
    // Disk failure is terminal and never publishes a partial destination.
    const auto failed=root.getChildFile("master-disk-failure.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",failed.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master failure take admitted");
    waitState("recording","master failure take records",true);
    for(int i=0;i<block;++i){audio.setSample(0,i,0.1f);audio.setSample(1,i,0.1f);}
    p->processBlock(audio,midi);midi.clear();
    reply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","stop");
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master failure take stops");
    p->processBlock(flush,midi);midi.clear();
    p->injectMasterRecordFailureForTest(1);
    auto failedState=waitState("failed","master disk failure is reported",true);
    masterCheck(!failed.existsAsFile(),"master disk failure never publishes a partial file");
    masterCheck(failedState.getProperty("masterRecordStatus",{}).toString().containsIgnoreCase("could not write"),
        "master disk failure status");
    for(unsigned n=0;n<20;++n){(void)snapshot();}
    masterCheck(stateOf(snapshot())=="failed","master disk failure is not relabelled as cancellation");
    // Explicit cancel discards the temporary take and never publishes it.
    const auto cancelledFile=root.getChildFile("master-cancelled.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",cancelledFile.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master cancel take admitted");
    waitState("recording","master cancel take records",true);
    for(int i=0;i<block;++i){audio.setSample(0,i,0.1f);audio.setSample(1,i,-0.1f);}
    p->processBlock(audio,midi);midi.clear();
    reply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","cancel");
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master cancel accepted");
    p->processBlock(flush,midi);midi.clear();
    waitState("cancelled","master cancel is terminal",true);
    masterCheck(!cancelledFile.existsAsFile(),"master cancel never publishes a file");
    // Native chooser path, cancellation and stale completion fencing.
    const auto chosen=root.getChildFile("master-chooser.wav");
    auto chooser=std::make_shared<std::function<void(juce::File)>>();
    p->setMasterRecordDestinationForTest([chooser](const juce::String&,std::function<void(juce::File)> complete){
        *chooser=std::move(complete);
    });
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("choose",true);
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master chooser opens");
    masterCheck(stateOf(snapshot())=="choosing","master chooser reports choosing");
    masterCheck(chooser&&*chooser,"master chooser callback captured");
    auto stale=*chooser;
    p->cancelMasterRecordChooser();
    masterCheck(stateOf(snapshot())=="cancelled","master chooser cancels without a take");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("choose",true);
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"master chooser reopens");
    auto fresh=*chooser;
    stale(chosen); // A retired dialog completion must not start a take.
    masterCheck(stateOf(snapshot())=="choosing"&&!chosen.existsAsFile(),"stale master chooser completion is ignored");
    fresh(juce::File{});
    masterCheck(stateOf(snapshot())=="cancelled","master chooser empty selection cancels");
    masterCheck(!chosen.existsAsFile(),"master cancelled chooser writes nothing");
    // R2: device release must retire an open chooser or active take on the
    // message owner, reject late completions and remove the temporary file.
    const auto releaseDir=root.getChildFile("release");
    masterCheck(releaseDir.createDirectory().wasOk(),"master release temp directory");
    auto prepare=[&]{
        p->prepareToPlay(48000,block);
        for(int n=0;n<2048;n+=block)pump();
    };
    const auto releaseChooseFile=releaseDir.getChildFile("chooser.wav");
    auto releaseChoose=std::make_shared<std::function<void(juce::File)>>();
    p->setMasterRecordDestinationForTest([releaseChoose](const juce::String&,std::function<void(juce::File)> complete){
        *releaseChoose=std::move(complete);
    });
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("choose",true);
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"release chooser opens");
    masterCheck(stateOf(snapshot())=="choosing","release chooser reports choosing");
    masterCheck(releaseChoose&&*releaseChoose,"release chooser callback captured");
    auto staleReleaseChoose=*releaseChoose;
    p->releaseResources();
    staleReleaseChoose(releaseChooseFile);
    auto chooserReleased=snapshot();
    masterCheck(stateOf(chooserReleased)=="cancelled","release cancels an open chooser");
    masterCheck(!releaseChooseFile.existsAsFile(),"release chooser never starts a take");
    masterCheck(releaseDir.getNumberOfChildFiles(juce::File::findFiles)==0,
        "release chooser leaves no temporary file");
    prepare();
    const auto startingFile=releaseDir.getChildFile("starting.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",startingFile.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"release starting take admitted");
    masterCheck(stateOf(snapshot())=="starting","release starting take is queued");
    p->releaseResources();
    auto startingReleased=snapshot();
    masterCheck(stateOf(startingReleased)=="cancelled","release cancels a starting take");
    masterCheck(!startingFile.existsAsFile(),"release starting take never publishes");
    masterCheck(releaseDir.getNumberOfChildFiles(juce::File::findFiles)==0,
        "release starting take cleans its temporary file");
    prepare();
    const auto recordingFile=releaseDir.getChildFile("recording.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",recordingFile.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"release recording take admitted");
    waitState("recording","release recording take starts",true);
    for(int i=0;i<block;++i){audio.setSample(0,i,0.3f);audio.setSample(1,i,-0.3f);}
    p->processBlock(audio,midi);midi.clear();
    p->releaseResources();
    auto recordingReleased=snapshot();
    masterCheck(stateOf(recordingReleased)=="cancelled","release cancels an active take");
    masterCheck(!recordingFile.existsAsFile(),"release active take never publishes a partial file");
    masterCheck(releaseDir.getNumberOfChildFiles(juce::File::findFiles)==0,
        "release active take cleans its temporary file");
    masterCheck(!static_cast<bool>(recordingReleased.getProperty("masterRecordBusy",true)),
        "release does not leave the recorder busy");
    prepare();
    const auto stoppingFile=releaseDir.getChildFile("stopping.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",stoppingFile.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"release stopping take admitted");
    waitState("recording","release stopping take starts",true);
    for(int i=0;i<block;++i){audio.setSample(0,i,0.2f);audio.setSample(1,i,0.2f);}
    p->processBlock(audio,midi);midi.clear();
    reply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","stop");
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"release stopping take stops");
    p->releaseResources();
    auto stoppingReleased=snapshot();
    masterCheck(stateOf(stoppingReleased)=="cancelled","release cancels a stopping take");
    masterCheck(!stoppingFile.existsAsFile(),"release stopping take never publishes");
    masterCheck(releaseDir.getNumberOfChildFiles(juce::File::findFiles)==0,
        "release stopping take cleans its temporary file");
    // A subsequent prepare/start/stop cycle must record normally.
    prepare();
    const auto recoveredFile=root.getChildFile("master-recovered.wav");
    reply=call([&](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","start");
        object.setProperty("output",recoveredFile.getFullPathName());
        object.setProperty("generation",static_cast<int>(snapshot().getProperty("generation",{})));
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),reply.getProperty("error",{}).toString().toRawUTF8());
    waitState("recording","release recovery records",true);
    for(int i=0;i<block;++i){audio.setSample(0,i,0.25f);audio.setSample(1,i,-0.25f);}
    p->processBlock(audio,midi);midi.clear();
    reply=call([](juce::DynamicObject& object){
        object.setProperty("operation","masterRecord");
        object.setProperty("action","stop");
    });
    masterCheck(static_cast<bool>(reply.getProperty("ok",{})),"release recovery stops");
    p->processBlock(flush,midi);midi.clear();
    auto recovered=waitState("saved","release recovery finalizes");
    masterCheck(recoveredFile.existsAsFile(),"release recovery publishes its take");
    masterCheck(static_cast<juce::int64>(recovered.getProperty("masterRecordFrames",0))==block,
        "release recovery exact frame count");
    p->setMasterRecordDestinationForTest({});
    cleanup();
    localMasterRecordProcessorTests(block);
    masterRecordRepairProcessorTests(block);
    droneMasterStemProcessorTests(block);
    samplerMasterStemProcessorTests(block);
    std::cout<<"PASS: RECORD MASTER production processor at "<<block<<" frames: exact start/stop performed input+loop mix,"
        " sample-aligned InputId 0 DRY/WET EXP INPUT stems, loop, drone and sampler DRY/WET EXP ALL stems with exact native oracles,"
        " overwrite conflict/rollback/header-failure cleanup,"
        " finalize-only publication, disk failure, explicit cancel, chooser cancel/stale fencing,"
        " device release during chooser/start/record/stop with temporary cleanup and recovery,"
        " and the rate-aware 384 kHz WAV take cap\n";
    return 0;
}
