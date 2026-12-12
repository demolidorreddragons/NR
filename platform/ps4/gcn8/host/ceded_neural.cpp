
#include "ceded_neural.h"
#include "packed_model_loader.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <set>
namespace pne::gcn8::host {
namespace {
struct Json{enum T{Null,Bool,Num,Str,Arr,Obj}t=Null;bool b=false;double n=0;std::string s;std::vector<Json> a;std::map<std::string,Json> o;};
struct Parser{const char*p;const char*e;bool ok=true;
 void ws(){while(p<e&&(*p==' '||*p=='\n'||*p=='\r'||*p=='\t'))p++;}
 Json val(int d=0){Json j;if(d>64){ok=false;return j;}ws();if(p>=e){ok=false;return j;}
  if(*p=='{'){j.t=Json::Obj;p++;ws();if(p<e&&*p=='}'){p++;return j;}while(ok){ws();auto k=str();if(!ok)break;ws();if(p>=e||*p++!=':'){ok=false;break;}auto v=val(d+1);if(j.o.count(k.s))ok=false;j.o[k.s]=v;ws();if(p<e&&*p==','){p++;continue;}if(p<e&&*p=='}'){p++;break;}ok=false;}return j;}
  if(*p=='['){j.t=Json::Arr;p++;ws();if(p<e&&*p==']'){p++;return j;}while(ok){j.a.push_back(val(d+1));ws();if(p<e&&*p==','){p++;continue;}if(p<e&&*p==']'){p++;break;}ok=false;}return j;}
  if(*p=='"')return str();
  if(e-p>=4&&!strncmp(p,"true",4)){p+=4;j.t=Json::Bool;j.b=true;return j;}
  if(e-p>=5&&!strncmp(p,"false",5)){p+=5;j.t=Json::Bool;return j;}
  if(e-p>=4&&!strncmp(p,"null",4)){p+=4;return j;}
  char*end=nullptr;j.n=strtod(p,&end);if(end==p)ok=false;else{p=end;j.t=Json::Num;}return j;}
 Json str(){Json j;j.t=Json::Str;if(p>=e||*p++!='"'){ok=false;return j;}while(p<e&&*p!='"'){char c=*p++;if(c=='\\'){if(p>=e){ok=false;break;}char x=*p++;j.s+= x=='n'?'\n':x=='t'?'\t':x=='r'?'\r':x;}else j.s+=c;}if(p<e)p++;else ok=false;return j;}
};
const Json* get(const Json&j,const char*k){auto i=j.o.find(k);return i==j.o.end()?nullptr:&i->second;}
bool uintv(const Json*j,std::uint64_t&v){if(!j||j->t!=Json::Num||j->n<0||j->n>1.8e19||std::floor(j->n)!=j->n)return false;v=(std::uint64_t)j->n;return true;}
bool boolv(const Json*j,bool&v){if(!j)return true;if(j->t!=Json::Bool)return false;v=j->b;return true;}
std::vector<std::uint8_t> readfile(const char*path,bool&ok){std::ifstream f(path,std::ios::binary);ok=!!f;if(!ok)return{};f.seekg(0,std::ios::end);auto n=f.tellg();f.seekg(0);std::vector<std::uint8_t> d((size_t)n);ok=!!f.read((char*)d.data(),n);return d;}
}
const char* ceded_error_string(CededError e)noexcept{switch(e){case CededError::none:return"none";case CededError::null_argument:return"null_argument";case CededError::unreadable:return"unreadable";case CededError::parse:return"parse";case CededError::profile_mismatch:return"profile_mismatch";case CededError::invalid_tensor:return"invalid_tensor";case CededError::duplicate_tensor:return"duplicate_tensor";case CededError::slice_out_of_bounds:return"slice_out_of_bounds";case CededError::overlapping_weight:return"overlapping_weight";case CededError::weights_mismatch:return"weights_mismatch";}return"unknown";}
CededError load_ceded_model(const char*mp,const char*wp,bool profile,CededModel*out,std::string*detail){
 auto fail=[&](CededError e,const char*m){if(out)*out={};if(detail)*detail=m;return e;};
 if(!mp||!out)return fail(CededError::null_argument,"null argument");
 bool ok;auto bytes=readfile(mp,ok);if(!ok)return fail(CededError::unreadable,"manifest unreadable");
 Parser ps{(const char*)bytes.data(),(const char*)bytes.data()+bytes.size()};
 Json root=ps.val();ps.ws();if(!ps.ok||ps.p!=ps.e||root.t!=Json::Obj)return fail(CededError::parse,"manifest parse");
 CededModel m;auto*mn=get(root,"model_name");auto*ver=get(root,"version");auto*tensors=get(root,"tensors");
 if(!mn||mn->t!=Json::Str||!ver||ver->t!=Json::Str||!tensors||tensors->t!=Json::Arr||!uintv(get(root,"block_count"),m.block_count)||!uintv(get(root,"total_size"),m.total_size))return fail(CededError::parse,"missing top fields");
 m.model_name=mn->s;m.version=ver->s;
 std::set<std::string> names;
 for(auto&t:tensors->a){CededTensor x;auto*name=get(t,"name");auto*dtype=get(t,"dtype");auto*layout=get(t,"layout");auto*shape=get(t,"shape");
  if(t.t!=Json::Obj||!name||name->t!=Json::Str||name->s.empty()||!dtype||dtype->t!=Json::Str||!layout||layout->t!=Json::Str||!shape||shape->t!=Json::Arr||shape->a.empty()||shape->a.size()>4||!uintv(get(t,"block_id"),x.block_id)||!uintv(get(t,"offset"),x.offset)||!uintv(get(t,"size"),x.size))return fail(CededError::invalid_tensor,"tensor fields");
  x.name=name->s;x.dtype=dtype->s;x.layout=layout->s;
  if(!names.insert(x.name).second)return fail(CededError::duplicate_tensor,"duplicate tensor");
  if(x.dtype!="float16"||x.layout!="nchw"||x.block_id>=m.block_count)return fail(CededError::invalid_tensor,"dtype/layout/block");
  std::uint64_t prod=1;for(auto&d:shape->a){std::uint64_t v;if(!uintv(&d,v)||v==0||prod>std::numeric_limits<std::uint64_t>::max()/v)return fail(CededError::invalid_tensor,"shape");prod*=v;x.shape.push_back(v);}
  if(!boolv(get(t,"is_input"),x.is_input)||!boolv(get(t,"is_intermediate"),x.is_intermediate)||!boolv(get(t,"is_output"),x.is_output)||!boolv(get(t,"is_weight"),x.is_weight))return fail(CededError::invalid_tensor,"flags");
  // Peso f16: size tem de ser shape*2. Ativacao: 0 ou shape*2.
  if(x.is_weight&&x.size!=prod*2)return fail(CededError::invalid_tensor,"weight size != shape*2");
  if(!x.is_weight&&x.size!=0&&x.size!=prod*2)return fail(CededError::invalid_tensor,"activation size");
  m.tensors.push_back(x);}
 if(profile&&(m.block_count!=kCededBlockCount||m.tensors.size()!=kCededTensorCount||m.total_size!=kCededTotalSize))return fail(CededError::profile_mismatch,"67/157/total profile");
 if(wp){auto w=readfile(wp,ok);if(!ok)return fail(CededError::unreadable,"weights unreadable");m.weights_bytes=w.size();
  if(profile&&(w.size()!=kCededWeightsBytes||packed_model_sha256_hex(w.data(),w.size())!=kCededWeightsSha256))return fail(CededError::weights_mismatch,"weights size/sha");
  std::vector<std::pair<std::uint64_t,std::uint64_t>> slices;
  for(auto&t:m.tensors)if(t.is_weight){if(t.offset>w.size()||t.size>w.size()-t.offset)return fail(CededError::slice_out_of_bounds,"weight slice");slices.emplace_back(t.offset,t.offset+t.size);}
  std::sort(slices.begin(),slices.end());for(size_t i=1;i<slices.size();i++)if(slices[i].first<slices[i-1].second)return fail(CededError::overlapping_weight,"weight overlap");}
 m.ceded_profile_verified=profile;*out=m;return CededError::none;}
std::uint32_t ceded_semantics_blockers()noexcept{return 1|2|4|8|16|32;}
bool ceded_semantics_complete()noexcept{return false;}
float f16_to_f32(std::uint16_t h)noexcept{int s=(h>>15)&1,e=(h>>10)&31,f=h&1023;float v;if(e==0)v=std::ldexp((float)f,-24);else if(e==31)v=f?NAN:INFINITY;else v=std::ldexp(1.0f+f/1024.0f,e-15);return s?-v:v;}
std::uint16_t f32_to_f16(float v)noexcept{if(std::isnan(v))return 0x7e00;int s=std::signbit(v)?0x8000:0;v=std::fabs(v);if(v==0)return s;if(std::isinf(v))return s|0x7c00;if(v>=65520)return s|0x7c00;
 // round-to-nearest-even via scaling search on exponent
 int e;float m=std::frexp(v,&e); // v=m*2^e, m in [.5,1)
 int exp=e+14; // biased for 1.f form: value=(2m)*2^(e-1)
 if(exp<=0){float scaled=std::ldexp(v,24);long f=lrintf(scaled);if(f>=1024)return s|0x0400;return s|(std::uint16_t)f;}
 float frac=(2*m-1)*1024;long f=lrintf(frac);if(f==1024){f=0;exp++;if(exp>=31)return s|0x7c00;}return s|(exp<<10)|(std::uint16_t)f;}
float e4m3_to_f32(std::uint8_t x)noexcept{int s=(x>>7)&1,e=(x>>3)&15,f=x&7;if(e==15&&f==7)return NAN;float v=e==0?std::ldexp((float)f,-9):std::ldexp(1.0f+f/8.0f,e-7);return s?-v:v;}
std::uint8_t f32_to_e4m3(float v)noexcept{if(std::isnan(v))return 0x7f;int s=std::signbit(v)?0x80:0;v=std::fabs(v);if(v>=464)return s|0x7e;
 int best=0;float bd=1e30f;for(int i=0;i<0x7f;i++){float d=std::fabs(e4m3_to_f32((std::uint8_t)i)-v);if(d<bd||(d==bd&&(i&1)==0&&(best&1))){bd=d;best=i;}}return s|(std::uint8_t)best;}
bool ceded_transition_reference(const std::uint16_t*in,const std::uint16_t*weight,const std::uint16_t*skip,std::uint16_t scale,std::uint32_t h,std::uint32_t w,std::uint32_t c,std::uint8_t*out)noexcept{
 if(!in||!weight||!skip||!out||!h||!w||!c)return false;float sc=f16_to_f32(scale);
 for(std::uint32_t y=0;y<2*h;y++)for(std::uint32_t x=0;x<2*w;x++)for(std::uint32_t oc=0;oc<c;oc++){
  const std::uint16_t*src=in+((size_t)(y/2)*w+(x/2))*2*c;float acc=0;
  for(std::uint32_t ic=0;ic<2*c;ic++)acc+=f16_to_f32(src[ic])*f16_to_f32(weight[(size_t)oc*2*c+ic]);
  float gemm=f16_to_f32(f32_to_f16(acc));
  float merged=f16_to_f32(f32_to_f16(gemm+f16_to_f32(skip[((size_t)y*2*w+x)*c+oc])*sc));
  out[((size_t)y*2*w+x)*c+oc]=f32_to_e4m3(merged);}
 return true;}
CededTransitionCost ceded_transition_cost(std::uint32_t h,std::uint32_t w,std::uint32_t c)noexcept{CededTransitionCost r;r.macs=(std::uint64_t)h*w*2*c*c;r.output_elements=(std::uint64_t)4*h*w*c;r.weight_bytes=(std::uint64_t)2*c*c*2;return r;}
}
