#pragma once
// (collection) A crash writes what and where to stderr (= userdata\logs\t2k_native.log from the launcher) before the
// process dies: the exception, the faulting address as module+offset and the call chain, also for a C++ exception
// nobody caught (std::terminate). For crashes that happen only elsewhere (the Steam Deck: the bonus round failed
// after a score, 2026-12-08); the offsets are read against build\t2k_native.pdb (llvm-symbolizer --obj=... 0x...).
#ifdef _WIN32
#include <windows.h>
#include <cstdio>
#include <exception>
#include <cstdlib>

namespace crash_report {
inline void where(DWORD64 pc,char* out,size_t size){
    HMODULE m=nullptr;wchar_t path[MAX_PATH]{};
    if(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(pc),&m) && GetModuleFileNameW(m,path,MAX_PATH)){
        const wchar_t* name=path;for(const wchar_t* c=path;*c;++c)if(*c==L'\\' || *c==L'/')name=c+1;
        std::snprintf(out,size,"%ls+0x%llx",name,static_cast<unsigned long long>(pc-reinterpret_cast<DWORD64>(m)));
    }else std::snprintf(out,size,"0x%llx",static_cast<unsigned long long>(pc));
}
inline void stack(CONTEXT ctx){
    char at[300];
    for(int depth=0;depth<32 && ctx.Rip;++depth){
        where(ctx.Rip,at,sizeof at);std::fprintf(stderr,"  %2d %s\n",depth,at);
        DWORD64 base=0;
        if(auto* fe=RtlLookupFunctionEntry(ctx.Rip,&base,nullptr)){
            void* data=nullptr;DWORD64 frame=0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,ctx.Rip,fe,&ctx,&data,&frame,nullptr);
        }else{
            if(!ctx.Rsp)break;
            ctx.Rip=*reinterpret_cast<DWORD64*>(ctx.Rsp);ctx.Rsp+=8;
        }
    }
    std::fflush(stderr);
}
inline LONG WINAPI on_exception(EXCEPTION_POINTERS* e){
    static volatile LONG once=0;
    if(InterlockedExchange(&once,1))return EXCEPTION_CONTINUE_SEARCH;
    const auto* r=e->ExceptionRecord;char at[300];
    where(reinterpret_cast<DWORD64>(r->ExceptionAddress),at,sizeof at);
    std::fprintf(stderr,"CRASH: exception 0x%08lx at %s (thread %lu)\n",r->ExceptionCode,at,GetCurrentThreadId());
    if(r->ExceptionCode==EXCEPTION_ACCESS_VIOLATION && r->NumberParameters>=2)
        std::fprintf(stderr,"  %s address 0x%llx\n",r->ExceptionInformation[0]==0?"reading":r->ExceptionInformation[0]==1?"writing":"executing",
                     static_cast<unsigned long long>(r->ExceptionInformation[1]));
    stack(*e->ContextRecord);
    return EXCEPTION_CONTINUE_SEARCH;
}
inline void Install(){
    SetUnhandledExceptionFilter(on_exception);
    std::set_terminate([]{
        const char* what="(not a std::exception)";
        try{if(auto p=std::current_exception())std::rethrow_exception(p);else what="(no exception: terminate called)";}
        catch(const std::exception& x){std::fprintf(stderr,"CRASH: uncaught exception: %s\n",x.what());what=nullptr;}
        catch(...){}
        if(what)std::fprintf(stderr,"CRASH: uncaught exception %s\n",what);
        CONTEXT ctx{};RtlCaptureContext(&ctx);stack(ctx);
        std::abort();
    });
}
}
#elif defined(__APPLE__)
// (MACOS.md) The same on the Mac: fatal signals and std::terminate. Addresses are module+offset from the module's load
// address; read them with `atos -o build-mac/t2k_native -l 0x100000000 0x100000000+offset` (the executable's
// __TEXT starts there). Stacks follow the frame-pointer chain (the arm64 and x86-64 macOS ABIs keep frame pointers).
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ucontext.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

