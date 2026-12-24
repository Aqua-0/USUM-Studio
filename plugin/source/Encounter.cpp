#include "GameBuild.hpp"
#include <CTRPluginFramework.hpp>
#include <atomic>
#include "Encounter.hpp"

namespace Encounter {
using namespace CTRPluginFramework;
namespace {
struct Entry { u32 address, first, second; };
alignas(4) u8 opponentRecord[260];
std::atomic<bool> snapshotReady{false}, rematchRequested{false};
bool buildingRematch=false; // Scoped to CheckEncount on the game thread.
Hook normalHook, extendedHook;
Hook fieldHook;
u32 fieldBase=0;
std::atomic<bool> startRequested{false};
std::atomic<int> nextSetup{-1};
int creatingSetup=-1;
bool installed;
std::atomic<bool> armed{false};
std::atomic<int> initialWeather{-1};
std::atomic<const char*> message{nullptr};
bool matches(Entry e) {
    u32 a,b;
    return Process::Read32(e.address,a) && Process::Read32(e.address+4,b) && a==e.first && b==e.second;
}
bool matches(battle_versions::Site site) {
    const auto &e=battle_versions::entries[site];
    return matches({GameBuild::at(site),e.first,e.second});
}
template<class T> T read(const void* base,unsigned off) {
    return *reinterpret_cast<const T*>(static_cast<const u8*>(base)+off);
}
int checkField(void* request) {
    int event=HookContext::GetCurrent().OriginalFunction<int>(request);
    bool rematch=rematchRequested.exchange(false);
    int config=nextSetup.exchange(-1);
    if(!startRequested.exchange(false) && !rematch && config<0) return event;
    if(event) {message.store("Field is busy; try again when standing still");return event;}
    auto game=read<void*>(request,4);
    auto map=read<void*>(request,16);
    if(!game || !map || read<void*>(game,44)!=map ||
       !reinterpret_cast<int(*)()>(fieldBase+0x16b20)()) {
        message.store("Stand in an area with wild encounters");return event;
    }
    auto data=read<void*>(game,36);
    auto models=data ? read<void*>(data,204) : nullptr;
    if(!models || !read<void*>(models,12)) {message.store("Player unavailable in field");return event;}
    auto index=reinterpret_cast<unsigned(*)(void*)>(fieldBase+0x6c834)(read<void*>(models,12));
    auto enc=read<void*>(map,248);
    using Force=bool(*)(void*,unsigned,unsigned,unsigned);
    if(rematch && !snapshotReady.load()) {message.store("Opponent snapshot unavailable");return event;}
    creatingSetup=config;
    buildingRematch=rematch;
    bool started=enc && index!=UINT32_MAX && reinterpret_cast<Force>(fieldBase+0x7511c)(enc,1,index,0xffff);
    buildingRematch=false;
    creatingSetup=-1;
    if(!started) {
        message.store("No wild encounter available here");return event;
    }
    const char* empty=nullptr;
    message.compare_exchange_strong(empty,"Wild encounter started");return 1;
}
void apply(void* event, bool rematch=false) {
    if((creatingSetup<0 && !rematch && !armed.load() && initialWeather.load()<0) || !event) return;
    auto setup=read<u8*>(event,32);
    // Exclude nonlocal, scripted, forced-capture, trial, sanctuary and totem encounters.
    if(!setup || setup[0]!=0 || setup[1]!=0 || setup[104] || setup[105] || setup[814] ||
       (read<u32>(setup,804)&0x1020c000u)) return;
    auto player=read<void*>(setup,128), enemy=read<void*>(setup,132);
    if(!player || !enemy || player==enemy) return;
    auto size=reinterpret_cast<u32(*)(const void*)>(GameBuild::at(battle_versions::count));
    auto get=reinterpret_cast<void*(*)(void*,u32)>(GameBuild::at(battle_versions::member));
    unsigned partySize=size(player);
    if(size(enemy)!=1 || partySize>6) return;
    int weather=creatingSetup<0 ? initialWeather.exchange(-1) : (creatingSetup&7)-1;
    // BATTLE_SETUP_PARAM.fieldSituation.weather (u8); the game's battle logic consumes this at entry.
    if(weather>=0) {setup[0x12]=static_cast<u8>(weather);message.store("Next-encounter weather applied");}
    if(creatingSetup>=0 ? !(creatingSetup&8) : (!armed.exchange(false) && !rematch)) return;
    unsigned ready=0;
    for(unsigned i=0;i<partySize;++i) {
        void* mon=get(player,i);
        if(mon && !reinterpret_cast<bool(*)(void*,u32)>(GameBuild::at(battle_versions::egg))(mon,2) &&
           reinterpret_cast<u32(*)(void*)>(GameBuild::at(battle_versions::hp))(mon)) ++ready;
    }
    if(ready<2) {message.store("Doubles skipped: need two healthy non-Egg Pokemon");return;}
    void* opponent=get(enemy,0);
    if(!opponent || !reinterpret_cast<bool(*)(void*,const void*)>(GameBuild::at(battle_versions::add))(enemy,opponent)) {
        message.store("Doubles skipped: second opponent unavailable");return;
    }
    setup[1]=1; // BTL_RULE_DOUBLE. Both combatants are owned by the encounter party.
    setup[816]=0; // Keep SOS from creating an extra opponent in this layout.
    message.store(rematch ? "Doubles rematch started with saved opponent" : "Wild doubles started");
}
void* callWild(void* manager,void* game,void* set,u32 options,const void* party) {
    if(buildingRematch && !party && options==0x101) {
        auto heap=reinterpret_cast<void*(*)(int)>(GameBuild::at(battle_versions::heapById))(11);
        if(!heap) {message.store("Encounter heap unavailable");return nullptr;}
        alignas(4) u8 temporary[28]{};
        reinterpret_cast<void(*)(void*,void*)>(GameBuild::at(battle_versions::partyCtor))(temporary,heap);
        auto get=reinterpret_cast<void*(*)(void*,u32)>(GameBuild::at(battle_versions::member));
        // Populate the count through AddMember, then restore into the owned slot.
        auto slot=get(temporary,0);
        void* event=nullptr;
        if(slot) {
            reinterpret_cast<void(*)(void*,const void*)>(GameBuild::at(battle_versions::deserialize))(slot,opponentRecord);
            if(reinterpret_cast<bool(*)(void*,const void*)>(GameBuild::at(battle_versions::add))(temporary,slot)) {
                event=HookContext::GetCurrent().OriginalFunction<void*>(manager,game,set,options,temporary);
                apply(event,true);
            }
        }
        reinterpret_cast<void(*)(void*)>(GameBuild::at(battle_versions::partyDtor))(temporary);
        if(!event) message.store("Could not construct doubles rematch");
        return event;
    }
    auto event=HookContext::GetCurrent().OriginalFunction<void*>(manager,game,set,options,party);
    if(!party && options==0x101) apply(event);
    return event;
}
void* callWildEx(void* manager,void* game,void* set,u32 options,u32 bgm,const void* party) {
    auto event=HookContext::GetCurrent().OriginalFunction<void*>(manager,game,set,options,bgm,party);
    if(!party && options==0x101) apply(event);
    return event;
}
}
static const char* install() {
    if(!installed) {
        if(GameBuild::active==battle_versions::Unknown ||
           !matches(battle_versions::wild) || !matches(battle_versions::wildEx) || !matches(battle_versions::add) || !matches(battle_versions::count) ||
           !matches(battle_versions::serialize) || !matches(battle_versions::deserialize) || !matches(battle_versions::heapById) ||
           !matches(battle_versions::partyCtor) || !matches(battle_versions::partyDtor) || !matches(battle_versions::member) || !matches(battle_versions::hp) || !matches(battle_versions::egg)) return "Encounter code does not match this build";
        if(normalHook.InitializeForMitm(GameBuild::at(battle_versions::wild),reinterpret_cast<u32>(callWild)).Enable()!=HookResult::Success)
            return "Wild encounter hook unavailable";
        if(extendedHook.InitializeForMitm(GameBuild::at(battle_versions::wildEx),reinterpret_cast<u32>(callWildEx)).Enable()!=HookResult::Success) {
            normalHook.Disable();return "Extended wild encounter hook unavailable";
        }
        installed=true;
    }
    return nullptr;
}
void attachField(unsigned address) {
    if(fieldBase || !matches({address+0x24bb4,0xe92d41f0,0xe1a04000}) ||
       !matches({address+0x16b20,0xe92d4070,0xebffa670}) ||
       !matches({address+0x6c834,0xe92d41f0,0xe3e07000}) ||
       !matches({address+0x7511c,0xe92d4ff0,0xe1a04000})) return;
    fieldBase=address;
    if(fieldHook.InitializeForMitm(address+0x24bb4,reinterpret_cast<u32>(checkField)).Enable()!=HookResult::Success)
        fieldBase=0;
}
void detachField(unsigned address) {
    if(fieldBase && fieldBase==address) {
        startRequested.store(false);rematchRequested.store(false);fieldHook.Disable();fieldBase=0;
    }
}
bool fieldAttached() {return fieldBase!=0;}
void startConfigured(int config) {if(auto error=install()) {message.store(error);return;} nextSetup.store(config);}
const char* startWild() {
    if(!fieldBase) return "Open the plugin connection while standing in the field";
    startRequested.store(true);return "Waiting for field controls";
}
const char* saveOpponent(void* param) {
    snapshotReady.store(false);
    if(!param) return "Requires an ordinary wild single battle";
    if(auto error=install()) return error;
    auto setup=static_cast<u8*>(param);
    if(setup[0] || setup[1] || setup[104] || setup[105] || setup[814] ||
       (read<u32>(setup,804)&0x1020c000u)) return "Requires an ordinary wild single battle";
    auto enemy=read<void*>(setup,132);
    if(!enemy || reinterpret_cast<u32(*)(const void*)>(GameBuild::at(battle_versions::count))(enemy)!=1)
        return "Requires one wild opponent";
    auto mon=reinterpret_cast<void*(*)(void*,u32)>(GameBuild::at(battle_versions::member))(enemy,0);
    auto accessor=mon ? read<void*>(mon,12) : nullptr;
    if(!accessor) return "Opponent unavailable";
    reinterpret_cast<void(*)(void*,void*)>(GameBuild::at(battle_versions::serialize))(accessor,opponentRecord);
    snapshotReady.store(true);
    return "Opponent saved. Leave battle and choose Start doubles rematch in the field";
}
const char* startRematch() {
    if(!snapshotReady.load()) return "Save an opponent at the Fight menu first";
    if(!fieldBase) return "Open the plugin menu while standing in encounter grass";
    rematchRequested.store(true);return "Waiting for field controls";
}
const char* arm() {
    if(auto error=install()) return error;
    armed.store(true);
    return "Armed: next ordinary wild encounter uses doubles";
}
const char* armWeather(unsigned weather) {
    if(weather>4) return "Unknown encounter weather";
    if(auto error=install()) return error;
    initialWeather.store(weather);
    return "Weather armed for next ordinary wild encounter";
}
void cancel() {nextSetup.store(-1);rematchRequested.store(false);snapshotReady.store(false);startRequested.store(false);initialWeather.store(-1);armed.store(false);message.store(nullptr);}
const char* result() {return message.exchange(nullptr);}
void shutdown() {detachField(fieldBase);cancel();if(installed){normalHook.Disable();extendedHook.Disable();installed=false;}}
}
