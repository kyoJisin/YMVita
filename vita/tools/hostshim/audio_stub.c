/* Host shim for tools/preview: stub the audio getters so ui.c compiles and
 * renders on the PC without the Vita audio engine. Real audio is Vita-only. */
#include "audio.h"
#include <string.h>

void ym_audio_get_status(YmAudioStatus *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->state = YM_AUDIO_IDLE;
    out->duration_ms = -1;
    out->volume = 100;
}
