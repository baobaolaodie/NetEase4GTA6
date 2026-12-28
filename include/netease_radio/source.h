// Explicit lifecycle: the consumer owns the control thread. No work in DllMain.
#pragma once
#include <stdint.h>

#if defined(NER_GAME_HOST)
#define NER_API
#elif defined(NER_SOURCE_BUILD)
#define NER_API __declspec(dllexport)
#else
#define NER_API __declspec(dllimport)
#endif
#ifdef __cplusplus
extern "C" {
#endif

// Exclusive UTF-8 profile directory. Returns 1 on success.
// Call once per module instance. Never call start/stop from DllMain.
NER_API int ner_start(const char* profile);
NER_API int ner_station_language(void);
// Only the game control thread updates vehicle state. Never tune the vehicle here.
NER_API void ner_vehicle(int in_car, int tuned, int frozen, int continuing);
// Single audio consumer. 48 kHz float stereo; unfilled frames are zeroed.
NER_API uint32_t ner_read(float* stereo, uint32_t frames);
// Control thread only. UTF-8, zero-terminated. Returns 0 when no song is playing.
NER_API int ner_track(char* title, uint32_t titleSize, char* artist, uint32_t artistSize);
// Stop all consumer calls before closing, and close before unloading the module.
NER_API void ner_stop(void);
#ifdef __cplusplus
}
#endif
