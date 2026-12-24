// Only the game's action-selection thread touches model pointers.
namespace Motion {
std::atomic<unsigned> request{0},heartbeat{0},snapshot{0};
void *owner=nullptr;
int slot=-1;
float savedSpeed=1;
bool savedLoop=false;
using Set=void(*)(void*,float,unsigned,unsigned);
void set(void *p,unsigned method,float value){
    field<Set>(field<void*>(p,0),method)(p,value,0,31);
}
void change(void *p,int index,bool loop){
    reinterpret_cast<void(*)(void*,int,bool)>(GameBuild::at(battle_versions::motion))(p,index,true);
    field<Byte>(p,0x12b5)=loop;
    field<void(*)(void*,int,unsigned,unsigned)>(field<void*>(p,0),0x40)(p,loop,0,31);
}
void forget(){
    owner=nullptr; slot=-1;snapshot.store(0);request.store(0);heartbeat.store(0);
}
void stop(){
    if(owner && view){
        auto obj=field<void*>(view,0xf4);
        if(obj && field<void*>(obj,0xa0)==owner){
            change(owner,0,savedLoop);
            set(owner,0x48,savedSpeed);
        }
    }
    forget();
}
void tick(){
    heartbeat.store(unsigned(osGetTime()));
    unsigned cmd=request.exchange(0);
    if(!cmd && !owner)return;
    if(cmd==1){stop();return;}
    auto obj=field<void*>(view,0xf4);
    auto p=obj?field<void*>(obj,0xa0):nullptr;
    auto client=field<void*>(view,0xd0);
    auto main=client?field<void*>(client,0):nullptr;
    auto setup=main?field<Byte*>(main,12):nullptr;
    if(!setup||field<void*>(main,0xa3c)!=client||setup[0]||setup[1]||setup[104]||setup[105]||setup[814]||
       (field<unsigned>(setup,804)&0x1020c000u)||!p||field<Byte>(view,0x229)||field<int>(view,0x1e4)!=-1||
       field<int>(p,0x12ac)!=18||!field<void*>(p,0x12b0)||!field<void*>(p,0x20)){
        stop();report.store("Motion requires a ready wild single opponent");return;
    }
    if(owner && owner!=p){forget();return;}
    int index=(cmd>>4)&31;
    int op=cmd&15;
    if(op==2){
        auto bank=field<void**>(p,0x12b0);
        if(index>=18||!bank[index]||!bank[0]){report.store("Motion slot unavailable on this model");return;}
        if(!owner){
            savedSpeed=reinterpret_cast<float(*)(void*,unsigned,unsigned)>(GameBuild::at(battle_versions::speed))(p,0,31);
            savedLoop=field<Byte>(p,0x12b5);
        }
        owner=p;slot=index;
        change(p,slot,true);
        set(p,0x44,0);
    }
    if(!owner){report.store("Motion requires Play first");return;}
    if(field<int>(p,0x12b8)!=slot){stop();report.store("Motion ended by game");return;}
    // AnimationController::GetAnimationSlotList, slot zero, joint track.
    void *tracks[5]={};
    reinterpret_cast<void(*)(void**,void*,int)>(GameBuild::at(battle_versions::tracks))(tracks,field<void*>(p,0x20),0);
    auto joint=tracks[0];
    float end=joint?field<float>(joint,0x1c):0;
    if(!(end>=1 && end<=4095)){stop();report.store("Motion has no playable joint track");return;}
    float frame=field<float>(joint,8);
    static bool repeat;
    static float speed;
    if(op==2||op==3){repeat=cmd&512;speed=float((cmd>>10)&511)/100;}
    if(op>=4){
        speed=0;
        frame=op==4?frame-1:op==5?frame+1:float(cmd>>10);
        frame=frame<0?0:frame>end?end:frame;
        set(p,0x44,frame);
    }
    if(!repeat && frame+speed>=end && speed>0){speed=0;frame=end;set(p,0x44,end);}
    set(p,0x48,speed);
    snapshot.store((unsigned(slot+1)<<25)|(speed>0?1u<<24:0)|(unsigned(end)<<12)|unsigned(frame));
}
}
