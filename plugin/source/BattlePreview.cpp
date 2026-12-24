#include "BattleContent.hpp"
#include "GameBuild.hpp"
#include <CTRPluginFramework.hpp>
#include <atomic>
#include "BattlePreview.hpp"
#include "Encounter.hpp"

namespace Preview {
using namespace CTRPluginFramework;
namespace {
using Byte = uint8_t;
template<class T> T &field(void *p, unsigned off) {
    return *reinterpret_cast<T*>(static_cast<Byte*>(p) + off);
}
enum Phase { Idle, Writing, Queued, Starting, Running, StatusQueued, StatusPlaying, ModelQueued, LoadingModel };
std::atomic<Phase> phase{Idle};
std::atomic<bool> supported{false}, attached{false}, hold{false};
std::atomic<const char*> report{"Waiting for Battle module"};
Hook disposeModule, update, pollAction, escapeCommand;
uintptr_t base;
void *view;
Byte bytes[Capacity], savedSlots[8];
unsigned length;
// Internal stat request: party slot, property (0..6 stage, 7..11 raw stat), 16-bit value.
std::atomic<int> restartRequested{-1}, leavingConfig{-1}, fieldConfig{-1};
std::atomic<BattleContent::Layout> layout{BattleContent::None};
std::atomic<bool> expanded{false};
std::atomic<bool> captureOpponent{false};
std::atomic<int> rankRequest{-1}, rankReply{-1};
uint16_t word16(const Byte *p) { uint16_t n; std::memcpy(&n,p,sizeof(n)); return n; }
#include "Indicators.inc"
std::atomic<int> sheetRequest{-1}, sheetReady{-1};
int sheetValues[24];
void refreshCondition(void* current, void* battler, unsigned sick) {
    void* ui=field<void*>(current,0xd8);
    if(!ui) return;
    for(unsigned pos=0;pos<6;++pos) {
        auto gauge=field<void*>(ui,0x548+4*pos);
        if(gauge && field<void*>(gauge,12)==battler && field<void*>(current,0xf0+4*pos)) {
            // CMD_EFFECT_SetGaugeStatus refreshes the gauges, ball bar and model.
            reinterpret_cast<void(*)(void*,unsigned,unsigned)>(base+0x3c19c)(current,sick,pos);
            return;
        }
    }
    // A benched battler has no model. Its condition still affects the party bar.
    reinterpret_cast<void(*)(void*)>(base+0x797b8)(ui);
}

int battlerValue(void *current,int request) {
    int id = request >> 24, stat = (request >> 16) & 255, value = request & 65535;
    if (id >= 6) id += 6; // Client 1 occupies battle IDs 12 through 17.
    auto client = field<void*>(current,0xd0);
    auto main = client ? field<void*>(client,0) : nullptr;
    auto setup = main ? field<Byte*>(main,12) : nullptr;
    auto server = main ? field<void*>(main,0xa40) : nullptr;
    // Confirm a local wild encounter and both containers' ownership and role.
    if (!setup || setup[0] != 0 || field<void*>(main,0xa3c) != client ||
        !server || field<void*>(server,0) != main || field<Byte>(server,324) != 1 ||
        field<Byte>(client,324) != 0) { return -2; }
    if (stat == 21 || stat == 22) {
        auto clientField = static_cast<Byte*>(client) + 328;
        auto serverField = static_cast<Byte*>(server) + 328;
        if (clientField[0] || serverField[0]!=1) {return -2;}
        if (stat == 22) {
            if (clientField[17]!=serverField[17]) {return -7;}
            if (value!=65535) {
                unsigned ground=value ? value : serverField[17];
                auto change=reinterpret_cast<bool(*)(void*,unsigned,uint64_t)>(base+0x8e6a0);
                // Five-turn continuation with no source battler. The game restores
                // permanent duration when ground equals the encounter's base ground.
                uint64_t duration=(5u<<8)|(31u<<3)|2u;
                change(serverField,ground,duration);
                change(clientField,ground,duration);
            }
            if (serverField[18]!=clientField[18]) {return -7;}
            return (request & ~65535) | serverField[18];
        }
        if (value!=65535) {
            auto setWeather=reinterpret_cast<void(*)(void*,unsigned,unsigned,unsigned,unsigned)>(base+0x8da18);
            unsigned turns=value ? 5 : 0;
            setWeather(serverField,value,turns,0,31);
            setWeather(clientField,value,turns,0,31);
            auto ui=field<void*>(current,0xd8);
            auto frame=ui ? field<void*>(ui,0x428) : nullptr;
            if (frame) reinterpret_cast<void(*)(void*,unsigned)>(base+0x629b0)(frame,value);
        }
        if (serverField[1]>7 || clientField[1]!=serverField[1]) {return -6;}
        return (request & ~65535) | serverField[1];
    }
    auto left = field<Byte*>(client,132 + 4*id);
    auto right = field<Byte*>(server,132 + 4*id);
    if (!left || !right || left[25] != id || right[25] != id) {return -3;}
    if (stat == 23) {
        auto &clientAbility=field<uint16_t>(left,564);
        auto &serverAbility=field<uint16_t>(right,564);
        if (clientAbility!=serverAbility) {return -8;}
        if (value!=65535 && value!=serverAbility) {
            // Party order tracks switches. Only occupied front positions have live handlers.
            auto party=static_cast<Byte*>(server)+4+(id>=12 ? 28 : 0);
            unsigned covered=setup[1]==1 ? 2 : 1, members=party[24];
            if (setup[1]>1 || members>6) {return -8;}
            bool active=false;
            for (unsigned i=0;i<covered && i<members;++i)
                if (field<void*>(party,4*i)==right && word16(right+16)>0) active=true;
            if (active) reinterpret_cast<void(*)(void*)>(base+0x84994)(right);
            serverAbility=clientAbility=static_cast<uint16_t>(value);
            if (active) reinterpret_cast<void*(*)(void*)>(base+0x848e0)(right);
        }
        value=serverAbility;
    } else if (stat == 20) {
        const bool edited=value!=65535;
        if (value != 65535) {
            if (value == 0) {
                auto cure = reinterpret_cast<void(*)(void*)>(base+0x8e638);
                cure(left); cure(right);
            } else {
                // No source battler. Sleep uses a two-count timer; toxic counts up to 15.
                uint64_t condition = (31u<<3) | (value==2 ? (2u | (2u<<8)) : 1u);
                if (value==6) condition |= 15u<<8;
                auto set = reinterpret_cast<void(*)(void*,unsigned,const uint64_t*)>(base+0x908d0);
                unsigned sick = value==6 ? 5 : value;
                set(left,sick,&condition); set(right,sick,&condition);
            }
        }
        value=0;
        for (int sick=1;sick<=5;++sick) {
            unsigned record=word(right+32+8*sick);
            if ((record&7)==0) continue;
            value=sick==5 && ((record>>8)&63)!=0 ? 6 : sick;
            break;
        }
        if(edited) refreshCondition(current,left,value==6 ? 5 : value);
    } else if (stat < 7) {
        unsigned offset = 490 + stat;
        if (left[offset] > 12 || right[offset] > 12) {return -3;}
        if (value != 65535) left[offset] = right[offset] = static_cast<Byte>(value);
        value = right[offset];
    } else if (stat < 12) {
        unsigned offset = 474 + 2*(stat-7);
        auto &clientStat = field<uint16_t>(left,offset);
        auto &serverStat = field<uint16_t>(right,offset);
        if (value != 65535) clientStat = serverStat = static_cast<uint16_t>(value);
        value = serverStat;
    } else {
        bool editPP = stat >= 16;
        unsigned slot = (stat-12)%4;
        Byte *c = left + 508 + 14*slot, *s = right + 508 + 14*slot;
        if (slot >= left[568] || slot >= right[568] || !word16(s+6) || word16(s+6)!=word16(c+6)) {
            return -4;
        }
        if (editPP) {
            if (value != 65535) {
                if (value > s[9] || value > c[9]) {return -5;}
                // Keep the original move and its PP intact when editing a temporary battle move.
                for (auto move : {c,s}) {move[12]=0; move[8]=static_cast<Byte>(value);}
            }
            value=s[8];
        } else {
            if (value != 65535) {
                using UpdateMove = void(*)(void*,void*,unsigned,unsigned,bool);
                auto replace = reinterpret_cast<UpdateMove>(base+0x295c8);
                replace(left,c,value,0,false);
                replace(right,s,value,0,false);
            }
            value=word16(s+6);
        }
    }
    return (request & ~65535) | value;
}
void processRank(void *current) {
    int request=rankRequest.exchange(-1);
    if(request>=0) rankReply.store(battlerValue(current,request));
    if(sheetReady.load()!=-1) return;
    int slot=sheetRequest.exchange(-1);
    if(slot<0) return;
    for(int stat=0;stat<24;++stat) {
        if(stat==21 || stat==22) continue;
        int result=battlerValue(current,(slot<<24)|(stat<<16)|65535);
        sheetValues[stat]=result<0 ? -1 : result&65535;
    }
    sheetReady.store(slot);
}
unsigned statusSlot, statusOverride;
bool fixedCamera;
std::atomic<bool> lockMenuCamera{false};
const char *playbackResult;
// SeqFile::mFrame is the next frame to dispatch. A stop is inclusive.
std::atomic<int> stopAfter{-1}, pausedAt{-1};
void *previewFile;
const Byte *weatherCursor, *sequenceEnd;
void refreshDispatchedWeather(void *current) {
    if (!weatherCursor || !previewFile || phase.load() != Running) return;
    auto sys = field<void*>(current, 0xb8);
    if (!sys || field<void*>(sys, 12) != previewFile) return;
    auto dispatched = field<const Byte*>(previewFile, 4);
    if (dispatched < weatherCursor || dispatched > sequenceEnd) return;
    static const Byte sizes[] = {
#include "command_sizes.inc"
    };
    while (dispatched - weatherCursor >= 16) {
        unsigned id = weatherCursor[14] | (unsigned(weatherCursor[15]) << 8);
        if (id >= sizeof(sizes) || dispatched - weatherCursor < 16 + sizes[id]) break;
        if (id == 0xab) {
            unsigned weather = word(weatherCursor + 16);
            auto ui = field<void*>(current, 0xd8);
            auto frame = ui ? field<void*>(ui, 0x428) : nullptr;
            if (weather <= 7 && frame)
                reinterpret_cast<void(*)(void*,unsigned)>(base + 0x629b0)(frame, weather);
        }
        weatherCursor += 16 + sizes[id];
    }
}
bool atStop(void *current) {
    if (phase.load() != Running || !previewFile) return false;
    int target = stopAfter.load();
    if (target == -1) { pausedAt.store(-1); return false; }
    void *system = field<void*>(current, 0xb8);
    if (!system || field<void*>(system, 12) != previewFile) return false;
    if (target == -2) {
        // After dispatch, the cursor points to the next actual command or the terminator.
        uintptr_t begin = reinterpret_cast<uintptr_t>(field<void*>(previewFile,0));
        uintptr_t cursor = reinterpret_cast<uintptr_t>(field<void*>(previewFile,4));
        unsigned size = length ? length : 1464;
        int following = -1;
        if (cursor >= begin && cursor-begin >= 16 && cursor-begin <= size-4) {
            unsigned stamp = word(reinterpret_cast<void*>(cursor));
            if (stamp <= static_cast<unsigned>(field<int>(previewFile,16))) following = int(stamp);
        }
        stopAfter.compare_exchange_strong(target, following);
        target = stopAfter.load();
        if (target < 0) {pausedAt.store(-1); return false;}
    }
    int next = field<int>(previewFile, 12);
    if (next <= target || next < 1) { pausedAt.store(-1); return false; }
    pausedAt.store(next - 1);
    return true;
}
template<class T> T routine(unsigned offset) { return reinterpret_cast<T>(base + offset); }

// Single producer (battle thread), single consumer (editor socket thread).
struct Sample {
    unsigned frame, slot;
    int values[29];
};
Sample samples[64];
std::atomic<unsigned> producer{0},consumer{0};
std::atomic<int> watchPair{-1};
std::atomic<bool> missed{false};
Sample previous[2];
unsigned sampleFrame;
bool watching;


void sampleBattle(void* current) {
    int pair=watchPair.load();
    if(pair<0 || !watching || current!=view) return;
    ++sampleFrame;
    for(unsigned side=0;side<2;++side) {
        int slot=side ? 6+pair%6 : pair/6;
        int request=(slot<<24)|65535;
        if(battlerValue(current,request)<0) continue;
        auto client=field<void*>(current,0xd0);
        auto server=field<void*>(field<void*>(client,0),0xa40);
        auto mon=field<Byte*>(server,132+4*(slot+(side ? 6 : 0)));
        Sample sample{sampleFrame,unsigned(slot),{}};
        for(int stat=0;stat<24;++stat) {
            int result=battlerValue(current,request|(stat<<16));
            sample.values[stat]=result<0 ? -1 : result&65535;
        }
        // BTL_POKEPARAM core: species, max HP, current HP, held item, level.
        for(int i=0;i<4;++i) sample.values[24+i]=word16(mon+12+2*i);
        sample.values[28]=mon[24];
        if(previous[side].frame && previous[side].slot==sample.slot &&
           !std::memcmp(sample.values,previous[side].values,sizeof(sample.values))) continue;
        unsigned index=producer.load();
        if(index-consumer.load()>=64) {missed.store(true);return;}
        previous[side]=samples[index%64]=sample;
        producer.store(index+1);
    }
}

void updateView(void *current) {
    sampleBattle(current);
    view = current;
    if (atStop(current)) return;
    HookContext::GetCurrent().OriginalFunction<void>(current);
    refreshDispatchedWeather(current);
}

// Inspect the game-owned buffer before using it as preview storage. Match
// command boundaries and the terminator before fingerprinting the whole file.
bool retailSlot(const Byte *data, unsigned capacity) {
    if (!data || !timeline(data, capacity, nullptr, false)) return false;
    unsigned hash = 2166136261u;
    for (unsigned i = 0; i < capacity; ++i) hash = (hash ^ data[i]) * 16777619u;
    return hash == (capacity == Capacity ? 0x4a08c51u : 0x2b2c6ddeu);
}

void restore(void *ui) {
    std::memcpy(&field<Byte>(view, 0x20a), savedSlots, sizeof(savedSlots));
    routine<void(*)(void*)>(0x78ad0)(ui);
    previewFile = nullptr;
    pausedAt.store(-1);
    phase.store(Idle);
}

#include "Model.inc"
#include "Motion.inc"
#include "CameraAngles.inc"
// Called by the game's normal action-selection poll on its main thread.
int poll(void *ui) {
    auto &context = HookContext::GetCurrent();
    if (!view || field<void*>(view, 0xd8) != ui)
        return context.OriginalFunction<int>(ui);
    auto state=phase.load();
    Angles::tick(field<void*>(view,0xb4),restartRequested.load()<0 &&
                 (state==Idle||state==ModelQueued||state==LoadingModel));
    if(phase.load()==Idle && restartRequested.load()<0) Motion::tick(); else Motion::stop();
    if (phase.load() == Idle) {
        readBadges(view);
        if(leavingConfig.exchange(-1)>=0) report.store("Escape did not finish. Battle setup cancelled");
        int config=restartRequested.exchange(-1);
        if(config>=0) {
            auto client=field<void*>(view,0xd0);
            auto main=client ? field<void*>(client,0) : nullptr;
            auto setup=main ? field<Byte*>(main,12) : nullptr;
            if(!setup || field<void*>(main,0xa3c)!=client || setup[0] || setup[1]>1 ||
               setup[104] || setup[105] || setup[814] || (field<unsigned>(setup,804)&0x1020c000u))
                report.store("Restart requires an ordinary local wild battle");
            else {
                int selected=context.OriginalFunction<int>(ui);
                if(selected) {report.store("Action already selected");return selected;}
                leavingConfig.store(config);hold.store(false);
                report.store("Leaving wild battle for new encounter");
                return 5; // Native Run selection consumed by CMD_UI_SelectAction_Wait.
            }
        }
        if(watchPair.load()>=0 && !watching) {
            sampleFrame=0;
            previous[0].frame=previous[1].frame=0;
            watching=true;
        } else if(watchPair.load()<0) watching=false;
        processRank(view);
        if(captureOpponent.exchange(false)) {
            auto client=field<void*>(view,0xd0);
            auto main=client ? field<void*>(client,0) : nullptr;
            report.store(Encounter::saveOpponent(main && field<void*>(main,0xa3c)==client ? field<void*>(main,12) : nullptr));
        }
    }
    if (lockMenuCamera.load()) {
        auto camera = field<void*>(view, 0xb4);
        if (camera && field<Byte>(camera, 0xbc)) field<Byte>(camera, 0xbd) = 1;
    }
    auto current = phase.load();
    if(current==LoadingModel) {finishModel();return 0;}
    if(current==ModelQueued) {
        int selected=hold.load()?0:context.OriginalFunction<int>(ui);
        if(selected) {Angles::restore(field<void*>(view,0xb4));phase.store(Idle);report.store("Action already selected");return selected;}
        beginModel();
        return 0;
    }
    if(current==StatusPlaying) {
        if(routine<bool(*)(void*,bool)>(0x79edc)(view,false)) {
            restore(ui);
            report.store("Status animation finished");
        }
        return 0;
    }
    if(current==StatusQueued) {
        int selected=context.OriginalFunction<int>(ui);
        if(selected) {Angles::restore(field<void*>(view,0xb4));phase.store(Idle);report.store("Action already selected");return selected;}
        auto camera=field<void*>(view,0xb4);
        if(!camera || field<int>(view,0x1e4)!=-1) return 0;
        if(field<Byte>(camera,0xbc)) {field<Byte>(camera,0xbd)=1;return 0;}
        int record=battlerValue(view,(statusSlot<<24)|(20<<16)|65535);
        auto client=field<void*>(view,0xd0);
        auto mon=record<0 ? nullptr : field<void*>(client,132+4*(statusSlot+(statusSlot>=6 ? 6 : 0)));
        unsigned pos=0;
        for(;mon && pos<6;++pos) {
            auto gauge=field<void*>(ui,0x548+4*pos);
            if(gauge && field<void*>(gauge,12)==mon && field<void*>(view,0xf0+4*pos)) break;
        }
        if(!mon || pos==6) {phase.store(Idle);report.store("Select a Pokemon on the battlefield");return 0;}
        unsigned sick=statusOverride ? statusOverride : record&65535;
        // Stock USUM sequence members: base 801 plus the BTLEFF status index.
        const unsigned members[]={0,847,843,846,845,844,844};
        if(!sick || sick>6) {phase.store(Idle);report.store("Healthy Pokemon: choose Burn or Poison to preview");return 0;}
        std::memcpy(savedSlots,&field<Byte>(view,0x20a),sizeof(savedSlots));
        Byte target=static_cast<Byte>(pos);
        Byte slots[]={target,target,target,255,255,255,255,255};
        std::memcpy(&field<Byte>(view,0x20a),slots,sizeof(slots));
        routine<void(*)(void*,int)>(0x7a140)(view,members[sick]);
        phase.store(StatusPlaying);
        report.store("Playing status animation");
        return 0;
    }
    if (current == Running) {
        if (atStop(view)) return 0;
        if (routine<bool(*)(void*,bool)>(0x79edc)(view, false)) {
            restore(ui);
            report.store(playbackResult);
        }
        return 0;
    }
    if (current != Queued && !hold.load()) {int action=context.OriginalFunction<int>(ui);if(action){Angles::restore(field<void*>(view,0xb4));Motion::stop();}return action;}
    int action = hold.load() ? 0 : context.OriginalFunction<int>(ui);
    if (action != 0) {
        // UI has already accepted an action; preserve its result for the caller.
        phase.store(Idle);
        report.store("Action already selected");
        return action;
    }
    if (current != Queued) return 0;
    auto camera = field<void*>(view, 0xb4);
    if (!camera || field<int>(view, 0x1e4) != -1) return 0;
    if (field<Byte>(camera, 0xbc)) {
        field<Byte>(camera, 0xbd) = 1;
        return 0;
    }
    Phase expected = Queued;
    if (!phase.compare_exchange_strong(expected, Starting)) return 0;
    using GetRule = int(*)(void*);
    auto getRule = field<GetRule>(field<void*>(view, 0), 0x90);
    auto nearModel = field<void*>(view, 0xf0);
    auto farModel = field<void*>(view, 0xf4);
    if (getRule(view) != 0 || !nearModel || !farModel || !field<unsigned>(nearModel, 0xbc) ||
        !field<unsigned>(farModel, 0xbc)) {
        phase.store(Idle);
        report.store("Preview needs both singles battlers");
        return 0;
    }
    hold.store(true);
    std::memcpy(savedSlots, &field<Byte>(view, 0x20a), sizeof(savedSlots));
    const Byte slots[] = {0,1,1,255,255,255,255,255};
    std::memcpy(&field<Byte>(view, 0x20a), slots, sizeof(slots));
    // Slot 999 supplies game-owned storage. Replace its contents before the
    // first resource-preload pass, while the sequence system is paused.
    routine<void(*)(void*,int)>(0x7a140)(view, length ? 999 : 33);
    auto sys = field<void*>(view, 0xb8);
    auto file = field<void*>(sys, 12);
    if (!file) {
        field<int>(view, 0x1e4) = -1;
        field<int>(view, 0x1e0) = 3;
        field<Byte>(view, 0x1e8) = 0;
        field<Byte>(sys, 16) = 0;
        restore(ui);
        report.store("Sequence allocation failed");
        return 0;
    }
    auto data = field<Byte*>(file, 0);
    unsigned capacity = length ? Capacity : 1464;
    auto source = length ? bytes : data;
    unsigned size = length ? length : capacity;
    weatherCursor = nullptr;
    playbackResult = "Preview finished";
    if ((length || fixedCamera) && !retailSlot(data,capacity)) {
        // Close via the same state machine using an empty valid timeline.
        // The already parsed header ensures this stock allocation has 16 bytes
        // of header and at least the 4-byte end marker.
        field<unsigned>(data,12) = 0;
        field<unsigned>(data,16) = UINT32_MAX;
        field<int>(file,16) = 0;
        playbackResult = "Retail sequence mismatch; preview skipped";
    } else if (length || fixedCamera) {
        unsigned packed = timeline(source, size, data, fixedCamera);
        weatherCursor = data + 16;
        sequenceEnd = data + packed;
        field<int>(file, 16) = word(data + 12);
    }
    field<int>(view, 0x1e4) = 33;
    previewFile = file;
    phase.store(Running);
    report.store("Playing");
    return 0;
}

bool signature(uintptr_t address, unsigned first, unsigned second) {
    return Process::CheckAddress(address, MEMPERM_EXECUTE) &&
           word(reinterpret_cast<void*>(address)) == first &&
           word(reinterpret_cast<void*>(address+4)) == second;
}
bool install(Hook &h, uintptr_t address, uintptr_t callback) {
    return h.InitializeForMitm(address, callback).Enable() == HookResult::Success;
}
// ServerFlow::scproc_NigeruCmdSub accepts separate flags for skipping the
// Speed roll and escaping through trapping effects. Let the engine finish
// the escape so its battle result, messages and field transition stay in sync.
bool resolveEscape(void* flow, void* battler, bool skipRoll, bool forceEscape) {
    if (leavingConfig.load() >= 0 && field<Byte>(battler,25) < 6) {
        skipRoll = true;
        forceEscape = true;
        report.store("Restart escape confirmed");
    }
    return HookContext::GetCurrent().OriginalFunction<bool>(flow,battler,skipRoll,forceEscape);
}
void attachBattle(uintptr_t address) {
    if (!signature(address+0x3c19c,0xe92d4070,0xe1a06001) ||
        !signature(address+0x797b8,0xe92d4070,0xe1a05000) ||
        !signature(address+0x19924,0xe92d47f0,0xe1a04000) ||
        !signature(address+0x19930,0xe1a08002,0xe5900004) ||
        !signature(address+0x19938,0xe1a05003,0xeb01e3da) ||
        !signature(address+0x3d418,0xe92d43f0,0xe1a04000) ||
        !signature(address+0xb455c,0xe92d4010,0xe5d0105c) ||
        !signature(address+0x7a140,0xe92d4010,0xe1a04000) ||
        !signature(address+0x79edc,0xe92d40f0,0xe1a04000) ||
        !signature(address+0x848e0,0xe92d41f0,0xe24dd010) ||
        !signature(address+0x84994,0xe92d4070,0xe5d00019) ||
        !signature(address+0x8e6a0,0xe92d41ff,0xe24dd008) ||
        !signature(address+0x8da18,0xe92d4070,0xe1a04000) ||
        !signature(address+0x908d0,0xe92d43f0,0xe1a06000) ||
        !signature(address+0x8e638,0xe92d4070,0xe24dd008) ||
        !signature(address+0x295c8,0xe92d41f0,0xe1a04001) ||
        !signature(address+0x29684,0xe5c50002,0xe5c4700c) ||
        !signature(address+0xf538,0xe5950a3c,0xe3a02000) ||
        !signature(address+0xf548,0xe5950a40,0xe3a02001) ||
        !signature(address+0x299f8,0xe3a01006,0xe5c011ea) ||
        !signature(address+0x629b0,0xe92d4010,0xe1a04000) ||
        !signature(address+0xb3a28,0xe5942428,0xe2846b01) ||
        !signature(address+0x78ad0,0xe92d4070,0xe1a05000)) {
        report.store("Battle signature mismatch");
        return;
    }
    base = address;
    if (!install(update,address+0x3d418,reinterpret_cast<uintptr_t>(updateView)) ||
        !install(pollAction,address+0xb455c,reinterpret_cast<uintptr_t>(poll)) ||
        !install(escapeCommand,address+0x19924,reinterpret_cast<uintptr_t>(resolveEscape))) {
        pollAction.Disable();
        update.Disable();
        base = 0;
        report.store("Battle hooks unavailable");
        return;
    }
    if(signature(GameBuild::at(battle_versions::loadBank),0xe92d4070,0xe24dd040))install(dataLoad,GameBuild::at(battle_versions::loadBank),reinterpret_cast<uintptr_t>(loadBank));
    modelAvailable.store(signature(address+0x55080,0xe92d4070,0xe1a05002) &&
        signature(address+0x71808,0xebfe3f88,0xe58d6010) &&
        modelParams.Initialize(address+0x71808,reinterpret_cast<uintptr_t>(visualCall))
            .SetFlags(USE_LR_TO_RETURN).Enable()==HookResult::Success);
    auto detected = BattleContent::detect([address](unsigned offset, unsigned first, unsigned second) {
        return signature(address + offset, first, second);
    });
    layout.store(detected);
    expanded.store(detected != BattleContent::Retail);
    attached.store(true);
    report.store(expanded.load() ? "Expansion battle ready" : "Ready at Fight menu");
}
void unloaded(void *manager, void *module) {
    Encounter::detachField(reinterpret_cast<uintptr_t>(module));
    if (base && reinterpret_cast<uintptr_t>(module) == base) {
        fieldConfig.store(leavingConfig.exchange(-1));restartRequested.store(-1);
        sheetRequest.store(-1); sheetReady.store(-1);
        captureOpponent.store(false);
        rankRequest.store(-1); rankReply.store(-1);
        Angles::owner=nullptr;Angles::selected.store(0);
        lockMenuCamera.store(false);
        watching=false;watchPair.store(-1);
        attached.store(false);
        badges.store(0);
        if(modelAvailable.exchange(false)) modelParams.Disable();
        dataLoad.Disable();
    escapeCommand.Disable();
        pollAction.Disable();
        update.Disable();
        base = 0;
        view = nullptr;
        Motion::forget();
        previewFile = nullptr;
        pausedAt.store(-1);
        hold.store(false);
        phase.store(Idle);
        report.store("Waiting for next battle");
    }
    HookContext::GetCurrent().OriginalFunction<void>(manager,module);
}
}

// Called from the plugin menu while the game is paused. Find the loaded
// Battle image by its CRO header and module name before installing any hooks.
static bool drawing=false;
void startIndicators() {
    if(!drawing) {OSD::Run(drawBadges);drawing=true;}
}
void stopIndicators() {
    if(drawing) {OSD::Stop(drawBadges);drawing=false;}
}
void indicators(bool enabled) {showBadges.store(enabled);badges.store(0);if(enabled) {startIndicators();initialize();} else stopIndicators();}
void initialize() {
    if (attached.load()) return;
    if (GameBuild::active == battle_versions::Unknown ||
        (!supported.load() && !signature(GameBuild::at(battle_versions::unload),0xe92d41f0,0xe1a06001))) {
        report.store("Unsupported battle executable");
        return;
    }
    if (!supported.load()) {
        if (!install(disposeModule,GameBuild::at(battle_versions::unload),reinterpret_cast<uintptr_t>(unloaded))) {
            report.store("Battle unload hook unavailable");
            return;
        }
        supported.store(true);
    }
    for (u32 address = 0x100000; address < 0x07000000;) {
        MemInfo info{};
        PageInfo page{};
        if (R_FAILED(svcQueryMemory(&info, &page, address))) break;
        const u32 next = info.base_addr + info.size;
        if (next <= address) break;
        if ((info.perm & (MEMPERM_READ | MEMPERM_EXECUTE)) == (MEMPERM_READ | MEMPERM_EXECUTE) && info.size >= 0x1000) {
            u32 magic, name, first, last;
            // The seven bytes of "Battle" including NUL can lie at an
            // unaligned address. Check both ends before comparing it.
            if (Process::Read32(info.base_addr+0x80,magic) && magic==0x44584946 &&
                Process::Read32(info.base_addr+0x84,name) && name<=UINT32_MAX-8 &&
                Process::CheckAddress(name,MEMPERM_READ) && Process::CheckAddress(name+7,MEMPERM_READ) &&
                !std::memcmp(reinterpret_cast<const void*>(name),"FieldRo",8))
                Encounter::attachField(info.base_addr);
            if (Process::Read32(info.base_addr+0x80, magic) && magic == 0x44584946 &&
                Process::Read32(info.base_addr+0x84, name) && name <= UINT32_MAX-7 &&
                Process::CheckAddress(name,MEMPERM_READ) &&
                Process::CheckAddress(name+6,MEMPERM_READ) &&
                std::memcmp(reinterpret_cast<const void*>(name),"Battle",7)==0 &&
                Process::Read32(info.base_addr+0x3d418,first) &&
                Process::Read32(info.base_addr+0xb455c,last) &&
                first==0xe92d43f0 && last==0xe92d4010) {
                attachBattle(info.base_addr);
                return;
            }
        }
        address = next;
    }
    report.store("Enter a singles battle and open the plugin menu");
}
void shutdown() {
    if (!supported.load()) return;
    if(modelAvailable.exchange(false)) modelParams.Disable();
        dataLoad.Disable();
    escapeCommand.Disable();
    pollAction.Disable();
    update.Disable();
    disposeModule.Disable();
}
bool queue(const Byte *sequence, unsigned size, bool fixed, int target) {
    if (!attached.load() || (size && (!sequence || !timeline(sequence,size,nullptr,false)))) return false;
    Phase expected = Idle;
    if (!phase.compare_exchange_strong(expected,Writing)) return false;
    if (size) std::memcpy(bytes, sequence, size);
    stopAfter.store(target);
    pausedAt.store(-1);
    fixedCamera = fixed;
    length = size;
    report.store("Waiting for idle action menu");
    expected = Writing;
    return phase.compare_exchange_strong(expected, Queued);
}
const char *motion(unsigned cmd){
    if(!cmd)return nullptr;
    unsigned op=cmd&15;
    if(cmd!=1 && (op<2||op>6||cmd>>10>(op==6?4095u:400u)))return "Motion invalid command";
    if(!attached.load()||phase.load()!=Idle||!Motion::heartbeat.load()||unsigned(osGetTime())-Motion::heartbeat.load()>500)return "Motion unavailable outside Fight menu";
    if(!modelAvailable.load()||!signature(GameBuild::at(battle_versions::motion),0xe92d41f0,0xe2805a01)||
       !signature(GameBuild::at(battle_versions::tracks),0xe92d47f0,0xe1a05000)||!signature(GameBuild::at(battle_versions::speed),0xe52de004,0xe1a03002))
        return "Motion unavailable on this build";
    report.store("Motion queued");
    Motion::request.store(cmd);return "Motion queued";
}
unsigned motionState(){return Motion::snapshot.load();}
int pausedFrame() { return pausedAt.load(); }
bool setStop(int frame) {
    if (phase.load() != Running) return false;
    stopAfter.store(frame);
    return true;
}
bool requestOpponent() {
    if(!attached.load() || phase.load()!=Idle) return false;
    captureOpponent.store(true);
    return true;
}
void cancelRestart() {
    restartRequested.store(-1);leavingConfig.store(-1);fieldConfig.store(-1);
}
void locateBattleOrField() {
    if(attached.load()) return;
    bool paused=Process::IsPaused();
    if(!paused) Process::Pause();
    initialize();
    if(!paused) Process::Play();
}
bool newEncounter(unsigned config) {
    locateBattleOrField();
    if(config>13 || (config&7)>5 || phase.load()!=Idle) return false;
    if(attached.load()) restartRequested.store(config);
    else if(Encounter::fieldAttached()) Encounter::startConfigured(config);
    else return false;
    return true;
}
void continueRestart() {
    static unsigned waits=0;
    if(fieldConfig.load()<0) {waits=0;return;}
    if(++waits>300) {cancelRestart();report.store("Field did not become ready");return;}
    if(waits%10!=1 || Process::IsPaused()) return;
    Process::Pause();
    initialize();
    if(Encounter::fieldAttached()) {
        int config=fieldConfig.exchange(-1);
        if(config>=0) Encounter::startConfigured(config);
    }
    Process::Play();
}
bool playStatus(unsigned payload) {
    locateBattleOrField();
    unsigned slot=payload>>8, effect=payload&255;
    if(!attached.load() || slot>=12 || (effect && effect!=4 && effect!=5)) return false;
    Phase expected=Idle;
    if(!phase.compare_exchange_strong(expected,Writing)) return false;
    statusSlot=slot;statusOverride=effect;
    expected=Writing;
    return phase.compare_exchange_strong(expected,StatusQueued);
}
bool watch(int pair) {
    if(pair<0) {watchPair.store(-1);return true;}
    locateBattleOrField();
    if(!attached.load() || pair>=36) return false;
    watchPair.store(pair);
    return true;
}
bool nextSample(std::string& line) {
    if(missed.exchange(false)) {line="TRACE GAP";return true;}
    unsigned index=consumer.load();
    if(index==producer.load()) return false;
    auto sample=samples[index%64];
    consumer.store(index+1);
    line=Utils::Format("TRACE %u %u",sample.frame,sample.slot);
    for(int value:sample.values) line+=Utils::Format(" %d",value);
    return true;
}
bool requestModel(unsigned value) {
    unsigned side=(value&0x10000u)?0:1; value&=~0x10000u;
    locateBattleOrField();
    unsigned id=value&2047;
    if(!attached.load() || !modelAvailable.load() || (value &&
        (expanded.load() ? id>=sizeof(allForms) || (value>>11)>=(id==215?3:allForms[id])
                         : id>=sizeof(stockForms) || (value>>11)>=stockForms[id]))) return false;
    Phase expected=Idle;
    if(!phase.compare_exchange_strong(expected,Writing)) return false;
    visualSide=side;appearance=value;
    report.store(side?"Waiting for opponent model":"Waiting for player model");
    expected=Writing;
    return phase.compare_exchange_strong(expected,ModelQueued);
}
bool requestSheet(unsigned slot) {
    locateBattleOrField();
    if(slot>=12 || !attached.load() || phase.load()!=Idle) return false;
    sheetRequest.store(slot); return true;
}
bool takeSheet(std::string &out) {
    int slot=sheetReady.load();
    if(slot<0) return false;
    out=Utils::Format("SHEET %d",slot);
    for(int i=0;i<24;++i) out+=Utils::Format(" %d",sheetValues[i]);
    sheetReady.store(-1); return true;
}
bool requestStat(unsigned payload) {
    unsigned stat = (payload >> 16) & 255, value = payload & 65535;
    if (!attached.load() || phase.load() != Idle || (payload >> 24) >= 12 || stat > 23) return false;
    if (value != 65535) {
        if (stat < 7 && value > 12) return false;
        if (stat >= 7 && stat < 12 && (!value || value>999)) return false;
        if (stat >= 12 && stat < 16 && !BattleContent::move(layout.load(), value)) return false;
        if (stat == 23 && !BattleContent::ability(layout.load(), value)) return false;
        if ((stat == 21 || stat == 22) && value > 4) return false;
        if (stat == 20 && value > 6) return false;
        if (stat >= 16 && stat < 20 && value > 64) return false;
    }
    int empty = -1;
    return rankRequest.compare_exchange_strong(empty, static_cast<int>(payload));
}
int takeRankReply() { return rankReply.exchange(-1); }
bool setAngle(unsigned v){
    unsigned index=v&15, distance=(v>>4)&2047;
    if(!attached.load()||!index||distance<150||distance>1800||(v>>15)>500)return false;
    lockMenuCamera.store(true);
    Angles::selected.store(v);
    return true;
}
bool setMenuCamera(bool lock) {
    if (!attached.load()) return false;
    Angles::selected.store(0);
    lockMenuCamera.store(lock);
    return true;
}
void release() {
    Angles::selected.store(0);
    Motion::request.store(1);
    sheetRequest.store(-1); sheetReady.store(-1);
        captureOpponent.store(false);
        rankRequest.store(-1); rankReply.store(-1);
    lockMenuCamera.store(false);
    stopAfter.store(-1);
    Phase expected = Queued;
    phase.compare_exchange_strong(expected,Idle);
    expected=ModelQueued;
    phase.compare_exchange_strong(expected,Idle);
    expected=StatusQueued;
    phase.compare_exchange_strong(expected,Idle);
    hold.store(false);
    if (phase.load() == Idle && attached.load()) report.store("Battle resumed");
}
const char *contentLimits() {
    return BattleContent::limits(attached.load() ? layout.load() : BattleContent::None);
}
const char *status() {return report.load();}
}
