#pragma once
#include <cstdint>
#include <cassert>
#include "types.h"
uint32_t stateBits=0, chosen=11;
int car=1, calls=0, language=12;
bool powerOn=true, changing=false, hasRadio=true, havePlayer=true;
namespace PLAYER { Entity PLAYER_PED_ID(){return {havePlayer?1u:0u,0};} }
namespace PED { BOOL IS_PED_IN_ANY_VEHICLE(Entity,BOOL,BOOL,BOOL){return car!=0;} Entity GET_VEHICLE_PED_IS_USING(Entity,BOOL){return {uint64_t(car),0};} }
namespace DLC { bool GET_IS_LOADING_SCREEN_ACTIVE(){return false;} }
namespace CAM { bool IS_SCREEN_FADED_IN(){return true;} }
namespace LOCALIZATION {int GET_CURRENT_LANGUAGE(){return language;}}
namespace _UNNAMED {BOOL _0x2D6C7D8A73506B74(Entity,BOOL){return powerOn;}}
namespace AUDIO {bool DOES_PLAYER_VEH_HAVE_RADIO(){return hasRadio;} int GET_PLAYER_RADIO_STATION_INDEX(){return 140;} bool IS_RADIO_RETUNING(){return changing;}}
void logLine(const char*){} void showNotification(const char*){}
void drawRect(...){} void drawText(...){} void drawImage(...){} int createTexture(...){return -1;}
uint32_t getGameVersion(){return 1794606036;} bool nativeExists(uint64_t){return true;}
void scriptRegister(...){} void keyboardHandlerRegister(...){} void keyboardHandlerUnregister(...){} void scriptUnregister(...){}
void scriptWait(int){} void blockGameInput(int){}
constexpr int VH_BLOCK_PAD_NAV=2, VH_BLOCK_KEYBOARD=1;
float vehicleVolume = 1.0f;
int volumeReads = 0;
namespace _UNNAMED {
float _0x93D7D93C96518E53(Entity) { ++volumeReads; return vehicleVolume; }
}
