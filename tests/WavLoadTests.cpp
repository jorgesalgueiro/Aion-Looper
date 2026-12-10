// SPDX-License-Identifier: AGPL-3.0-only
// D2b20 decoder contract. Fixtures are encoded byte-by-byte here, independently
// of the production WAV encoder, so exact decoded PCM is not self-referential.
#include "core/Wav.h"
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>
#ifdef AION_CORE_TEST_ALLOCATION_HOOK
extern std::atomic<bool> failWorkerAllocation;
#endif
namespace {
void check(bool ok,const char* why){if(!ok){std::cerr<<"FAIL: "<<why<<'\n';std::exit(1);}}
void put16(std::vector<std::uint8_t>& bytes,std::uint16_t value){bytes.push_back(static_cast<std::uint8_t>(value));bytes.push_back(static_cast<std::uint8_t>(value>>8));}
void put24(std::vector<std::uint8_t>& bytes,std::int32_t value){
    const auto raw=static_cast<std::uint32_t>(value)&0xFFFFFFu;
    bytes.push_back(static_cast<std::uint8_t>(raw));bytes.push_back(static_cast<std::uint8_t>(raw>>8));bytes.push_back(static_cast<std::uint8_t>(raw>>16));
}
void put32(std::vector<std::uint8_t>& bytes,std::uint32_t value){for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(value>>(i*8)));}
void tag(std::vector<std::uint8_t>& bytes,const char* text){for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(text[i]));}
std::vector<std::uint8_t> wav(unsigned channels,std::uint32_t rate,const std::vector<std::int16_t>& samples,
                              bool oddJunk=false,std::uint16_t format=1,std::uint16_t bits=16) {
    std::vector<std::uint8_t> body;
    tag(body,"fmt ");put32(body,16);put16(body,format);put16(body,static_cast<std::uint16_t>(channels));
    put32(body,rate);put32(body,rate*channels*bits/8);put16(body,static_cast<std::uint16_t>(channels*bits/8));put16(body,bits);
    if(oddJunk){tag(body,"JUNK");put32(body,3);body.push_back(1);body.push_back(2);body.push_back(3);body.push_back(0);}
    tag(body,"data");put32(body,static_cast<std::uint32_t>(samples.size()*2));
    for(const auto value:samples)put16(body,static_cast<std::uint16_t>(value));
    std::vector<std::uint8_t> bytes;tag(bytes,"RIFF");put32(bytes,static_cast<std::uint32_t>(4+body.size()));tag(bytes,"WAVE");
    bytes.insert(bytes.end(),body.begin(),body.end());return bytes;
}
std::vector<std::uint8_t> wav24(unsigned channels,std::uint32_t rate,const std::vector<std::int32_t>& samples,
                                bool oddJunk=false,std::uint16_t format=1) {
    std::vector<std::uint8_t> body;
    tag(body,"fmt ");put32(body,16);put16(body,format);put16(body,static_cast<std::uint16_t>(channels));
    put32(body,rate);put32(body,rate*channels*3);put16(body,static_cast<std::uint16_t>(channels*3));put16(body,24);
    if(oddJunk){tag(body,"JUNK");put32(body,5);for(unsigned i=0;i<5;++i)body.push_back(static_cast<std::uint8_t>(0x5A+i));body.push_back(0);}
    tag(body,"data");put32(body,static_cast<std::uint32_t>(samples.size()*3));
    for(const auto value:samples)put24(body,value);
    if((samples.size()*3u)&1u)body.push_back(0);
    std::vector<std::uint8_t> bytes;tag(bytes,"RIFF");put32(bytes,static_cast<std::uint32_t>(4+body.size()));tag(bytes,"WAVE");
    bytes.insert(bytes.end(),body.begin(),body.end());return bytes;
}
std::vector<std::uint8_t> wavFloat(unsigned channels,std::uint32_t rate,
                                   const std::vector<std::uint32_t>& bitPatterns,
                                   bool oddJunk=false,bool factChunk=false) {
    const auto dataBytes=static_cast<std::uint32_t>(bitPatterns.size()*4);
    std::vector<std::uint8_t> body;
    tag(body,"fmt ");put32(body,16);put16(body,3);put16(body,static_cast<std::uint16_t>(channels));
    put32(body,rate);put32(body,rate*channels*4);put16(body,static_cast<std::uint16_t>(channels*4));put16(body,32);
    if(factChunk){tag(body,"fact");put32(body,4);put32(body,static_cast<std::uint32_t>(bitPatterns.size()/channels));}
    if(oddJunk){tag(body,"JUNK");put32(body,3);body.push_back(1);body.push_back(2);body.push_back(3);body.push_back(0);}
    tag(body,"data");put32(body,dataBytes);
    for(const auto bits:bitPatterns)put32(body,bits);
    if(dataBytes&1)body.push_back(0);
    std::vector<std::uint8_t> bytes;tag(bytes,"RIFF");put32(bytes,static_cast<std::uint32_t>(4+body.size()));tag(bytes,"WAVE");
    bytes.insert(bytes.end(),body.begin(),body.end());return bytes;
}
std::vector<std::uint8_t> wavFloatValues(unsigned channels,std::uint32_t rate,const std::vector<float>& samples){
    std::vector<std::uint32_t> bits(samples.size());
    for(std::size_t i=0;i<samples.size();++i)bits[i]=std::bit_cast<std::uint32_t>(samples[i]);
    return wavFloat(channels,rate,bits);
}
double resampleRms(const std::vector<float>& values,std::size_t begin,std::size_t end){
    double sum=0.0;
    for(std::size_t i=begin;i<end;++i)sum+=double(values[i])*double(values[i]);
    return std::sqrt(sum/double(end-begin));
}
std::vector<std::uint8_t> patch16(std::vector<std::uint8_t> bytes,std::size_t offset,std::uint16_t value){
    bytes[offset]=static_cast<std::uint8_t>(value);bytes[offset+1]=static_cast<std::uint8_t>(value>>8);return bytes;
}
std::vector<std::uint8_t> patch32(std::vector<std::uint8_t> bytes,std::size_t offset,std::uint32_t value){
    for(unsigned i=0;i<4;++i)bytes[offset+i]=static_cast<std::uint8_t>(value>>(i*8));return bytes;
}
void expect(aion::WavDecodeStatus actual,aion::WavDecodeStatus expected,const char* why){check(actual==expected,why);}
}
void wavLoadTests(){
    using namespace aion;
    const std::vector<std::int16_t> stereo{-32768,-32767,-12345,12345,-1,0,1,32767};
    auto bytes=wav(2,48000,stereo);
    WavData decoded;
    check(decodeWavPcm16(bytes,48000,100,decoded)==WavDecodeStatus::ok,"stereo PCM16 decodes");
    check(decoded.channels==2&&decoded.sampleRate==48000&&decoded.length()==4,"stereo identity");
    for(unsigned i=0;i<4;++i)for(unsigned c=0;c<2;++c){
        const auto expected=static_cast<float>(stereo[i*2+c])/32768.0f;
        const auto actual=c?decoded.right[i]:decoded.left[i];
        check(actual==expected,"stereo sample exact /32768");
    }
    const std::vector<std::int16_t> mono{-32768,-1,0,1,32767};
    decoded={};
    check(decodeWavPcm16(wav(1,44100,mono),44100,100,decoded)==WavDecodeStatus::ok,"mono PCM16 decodes");
    check(decoded.channels==1&&decoded.right.empty()&&decoded.length()==5,"mono storage stays mono");
    for(unsigned i=0;i<mono.size();++i)check(decoded.left[i]==static_cast<float>(mono[i])/32768.0f,"mono sample exact");
    // Unknown odd-sized chunks are skipped with their RIFF padding.
    decoded={};
    check(decodeWavPcm16(wav(2,48000,stereo,true),48000,100,decoded)==WavDecodeStatus::ok,"odd JUNK chunk skipped");
    check(decoded.length()==4&&decoded.left[0]==-1.0f,"JUNK does not shift data");
    // PCM24: exact sign extension and /8388608 scaling for min/max/-1/0/+1,
    // asymmetric stereo, mono, and an odd-sized padded chunk.
    const std::vector<std::int32_t> stereo24{-8388608,8388607,-1,1,0,123457,-123457,4194304,5592405,-5592405};
    decoded={};
    check(decodeWavPcm(wav24(2,48000,stereo24),48000,100,decoded)==WavDecodeStatus::ok,"stereo PCM24 decodes");
    check(decoded.channels==2&&decoded.sampleRate==48000&&decoded.length()==5,"PCM24 stereo identity");
    for(unsigned i=0;i<5;++i)for(unsigned c=0;c<2;++c){
        const auto expected=static_cast<float>(stereo24[i*2+c])/8388608.0f;
        const auto actual=c?decoded.right[i]:decoded.left[i];
        check(actual==expected,"PCM24 stereo sample exact /8388608");
    }
    const std::vector<std::int32_t> mono24{-8388608,-1,0,1,8388607};
    decoded={};
    check(decodeWavPcm(wav24(1,44100,mono24),44100,100,decoded)==WavDecodeStatus::ok,"mono PCM24 decodes");
    check(decoded.channels==1&&decoded.right.empty()&&decoded.length()==5,"PCM24 mono storage stays mono");
    for(unsigned i=0;i<mono24.size();++i)check(decoded.left[i]==static_cast<float>(mono24[i])/8388608.0f,"PCM24 mono sample exact");
    decoded={};
    check(decodeWavPcm(wav24(2,48000,stereo24,true),48000,100,decoded)==WavDecodeStatus::ok,"PCM24 odd JUNK chunk skipped");
    check(decoded.length()==5&&decoded.left[0]==-1.0f,"PCM24 JUNK does not shift data");
    const auto bytes24=wav24(2,48000,stereo24);
    check(decodeWavPcm(bytes,48000,100,decoded)==WavDecodeStatus::ok,"general decoder accepts PCM16");
    // PCM24 rejects unsupported format/bit depth/channel count/rate/pool/data
    // alignment/byte rate and truncation with the existing error statuses.
    expect(decodeWavPcm(wav24(2,48000,stereo24,false,3),48000,100,decoded),WavDecodeStatus::unsupportedFormat,"PCM24 format 3 rejected");
    expect(decodeWavPcm(patch16(bytes24,34,20),48000,100,decoded),WavDecodeStatus::unsupportedBitDepth,"PCM20 rejected");
    expect(decodeWavPcm(wav24(3,48000,stereo24),48000,100,decoded),WavDecodeStatus::unsupportedChannels,"PCM24 3 channels rejected");
    expect(decodeWavPcm(wav24(2,44100,stereo24),48000,100,decoded),WavDecodeStatus::sampleRateMismatch,"PCM24 rate mismatch rejected");
    expect(decodeWavPcm(wav24(1,48000,{}),48000,100,decoded),WavDecodeStatus::emptyData,"PCM24 empty data rejected");
    expect(decodeWavPcm(bytes24,48000,2,decoded),WavDecodeStatus::tooManyFrames,"PCM24 pool frame bound enforced");
    expect(decodeWavPcm(patch32(bytes24,40,29),48000,100,decoded),WavDecodeStatus::dataMisaligned,"PCM24 partial frame rejected");
    expect(decodeWavPcm(patch32(bytes24,28,48000*6+1),48000,100,decoded),WavDecodeStatus::malformedChunk,"PCM24 byte-rate rejected");
    expect(decodeWavPcm(patch16(bytes24,32,4),48000,100,decoded),WavDecodeStatus::malformedChunk,"PCM24 block-align rejected");
    expect(decodeWavPcm(patch32(bytes24,40,31),48000,100,decoded),WavDecodeStatus::truncated,"PCM24 declared data truncation rejected");
    expect(decodeWavPcm16(bytes24,48000,100,decoded),WavDecodeStatus::unsupportedBitDepth,"strict PCM16 helper rejects PCM24");
    std::atomic<bool> cancelled24{true};
    expect(decodeWavPcm(bytes24,48000,100,decoded,&cancelled24),WavDecodeStatus::cancelled,"PCM24 cancelled decode rejected promptly");
    check(decoded.left.empty()&&decoded.right.empty(),"PCM24 cancellation clears partial output");
#ifdef AION_CORE_TEST_ALLOCATION_HOOK
    failWorkerAllocation.store(true,std::memory_order_release);
    expect(decodeWavPcm(bytes24,48000,100,decoded),WavDecodeStatus::allocationFailure,"PCM24 allocation failure rejected");
    check(decoded.left.empty()&&decoded.right.empty(),"PCM24 allocation failure clears partial output");
#endif
    // Format-3 IEEE binary32: exact little-endian bit preservation for +0/-0,
    // +/-1, headroom above 1 through the documented 16.0 cap, subnormals and an
    // asymmetric stereo frame. Values are compared by bit pattern, not by an
    // arithmetic re-derivation.
    const std::vector<std::uint32_t> stereoFloat{
        0x00000000u,0x80000000u,0x3F800000u,0xBF800000u,
        0x3FC00000u,0xBFC00000u,0x40800000u,0xC0800000u,
        0x41800000u,0xC1800000u,0x00000001u,0x80000001u,
        0x00800000u,0x80800000u,0x3DCCCCCDu,0x40200000u};
    const auto floatBytes=wavFloat(2,48000,stereoFloat);
    decoded={};
    check(decodeWavPcm(floatBytes,48000,100,decoded)==WavDecodeStatus::ok,"stereo float32 decodes");
    check(decoded.channels==2&&decoded.sampleRate==48000&&decoded.length()==8,"float32 stereo identity");
    for(unsigned i=0;i<8;++i){
        check(std::bit_cast<std::uint32_t>(decoded.left[i])==stereoFloat[i*2],"float32 exact left bits");
        check(std::bit_cast<std::uint32_t>(decoded.right[i])==stereoFloat[i*2+1],"float32 exact right bits");
    }
    check(std::bit_cast<std::uint32_t>(decoded.left[0])==0x00000000u,"positive zero preserved");
    check(std::bit_cast<std::uint32_t>(decoded.right[0])==0x80000000u,"negative zero preserved");
    check(std::bit_cast<std::uint32_t>(decoded.left[4])==0x41800000u,"+16.0 headroom accepted exactly");
    check(std::bit_cast<std::uint32_t>(decoded.right[4])==0xC1800000u,"-16.0 headroom accepted exactly");
    // fact and unknown odd-sized chunks are skipped with RIFF padding.
    decoded={};
    check(decodeWavPcm(wavFloat(2,48000,stereoFloat,true,true),48000,100,decoded)==WavDecodeStatus::ok,"float32 fact/JUNK chunks skipped");
    check(decoded.length()==8&&std::bit_cast<std::uint32_t>(decoded.left[0])==0x00000000u
        &&std::bit_cast<std::uint32_t>(decoded.right[7])==0x40200000u,"float32 chunks do not shift data");
    const std::vector<std::uint32_t> monoFloat{0x80000000u,0x00000000u,0x3F800000u,0x41800000u,0x00000001u};
    decoded={};
    check(decodeWavPcm(wavFloat(1,44100,monoFloat),44100,100,decoded)==WavDecodeStatus::ok,"mono float32 decodes");
    check(decoded.channels==1&&decoded.right.empty()&&decoded.length()==5,"float32 mono storage stays mono");
    for(unsigned i=0;i<monoFloat.size();++i)check(std::bit_cast<std::uint32_t>(decoded.left[i])==monoFloat[i],"float32 mono exact bits");
    check(std::string(wavDecodeStatusName(WavDecodeStatus::floatOutOfRange))=="float_out_of_range","float range status name");
    // Nonfinite and above-cap values reject the whole import and clear any
    // previous output; the decoder never normalizes or clamps them.
    const std::vector<std::uint32_t> rejectedFloat{0x7FC00000u,0x7F800000u,0xFF800000u,0x41840000u,0xC1840000u,0x7F7FFFFFu};
    for(const auto bad:rejectedFloat){
        WavData partial;partial.channels=2;partial.sampleRate=48000;partial.left={5.0f};partial.right={6.0f};
        expect(decodeWavPcm(wavFloat(2,48000,{bad,0x00000000u}),48000,100,partial),WavDecodeStatus::floatOutOfRange,"nonfinite/out-of-range float rejected");
        check(partial.left.empty()&&partial.right.empty()&&partial.channels==0,"float rejection clears partial output");
    }
    // The strict PCM16 wrapper still rejects format-3 content, and malformed
    // float chunks keep the existing format/bit-depth/alignment/rate bounds.
    expect(decodeWavPcm16(floatBytes,48000,100,decoded),WavDecodeStatus::unsupportedFormat,"strict PCM16 helper rejects float32");
    expect(decodeWavPcm(patch16(floatBytes,20,1),48000,100,decoded),WavDecodeStatus::unsupportedBitDepth,"PCM32 format 1 rejected");
    expect(decodeWavPcm(patch16(floatBytes,20,2),48000,100,decoded),WavDecodeStatus::unsupportedFormat,"compressed format rejected");
    expect(decodeWavPcm(patch16(floatBytes,20,0xFFFE),48000,100,decoded),WavDecodeStatus::unsupportedFormat,"extensible format rejected");
    expect(decodeWavPcm(patch16(floatBytes,34,16),48000,100,decoded),WavDecodeStatus::unsupportedFormat,"float16 format 3 rejected");
    expect(decodeWavPcm(patch16(floatBytes,34,64),48000,100,decoded),WavDecodeStatus::unsupportedFormat,"float64 format 3 rejected");
    expect(decodeWavPcm(wavFloat(3,48000,{0,0,0,0x3F800000u,0x3F800000u,0x3F800000u}),48000,100,decoded),WavDecodeStatus::unsupportedChannels,"float32 3 channels rejected");
    expect(decodeWavPcm(wavFloat(2,44100,stereoFloat),48000,100,decoded),WavDecodeStatus::sampleRateMismatch,"float32 rate mismatch rejected");
    expect(decodeWavPcm(wavFloat(2,48000,{}),48000,100,decoded),WavDecodeStatus::emptyData,"float32 empty data rejected");
    expect(decodeWavPcm(floatBytes,48000,2,decoded),WavDecodeStatus::tooManyFrames,"float32 pool frame bound enforced");
    expect(decodeWavPcm(patch32(floatBytes,40,63),48000,100,decoded),WavDecodeStatus::dataMisaligned,"float32 partial frame rejected");
    expect(decodeWavPcm(patch32(floatBytes,28,48000*8+1),48000,100,decoded),WavDecodeStatus::malformedChunk,"float32 byte-rate rejected");
    expect(decodeWavPcm(patch16(floatBytes,32,6),48000,100,decoded),WavDecodeStatus::malformedChunk,"float32 block-align rejected");
    expect(decodeWavPcm(patch32(floatBytes,40,68),48000,100,decoded),WavDecodeStatus::truncated,"float32 declared data truncation rejected");
    std::atomic<bool> cancelledFloat{true};
    expect(decodeWavPcm(floatBytes,48000,100,decoded,&cancelledFloat),WavDecodeStatus::cancelled,"float32 cancelled decode rejected promptly");
    check(decoded.left.empty()&&decoded.right.empty(),"float32 cancellation clears partial output");
#ifdef AION_CORE_TEST_ALLOCATION_HOOK
    failWorkerAllocation.store(true,std::memory_order_release);
    expect(decodeWavPcm(floatBytes,48000,100,decoded),WavDecodeStatus::allocationFailure,"float32 allocation failure rejected");
    check(decoded.left.empty()&&decoded.right.empty(),"float32 allocation failure clears partial output");
#endif
    WavData untouched;untouched.channels=2;untouched.sampleRate=1;untouched.left={7};
    expect(decodeWavPcm16({},48000,100,untouched),WavDecodeStatus::empty,"empty file rejected");
    check(untouched.left.empty()&&untouched.channels==0,"rejection clears output");
    auto truncated=bytes;truncated.resize(20);
    expect(decodeWavPcm16(truncated,48000,100,decoded),WavDecodeStatus::truncated,"truncated header rejected");
    auto bad=bytes;bad[0]='X';
    expect(decodeWavPcm16(bad,48000,100,decoded),WavDecodeStatus::notRiff,"non-RIFF rejected");
    bad=bytes;bad[8]='X';
    expect(decodeWavPcm16(bad,48000,100,decoded),WavDecodeStatus::notWave,"non-WAVE rejected");
    expect(decodeWavPcm16(wav(2,48000,stereo,false,3,16),48000,100,decoded),WavDecodeStatus::unsupportedFormat,"float/other format rejected");
    expect(decodeWavPcm16(wav(2,48000,stereo,false,1,24),48000,100,decoded),WavDecodeStatus::unsupportedBitDepth,"24-bit rejected");
    expect(decodeWavPcm16(wav(3,48000,stereo),48000,100,decoded),WavDecodeStatus::unsupportedChannels,"3 channels rejected");
    expect(decodeWavPcm16(wav(2,44100,stereo),48000,100,decoded),WavDecodeStatus::sampleRateMismatch,"rate mismatch rejected");
    expect(decodeWavPcm16(wav(1,48000,{}),48000,100,decoded),WavDecodeStatus::emptyData,"empty data rejected");
    expect(decodeWavPcm16(wav(2,48000,stereo),48000,3,decoded),WavDecodeStatus::tooManyFrames,"pool frame bound enforced");
    std::atomic<bool> cancelled{true};
    expect(decodeWavPcm16(bytes,48000,100,decoded,&cancelled),WavDecodeStatus::cancelled,"cancelled decode rejected promptly");
    check(decoded.left.empty()&&decoded.right.empty(),"cancelled decode clears partial output");
    auto misaligned=wav(2,48000,stereo);
    // Grow the RIFF and data sizes by one but keep the payload short: the strict
    // chunk bound must reject rather than decode a partial frame.
    misaligned=patch32(misaligned,40,17);
    expect(decodeWavPcm16(misaligned,48000,100,decoded),WavDecodeStatus::truncated,"misaligned/declared data truncation rejected");
    // Preparation-time 44.1/48 kHz conversion. The decoder's same-rate contract
    // above is unchanged; this wrapper adds the two documented ratios only.
    auto converted=WavData{};
    check(decodeWavPcmForRate(bytes,48000,100,converted)==WavDecodeStatus::ok,"same-rate fast path accepts PCM16");
    check(converted.length()==4&&converted.channels==2,"same-rate fast path keeps the decode identity");
    const std::vector<std::uint32_t> sameRateBits{
        0x00000000u,0x80000000u,0x3F800000u,0xBF800000u,0x00000001u,0x00800000u,0x3FC00000u};
    const auto sameRateBytes=wavFloat(1,44100,sameRateBits);
    WavData strictSame,fastSame;
    check(decodeWavPcm(sameRateBytes,44100,100,strictSame)==WavDecodeStatus::ok,"strict 44.1 decode");
    check(decodeWavPcmForRate(sameRateBytes,44100,100,fastSame)==WavDecodeStatus::ok,"same-rate wrapper decode");
    check(fastSame.channels==1&&fastSame.sampleRate==44100&&fastSame.length()==sameRateBits.size(),"same-rate wrapper identity");
    for(std::size_t i=0;i<sameRateBits.size();++i)
        check(std::bit_cast<std::uint32_t>(fastSame.left[i])==std::bit_cast<std::uint32_t>(strictSame.left[i]),
            "same-rate wrapper preserves exact float bits");
    constexpr double testPi=3.14159265358979323846264338327950288;
    const auto makeSine=[&](double rate,double frequency,unsigned frames,double amplitude){
        std::vector<float> samples(frames);
        for(unsigned i=0;i<frames;++i)
            samples[i]=static_cast<float>(amplitude*std::sin(2.0*testPi*frequency*double(i)/rate));
        return samples;
    };
    // Duration is nearest-frame round half up. 8 input frames at 44.1 -> 48 is
    // 8.707 -> 9; 8 at 48 -> 44.1 is 7.35 -> 7. 80 at 48 -> 44.1 is 73.5 -> 74.
    const auto eightMono=wavFloatValues(1,44100,std::vector<float>(8,0.25f));
    check(decodeWavPcmForRate(eightMono,48000,100,converted)==WavDecodeStatus::ok,"44.1 -> 48 admitted");
    check(converted.channels==1&&converted.sampleRate==48000&&converted.length()==9,"44.1 -> 48 rounded duration/mono identity");
    check(decodeWavPcmForRate(wavFloatValues(1,48000,std::vector<float>(8,0.25f)),44100,100,converted)==WavDecodeStatus::ok,
        "48 -> 44.1 admitted");
    check(converted.channels==1&&converted.sampleRate==44100&&converted.length()==7,"48 -> 44.1 rounded duration/mono identity");
    check(decodeWavPcmForRate(wavFloatValues(1,44100,std::vector<float>(147,0.25f)),48000,1000,converted)==WavDecodeStatus::ok
        &&converted.length()==160,"44.1 -> 48 aligned duration");
    check(decodeWavPcmForRate(wavFloatValues(1,48000,std::vector<float>(80,0.25f)),44100,1000,converted)==WavDecodeStatus::ok
        &&converted.length()==74,"48 -> 44.1 half-up duration");
    check(decodeWavPcmForRate(wavFloatValues(1,44100,std::vector<float>(1,0.25f)),48000,1000,converted)==WavDecodeStatus::ok
        &&converted.length()==1,"44.1 -> 48 one-frame duration");
    check(decodeWavPcmForRate(wavFloatValues(1,48000,std::vector<float>(1,0.25f)),44100,1000,converted)==WavDecodeStatus::ok
        &&converted.length()==1,"48 -> 44.1 one-frame duration");
    // DC/interior gain stays unity (the kernel is not normalized or clipped).
    const auto upDc=wavFloatValues(1,44100,std::vector<float>(4096,0.25f));
    check(decodeWavPcmForRate(upDc,48000,100000,converted)==WavDecodeStatus::ok,"up DC conversion");
    check(converted.length()==4458,"up DC duration");
    double dcSum=0.0;
    for(std::size_t i=512;i<converted.left.size()-512;++i)dcSum+=converted.left[i];
    const auto upDcMean=dcSum/double(converted.left.size()-1024);
    check(std::fabs(upDcMean-0.25)<1e-4,"up DC interior gain");
    const auto downDc=wavFloatValues(1,48000,std::vector<float>(4096,0.25f));
    check(decodeWavPcmForRate(downDc,44100,100000,converted)==WavDecodeStatus::ok,"down DC conversion");
    check(converted.length()==3763,"down DC duration");
    dcSum=0.0;
    for(std::size_t i=512;i<converted.left.size()-512;++i)dcSum+=converted.left[i];
    const auto downDcMean=dcSum/double(converted.left.size()-1024);
    check(std::fabs(downDcMean-0.25)<1e-4,"down DC interior gain");
    // Asymmetric stereo is processed independently with the same phase/coeffs.
    const auto asymLeft=makeSine(44100,1000,2048,0.4);
    const auto asymRight=makeSine(44100,700,2048,0.2);
    std::vector<float> interleaved(asymLeft.size()*2);
    for(std::size_t i=0;i<asymLeft.size();++i){interleaved[i*2]=asymLeft[i];interleaved[i*2+1]=asymRight[i];}
    WavData upLeft,upRight,upStereo;
    check(decodeWavPcmForRate(wavFloatValues(1,44100,asymLeft),48000,100000,upLeft)==WavDecodeStatus::ok,"left conversion");
    check(decodeWavPcmForRate(wavFloatValues(1,44100,asymRight),48000,100000,upRight)==WavDecodeStatus::ok,"right conversion");
    check(decodeWavPcmForRate(wavFloatValues(2,44100,interleaved),48000,100000,upStereo)==WavDecodeStatus::ok,"stereo conversion");
    check(upStereo.channels==2&&upStereo.sampleRate==48000&&upStereo.length()==upLeft.length(),"stereo conversion identity");
    for(std::size_t i=0;i<upStereo.left.size();++i){
        check(upStereo.left[i]==upLeft.left[i],"stereo left stays aligned");
        check(upStereo.right[i]==upRight.left[i],"stereo right stays aligned");
    }
    // Impulse timing: the centred kernel has no pre-roll, so an impulse at an
    // exactly aligned input frame peaks at the aligned output frame.
    std::vector<float> upImpulse(400,0.0f);upImpulse[147]=1.0f;
    check(decodeWavPcmForRate(wavFloatValues(1,44100,upImpulse),48000,100000,converted)==WavDecodeStatus::ok,"up impulse conversion");
    std::size_t upPeak=0;
    for(std::size_t i=0;i<converted.left.size();++i)
        if(std::fabs(converted.left[i])>std::fabs(converted.left[upPeak]))upPeak=i;
    check(upPeak==160,"up impulse peak timing");
    check(std::fabs(converted.left[upPeak])>0.9,"up impulse peak gain");
    for(int d=1;d<=48;++d)
        check(std::fabs(double(converted.left[160+d])-double(converted.left[160-d]))<1e-6,"up impulse symmetry");
    std::vector<float> downImpulse(400,0.0f);downImpulse[160]=1.0f;
    check(decodeWavPcmForRate(wavFloatValues(1,48000,downImpulse),44100,100000,converted)==WavDecodeStatus::ok,"down impulse conversion");
    std::size_t downPeak=0;
    for(std::size_t i=0;i<converted.left.size();++i)
        if(std::fabs(converted.left[i])>std::fabs(converted.left[downPeak]))downPeak=i;
    check(downPeak==147,"down impulse peak timing");
    check(std::fabs(converted.left[downPeak])>0.85,"down impulse peak gain");
    for(int d=1;d<=32;++d)
        check(std::fabs(double(converted.left[147+d])-double(converted.left[147-d]))<1e-6,"down impulse symmetry");
    // Passband through 0.90 of the lower Nyquist; stopband from 0.98.
    const auto passUp=makeSine(44100,0.90*22050.0,16384,0.5);
    check(decodeWavPcmForRate(wavFloatValues(1,44100,passUp),48000,100000,converted)==WavDecodeStatus::ok,"up passband conversion");
    const auto upPassRms=resampleRms(converted.left,512,converted.left.size()-512);
    check(std::fabs(upPassRms/(0.5/std::sqrt(2.0))-1.0)<0.01,"up passband gain");
    const auto passDown=makeSine(48000,0.90*22050.0,16384,0.5);
    check(decodeWavPcmForRate(wavFloatValues(1,48000,passDown),44100,100000,converted)==WavDecodeStatus::ok,"down passband conversion");
    const auto downPassRms=resampleRms(converted.left,512,converted.left.size()-512);
    check(std::fabs(downPassRms/(0.5/std::sqrt(2.0))-1.0)<0.01,"down passband gain");
    const auto stopEdge=makeSine(48000,0.98*22050.0,16384,0.5);
    check(decodeWavPcmForRate(wavFloatValues(1,48000,stopEdge),44100,100000,converted)==WavDecodeStatus::ok,"down stopband edge conversion");
    const auto downStopEdgeRms=resampleRms(converted.left,512,converted.left.size()-512);
    check(downStopEdgeRms/(0.5/std::sqrt(2.0))<0.001,"down declared stopband edge rejection >= 60 dB");
    const auto stopDown=makeSine(48000,23000.0,16384,0.5);
    check(decodeWavPcmForRate(wavFloatValues(1,48000,stopDown),44100,100000,converted)==WavDecodeStatus::ok,"down stopband conversion");
    const auto downStopRms=resampleRms(converted.left,512,converted.left.size()-512);
    check(downStopRms/(0.5/std::sqrt(2.0))<0.001,"down stopband rejection >= 60 dB");
    // Other mismatches stay explicit; same-rate still uses the decoder contract.
    expect(decodeWavPcmForRate(wavFloatValues(1,32000,{0.5f}),48000,100,converted),
        WavDecodeStatus::sampleRateMismatch,"unsupported 32k -> 48k mismatch rejected");
    expect(decodeWavPcmForRate(wavFloatValues(1,44100,{0.5f}),44101,100,converted),
        WavDecodeStatus::sampleRateMismatch,"unsupported 44.1k -> 44.101k mismatch rejected");
    for(const double invalidTarget:{1e300,4294967296.0,48000.5,-1.0,0.0,
            std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()}){
        expect(decodeWavPcmForRate(eightMono,invalidTarget,100,converted),
            WavDecodeStatus::sampleRateMismatch,"invalid target rejected without integer narrowing");
        check(converted.left.empty()&&converted.right.empty(),"invalid target leaves no partial output");
    }
    expect(decodeWavPcmForRate(wavFloat(1,44100,{}),48000,100,converted),
        WavDecodeStatus::emptyData,"conversion rejects empty data");
    // Capacity is checked against the converted length before output allocation.
    expect(decodeWavPcmForRate(wavFloatValues(1,44100,std::vector<float>(160,0.5f)),48000,173,converted),
        WavDecodeStatus::tooManyFrames,"up converted pool bound enforced");
    check(converted.left.empty(),"up capacity rejection clears output");
    expect(decodeWavPcmForRate(wavFloatValues(1,48000,std::vector<float>(80,0.5f)),44100,73,converted),
        WavDecodeStatus::tooManyFrames,"down converted pool bound enforced");
    check(converted.left.empty(),"down capacity rejection clears output");
#ifdef AION_CORE_TEST_ALLOCATION_HOOK
    const auto oomBytes=wavFloatValues(1,44100,std::vector<float>(512,0.5f));
    failWorkerAllocation.store(true,std::memory_order_release);
    expect(decodeWavPcmForRate(oomBytes,48000,100000,converted),
        WavDecodeStatus::allocationFailure,"conversion allocation failure rejected");
    check(converted.left.empty()&&converted.right.empty(),"conversion allocation failure clears output");
    check(decodeWavPcmForRate(oomBytes,48000,100000,converted)==WavDecodeStatus::ok,
        "fresh conversion recovers after allocation failure");
#endif
    std::atomic<bool> cancelledConversion{true};
    expect(decodeWavPcmForRate(upDc,48000,100000,converted,&cancelledConversion),
        WavDecodeStatus::cancelled,"pre-cancelled conversion rejected");
    check(converted.left.empty(),"cancelled conversion clears output");
    // A mid-conversion flag must be observed before the whole buffer completes.
    {
        const auto largeBytes=wavFloatValues(1,44100,std::vector<float>(1000000,0.0f));
        std::atomic<bool> middleCancel{false};
        std::thread canceller([&middleCancel]{
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            middleCancel.store(true,std::memory_order_release);
        });
        const auto middleStatus=decodeWavPcmForRate(largeBytes,48000,2000000,converted,&middleCancel);
        canceller.join();
        expect(middleStatus,WavDecodeStatus::cancelled,"mid-conversion cancellation is responsive");
        check(converted.left.empty(),"mid-conversion cancellation clears output");
    }
    check(decodeWavPcmForRate(eightMono,48000,100,converted)==WavDecodeStatus::ok,
        "fresh conversion recovers after cancellation");
    check(converted.length()==9,"fresh conversion after cancellation has exact duration");
    std::cout<<"PASS: independent PCM16/PCM24/format-3 float32 mono/stereo decode, exact /32768, /8388608 and preserved float bits, +/-16.0 finite headroom cap with whole-import nonfinite/out-of-range rejection, fact/odd-chunk padding, strict malformed/format/rate/frame bounds, and 44.1/48 kHz windowed-sinc conversion with same-rate exact bits, both ratios, rounded duration, DC/passband gain, impulse timing, stopband rejection and capacity/cancellation recovery\n";
}
