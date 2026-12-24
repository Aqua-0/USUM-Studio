#pragma once
namespace BattleContent {
enum Layout { None, Retail, Expansion, SpecialOrder };

template<class Match>
Layout detect(Match match) {
    if (!match(0x93640,0x0a000001,0xe3550fe6) ||
        !match(0x23f64,0xea03ac35,0xe320f000)) return Retail;
    return match(0x110504,0xe3500053,0x83a00000) &&
           match(0x110540,0x000bbf87,0xe1a00005) ? SpecialOrder : Expansion;
}

inline bool move(Layout game, unsigned value) {
    if (game == None || !value) return false;
    return value <= 728 || (game != Retail && (value == 742 ||
           (value >= 744 && value <= 756) || (value >= 775 && value <= 920)));
}
inline bool ability(Layout game, unsigned value) {
    if (game == None || !value) return false;
    return value <= 233 || (game != Retail && (value <= 300 ||
           (value >= 305 && value <= 316) || value == 319 ||
           (value == 317 && game == SpecialOrder)));
}
inline const char *limits(Layout game) {
    if (game == None) return "CONTENT 0 0 0";
    if (game == Retail) return "CONTENT 807 728 233";
    return "CONTENT 1025 920 319";
}
}
