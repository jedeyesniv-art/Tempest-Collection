#pragma once
#include "TempestCommands.h"
#include "TempestEvents.h"
#include <cstdio>
#include <cstdlib>
namespace tempest_native {
// SHEEPIE SAVE (our cheat, not T3K's): the TxK / T4K rule that an enemy touching the claw gives the player about
// a moment (0.5 s by default, cheat_sheepie_ms) to fire the Superzapper, which saves the life. Only the full zap counts (the first of a life's
// two), so one save a life. The state lives in game memory - game-local RAM no code of the game touches
// (measured, NOTES.md) - so save states and the journal's frame re-runs keep it exactly.
// Kinds: grabbed = a flipper's grab (the claw's own contact callback, other party of type 0x200, death reason 1);
// hit = enemy contact (callback_enemy_contact) or any other claw contact (death reason 2). Spikes never count.
enum SheepieKind:uint32_t{sheepieGrab=1,sheepieHit=2};
inline uint32_t& session_sheepie(){static uint32_t kinds=0;return kinds;}   // the enabled kinds (host, from settings)
constexpr uint32_t kSheepieState=0x201FF000;   // +0 full zap ready, +4 state, +8 countdown (16.16 ticks), +12 kind,
                                               // a grab's +16 claw object, +20 contact flags, +24 / +28 event words,
                                               // +32.. kSheepieParked (object, values) pairs: enemies parked on the claw
constexpr unsigned kSheepieParked=4;
enum SheepieState:uint32_t{sheepieNone=0,sheepiePending=1,sheepieSaved=2,sheepieExpired=3,sheepieGrabDue=4};
constexpr uint32_t kSheepieWindow=10<<16;      // game ticks: 0.5 s at the default gameplay speed (20 ticks/s)
// The window a new save gets, in 16.16 game ticks (host: the menu's milliseconds at the running gameplay speed).
inline uint32_t& session_sheepie_window(){static uint32_t ticks=kSheepieWindow;return ticks;}
inline void sheepie_log(const char* what,uint32_t a=0){
    static const bool on=std::getenv("T3K_SHEEPIE_LOG")!=nullptr;if(on){std::printf("sheepie: %s %08X\n",what,a);std::fflush(stdout);}
}
// A claw death of this kind is about to happen. True: hold it (a save is pending or the zap is running), so skip
// the death; false: let the original code kill the claw. A contact is seen twice in a frame: first by the enemy
// (callback_score: an enemy dying on the claw marks it caught, $800DC274 bit 4; callback_enemy_contact: a shot), then
// by the claw's own callback (claw = its input; it alone ends a finished window). The claw's side of a grab records
// its input: if the window runs out, that death is replayed (sheepie_grab_due), as the dead enemy touches no more.
inline bool sheepie_hold_death(CommandMemory& m,uint32_t kind,const CallbackInput* claw=nullptr,uint32_t flags=0){
    if(!(session_sheepie()&kind))return false;
    uint32_t ready,state;if(!m.read32(kSheepieState,ready)||!m.read32(kSheepieState+4,state))return false;
    if(state==sheepieExpired||state==sheepieGrabDue){
        if(claw){sheepie_log("window over, death goes ahead",kind);if(!m.write32(kSheepieState+4,sheepieNone))return false;}
        return false;
    }
    if(state==sheepieNone){if(!ready)return false;sheepie_log("contact, save pending",kind);sheepie_log("window (16.16 game ticks)",session_sheepie_window());
        if(!m.write32(kSheepieState+4,sheepiePending)||!m.write32(kSheepieState+8,session_sheepie_window())||!m.write32(kSheepieState+12,sheepieHit))return false;state=sheepiePending;}
    if(state==sheepiePending&&claw&&kind==sheepieGrab)   // the claw's side of a grab: what its death needs
        return m.write32(kSheepieState+12,sheepieGrab)&&m.write32(kSheepieState+16,claw->object)&&m.write32(kSheepieState+20,flags)&&
               m.write32(kSheepieState+24,claw->arguments[2])&&m.write32(kSheepieState+28,claw->arguments[3]);
    return true;
}
// In the claw's per-frame callback: a grab whose window ran out dies now, by the original grab branch of 0x80014CD6
// (TempestCallbacks.h) with the contact's recorded words. True when it did (the callback then returns).
inline bool sheepie_grab_due(CommandMemory& m,const CallbackInput& in,bool& died){
    died=false;if(!session_sheepie())return true;
    uint32_t state,object,flags,a2,a3,player;if(!m.read32(kSheepieState+4,state))return false;if(state!=sheepieGrabDue)return true;
    if(!m.read32(kSheepieState+16,object)||object!=in.object)return true;   // not this claw: the step's fallback kills it
    if(!m.read32(kSheepieState+20,flags)||!m.read32(kSheepieState+24,a2)||!m.read32(kSheepieState+28,a3))return false;
    sheepie_log("window over, grab death goes ahead");died=true;
    return m.write32(kSheepieState+4,sheepieNone)&&append_event_packet(m,0x30004,{0x8010CE60,flags,a2,a3})&&append_object_event(m,0x12D05,in.object)&&
           m.read32(0x800DC274,player)&&m.write32(0x800DC274,player|4)&&m.write32(in.parameters+0x28,1);
}
// An enemy that died on the claw is parked as its captor ($800BA2E4: the grab death drags it down the tube;
// callback_disable_common), never exploding. While a save is held, note it: a save explodes it (sheepie_release).
inline bool sheepie_note_parked(CommandMemory& m,const CallbackInput& in){
    if(!session_sheepie())return true;uint32_t state,object;if(!m.read32(kSheepieState+4,state))return false;
    if(state!=sheepiePending&&state!=sheepieSaved)return true;
    for(unsigned k=0;k<kSheepieParked;++k){if(!m.read32(kSheepieState+32+k*8,object))return false;
        if(!object||object==in.object)return m.write32(kSheepieState+32+k*8,in.object)&&m.write32(kSheepieState+36+k*8,in.values);}
    return true;   // (more than four at once: the rest stay parked until the life or level ends)
}
// The claw was saved: the parked enemies explode as a shot one does (callback_disable_common's other branch).
inline bool sheepie_release(CommandMemory& m){
    for(unsigned k=0;k<kSheepieParked;++k){uint32_t object,values;
        if(!m.read32(kSheepieState+32+k*8,object)||!m.read32(kSheepieState+36+k*8,values))return false;if(!object)continue;
        sheepie_log("parked enemy explodes",object);uint32_t vector=(values+0x20)&~15U,words[4]{0,0x1000,0x10000,0x82000304};
        for(unsigned i=0;i<4;++i)if(!m.write32(vector+i*4,words[i]))return false;
        if(!m.write32(object+0x30,0x200000)||!m.write32(object+0x24,0x900)||!m.write32(kSheepieState+32+k*8,0))return false;
    }
    return true;
}
inline bool sheepie_clear_parked(CommandMemory& m){for(unsigned k=0;k<kSheepieParked*2;++k)if(!m.write32(kSheepieState+32+k*4,0))return false;return true;}
// Each gameplay step, before the object pass. zaps = the life's zap count (2 = the full zap still unused);
// zapping = a zap is running; lifeStart = a life's first step. Returns false only on a memory failure.
inline bool sheepie_step(CommandMemory& m,const SimulationStep& step,uint32_t zaps,bool zapping,bool lifeStart){
    if(!session_sheepie())return true;   // off: game memory untouched (play and its checksums as without the cheat)
    if(lifeStart)return m.write32(kSheepieState,zaps==2)&&m.write32(kSheepieState+4,sheepieNone)&&m.write32(kSheepieState+8,0)&&sheepie_clear_parked(m);
    uint32_t state,left;if(!m.read32(kSheepieState+4,state)||!m.read32(kSheepieState+8,left))return false;
    uint32_t player=0;m.read32(0x800DC274,player);   // (logged: bit 4 = the claw caught)
    if(state==sheepiePending&&zaps<2){sheepie_log("SAVED by the zap, claw flags",player);state=sheepieSaved;}
    else if(state==sheepieSaved&&!zapping){sheepie_log("zap over, claw flags",player);state=sheepieNone;}
    else if(state==sheepiePending){left-=uint32_t(step.delta(0x10000));
        if(int32_t(left)<=0){uint32_t kind;if(!m.read32(kSheepieState+12,kind))return false;sheepie_log("window over");state=kind==sheepieGrab?sheepieGrabDue:sheepieExpired;}}
    else if(state==sheepieExpired||state==sheepieGrabDue){uint32_t flags;sheepie_log("nothing touching, claw dies (hit)");   // no contact callback took it
        if(!m.read32(0x800DC274,flags)||!m.write32(0x800DC274,flags|0x20))return false;state=sheepieNone;}
    if(state==sheepieSaved&&!sheepie_release(m))return false;   // (also enemies parked on it while the zap runs)
    return m.write32(kSheepieState,zaps==2)&&m.write32(kSheepieState+4,state)&&m.write32(kSheepieState+8,left);
}
}
