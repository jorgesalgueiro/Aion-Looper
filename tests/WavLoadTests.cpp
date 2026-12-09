// SPDX-License-Identifier: AGPL-3.0-only
// D2b20 decoder contract. Fixtures are encoded byte-by-byte here, independently
// of the production WAV encoder, so exact decoded PCM is not self-referential.
#include "core/Wav.h"
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>
namespace {
void check(bool ok,const char* why){if(!ok){std::cerr<<"FAIL: "<<why<<'\n';std::exit(1);}}
void put16(std::vector<std::uint8_t>& bytes,std::uint16_t value){bytes.push_back(static_cast<std::uint8_t>(value));bytes.push_back(static_cast<std::uint8_t>(value>>8));}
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
    std::cout<<"PASS: independent PCM16 mono/stereo decode, exact /32768 values, odd-chunk padding and strict malformed/format/rate/frame bounds\n";
}
