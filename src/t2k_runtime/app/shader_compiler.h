#pragma once
// (collection) THE SHADERS ARE BUILT IN: tools/t2kn_shaders.py compiles every Direct3D 11 program of this app
// with Microsoft's compiler into res/t2kn_shaders.bin, embedded here, and D3DCompile below hands the made
// program out (found by a hash of the source, entry, profile, define and flags). Until 2026-12-23 each was compiled the
// first time its effect was drawn, in play: 35 ms at the first menu on a fast PC, several times that on a Steam Deck.
// Prepare() also gives every one to the graphics driver at start, so its own work on them (DXVK: a pipeline) is not
// done in play either. A program that is not in the file (a changed source) is compiled as before and the log says
// "shaders: NOT BUILT IN": run the tool again.
//
// The compiler for those: under Proton (Steam Deck, Linux) d3dcompiler_47 is Wine's own HLSL compiler, which
// miscompiles some of them: the bonus round's cloud plane drew only its edge rows and the rings faded (owner,
// 2026-12-08; Deck only, never on Windows - DXVK with Microsoft's compiler drew them right). So the collection ships
// Microsoft's redistributable d3dcompiler_47.dll (Windows SDK Redist\D3D\x64) renamed t2k_d3dcompiler.dll beside the
// exe - under its own name Wine cannot swap in its builtin - and loads that first, falling back to the system's.
// T2KN_SYSTEM_COMPILER=1: the system's (tests). T2KN_COMPILE_SHADERS=1: nothing built in, as before (tests).
#include <d3d11.h>
#include <d3dcompiler.h>
#include <windows.h>
#include <wrl/client.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace t2k_shaders {
inline pD3DCompile compiler(){
    static const pD3DCompile chosen=[]()->pD3DCompile{
        if(!std::getenv("T2KN_SYSTEM_COMPILER")){
            wchar_t path[MAX_PATH]{};
            const DWORD n=GetModuleFileNameW(nullptr,path,MAX_PATH);
            if(n && n<MAX_PATH){
                std::wstring dll(path);dll.resize(dll.find_last_of(L"\\/")+1);dll+=L"t2k_d3dcompiler.dll";
                if(HMODULE m=LoadLibraryW(dll.c_str()))
                    if(auto f=reinterpret_cast<pD3DCompile>(reinterpret_cast<void*>(GetProcAddress(m,"D3DCompile")))){
                        std::fprintf(stderr,"shaders: compiled by t2k_d3dcompiler.dll\n");return f;
                    }
            }
        }
        std::fprintf(stderr,"shaders: compiled by the system's d3dcompiler_47\n");
        return &::D3DCompile;
    }();
    return chosen;
}

