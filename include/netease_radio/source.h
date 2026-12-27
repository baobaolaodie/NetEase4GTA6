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

// Absolute, writable, dedicated UTF-8 profile directory. Returns the loopback port or zero.
// Call once per module instance. Never call start/stop from DllMain.
NER_API int ner_start(const char* profile);
// The vehicle host, not the web UI, owns this gate. Defaults to silent.
NER_API void ner_reception(int selected, int frozen);
// Only the game control thread updates vehicle state. Never tune the vehicle here.
NER_API void ner_vehicle(int in_car, int tuned, int frozen, int continuing);
NER_API int ner_selected(void);
NER_API void ner_command(int code); // 1 toggle, 2 next, 3 previous
// Single audio consumer. 48 kHz float stereo; unfilled frames are zeroed.
NER_API uint32_t ner_read(float* stereo, uint32_t frames);
// Control thread only. UTF-8, zero-terminated. Returns 0 when no song is playing.
NER_API int ner_track(char* title, uint32_t titleSize, char* artist, uint32_t artistSize);
// Stop all consumer calls before closing, and close before unloading the module.
NER_API void ner_stop(void);
#ifdef __cplusplus
}
#endif
