// Rotate only unused same-sized PokeModelSystem slots, keeping each VRAM
// reservation paired with its heap. Never touch slots occupied by battlers.
unsigned turnHeap=0;
unsigned heapSpace(void *heap){
    return field<unsigned(*)(void*)>(field<void*>(heap,0),0x2c)(heap);
}
void chooseHeap(){
    auto sys=field<void*>(view,0xc0);
    if(!sys)return;
    int n=field<int>(sys,0x10);
    auto heaps=field<void**>(sys,0x5c);
    auto vram=field<void**>(sys,0x60);
    auto used=field<Byte*>(sys,0x64);
    if(n<2||n>6||!heaps||!used||!vram)return;
    int first=-1,best=-1;
    unsigned space=0;
    for(int i=0;i<n;i++){
        if(!used[i] && first<0)first=i;
        int j=(i+turnHeap)%n;
        if(used[j]||!heaps[j])continue;
        unsigned bytes=heapSpace(heaps[j]);
        if(bytes>space){best=j;space=bytes;}
    }
    if(first<0||best<0)return;
    turnHeap=1;
    std::swap(heaps[first],heaps[best]);
    std::swap(vram[first],vram[best]);
}
