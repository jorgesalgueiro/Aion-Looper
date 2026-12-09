// SPDX-License-Identifier: AGPL-3.0-only
// D2b20 decoder contract. Fixtures are encoded byte-by-byte here, independently
// of the production WAV encoder, so exact decoded PCM is not self-referential.
#include "core/Wav.h"
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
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
    std::cout<<"PASS: independent PCM16/PCM24/format-3 float32 mono/stereo decode, exact /32768, /8388608 and preserved float bits, +/-16.0 finite headroom cap with whole-import nonfinite/out-of-range rejection, fact/odd-chunk padding and strict malformed/format/rate/frame bounds\n";
}
