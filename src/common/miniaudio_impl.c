// The one translation unit that compiles miniaudio (third_party/miniaudio, MIT-0 / public domain),
// for Sfx (src/common/sfx.cpp). Playback and decoding only, WASAPI only.

#define MA_NO_ENCODING
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#define MA_ENABLE_WASAPI
#define MA_NO_FLAC
#define MA_NO_MP3
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
