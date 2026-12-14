/* Host-only stand-in for <cell/audio.h>, used by tests/sdk/libmstream-route-test.sh
 * so <cell/mstream.h> compiles on the host: it only names these types. */
#ifndef LIBMSTREAM_HOST_CELL_AUDIO_H
#define LIBMSTREAM_HOST_CELL_AUDIO_H
typedef struct CellAudioPortParam CellAudioPortParam;
typedef struct CellAudioPortConfig CellAudioPortConfig;
#endif
