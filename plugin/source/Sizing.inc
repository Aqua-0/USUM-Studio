// Edit temporary transform inputs only, never keep a game pointer.
namespace Fit {
Hook hook,viewerHook;
bool enabled=false;
constexpr unsigned capacity=4096;
struct Entry { u32 key; int scale,x,y,z; };
static_assert(sizeof(Entry)==20,"wire layout");
Entry saved[capacity],draft,source;
constexpr unsigned framing=9; // shared PC and Summary, thousandths of A094 units
unsigned count=0;
std::atomic<unsigned> active{0},seen[6],stamp[6],updated{0};
std::atomic_flag busy=ATOMIC_FLAG_INIT;
unsigned scene=0;
std::string path;
bool valid(const Entry &v){
    if((v.key>>16)==framing)return (v.key&2047)>0 && (v.key&2047)<=1025 &&
        v.scale>=10 && v.scale<=10000 && v.x>=-5000 && v.x<=5000 &&
        v.y>=-360000 && v.y<=360000 && v.z>=-360000 && v.z<=360000;
    return v.key>>16>=1 && v.key>>16<=8 && (v.key&2047)>0 && (v.key&2047)<=1025 &&
        v.scale>=100 && v.scale<=3000 && v.x>=-5000 && v.x<=5000 &&
        v.y>=-5000 && v.y<=5000 && v.z>=-5000 && v.z<=5000;
}
unsigned detect(){
    unsigned best=0;
    const char* names[]={"","Battle","Status","Box","Zukan","Kawaigari","FinderStudioViewer","Resort","DendouDemo"};
    for(u32 a=0x600000;a<0x7000000;){
        MemInfo m{};PageInfo pg{};
        if(R_FAILED(svcQueryMemory(&m,&pg,a)) || m.base_addr+m.size<=a)break;
        a=m.base_addr+m.size;
        u32 magic,name;
        if((m.perm&5)!=5 || m.size<4096 || !Process::Read32(m.base_addr+128,magic) ||
           magic!=0x44584946 || !Process::Read32(m.base_addr+132,name) || name>=0x7000000 ||
           !Process::CheckAddress(name,MEMPERM_READ)||!Process::CheckAddress(name+19,MEMPERM_READ))continue;
        for(unsigned i=1;i<=8;i++)if(!std::strcmp((char*)name,names[i]) && (!best || i<best))best=i;
    }
    return best;
}
unsigned find(unsigned key){
    for(unsigned i=0;i<count;i++)if(saved[i].key==key)return i;
    return count;
}
u64 scanAt=0;
unsigned cursor=0;
void update(u8 *p){
    auto &ctx=HookContext::GetCurrent();
    const unsigned id=*reinterpret_cast<u16*>(p+0x122c)|(unsigned(p[0x122e])<<11);
    u64 now=osGetTime();
    if(now>=scanAt){
        unsigned next=detect();scanAt=now+500;
        if(scene!=next){scene=next;for(auto &slot:seen)slot.store(0);cursor=0;}
    }
    const bool frame=scene==2||scene==3;
    unsigned key=((frame?framing:scene)<<16)|id;
    bool found=false;
    for(unsigned i=0;i<6;i++)if(seen[i]==key){stamp[i]=u32(now);found=true;}
    if(!found){
        unsigned i=cursor++%6;
        stamp[i]=u32(now);seen[i]=key;
    }
    updated.store(u32(now));
    active.store(key);
    if(frame){ctx.OriginalFunction<void>(p);return;}
    Entry v{key,1000,0,0,0};
    if(scene && !busy.test_and_set()){
        unsigned i=find(key);
        if(draft.key==key)v=draft;
        else if(i<count)v=saved[i];
        busy.clear();
    }
    if(v.scale==1000 && !v.x && !v.y && !v.z){
        ctx.OriginalFunction<void>(p);return;
    }
    float *s=reinterpret_cast<float*>(p+0x1b84),*pos=reinterpret_cast<float*>(p+0x1b94);
    float scale[3],xyz[3];
    for(int i=0;i<3;i++){scale[i]=s[i];xyz[i]=pos[i];s[i]*=v.scale*.001f;}
    pos[0]+=v.x*.1f;pos[1]+=v.y*.1f;pos[2]+=v.z*.1f;
    p[0x1b80]=1;
    ctx.OriginalFunction<void>(p);
    for(int i=0;i<3;i++){s[i]=scale[i];pos[i]=xyz[i];}
    p[0x1b80]=1; // rebuild from untouched native values on reset

}
// CModelViewerInFrame::Update uses these cached settings before computing
// the bounding frame. Leave the model, original cache and archive untouched.
void viewer(u8 *view,void *camera,void *data){
    auto &ctx=HookContext::GetCurrent();
    auto model=*reinterpret_cast<u8**>(view+0x1c);
    Entry v{};
    float *frame=reinterpret_cast<float*>(view+0x14);
    float *angle=reinterpret_cast<float*>(view+0x20);
    constexpr float rad=0.017453292519943295f;
    if(model && (scene==2||scene==3) && !busy.test_and_set()){
        unsigned key=(framing<<16)|*reinterpret_cast<u16*>(model+0x122c)|(unsigned(model[0x122e])<<11);
        auto units=[](float f){return int(f*1000.f+(f<0?-.5f:.5f));};
        source={key,units(frame[0]),units(frame[1]),units(angle[0]/rad),units(angle[1]/rad)};
        unsigned i=find(key);
        if(draft.key==key)v=draft;
        else if(i<count)v=saved[i];
        busy.clear();
    }
    if(!v.key){ctx.OriginalFunction<void>(view,camera,data);return;}
    float a=frame[0],b=frame[1],c=angle[0],d=angle[1];
    frame[0]=v.scale/1000.f;frame[1]=v.x/1000.f;
    angle[0]=(v.y/1000.f)*rad;angle[1]=(v.z/1000.f)*rad;
    ctx.OriginalFunction<void>(view,camera,data);
    frame[0]=a;frame[1]=b;angle[0]=c;angle[1]=d;
}
bool start(){
    if(enabled)return true;
    u32 a,b;
    if(GameBuild::active==battle_versions::Unknown ||
       !Process::Read32(GameBuild::at(battle_versions::update),a)||!Process::Read32(GameBuild::at(battle_versions::update)+4,b)||a!=0xe92d47f0||b!=0xe1a05000)return false;
    if(!Process::Read32(GameBuild::at(battle_versions::viewer),a)||!Process::Read32(GameBuild::at(battle_versions::viewer)+4,b)||a!=0xe92d40f0||b!=0xe1a04000)return false;
    if(viewerHook.InitializeForMitm(GameBuild::at(battle_versions::viewer),(uintptr_t)viewer).Enable()!=HookResult::Success)return false;
    enabled=hook.InitializeForMitm(GameBuild::at(battle_versions::update),(uintptr_t)update).Enable()==HookResult::Success;
    if(!enabled)viewerHook.Disable();
    return enabled;
}
void load(){
    File f;
    if(File::Open(f,path,File::READ)!=File::SUCCESS)return;
    auto n=f.GetSize(); if(!n||n>sizeof(saved)||n%sizeof(Entry)||f.Read(saved,n)!=File::SUCCESS)return;
    for(unsigned i=0;i<n/sizeof(Entry);i++)if(!valid(saved[i]))return;
    count=n/sizeof(Entry);start();
}
bool store(){
    File f;auto tmp=path+".tmp",bak=path+".bak";
    if(File::Open(f,tmp,File::WRITE|File::CREATE|File::TRUNCATE)!=File::SUCCESS)return false;
    if((count&&f.Write(saved,sizeof(Entry)*count)!=File::SUCCESS)||f.Flush()!=File::SUCCESS)return false;
    f.Close();
    if(File::Exists(path)==1){
        File::Remove(bak);
        if(File::Rename(path,bak)!=File::SUCCESS)return false;
    }
    if(File::Rename(tmp,path)==File::SUCCESS)return true;
    File::Rename(bak,path);return false;
}
void clear(){while(busy.test_and_set())svcSleepThread(10000);draft.key=0;busy.clear();}
std::string command(const u8 *data,unsigned len){
    if(!start())return "FIT! Sizing hooks unavailable for this game build";
    if(len!=24)return "FIT! Invalid packet";
    u32 op=Preview::word(data);
    Entry v;std::memcpy(&v,data+4,sizeof(v));
    unsigned last=active.load();
    if(!last || !(last>>16) || u32(osGetTime())-updated.load()>1200)return Utils::Format("FIT! Waiting for supported screen (%u)",last);
    if(!v.key)v.key=last;
    auto recent=[](int i){return seen[i].load()!=0 && u32(osGetTime())-stamp[i].load()<550;};
    bool visible=false;
    for(int i=0;i<6;i++)if(recent(i)&&seen[i]==v.key)visible=true;
    if(!visible)return "FIT! Model changed. Read the current screen again.";
    bool frame=(last>>16)==framing;
    if(((op==1||op==2)&&!valid(v))||op>4||v.key>>16!=last>>16||(frame&&v.key!=last))return "FIT! Read the current scene again";
    while(busy.test_and_set())svcSleepThread(10000);
    unsigned i=find(v.key);
    if(frame && (source.key!=v.key||!valid(source))){busy.clear();return "FIT! Waiting for PC or Summary camera";}
    Entry base=frame?source:Entry{v.key,1000,0,0,0};
    Entry old=i<count?saved[i]:base;
    if(op==0||op==3)v=(op==0&&frame&&draft.key==v.key)?draft:old;
    if(op==4)v=base;
    if(op==2 && i==capacity){busy.clear();return "FIT! Preset limit reached";}
    unsigned before=count;
    if(op==2){saved[i]=v;if(i==count)count++;}
    draft=v;
    busy.clear();
    if(op==2&&!store()){
        while(busy.test_and_set())svcSleepThread(10000);
        saved[i]=old;count=before;busy.clear();
        return "FIT! SD write failed";
    }
    std::string result=Utils::Format("FIT %u %u %d %d %d %d",op,v.key,v.scale,v.x,v.y,v.z);
    for(int j=0;j<6;j++)if(!frame&&recent(j))result+=Utils::Format(" %u",seen[j].load());
    return result;
}
}
