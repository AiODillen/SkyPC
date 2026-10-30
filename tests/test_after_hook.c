#include "funcs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); exit(1); } } while(0)
extern const NtrGameInfo* ntr_game_load(const NtrHostApi* api);
static int nested, count, tails, points;
static void point_probe_impl(NtrCpu* c) { CHECK(c->z==(c->r[0]==0)); ++points; }
static uint32_t entries[8], returns[8];
static void entry_probe_impl(NtrCpu* c) {
    if (c->r[0]==1 && !nested) {
        NtrCpu saved=*c;nested=1;c->r[0]=0;
        fn_main_00001000(c);CHECK(c->r[0]==7);*c=saved;nested=0;
    }
}
static void return_probe_impl(NtrCpu* c,const uint32_t* entry) {
    CHECK(entry[13]==0x12345678 && entry[14]==0x3000);
    CHECK(count<8);entries[count]=entry[0];returns[count++]=c->r[0];
}
static void tail_probe_impl(NtrCpu* c,const uint32_t* entry) {
    CHECK(entry[0]==5 && c->r[0]==8);++tails;
}
static void jump_impl(NtrCpu* c,uint32_t target,uint32_t from,uint32_t lr) {
    CHECK(target==0x1000 && lr==0x3000);fn_main_00001000(c);
}
static void* lookup(const char* name) {
    if (!strcmp(name,"entry_probe")) return (void*)entry_probe_impl;
    if (!strcmp(name,"return_probe")) return (void*)return_probe_impl;
    if (!strcmp(name,"tail_probe")) return (void*)tail_probe_impl;
    if (!strcmp(name,"point_probe")) return (void*)point_probe_impl;
    return NULL;
}
int main(void) {
    NtrHostApi api={0};api.abi=NTR_ABI_VERSION;api.size=sizeof api;api.find_hook=lookup;api.jump=jump_impl;
    CHECK(ntr_game_load(&api));
    NtrCpu c={0};c.next_event=INT64_MAX;c.r[13]=0x12345678;c.r[14]=0x3000;
    c.r[0]=1;fn_main_00001000(&c);CHECK(c.r[0]==4 && count==2);
    CHECK(entries[0]==0 && returns[0]==7 && entries[1]==1 && returns[1]==4);
    c.r[0]=5;fn_main_00001040(&c);CHECK(c.r[0]==8 && count==3 && tails==1);
    CHECK(entries[2]==5 && returns[2]==8);
    CHECK(points==3); // Reached before the conditional MOV, including its not-taken case and nested call.
    puts("emitted after hooks: conditional returns, nested entry arguments, tail-call completion passed");
}
