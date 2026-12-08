#include "collection_window.h"
#include "runlog.h"
namespace {
std::vector<uint8_t> cartridge(const fs::path& file){
    std::ifstream in(file,std::ios::binary|std::ios::ate);
    if(!in || in.tellg()!=0x200000)return {};
    in.seekg(0);
    std::vector<uint8_t> data(0x200000);
    if(!in.read(reinterpret_cast<char*>(data.data()),data.size()))return {};
    uint64_t hash=14695981039346656037ull;
    for(auto b:data)hash=(hash^b)*1099511628211ull;
    if(hash!=0x0030407d0269ce03ull)return {};
    return data;
}
}
int main(int argc,char** argv){
    try{
        const fs::path base=fs::u8path(SDL_GetBasePath());
        fs::path file,userdata=base/"userdata";
        bool launcher=false;
        for(int i=1;i<argc;++i){
            const std::string arg=argv[i];
            if(arg=="--from-launcher")launcher=true;
            else if(arg.starts_with("--userdata="))userdata=fs::u8path(arg.substr(11));
            else if(file.empty() && !arg.starts_with("--"))file=fs::u8path(arg);
            else throw std::runtime_error("Usage: t2k [cartridge.jag] [--from-launcher] [--userdata=folder]");
        }
        std::vector<uint8_t> rom;
        if(!file.empty())rom=cartridge(file);
        else for(auto dir:{base/"game",base}){
            std::error_code ec;
            for(auto& e:fs::directory_iterator(dir,ec)){
                if(!e.is_regular_file())continue;
                rom=cartridge(e.path());
                if(!rom.empty())break;
            }
            if(!rom.empty())break;
        }
        if(rom.empty())throw std::runtime_error("Put the 1994 Jaguar Tempest 2000 cartridge in the collection's game folder.");
        fs::create_directories(userdata);
        if(launcher)runlog::Start(fs::absolute(userdata),"t2k_native"); // (collection) userdata\logs\t2k_native.log
        settings::Load((userdata/"settings.txt").string());
        volume::Init(userdata,"t2k");
        t2k_menu::Install(launcher);
        const auto region=VideoRegion::Ntsc;
        Collection host;host.open(region);
        if(settings::Num("fullscreen",0))require(SDL_SetWindowFullscreen(host.window,true));
        host.use_monitor_clock();
        SDL_SetRenderVSync(host.renderer,1);
        FileEeprom save(userdata/"tempest2000-native.eeprom");
        CartridgeRuntime game(rom,region,save,host);
        game.set_claw_input(&host.input,&host.second_input);
        while(!host.quit)game.step_foreground();
        return 0;
    }catch(const std::exception& e){
        std::fprintf(stderr,"t2k_native: %s\n",e.what());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Tempest 2000 (native)",e.what(),nullptr);
        return 1;
    }
}
