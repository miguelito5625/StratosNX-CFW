/*
 * vgc_v2_audio.h — Motor de audio no bloqueante para XCI Loader NX V2.
 * Mezcla en tiempo real sobre libnx audout (48 kHz, estereo, PCM 16-bit):
 *   - Voz 1: efecto tactil "tic" de navegacion pre-sintetizado en RAM.
 *   - Voz 2: sonido personalizado (.ogg Vorbis) del juego seleccionado al navegar,
 *            con corte inmediato sin superposicion y cache LRU en RAM.
 */
#ifndef VGC_V2_AUDIO_H
#define VGC_V2_AUDIO_H

#include <stdbool.h>
#include <stdint.h>

/* Inicializa audout, el mezclador de baja latencia y el decodificador asincrono OGG. */
bool vgcV2AudioInit(void);

/* Mantiene compatibilidad con el bucle principal (no bloqueante). */
void vgcV2AudioPoll(void);

/* Reproduce el efecto "tic" de navegacion de forma instantanea y no bloqueante. */
void vgcV2AudioPlayNavTick(void);

/* Reproduce el sonido personalizado del juego (BaseTitleID) durante la navegacion.
 * Detiene inmediatamente cualquier sonido de juego anterior para evitar superposiciones.
 * Si el archivo .ogg no existe localmente, simplemente silencia la voz anterior sin error. */
void vgcV2AudioPlayJingle(uint64_t base_title_id);

/* Detiene inmediatamente cualquier sonido de juego en reproduccion y cancela decodificaciones pendientes. */
void vgcV2AudioStopJingle(void);

/* Notifica que se descargo/actualizo el .ogg de un juego para invalidar misses/cache previos. */
void vgcV2AudioNotifyJingleUpdated(uint64_t base_title_id);

/* Detiene hilos, audout y libera toda la memoria de audio. */
void vgcV2AudioExit(void);

#endif /* VGC_V2_AUDIO_H */
