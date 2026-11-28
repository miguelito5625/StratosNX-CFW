/*
 * vgc_v2_forwarder.h — Auto-instalacion del forwarder de Menu HOME al iniciar XCI Loader NX
 * (comportamiento estilo Tinfoil: si ya existe el forwarder instalado, no hace nada).
 */
#ifndef VGC_V2_FORWARDER_H
#define VGC_V2_FORWARDER_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    VGC_FWD_ALREADY_INSTALLED = 0,
    VGC_FWD_INSTALLED_NOW     = 1,
    VGC_FWD_FAILED            = 2
} VgcFwdInstallStatus;

typedef void (*VgcFwdStatusCb)(const char *message, void *userdata);

/*
 * Comprueba si el forwarder de XCI Loader NX (055843494C440000) ya existe en el sistema.
 * - Si ya esta instalado (en microSD o NAND, o si la app se abrio desde el propio forwarder),
 *   devuelve VGC_FWD_ALREADY_INSTALLED sin modificar nada.
 * - Si no existe, instala automaticamente sus 3 NCAs embebidos en NCM y registra el icono en NS.
 * - Nunca bloquea ni falla el arranque de la app si ocurre algun error (lo registra en vgc_debug.log).
 */
VgcFwdInstallStatus vgcV2EnsureHomeForwarderInstalled(VgcFwdStatusCb cb, void *userdata);

#endif /* VGC_V2_FORWARDER_H */
