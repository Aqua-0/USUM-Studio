#pragma once
namespace Encounter {
bool fieldAttached();
void startConfigured(int config);
void attachField(unsigned address);
void detachField(unsigned address);
const char* startWild();
const char* saveOpponent(void* setup);
const char* startRematch();
const char* arm();
const char* armWeather(unsigned weather);
void cancel();
const char* result();
void shutdown();
}
