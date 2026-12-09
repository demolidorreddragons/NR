// Synchronous fallback bridge. The plugin Makefile links
// src/telemetry_bridge.cpp (queued worker); this copy must still be
// safe if ever linked instead: every entry point is serialized, the
// present/readback paths never block on contention (trylock, drop and
// count), and drops are exposed via pne_telemetry_dropped_count().
#include "telemetry_bridge.h"
#include "pne/telemetry.hpp"
#include <pthread.h>
#include <cstdio>
#include <memory>
#include <string>
namespace {
pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t g_drop_lock = PTHREAD_MUTEX_INITIALIZER;
uint64_t g_dropped = 0;
std::unique_ptr<pne::telemetry::Writer> g_writer;
std::string g_root;
void note_drop() {
 pthread_mutex_lock(&g_drop_lock);
 ++g_dropped;
 pthread_mutex_unlock(&g_drop_lock);
}
}  // namespace
extern "C" int pne_telemetry_start(const char* root) {
 if(!root||!*root)return 0;
 pthread_mutex_lock(&g_lock);
 if(g_writer&&g_writer->active()){pthread_mutex_unlock(&g_lock);return 1;}
 g_root=root;g_writer.reset(new pne::telemetry::Writer(g_root.c_str()));
 const bool ok=g_writer->start();
 if(!ok)g_writer.reset();
 pthread_mutex_unlock(&g_lock);
 return ok?1:0;
}
extern "C" void pne_telemetry_stop(void){
 pthread_mutex_lock(&g_lock);
 if(g_writer)g_writer->stop();
 g_writer.reset();
 pthread_mutex_unlock(&g_lock);
}
extern "C" void pne_telemetry_on_present(uint64_t t,uint64_t f,uint32_t id,uint32_t b){
 if(pthread_mutex_trylock(&g_lock)!=0){note_drop();return;}
 const bool ok=g_writer&&g_writer->active()&&g_writer->append_present({t,f,id,b});
 pthread_mutex_unlock(&g_lock);
 if(!ok)note_drop();
}
extern "C" int pne_adapter_submit_readback(const uint8_t* rgba,uint32_t w,uint32_t h,size_t pitch,uint32_t frame){
 if(!rgba){note_drop();return 0;}
 if(pthread_mutex_trylock(&g_lock)!=0){note_drop();return 0;}
 bool ok=false;
 if(g_writer&&g_writer->active()){
  char name[64];std::snprintf(name,sizeof(name),"frame_%08u.bmp",frame);
  ok=g_writer->write_rgba8_bmp((g_root+"/"+name).c_str(),rgba,w,h,pitch);
 }
 pthread_mutex_unlock(&g_lock);
 if(!ok)note_drop();
 return ok?1:0;
}
extern "C" uint64_t pne_telemetry_dropped_count(void){
 pthread_mutex_lock(&g_drop_lock);
 const uint64_t value=g_dropped;
 pthread_mutex_unlock(&g_drop_lock);
 return value;
}
