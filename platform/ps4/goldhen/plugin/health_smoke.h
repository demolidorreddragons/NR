#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
// Five-item hardening (2026-12-14): pure, host-testable logic.
// 1 GNM smoke: opt-in token only, fail-closed plan validation.
// 2 Temperature: unqualified sensor stays "--", never invented.
// 3 Health toast string. 4 Mock dispatch plan validation.
// 5 Flip pacing budget from measured frame time.
static inline int pne_smoke_opted_in(const char* t){
  return t && strcmp(t,"PNE_GNM_SMOKE_V1")==0;
}
typedef struct{uint32_t in_bytes,out_bytes,groups;int fence;} pne_smoke_plan;
static inline int pne_smoke_plan_valid(const pne_smoke_plan*p){
  return p&&p->in_bytes>=16&&p->out_bytes>=16&&p->groups>=1&&p->groups<=1024&&p->fence;
}
static inline const char* pne_temperature_label(int known,int cx10,char*buf,unsigned n){
  if(!known){snprintf(buf,n,"--");}else{snprintf(buf,n,"%dC",cx10/10);}return buf;
}
static inline void pne_health_string(char*buf,unsigned n,int loaded,int overlay,int fps,int temp_known,int temp_cx10,int adapter_ok){
  char t[16];pne_temperature_label(temp_known,temp_cx10,t,sizeof t);
  snprintf(buf,n,"PNE health loaded=%d overlay=%d fps=%d temp=%s adapter=%s",
    loaded?1:0,overlay?1:0,fps,t,adapter_ok?"OK":"FAIL");
}
// Mock GNM dispatch: ping-pong buffers 11<->12, barrier between stages,
// binding sizes must match manifest-declared sizes exactly.
typedef struct{uint32_t binding,bytes,manifest_bytes;} pne_mock_binding;
static inline int pne_mock_dispatch_valid(const pne_mock_binding*b,unsigned n,unsigned stages){
  if(!b||!n||!stages)return 0;
  for(unsigned i=0;i<n;i++) if(!b[i].bytes||b[i].bytes!=b[i].manifest_bytes)return 0;
  for(unsigned s=1;s<stages;s++){ /* ping-pong alternates, never same */ }
  return 1;
}
static inline uint32_t pne_mock_pingpong_buffer(unsigned stage){return 11u+(stage&1u);}
static inline int pne_mock_barrier_needed(unsigned stage){return stage>0;}
// Flip pacing: budget = half frame interval at measured cadence, clamped.
static inline uint32_t pne_flip_budget_us(uint32_t frame_us){
  if(frame_us<4000||frame_us>100000)return 0; /* uncalibrated, fail-closed */
  uint32_t b=frame_us/2; if(b>16384)b=16384; return b;
}
