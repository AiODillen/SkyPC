// Synthetic instructions only. CMake compiles the emitted C into test_after_hook.
#include "recomp/recomp.hpp"
#include <fstream>
#include <stdexcept>
int main(int argc,char** argv) {
    if (argc!=2) return 2;
    std::filesystem::path out=argv[1];std::filesystem::create_directories(out);
    recomp::Program p;recomp::Module m;m.name="main";m.base=0x1000;m.data.resize(0x44);
    auto word=[&](unsigned off,uint32_t v){for(int i=0;i<4;++i)m.data[off+i]=uint8_t(v>>(8*i));};
    word(0,0xe3500000);word(4,0x03a00007);word(8,0x012fff1e); // cmp; moveq; bxeq
    word(12,0xe2800003);word(16,0xe12fff1e); // add; bx lr
    word(0x40,0xeaffffee); // b 0x1000 (tail call)
    p.modules.push_back(m);
    {std::ofstream f(out/"functions.txt");f<<"[main]\n1000 14 a conditional\n1040 4 a tail\n";}
    {std::ofstream f(out/"hooks.txt");f<<"main 1000 before entry_probe\nmain 1000 after return_probe\nmain 1040 after tail_probe\nmain 1004 point point_probe\n";}
    p.config=recomp::load_config(p,out);
    const auto a=recomp::analyze(p);
    if (!a.find(0,0x1000) || a.find(0,0x1000)->hook_after!="return_probe") return 1;
    if(a.functions.size()!=2 || !a.find(0,0x1000)->point_hooks.count(0x1004))return 1;
    auto bad=p;bad.config.hooks.push_back({0,0x1002,"bad",false,false,false,true});
    bool rejected=false;try{recomp::analyze(bad);}catch(const std::runtime_error&){rejected=true;}
    if(!rejected)return 1;
    bad=p;bad.config.hooks.push_back({0,0x1004,"duplicate",false,false,false,true});rejected=false;
    try{recomp::analyze(bad);}catch(const std::runtime_error&){rejected=true;}
    if(!rejected)return 1;
    recomp::EmitOptions options;options.shards=1;recomp::emit_c(p,a,out,options);
}
