#pragma once
#include <string>
#include "Sequence.hpp"
namespace Preview {
void initialize();
void startIndicators();
void stopIndicators();
void indicators(bool enabled);
void shutdown();
bool queue(const uint8_t *sequence, unsigned length, bool fixed, int stopAfter = -1);
const char *motion(unsigned cmd);
unsigned motionState();
int pausedFrame();
bool setStop(int frame);
bool requestOpponent();
bool newEncounter(unsigned config);
void continueRestart();
void cancelRestart();
bool playStatus(unsigned payload);
bool watch(int pair);
bool nextSample(std::string& line);
bool requestModel(unsigned value);
bool requestSheet(unsigned slot);
bool takeSheet(std::string &out);
bool requestStat(unsigned payload);
int takeRankReply();
bool setAngle(unsigned v);
bool setMenuCamera(bool lock);
void release();
const char *status();
const char *contentLimits();
}
