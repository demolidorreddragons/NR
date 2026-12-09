#include "pne/github_oauth.hpp"
#include "plugin_common.h"
#include <orbis/Http.h>
#include <orbis/Ssl.h>
#include <orbis/Net.h>
#include <orbis/Sysmodule.h>
#include <pthread.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
extern "C" int nanosleep(const struct timespec*, struct timespec*);
extern "C" int *__error(void);
extern "C" int *__errno_location(void) { return __error(); }
#include <string>
#include <vector>

namespace {
int g_pool=-1, g_ssl=-1, g_http=-1, g_template=-1;
bool g_loaded_net=false, g_loaded_ssl=false, g_loaded_http=false;
// g_lock: shared state. g_http_lock: serializes init/request/close so
// auth and upload threads never race module load/unload. g_lifecycle:
// serializes begin/confirm/disconnect so a thread is joined exactly
// once, by exactly one caller.
pthread_mutex_t g_lock=PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t g_http_lock=PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t g_lifecycle=PTHREAD_MUTEX_INITIALIZER;
struct BatchEntry {
 std::string local, remote;
 uint64_t size=0, hash=0;
};
std::string g_token;
bool g_authorized=false, g_auth_active=false, g_auth_joinable=false;
bool g_upload_active=false, g_upload_joinable=false, g_cancel_auth=false, g_upload_pending=false;
std::vector<BatchEntry> g_pending_batch, g_upload_batch;
pthread_t g_auth_thread, g_upload_thread;
constexpr size_t kMaxResponse=65536;
// Contents GET/PUT responses embed base64 of the existing file, so a
// re-upload above ~48 KiB overflowed the 64 KiB store cap. Those
// responses are streamed (sha extracted / body discarded) under this
// larger byte cap instead of being stored.
constexpr size_t kMaxStreamedResponse=32*1024*1024;
constexpr size_t kMaxUpload=16*1024*1024;
constexpr size_t kMaxBatchFiles=64;
constexpr uint64_t kMaxBatchBytes=64ull*1024*1024;
// FNV-1a 64 fingerprint for the confirmation gate (not cryptographic):
// detects content changes between preview and confirm/upload.
uint64_t fnv_update(uint64_t hash,const unsigned char* data,size_t length) {
 for(size_t i=0;i<length;++i){hash^=data[i];hash*=1099511628211ULL;}
 return hash;
}
constexpr uint64_t kFnvOffset=1469598103934665603ULL;

bool cancelled() {
 pthread_mutex_lock(&g_lock);
 bool value=g_cancel_auth;
 pthread_mutex_unlock(&g_lock);
 return value;
}
void close_http_locked();
// Caller must hold g_http_lock.
bool init_http_locked() {
 if(g_http>=0 && g_template>=0) return true;
 if(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET)!=0){close_http_locked();return false;}
 g_loaded_net=true;
 if(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL)!=0){close_http_locked();return false;}
 g_loaded_ssl=true;
 if(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP)!=0){close_http_locked();return false;}
 g_loaded_http=true;
 if(sceNetInit()<0){close_http_locked();return false;}
 g_pool=sceNetPoolCreate("pne_github",64*1024,0);
 if(g_pool<0){close_http_locked();return false;}
 g_ssl=sceSslInit(304*1024);
 if(g_ssl<0){close_http_locked();return false;}
 g_http=sceHttpInit(g_pool,g_ssl,128*1024);
 if(g_http<0){close_http_locked();return false;}
 g_template=sceHttpCreateTemplate(g_http,"PS4-Neural-Engine/1.0",ORBIS_HTTP_VERSION_1_1,0);
 if(g_template<0){close_http_locked();return false;}
 return true;
}
// Caller must hold g_http_lock. Only tears down what this client
// actually initialized/loaded; never unloads a module it did not load.
void close_http_locked() {
 if(g_template>=0) sceHttpDeleteTemplate(g_template);
 if(g_http>=0) sceHttpTerm(g_http);
 if(g_ssl>=0) sceSslTerm();
 if(g_pool>=0) sceNetPoolDestroy(g_pool);
 g_template=g_http=g_ssl=g_pool=-1;
 if(g_loaded_http) (void)sceSysmoduleUnloadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP);
 if(g_loaded_ssl) (void)sceSysmoduleUnloadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL);
 if(g_loaded_net) (void)sceSysmoduleUnloadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET);
 g_loaded_http=g_loaded_ssl=g_loaded_net=false;
}
bool valid_sha(const std::string& sha) {
 if(sha.size()!=40) return false;
 for(char c:sha) if(!((c>='0'&&c<='9')||(c>='a'&&c<='f'))) return false;
 return true;
}
enum class ResponseMode { Store, Discard, ExtractSha };
bool json_string(const std::string& j,const char* key,std::string& out);
bool request(const char* url,const char* method,const char* body,
             const char* bearer,std::string& response,int& status,
             ResponseMode mode=ResponseMode::Store,
             std::string* sha_out=nullptr) {
 response.clear(); status=0;
 if(sha_out) sha_out->clear();
 pthread_mutex_lock(&g_http_lock);
 if(!init_http_locked()){pthread_mutex_unlock(&g_http_lock);return false;}
 int conn=sceHttpCreateConnectionWithURL(g_template,url,0);
 if(conn<0){pthread_mutex_unlock(&g_http_lock);return false;}
 (void)sceHttpSetConnectTimeOut(conn,15000000);
 (void)sceHttpSetSendTimeOut(conn,30000000);
 (void)sceHttpSetResolveTimeOut(conn,15000000);
 size_t body_len=body?strlen(body):0;
 int req=sceHttpCreateRequestWithURL2(conn,method,url,body_len);
 if(req<0){sceHttpDeleteConnection(conn);pthread_mutex_unlock(&g_http_lock);return false;}
 bool ok=sceHttpAddRequestHeader(req,"Accept","application/json",0)>=0;
 if(body) ok=ok && sceHttpAddRequestHeader(req,"Content-Type",
   strcmp(method,"PUT")==0 ? "application/json" : "application/x-www-form-urlencoded",0)>=0;
 if(strstr(url,"api.github.com")!=nullptr)
  ok=ok && sceHttpAddRequestHeader(req,"X-GitHub-Api-Version","2022-11-28",0)>=0;
 std::string auth_header;
 if(bearer && *bearer) {
  auth_header="Bearer ";auth_header+=bearer;
  ok=ok && sceHttpAddRequestHeader(req,"Authorization",auth_header.c_str(),0)>=0;
 }
 if(ok) ok=sceHttpSendRequest(req,body,body_len)>=0;
 if(ok) ok=sceHttpGetStatusCode(req,&status)>=0;
 if(ok) {
  char buf[4096];
  size_t total=0;
  std::string tail;
  const size_t cap=mode==ResponseMode::Store?kMaxResponse:kMaxStreamedResponse;
  for(;;){int n=sceHttpReadData(req,buf,sizeof(buf));if(n<0){ok=false;break;}if(n==0)break;
   total+=(size_t)n;
   if(total>cap){ok=false;break;}
   if(mode==ResponseMode::Store) response.append(buf,(size_t)n);
   else if(mode==ResponseMode::ExtractSha && sha_out && sha_out->empty()) {
    // Keep an overlap tail so a sha split across reads is still found;
    // base64 content cannot contain the quoted "sha" key pattern.
    std::string window=tail+std::string(buf,(size_t)n);
    std::string candidate;
    if(json_string(window,"sha",candidate) && valid_sha(candidate)) *sha_out=candidate;
    tail=window.size()>256?window.substr(window.size()-256):window;
   }
  }
 }
 if(!auth_header.empty())memset(&auth_header[0],0,auth_header.size());
 sceHttpDeleteRequest(req);sceHttpDeleteConnection(conn);
 pthread_mutex_unlock(&g_http_lock);
 return ok;
}
bool json_string(const std::string& j,const char* key,std::string& out) {
 std::string k="\"";k+=key;k+="\"";
 size_t p=j.find(k);if(p==std::string::npos)return false;
 p=j.find(':',p+k.size());if(p==std::string::npos)return false;
 p=j.find('"',p+1);if(p==std::string::npos)return false;
 size_t e=j.find('"',p+1);if(e==std::string::npos)return false;
 out=j.substr(p+1,e-p-1);return true;
}
int json_int(const std::string& j,const char* key,int fallback) {
 std::string k="\"";k+=key;k+="\"";size_t p=j.find(k);
 if(p==std::string::npos)return fallback;p=j.find(':',p+k.size());
 if(p==std::string::npos)return fallback;return atoi(j.c_str()+p+1);
}
std::string form_encode(const char* s) {
 std::string o;const char* h="0123456789ABCDEF";
 for(;*s;++s){unsigned char c=(unsigned char)*s;
  if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~')o+=(char)c;
  else if(c==' ')o+='+';
  else{o+='%';o+=h[c>>4];o+=h[c&15];}}
 return o;
}
std::string base64(const std::vector<unsigned char>& in) {
 static const char t[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
 std::string o;o.reserve((in.size()+2)/3*4);
 for(size_t i=0;i<in.size();i+=3){unsigned a=in[i],b=i+1<in.size()?in[i+1]:0,c=i+2<in.size()?in[i+2]:0;
  o+=t[a>>2];o+=t[((a&3)<<4)|(b>>4)];o+=i+1<in.size()?t[((b&15)<<2)|(c>>6)]:'=';
  o+=i+2<in.size()?t[c&63]:'=';}
 return o;
}
bool authorize() {
 std::string body="client_id="+form_encode(pne::github::kClientId)+"&scope="+form_encode(pne::github::kUploadScope);
 std::string r;int status=0;
 if(!request(pne::github::kDeviceCodeUrl,"POST",body.c_str(),nullptr,r,status)||status!=200)return false;
 std::string dc,uc,uri;
 if(!json_string(r,"device_code",dc)||!json_string(r,"user_code",uc))return false;
 if(!json_string(r,"verification_uri",uri))uri=pne::github::kVerificationUrl;
 int interval=json_int(r,"interval",5), expires=json_int(r,"expires_in",900);
 if(interval<1||interval>60)interval=5;
 if(expires<1||expires>1800)return false;
 if(!r.empty())memset(&r[0],0,r.size());
 char note[256];snprintf(note,sizeof(note),"GitHub: %s | Acesse %s",uc.c_str(),uri.c_str());
 NotifyStatic(TEX_ICON_SYSTEM,note);
 for(int elapsed=0;elapsed<expires&&!cancelled();elapsed+=interval){
  for(int waited=0;waited<interval&&!cancelled();waited++)sceKernelUsleep(1000000ULL);
  if(cancelled())break;
  std::string poll="client_id="+form_encode(pne::github::kClientId)+
   "&device_code="+form_encode(dc.c_str())+
   "&grant_type="+form_encode(pne::github::kDeviceGrantType);
  if(!request(pne::github::kAccessTokenUrl,"POST",poll.c_str(),nullptr,r,status))return false;
  std::string token;
  if(json_string(r,"access_token",token)){
   if(!r.empty())memset(&r[0],0,r.size());
   pthread_mutex_lock(&g_lock);g_token=token;g_authorized=true;pthread_mutex_unlock(&g_lock);
   if(!token.empty())memset(&token[0],0,token.size());
   if(!dc.empty())memset(&dc[0],0,dc.size());
   return true;
  }
  bool pending=r.find("authorization_pending")!=std::string::npos;
  bool slow=r.find("slow_down")!=std::string::npos;
  bool denied=r.find("access_denied")!=std::string::npos||r.find("expired_token")!=std::string::npos;
  if(!r.empty())memset(&r[0],0,r.size());
  if(pending)continue;
  if(slow){interval+=5;continue;}
  if(denied)return false;
 }
 if(!dc.empty())memset(&dc[0],0,dc.size());
 return false;
}
bool upload_one(const BatchEntry& entry,const std::string& token) {
 FILE* f=fopen(entry.local.c_str(),"rb");if(!f)return false;
 if(fseek(f,0,SEEK_END)!=0){fclose(f);return false;}
 long n=ftell(f);if(n<=0||n>(long)kMaxUpload){fclose(f);return false;}
 rewind(f);std::vector<unsigned char> data((size_t)n);
 bool read=fread(data.data(),1,data.size(),f)==data.size();fclose(f);if(!read)return false;
 // Upload exactly what was confirmed: any change since the preview
 // (size or content fingerprint) aborts this file, fail-closed.
 if((uint64_t)data.size()!=entry.size ||
    fnv_update(kFnvOffset,data.data(),data.size())!=entry.hash) return false;
 std::string encoded=base64(data);
 std::string url="https://api.github.com/repos/";url+=pne::github::kRepository;url+="/contents/";url+=entry.remote;
 std::string old;int status=0;std::string sha;
 if(!request(url.c_str(),"GET",nullptr,token.c_str(),old,status,
             ResponseMode::ExtractSha,&sha))return false;
 if(status==200 && !valid_sha(sha))return false;
 if(status!=200 && status!=404)return false;
 std::string json="{\"message\":\"PS4 Neural Engine telemetry upload\",\"content\":\""+encoded+"\"";
 if(!sha.empty())json+=",\"sha\":\""+sha+"\"";
 json+="}";
 std::string response;
 bool ok=request(url.c_str(),"PUT",json.c_str(),token.c_str(),response,status,
                 ResponseMode::Discard);
 if(!encoded.empty())memset(&encoded[0],0,encoded.size());
 if(!json.empty())memset(&json[0],0,json.size());
 return ok&&(status==201||status==200);
}
bool upload_log() {
 std::string token;
 std::vector<BatchEntry> batch;
 pthread_mutex_lock(&g_lock);
 if(g_authorized)token=g_token;
 batch=g_upload_batch;
 pthread_mutex_unlock(&g_lock);
 if(token.empty()||batch.empty())return false;
 bool ok=true;
 for(const BatchEntry& entry:batch) if(!upload_one(entry,token))ok=false;
 if(!token.empty())memset(&token[0],0,token.size());
 return ok;
}
// Fingerprint one candidate file. Returns false on any unreadable,
// empty or oversize file: the batch fails closed instead of silently
// skipping files the user was not shown.
bool fingerprint(const char* local,const char* remote,BatchEntry& entry) {
 FILE* f=fopen(local,"rb");if(!f)return false;
 uint64_t hash=kFnvOffset,size=0;
 unsigned char buf[16384];
 for(;;){
  size_t n=fread(buf,1,sizeof(buf),f);
  if(n>0){hash=fnv_update(hash,buf,n);size+=n;if(size>kMaxUpload){fclose(f);return false;}}
  if(n<sizeof(buf)){if(ferror(f)){fclose(f);return false;}break;}
 }
 fclose(f);
 if(size==0)return false;
 entry.local=local;entry.remote=remote;entry.size=size;entry.hash=hash;
 return true;
}
bool safe_bmp_name(const char* name,size_t len) {
 if(len<5||strcmp(name+len-4,".bmp")!=0)return false;
 for(size_t i=0;i<len;i++){char c=name[i];
  if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.'))return false;}
 return true;
}
bool preview_upload_batch(std::vector<BatchEntry>& batch,uint64_t& bytes,
                          char* sample,size_t cap) {
 batch.clear();bytes=0;if(cap)sample[0]='\0';
 auto add=[&](const BatchEntry& entry,const char* name)->bool{
  if(batch.size()>=kMaxBatchFiles)return false;
  bytes+=entry.size;
  if(bytes>kMaxBatchBytes)return false;
  batch.push_back(entry);
  if(cap && strlen(sample)<cap-1) {
   size_t used=strlen(sample);
   snprintf(sample+used,cap-used,"%s%s",used?", ":"",name);
  }
  return true;
 };
 const char* csv="/data/PS4NeuralEngine/captures/frametimes.csv";
 if(access(csv,R_OK)==0){
  BatchEntry entry;
  if(!fingerprint(csv,"telemetry/frametimes.csv",entry))return false;
  if(!add(entry,"frametimes.csv"))return false;
 } else if(errno!=ENOENT) return false;
 DIR* d=opendir("/data/PS4NeuralEngine/captures");
 if(!d)return errno==ENOENT && !batch.empty();
 struct dirent* e;
 bool ok=true;
 while(ok && (e=readdir(d))!=nullptr){
  const char* name=e->d_name;size_t len=strlen(name);
  if(len<4||strcmp(name+len-4,".bmp")!=0)continue;
  if(!safe_bmp_name(name,len)){ok=false;break;}
  char local[512],remote[512];
  if(snprintf(local,sizeof(local),"/data/PS4NeuralEngine/captures/%s",name)>=(int)sizeof(local)){ok=false;break;}
  if(snprintf(remote,sizeof(remote),"telemetry/captures/%s",name)>=(int)sizeof(remote)){ok=false;break;}
  BatchEntry entry;
  if(!fingerprint(local,remote,entry)||!add(entry,name))ok=false;
 }
 closedir(d);
 return ok && !batch.empty();
}
bool same_batch(const std::vector<BatchEntry>& a,const std::vector<BatchEntry>& b) {
 if(a.size()!=b.size())return false;
 for(size_t i=0;i<a.size();++i)
  if(a[i].local!=b[i].local||a[i].remote!=b[i].remote||
     a[i].size!=b[i].size||a[i].hash!=b[i].hash)return false;
 return true;
}
void* upload_thread(void*) {
 bool ok=upload_log();
 NotifyStatic(TEX_ICON_SYSTEM,ok?"PNE: lote enviado ao GitHub":"PNE: falha ao enviar lote GitHub");
 pthread_mutex_lock(&g_lock);g_upload_active=false;g_upload_batch.clear();pthread_mutex_unlock(&g_lock);
 return nullptr;
}
void* auth_thread(void*) {
 bool ok=authorize();
 NotifyStatic(TEX_ICON_SYSTEM,ok?"PNE: GitHub autorizado nesta sessao":(cancelled()?"PNE: OAuth cancelado":"PNE: autorizacao GitHub falhou"));
 pthread_mutex_lock(&g_lock);g_auth_active=false;pthread_mutex_unlock(&g_lock);
 return nullptr;
}
}
extern "C" int pne_github_begin_authorization(void) {
 pthread_mutex_lock(&g_lifecycle);
 pthread_mutex_lock(&g_lock);
 if(g_auth_active||g_upload_active){pthread_mutex_unlock(&g_lock);pthread_mutex_unlock(&g_lifecycle);return 0;}
 const bool join=g_auth_joinable;
 pthread_t old=g_auth_thread;
 g_auth_joinable=false;
 pthread_mutex_unlock(&g_lock);
 if(join)pthread_join(old,nullptr);
 pthread_mutex_lock(&g_lock);
 g_cancel_auth=false;g_auth_active=true;
 if(pthread_create(&g_auth_thread,nullptr,auth_thread,nullptr)!=0){
  g_auth_active=false;pthread_mutex_unlock(&g_lock);pthread_mutex_unlock(&g_lifecycle);return 0;
 }
 g_auth_joinable=true;pthread_mutex_unlock(&g_lock);
 pthread_mutex_unlock(&g_lifecycle);return 1;
}
extern "C" int pne_github_upload_confirmed_log(void) {
 pthread_mutex_lock(&g_lifecycle);
 pthread_mutex_lock(&g_lock);
 const bool ready=g_authorized&&!g_auth_active&&!g_upload_active;
 pthread_mutex_unlock(&g_lock);
 if(!ready){pthread_mutex_unlock(&g_lifecycle);return 0;}
 std::vector<BatchEntry> batch;uint64_t bytes=0;char names[160];
 if(!preview_upload_batch(batch,bytes,names,sizeof(names))){
  pthread_mutex_unlock(&g_lifecycle);return 0;
 }
 pthread_mutex_lock(&g_lock);
 if(!g_upload_pending || !same_batch(batch,g_pending_batch)) {
  g_upload_pending=true;g_pending_batch=batch;
  pthread_mutex_unlock(&g_lock);
  char note[256];snprintf(note,sizeof(note),"Lote: %u arquivos, %.2f MB: %s",
   (unsigned)batch.size(),(double)bytes/(1024.0*1024.0),names);
  NotifyStatic(TEX_ICON_SYSTEM,note);
  pthread_mutex_unlock(&g_lifecycle);
  return 2;
 }
 g_upload_pending=false;
 g_upload_batch=g_pending_batch;
 g_pending_batch.clear();
 const bool join=g_upload_joinable;
 pthread_t old=g_upload_thread;
 g_upload_joinable=false;
 g_upload_active=true;
 pthread_mutex_unlock(&g_lock);
 if(join)pthread_join(old,nullptr);
 pthread_mutex_lock(&g_lock);
 if(pthread_create(&g_upload_thread,nullptr,upload_thread,nullptr)!=0){
  g_upload_active=false;g_upload_batch.clear();
  pthread_mutex_unlock(&g_lock);pthread_mutex_unlock(&g_lifecycle);return 0;
 }
 g_upload_joinable=true;pthread_mutex_unlock(&g_lock);
 pthread_mutex_unlock(&g_lifecycle);return 1;
}
extern "C" void pne_github_disconnect(void) {
 pthread_mutex_lock(&g_lifecycle);
 pthread_mutex_lock(&g_lock);g_cancel_auth=true;
 const bool join=g_auth_joinable, upload_join=g_upload_joinable;
 pthread_t t=g_auth_thread, ut=g_upload_thread;
 g_auth_joinable=false;g_upload_joinable=false;
 pthread_mutex_unlock(&g_lock);
 if(join)pthread_join(t,nullptr);
 if(upload_join)pthread_join(ut,nullptr);
 pthread_mutex_lock(&g_lock);
 if(!g_token.empty())memset(&g_token[0],0,g_token.size());
 g_token.clear();g_authorized=false;g_upload_pending=false;
 g_pending_batch.clear();g_upload_batch.clear();
 g_auth_active=false;g_upload_active=false;
 pthread_mutex_unlock(&g_lock);
 pthread_mutex_lock(&g_http_lock);
 close_http_locked();
 pthread_mutex_unlock(&g_http_lock);
 pthread_mutex_unlock(&g_lifecycle);
}
