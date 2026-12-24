// Only apply poses during action selection.
// Capture the native pose once, never a previously applied inspection pose.
namespace Angles {
std::atomic<unsigned> selected{0};
void *owner=nullptr;
struct Pose {float eye[3],target[3],offset[3],fov;};
static_assert(sizeof(Pose)==40,"camera layout");
Pose saved;
void restore(void *cam){
    if(owner && owner==cam){
        std::memcpy(&field<float>(cam,0x3c),&saved,sizeof(saved));
        field<Byte>(cam,0x38)=1;
    }
    owner=nullptr;
}
void tick(void *cam,bool active){
    unsigned v=selected.load();
    if(!cam||!v||!active){restore(cam);return;}
    if(field<Byte>(cam,0xbc)||field<Byte>(cam,0x70))return;
    if(owner!=cam){
        std::memcpy(&saved,&field<float>(cam,0x3c),sizeof(saved));
        owner=cam;
    }
    static const float dirs[][3]={
        {0,0,1},{-.7071f,.12f,.7071f},{.7071f,.12f,.7071f},
        {-1,.08f,0},{1,.08f,0},{0,.08f,-1},{0,.84f,.54f},
        // Stadium views orbit the midpoint of the battle.
        {-.56f,.22f,.80f},{.56f,.22f,.80f},
        {-.56f,.22f,-.80f},{.56f,.22f,-.80f},
        {-1,.10f,0},{1,.10f,0},{-.80f,.60f,0},{-.22f,.975f,0}
    };
    auto &dir=dirs[(v&15)-1];
    float dist=(v>>4)&2047;
    float y=int(v>>15)-100;
    float z=(v&15)>=8 ? 0.f : -225.f;
    Pose pose={{dir[0]*dist,y+dir[1]*dist,z+dir[2]*dist},{0,y,z},{0,0,0},32};
    std::memcpy(&field<float>(cam,0x3c),&pose,sizeof(pose));
    field<Byte>(cam,0x38)=1;
}
}
