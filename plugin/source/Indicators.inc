// Only the game thread touches Battle.cro. Publish four packed 3-bit
// snapshots to the draw callback, indexed by active side and party order.
std::atomic<unsigned> badges{0}, badgeTick{0};
std::atomic<bool> showBadges{true};
void readBadges(void *current) {
    if (!expanded.load() || !showBadges.load()) return;
    const unsigned now=osGetTime();
    if(now-badgeTick.load()<125) return;
    badgeTick.store(now);
    unsigned result=0;
    auto client=field<void*>(current,0xd0);
    auto main=client ? field<void*>(client,0) : nullptr;
    auto setup=main ? field<Byte*>(main,12) : nullptr;
    auto server=main ? field<void*>(main,0xa40) : nullptr;
    if (!setup || setup[0] || setup[1]>1 || !server || field<void*>(server,0)!=main ||
        field<void*>(main,0xa3c)!=client || field<Byte>(server,324)!=1) {
        badges.store(0);return;
    }
    // Same singleton and intrusive list used by the expansion's Gas handler.
    auto sys=*reinterpret_cast<void**>(base+0xe047c);
    auto node=sys ? field<void*>(sys,4) : nullptr;
    unsigned flags[18]={};
    for (unsigned count=0;node && count<256;++count,node=field<void*>(node,4)) {
        if (field<Byte>(node,16)!=0) continue;
        const unsigned move=field<uint16_t>(node,56);
        if(move==0xf360) {
            unsigned target=field<Byte>(node,58);
            if(target<18) flags[target]|=4;
        } else if(move==903 && field<unsigned>(node,32)) {
            unsigned target=field<unsigned>(node,28), turns=field<unsigned>(node,36);
            if(target<18 && turns>=1 && turns<=3) flags[target]|=turns;
        }
    }
    for(unsigned side=0;side<2;++side) {
        auto party=static_cast<Byte*>(server)+4+28*side;
        for(unsigned pos=0;pos<=setup[1] && pos<party[24];++pos) {
            auto mon=field<Byte*>(party,4*pos);
            if(mon && mon[25]<18 && word16(mon+16))
                result|=flags[mon[25]]<<(3*(side*2+pos));
        }
    }
    badges.store(result);
}
bool drawBadges(const Screen &screen) {
    if(screen.IsTop || !showBadges.load() || unsigned(osGetTime())-badgeTick.load()>600) return true;
    unsigned bits=badges.load();
    for(unsigned i=0;bits && i<4;++i,bits>>=3) {
        unsigned mask=bits&7;
        if(!mask) continue;
        const unsigned x=i<2 ? 3 : 161, y=3+16*(i%2);
        Color bg(20,29,44);
        std::string line=i<2 ? "You " : "Foe ";
        line+=char('1'+i%2);
        if(mask&4) line+="  Salt";
        if(mask&3) {line+="  Syrup ";line+=char('0'+(mask&3));}
        screen.DrawRect(x,y,156,15,bg);
        screen.DrawRect(x,y,3,15,i<2?Color(86,215,218):Color(255,169,95));
        screen.Draw(line,x+7,y+2,Color::White,bg);
    }
    return true;
}