// t2kn_shaders.bin: "T2KS", count, then for each: key (8), kind (4: 0 vertex, 1 pixel, 2 compute), size (4), the program
inline std::span<const uint8_t> built_in(){
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
    alignas(8) static constexpr uint8_t file[]={
#embed "../../../res/t2kn_shaders.bin"
    };
#pragma clang diagnostic pop
    static const bool off=std::getenv("T2KN_COMPILE_SHADERS")!=nullptr;
    return off?std::span<const uint8_t>():std::span<const uint8_t>(file);
}
struct Program {uint64_t key;uint32_t kind;std::span<const uint8_t> code;};
inline const std::vector<Program>& programs(){
    static const auto all=[]{
        std::vector<Program> list;
        const auto file=built_in();
        if(file.size()<8 || std::memcmp(file.data(),"T2KS",4)!=0)return list;
        uint32_t count;std::memcpy(&count,file.data()+4,4);
        for(size_t at=8;count-- && at+16<=file.size();){
            Program p;uint32_t size;
            std::memcpy(&p.key,file.data()+at,8);std::memcpy(&p.kind,file.data()+at+8,4);std::memcpy(&size,file.data()+at+12,4);
            at+=16;if(at+size>file.size())break;
            p.code=file.subspan(at,size);at+=size;list.push_back(p);
        }
        return list;
    }();
    return all;
}
// The same sum as t2kn_shaders.py's key(): FNV-1a over the parts, a 0 after each; line ends count as \n.
inline uint64_t key(const char* source,size_t size,const char* entry,const char* profile,const char* define,uint32_t flags){
    uint64_t h=14695981039346656037ull;
    const auto add=[&](const char* p,size_t n){
        for(size_t i=0;i<n;++i)if(p[i]!='\r')h=(h^uint8_t(p[i]))*1099511628211ull;
        h*=1099511628211ull;
    };
    add(source,size);add(entry,std::strlen(entry));add(profile,std::strlen(profile));
    add(define?define:"",define?std::strlen(define):0);
    const std::string f=std::to_string(flags);add(f.data(),f.size());
    return h;
}
class Blob final:public ID3DBlob {
    std::atomic<ULONG> refs_{1};
    std::span<const uint8_t> code_;
public:
    explicit Blob(std::span<const uint8_t> code):code_(code){}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID,void** out)override{*out=nullptr;return E_NOINTERFACE;}
    ULONG STDMETHODCALLTYPE AddRef()override{return ++refs_;}
    ULONG STDMETHODCALLTYPE Release()override{const ULONG n=--refs_;if(!n)delete this;return n;}
    LPVOID STDMETHODCALLTYPE GetBufferPointer()override{return const_cast<uint8_t*>(code_.data());}
    SIZE_T STDMETHODCALLTYPE GetBufferSize()override{return code_.size();}
};
inline HRESULT compile(const void* source,size_t size,const char* name,const D3D_SHADER_MACRO* macros,ID3DInclude* include,
                       const char* entry,const char* profile,UINT flags,UINT effect,ID3DBlob** code,ID3DBlob** errors){
    const uint64_t k=key(static_cast<const char*>(source),size,entry,profile,macros?macros[0].Name:nullptr,flags);
    for(const auto& p:programs())if(p.key==k){*code=new Blob(p.code);return S_OK;}
    const auto from=std::chrono::steady_clock::now();
    const HRESULT hr=compiler()(source,size,name,macros,include,entry,profile,flags,effect,code,errors);
    std::fprintf(stderr,"shaders: NOT BUILT IN: %s %s compiled in %.1f ms (tools/t2kn_shaders.py)\n",profile,entry,
                 std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-from).count());
    return hr;
}
// Every program made on the device at start and kept: the renderers' own later ones are the same programs, which the
// driver then knows.
inline void Prepare(ID3D11Device* device){
    static std::vector<Microsoft::WRL::ComPtr<ID3D11DeviceChild>> kept;
    if(!device || !kept.empty())return;
    const auto from=std::chrono::steady_clock::now();
    size_t bytes=0;
    for(const auto& p:programs()){
        Microsoft::WRL::ComPtr<ID3D11DeviceChild> made;
        const void* c=p.code.data();const size_t n=p.code.size();
        if(p.kind==0){Microsoft::WRL::ComPtr<ID3D11VertexShader> s;device->CreateVertexShader(c,n,nullptr,&s);made=s;}
        else if(p.kind==1){Microsoft::WRL::ComPtr<ID3D11PixelShader> s;device->CreatePixelShader(c,n,nullptr,&s);made=s;}
        else{Microsoft::WRL::ComPtr<ID3D11ComputeShader> s;device->CreateComputeShader(c,n,nullptr,&s);made=s;}
        if(made)kept.push_back(std::move(made));
        bytes+=n;
    }
    std::fprintf(stderr,"shaders: %zu built in (%zu KB), ready in %.1f ms\n",kept.size(),bytes/1024,
                 std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-from).count());
}
}
#define D3DCompile(...) t2k_shaders::compile(__VA_ARGS__)
