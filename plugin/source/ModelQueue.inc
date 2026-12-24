// The model loader copies its heap into each async request.
// The lower handle allocates from the opposite end of the same heap.
// Restore the owner immediately so ordinary model allocations stay unchanged.
Hook dataLoad;
// Keep the model,
// skeleton and runtime allocations on their native heap. In a wild single,
// place only this preview's textures at the far end of an idle model heap.
// PokeModel::Delete frees the buffer by pointer with the other banks.
void *textureHeap(void *owner){
    auto sys=field<void*>(view,0xc0);
    if(!sys)return owner;
    auto heaps=field<void**>(sys,0x5c);
    auto used=field<Byte*>(sys,0x64);
    int n=field<int>(sys,0x10);
    if(!heaps||!used||n<3||n>6)return owner;
    unsigned largest=0x150000;
    void *best=owner;
    for(int i=n-1;i>=0;--i){
        if(used[i]||!heaps[i]||heaps[i]==owner)continue;
        auto h=heaps[i];
        unsigned bytes=field<unsigned(*)(void*)>(field<void*>(h,0),0x2c)(h);
        if(bytes>largest){best=h;largest=bytes;}
    }
    return best;
}
void loadBank(void *p,void **out,int member){
    auto &ctx=HookContext::GetCurrent();
    auto &heap=field<void*>(p,0x121c);
    void *original=heap;
    if(phase.load()==LoadingModel && applied && original &&
       field<uint16_t>(p,0x122c)==(appearance&2047)){
        auto src=original;
        if(view && appearance && field<Byte>(p,0x122e)==(appearance>>11) &&
           out==reinterpret_cast<void**>(static_cast<Byte*>(p)+0x1240)){
            src=textureHeap(original);
        }
        auto lower=field<void*(*)(void*)>(field<void*>(src,0),0x34)(src);
        if(lower)heap=lower;
    }
    ctx.OriginalFunction<void>(p,out,member);
    heap=original;
}
