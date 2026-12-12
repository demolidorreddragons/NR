#include "ceded_neural.h"
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
using namespace pne::gcn8::host;
static int checks=0;
#define CHECK(c) do{checks++;if(!(c)){printf("FAIL %d %s\n",__LINE__,#c);assert(c);}}while(0)
int main(){
 // Fixture sintetica rotulada: nao e o manifesto cedido.
 auto dir=std::filesystem::temp_directory_path()/"pne_ceded_test";
 std::filesystem::create_directories(dir);
 auto mp=dir/"manifest.json";auto wp=dir/"weights.bin";
 {std::ofstream f(mp);f<<R"({"model_name":"nr","version":"1.0","block_count":2,"total_size":16,"tensors":[{"name":"w0","block_id":0,"dtype":"float16","layout":"nchw","shape":[2,2],"offset":0,"size":8,"is_weight":true},{"name":"a0","block_id":1,"dtype":"float16","layout":"nchw","shape":[1,4,2,2],"offset":0,"size":0,"is_intermediate":true}]})";}
 {std::ofstream f(wp,std::ios::binary);char b[16]={};f.write(b,16);}
 CededModel m;std::string d;
 CHECK(load_ceded_model(mp.string().c_str(),wp.string().c_str(),false,&m,&d)==CededError::none);
 CHECK(m.tensors.size()==2&&m.weights_bytes==16);
 CHECK(load_ceded_model(mp.string().c_str(),wp.string().c_str(),true,&m,&d)==CededError::profile_mismatch);
 CHECK(!ceded_semantics_complete()&&ceded_semantics_blockers()!=0);
 // f16/e4m3
 CHECK(f16_to_f32(f32_to_f16(1.5f))==1.5f);
 CHECK(f16_to_f32(f32_to_f16(-0.25f))==-0.25f);
 CHECK(e4m3_to_f32(f32_to_e4m3(1.0f))==1.0f);
 CHECK(e4m3_to_f32(f32_to_e4m3(448.0f))==448.0f);
 CHECK(std::isnan(e4m3_to_f32(0x7f)));
 // Transicao: h=w=1 c=1, in=[2,3], weight=[1,0] => gemm 2
 // skip=4 scale=0.5 => merged 4 em toda saida 2x2
 std::uint16_t in[2]={f32_to_f16(2),f32_to_f16(3)};
 std::uint16_t wt[2]={f32_to_f16(1),f32_to_f16(0)};
 std::uint16_t sk[4]={f32_to_f16(4),f32_to_f16(4),f32_to_f16(4),f32_to_f16(4)};
 std::uint8_t out[4]={};
 CHECK(ceded_transition_reference(in,wt,sk,f32_to_f16(0.5f),1,1,1,out));
 for(auto v:out)CHECK(e4m3_to_f32(v)==4.0f);
 CHECK(!ceded_transition_reference(nullptr,wt,sk,0,1,1,1,out));
 auto cost=ceded_transition_cost(36,60,256);
 CHECK(cost.macs==36ull*60*2*256*256);
 // Custo CPU host medido, bloco 48 geometria 1920x1080
 std::uint32_t H=9,W=15,C=256; // 1/16 da geometria 48, CI viavel
 std::vector<std::uint16_t> bin((size_t)H*W*2*C,f32_to_f16(0.01f)),bw((size_t)C*2*C,f32_to_f16(0.01f)),bs((size_t)4*H*W*C,f32_to_f16(0.01f));
 std::vector<std::uint8_t> bout((size_t)4*H*W*C);
 auto t0=std::chrono::steady_clock::now();
 CHECK(ceded_transition_reference(bin.data(),bw.data(),bs.data(),f32_to_f16(1),H,W,C,bout.data()));
 auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-t0).count();
 printf("ceded_neural: %d checks PASSED transition48_cpu_us=%lld macs=%llu\n",checks,(long long)us,(unsigned long long)cost.macs);
 return 0;
}