namespace crash_report {
inline void where(uintptr_t pc,char* out,size_t size){
    Dl_info info{};
    if(pc && dladdr(reinterpret_cast<const void*>(pc),&info) && info.dli_fbase){
        const char* name=info.dli_fname?info.dli_fname:"?";
        if(const char* slash=std::strrchr(name,'/'))name=slash+1;
        const int n=std::snprintf(out,size,"%s+0x%llx",name,static_cast<unsigned long long>(pc-reinterpret_cast<uintptr_t>(info.dli_fbase)));
        if(info.dli_sname && n>0 && size_t(n)<size)
            std::snprintf(out+n,size-n," (%s+0x%llx)",info.dli_sname,static_cast<unsigned long long>(pc-reinterpret_cast<uintptr_t>(info.dli_saddr)));
    }else std::snprintf(out,size,"0x%llx",static_cast<unsigned long long>(pc));
}
// Return addresses along the frame-pointer chain. Frames are read at fp+shift (a copy of the stack, or 0 for the live
// one); fp must stay in [low, high) and grow upwards, or the walk ends.
inline int walk(uintptr_t pc,uintptr_t fp,uintptr_t low,uintptr_t high,intptr_t shift,uintptr_t* out,int max){
    int depth=0;
    if(pc)out[depth++]=pc;
    while(depth<max && fp>=low && fp+16<=high && fp%sizeof(uintptr_t)==0){
        const auto* frame=reinterpret_cast<const uintptr_t*>(fp+shift);
        const uintptr_t next=frame[0],ret=frame[1]&0x0000ffffffffffffull;   // (no pointer-auth bits on arm64 user code)
        if(!ret)break;
        out[depth++]=ret;
        if(next<=fp)break;
        fp=next;
    }
    return depth;
}
inline void this_stack(uintptr_t& low,uintptr_t& high){
    high=reinterpret_cast<uintptr_t>(pthread_get_stackaddr_np(pthread_self()));
    low=high-pthread_get_stacksize_np(pthread_self());
}
inline void print(const uintptr_t* stack,int depth){
    char at[300];
    for(int i=0;i<depth;++i){where(stack[i],at,sizeof at);std::fprintf(stderr,"  %2d %s\n",i,at);}
    std::fflush(stderr);
}
inline void on_signal(int number,siginfo_t* info,void* context){
    static volatile sig_atomic_t once=0;
    if(once){signal(number,SIG_DFL);raise(number);return;}
    once=1;
    const auto* mc=static_cast<ucontext_t*>(context)->uc_mcontext;
#if defined(__arm64__) || defined(__aarch64__)
    const uintptr_t pc=__darwin_arm_thread_state64_get_pc(mc->__ss),fp=__darwin_arm_thread_state64_get_fp(mc->__ss),
                    lr=__darwin_arm_thread_state64_get_lr(mc->__ss);
#else
    const uintptr_t pc=mc->__ss.__rip,fp=mc->__ss.__rbp,lr=0;
#endif
    char at[300];where(pc,at,sizeof at);
    std::fprintf(stderr,"CRASH: signal %d (%s) at %s (thread %p)\n",number,strsignal(number),at,static_cast<void*>(pthread_self()));
    if(number==SIGSEGV || number==SIGBUS)std::fprintf(stderr,"  address 0x%llx\n",static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(info->si_addr)));
    if(lr){where(lr,at,sizeof at);std::fprintf(stderr,"  lr %s\n",at);}
    uintptr_t low=0,high=0;this_stack(low,high);
    uintptr_t stack[32];print(stack,walk(pc,fp,low,high,0,stack,32));
    signal(number,SIG_DFL);   // the default action (the process ends, with the system's own crash report)
}
inline void Install(){
    static char alternate[64*1024];   // a stack overflow is reported too
    stack_t ss{};ss.ss_sp=alternate;ss.ss_size=sizeof alternate;sigaltstack(&ss,nullptr);
    struct sigaction sa{};sa.sa_sigaction=on_signal;sa.sa_flags=SA_SIGINFO|SA_ONSTACK;sigemptyset(&sa.sa_mask);
    for(int number:{SIGSEGV,SIGBUS,SIGILL,SIGFPE,SIGTRAP})sigaction(number,&sa,nullptr);
    std::set_terminate([]{
        const char* what="(not a std::exception)";
        try{if(auto p=std::current_exception())std::rethrow_exception(p);else what="(no exception: terminate called)";}
        catch(const std::exception& x){std::fprintf(stderr,"CRASH: uncaught exception: %s\n",x.what());what=nullptr;}
        catch(...){}
        if(what)std::fprintf(stderr,"CRASH: uncaught exception %s\n",what);
        uintptr_t low=0,high=0;this_stack(low,high);
        uintptr_t stack[32];print(stack,walk(0,reinterpret_cast<uintptr_t>(__builtin_frame_address(0)),low,high,0,stack,32));
        std::abort();
    });
}
}
#else
namespace crash_report{inline void Install(){}}
#endif
