#ifndef VGC_DEBUG_H
#define VGC_DEBUG_H

#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VGC_UNIFIED_LOG_PATH "sdmc:/atmosphere/logs/vgc_debug.log"

/* Inicializa el archivo único de log al arrancar el sistema (crea cabecera de arranque) */
void vgcInitBootLogging(const char *override_path);

/* Abre el archivo único de log en modo append sin borrar entradas previas del arranque */
void vgcInitLogging(const char *override_path);

/* Devuelve configuracion cargada desde sdmc:/stratosnx.ini (lectura unica cacheada en RAM) */
uint8_t vgcGetLogLevel(void);
bool vgcIsNetlogEnabled(void);
void vgcGetNetlogTarget(char *out_host, size_t host_sz, uint16_t *out_port);

/* Escribe una línea con timestamp (tick ARM) segun el nivel configurado en sdmc:/stratosnx.ini */
void vgcLog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

void vgcCloseLogging(void);

#ifdef __cplusplus
}
#endif

#endif /* VGC_DEBUG_H */
