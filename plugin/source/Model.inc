#include "OpponentForms.inc"
Hook modelParams;
std::atomic<bool> modelAvailable{false};
unsigned appearance,visualSide=1;
bool applied;
unsigned modelWaitFrames=0;
#include "ModelQueue.inc"
#include "SwapHeap.inc"
extern "C" void fillVisual(Byte *param,void *pokemon,void *model) {
    routine<void(*)(Byte*,void*)>(0x1630)(param,pokemon);
    if(phase.load()!=LoadingModel || !view || field<void*>(view,0xf0+4*visualSide)!=model) return;
    if(appearance) {
        unsigned id=appearance&2047;
        field<uint16_t>(param,0)=id;
        param[2]=appearance>>11;
        param[3]=sexRatio[id]==255 ? 2 : sexRatio[id]==254 ? 1 : 0;
        param[4]=param[5]=0;
    }
    chooseHeap();
    applied=true;
}
// r4 is the model at the GetSimpleParam call in StartLoad_Battle.
__attribute__((naked)) void visualCall() {
    asm volatile("mov r2,r4\n b fillVisual");
}
void beginModel() {
    auto client=field<void*>(view,0xd0);
    auto main=client ? field<void*>(client,0) : nullptr;
    auto setup=main ? field<Byte*>(main,12) : nullptr;
    auto model=field<void*>(view,0xf0+4*visualSide);
    auto tasks=field<void*>(view,0xe8);
    if(!setup || field<void*>(main,0xa3c)!=client || setup[0] || setup[1] ||
       setup[104] || setup[105] || setup[814] || (field<unsigned>(setup,804)&0x1020c000u) ||
       !tasks || !model || !field<unsigned>(model,0xbc) || field<Byte>(view,0x229) ||
       field<int>(view,0x1e4)!=-1) {
        report.store("Use the idle Fight menu in a wild single battle");
        phase.store(Idle);
        return;
    }
    applied=false;
    modelWaitFrames=0;
    phase.store(LoadingModel);
    // The second argument (temporary heap) is unused here.
    routine<void(*)(void*,void*,void*,int)>(0x55080)(tasks,nullptr,view,visualSide);
}
void finishModel() {
    if(field<Byte>(view,0x229)) {
        if(++modelWaitFrames==150) report.store(applied ? "Model stalled loading replacement. Restart test battle if it persists" : "Model stalled releasing previous model. Restart test battle if it persists");
        return;
    }
    auto model=field<void*>(view,0xf0+4*visualSide);
    auto show=field<void(*)(void*,bool)>(field<void*>(model,0),0x88);
    show(model,true);
    report.store(!applied ? "Model override missed" : appearance ? (visualSide?"Opponent model ready":"Player model ready") : "Original model restored");
    phase.store(Idle);
}
