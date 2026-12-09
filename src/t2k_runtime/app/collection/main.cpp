#include "collection_window.h"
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
fs::path state_path(const fs::path& userdata){
    const int slot=std::clamp(int(settings::Num("state_slot",1)),1,5);
    return userdata/"states"/("t2kn_slot"+std::to_string(slot)+".state");
}
std::string slot_info(const fs::path& userdata){
    const auto p=state_path(userdata);
    const std::string slot="slot "+std::to_string(std::clamp(int(settings::Num("state_slot",1)),1,5));
    std::error_code ec;
    if(!fs::exists(p,ec))return slot+": empty";
    const auto t=std::chrono::clock_cast<std::chrono::system_clock>(fs::last_write_time(p,ec));
    const std::time_t tt=std::chrono::system_clock::to_time_t(t);
    char buf[64];std::strftime(buf,sizeof buf,"%d %b %H:%M",std::localtime(&tt));
    return slot+": "+buf;
}
// Between foreground steps: save to / load from the chosen slot; a message either way (also in the log).
void do_state(menu::Action action,CartridgeRuntime& game,Collection& host,const fs::path& userdata){
    std::string text;
    const auto path=state_path(userdata);
    if(action==menu::kSaveState){
        std::vector<uint8_t> data;game.save_state(data);
        std::error_code ec;fs::create_directories(path.parent_path(),ec);
        auto temp=path;temp+="."+std::to_string(SDL_GetTicksNS())+".tmp";
        bool ok=false;
        {std::ofstream o(temp,std::ios::binary);o.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()));o.close();ok=o.good();}
        if(ok){fs::rename(temp,path,ec);ok=!ec;}
        if(!ok)fs::remove(temp,ec);
        text=ok?"State saved ("+slot_info(userdata)+")":"Save failed";
    }else{
        std::ifstream f(path,std::ios::binary|std::ios::ate);
        if(!f)text="No state in this slot";
        else{
            try{
                const auto size=f.tellg();
                if(size<=0 || size>64*1024*1024)throw std::runtime_error("invalid state file size");
                std::vector<uint8_t> data(static_cast<size_t>(size));
                f.seekg(0);
                if(!f.read(reinterpret_cast<char*>(data.data()),data.size()))throw std::runtime_error("incomplete state file");
                game.load_state(data);host.loaded_state(game.now());text="State loaded ("+slot_info(userdata)+")";}
            catch(const std::exception& e){text=std::string("Not loaded: ")+e.what();}
        }
    }
    std::fprintf(stderr,"t2k_native: %s\n",text.c_str());
    menu::Toast(text,SDL_GetTicksNS());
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
        settings::Load((userdata/"settings.txt").string());
        volume::Init(userdata,"t2k");
        const auto region=VideoRegion::Ntsc;
        Collection host;host.open(region);
        t2k_menu::Install(launcher,host.Window::enhanced_graphics());
        if(settings::Num("fullscreen",0))require(SDL_SetWindowFullscreen(host.window,true));
        host.use_monitor_clock();
        SDL_SetRenderVSync(host.renderer,1);
        FileEeprom save(userdata/"tempest2000-native.eeprom");
        CartridgeRuntime game(rom,region,save,host);
        game.set_claw_input(&host.input,&host.second_input);
        menu::SetSlotInfo([&]{return slot_info(userdata);});
        while(!host.quit){
            game.step_foreground();
            if(host.state_request!=menu::kNone){
                do_state(host.state_request,game,host,userdata);
                host.state_request=menu::kNone;
            }
        }
        menu::SetSlotInfo({});
        return 0;
    }catch(const std::exception& e){
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Tempest 2000",e.what(),nullptr);
        return 1;
    }
}
