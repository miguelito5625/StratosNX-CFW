#ifndef VGC_HOME_MARKER_H
#define VGC_HOME_MARKER_H

#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

/*
 * Marcador ligero en tiempo de ejecucion para HomeNX daemon:
 * Indica que una de las apps de StratosNX (XCI Loader NX V2/V1 o NX XCI Converter)
 * esta activa en modo Aplicacion bajo el ProgramId actual, para cerrarla
 * limpiamente al pulsar HOME (evitando contencion sdmc:/exFAT con PhotoViewer)
 * mientras todas las demas apps/forwarders se minimizan con normalidad.
 */
#define VGC_HOME_MARKER_PATH "sdmc:/config/SwitchU/stratos_close_on_home.pid"

static bool g_vgc_home_marker_owned = false;

static inline void vgcHomeMarkerAcquire(const char *app_name) {
#ifdef __SWITCH__
    AppletType at = appletGetAppletType();
    if (at != AppletType_Application && at != AppletType_SystemApplication) {
        return;
    }

    u64 tid = 0;
    if (R_FAILED(svcGetInfo(&tid, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0)) || tid == 0) {
        return;
    }

    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/SwitchU", 0777);

    FILE *f = fopen(VGC_HOME_MARKER_PATH, "wb");
    if (f) {
        fprintf(f, "tid=%016llX\napp=%s\n",
                (unsigned long long)tid,
                (app_name && app_name[0]) ? app_name : "StratosApp");
        fclose(f);
        g_vgc_home_marker_owned = true;
    }
#else
    (void)app_name;
#endif
}

static inline void vgcHomeMarkerRelease(void) {
#ifdef __SWITCH__
    if (!g_vgc_home_marker_owned) {
        return;
    }
    remove(VGC_HOME_MARKER_PATH);
    g_vgc_home_marker_owned = false;
#endif
}

#endif /* VGC_HOME_MARKER_H */
