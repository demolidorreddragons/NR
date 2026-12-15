#include "health_smoke.h"
#include <cassert>
#include <cstring>
int main(){
 assert(!pne_smoke_opted_in(nullptr)); assert(!pne_smoke_opted_in("x"));
 assert(pne_smoke_opted_in("PNE_GNM_SMOKE_V1"));
 pne_smoke_plan p{64,64,8,1}; assert(pne_smoke_plan_valid(&p));
 p.fence=0; assert(!pne_smoke_plan_valid(&p));
 char buf[128]; pne_health_string(buf,sizeof buf,1,1,30,0,0,1);
 assert(strstr(buf,"temp=--")); assert(strstr(buf,"adapter=OK"));
 pne_health_string(buf,sizeof buf,1,0,60,1,720,0);
 assert(strstr(buf,"temp=72C")); assert(strstr(buf,"adapter=FAIL"));
 pne_mock_binding b[2]={{0,1024,1024},{1,2048,2048}};
 assert(pne_mock_dispatch_valid(b,2,13)); b[1].bytes=1;
 assert(!pne_mock_dispatch_valid(b,2,13));
 assert(pne_mock_pingpong_buffer(0)==11&&pne_mock_pingpong_buffer(1)==12);
 assert(!pne_mock_barrier_needed(0)&&pne_mock_barrier_needed(1));
 assert(pne_flip_budget_us(33333)==16384);
 assert(pne_flip_budget_us(16666)==8333);
 assert(pne_flip_budget_us(0)==0);
 return 0;
}
