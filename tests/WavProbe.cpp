#include "core/Wav.h"
#include <iostream>
#include <string>
#include <cmath>
#include <cstdlib>
int main(int argc,char** argv){
    const std::string format=argc==2?argv[1]:"pcm16";if(format!="pcm16"&&format!="float32")return 2;
    unsigned channels,length;std::string rate;if(!(std::cin>>channels>>length>>rate)||channels<1||channels>2)return 2;
    std::vector<float> left(length),right(channels==2?length:0);
    for(unsigned i=0;i<length;++i)for(unsigned c=0;c<channels;++c){std::string sample;if(!(std::cin>>sample))return 2;(c?right:left)[i]=std::strtof(sample.c_str(),nullptr);}
    const auto bytes=aion::encodeWav(left,right,std::stod(rate),channels,
        format=="float32"?aion::WavEncoding::float32:aion::WavEncoding::pcm16);
    const char* hex="0123456789abcdef";for(const auto b:bytes)std::cout<<hex[b>>4]<<hex[b&15];std::cout<<'\n';
}
