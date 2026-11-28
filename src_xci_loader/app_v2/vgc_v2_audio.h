/*
 * vgc_v2_audio.h — Motor de efectos de sonido ligeros (no bloqueantes) para XCI Loader NX.
 * Utiliza libnx audout (48 kHz, estereo, PCM 16-bit) con buffers pre-sintetizados en RAM.
 */
#ifndef VGC_V2_AUDIO_H
#define VGC_V2_AUDIO_H

#include <stdbool.h>

/* Inicializa audout y pre-sintetiza el efecto digital suave tipo "tic" de navegacion.
 * Si el servicio de audio no esta disponible, falla silenciosamente sin afectar la app. */
bool vgcV2AudioInit(void);

/* Libera buffers liberados por audout sin bloquear (opcional llamar en el bucle principal). */
void vgcV2AudioPoll(void);

/* Reproduce el efecto "tic" de navegacion de forma instantanea y no bloqueante. */
void vgcV2AudioPlayNavTick(void);

/* Detiene audout y libera los buffers alineados. */
void vgcV2AudioExit(void);

#endif /* VGC_V2_AUDIO_H */
