#ifndef NET_LOGGER_H
#define NET_LOGGER_H

#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include "../common/vgc_debug.h"

#define VGC_NETLOG_DEFAULT_HOST "192.168.1.18"
#define VGC_NETLOG_DEFAULT_PORT 5620

typedef struct {
    bool     config_loaded;
    bool     enabled;
    bool     nifm_inited;
    bool     socket_inited;
    bool     hello_sent;
    int      udp_fd;
    char     host[64];
    uint16_t port;
    struct sockaddr_in dest_addr;
    uint64_t sent_offset;
    uint32_t poll_divider;
    uint32_t sdmon_divider;
} VgcNetLogger;

static VgcNetLogger g_netlog = {
    .config_loaded = false,
    .enabled       = false,
    .nifm_inited   = false,
    .socket_inited = false,
    .hello_sent    = false,
    .udp_fd        = -1,
    .host          = VGC_NETLOG_DEFAULT_HOST,
    .port          = VGC_NETLOG_DEFAULT_PORT,
    .sent_offset   = 0,
    .poll_divider  = 0,
    .sdmon_divider = 0
};

static void vgcNetLogLoadConfig(void) {
    if (g_netlog.config_loaded) return;
    g_netlog.config_loaded = true;

    /* Leer exclusivamente desde sdmc:/stratosnx.ini (por defecto: enabled=false, sin red) */
    g_netlog.enabled = vgcIsNetlogEnabled();
    vgcGetNetlogTarget(g_netlog.host, sizeof(g_netlog.host), &g_netlog.port);
    if (g_netlog.host[0] == '\0') {
        strncpy(g_netlog.host, VGC_NETLOG_DEFAULT_HOST, sizeof(g_netlog.host) - 1);
        g_netlog.host[sizeof(g_netlog.host) - 1] = '\0';
    }
    if (g_netlog.port == 0) {
        g_netlog.port = VGC_NETLOG_DEFAULT_PORT;
    }
}

static bool vgcNetLogHasWifiIp(u32 *out_ip) {
    if (!g_netlog.nifm_inited) {
        if (R_FAILED(nifmInitialize(NifmServiceType_User))) {
            return false;
        }
        g_netlog.nifm_inited = true;
    }

    u32 ip = 0;
    if (R_FAILED(nifmGetCurrentIpAddress(&ip)) || ip == 0) {
        return false;
    }
    if (out_ip) *out_ip = ip;
    return true;
}

static bool vgcNetLogEnsureSocket(void) {
    if (g_netlog.socket_inited && g_netlog.udp_fd >= 0) {
        return true;
    }

    u32 ip = 0;
    if (!vgcNetLogHasWifiIp(&ip)) {
        return false;
    }

    vgcNetLogLoadConfig();

    /* Configuracion minima de BSD (~32 KB) para convivir sin impacto en pool_partition=2 (FW 23.0.1) */
    static const SocketInitConfig tiny_cfg = {
        .tcp_tx_buf_size     = 0x1000,
        .tcp_rx_buf_size     = 0x1000,
        .tcp_tx_buf_max_size = 0x2000,
        .tcp_rx_buf_max_size = 0x2000,
        .udp_tx_buf_size     = 0x2400,
        .udp_rx_buf_size     = 0x2400,
        .sb_efficiency       = 1,
        .num_bsd_sessions    = 1,
        .bsd_service_type    = BsdServiceType_User,
    };

    if (!g_netlog.socket_inited) {
        Result rc = socketInitialize(&tiny_cfg);
        if (R_FAILED(rc)) {
            return false;
        }
        g_netlog.socket_inited = true;
    }

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return false;
    }

    memset(&g_netlog.dest_addr, 0, sizeof(g_netlog.dest_addr));
    g_netlog.dest_addr.sin_family = AF_INET;
    g_netlog.dest_addr.sin_port = htons(g_netlog.port);
    if (inet_pton(AF_INET, g_netlog.host, &g_netlog.dest_addr.sin_addr) != 1) {
        close(fd);
        return false;
    }

    g_netlog.udp_fd = fd;

    if (!g_netlog.hello_sent) {
        g_netlog.hello_sent = true;
        char hello[192];
        int n = snprintf(hello, sizeof(hello),
                         "[NETLOG] Switch Wi-Fi conectado (IP=%u.%u.%u.%u) -> enviando %s a %s:%u\n",
                         (unsigned)(ip & 0xFF), (unsigned)((ip >> 8) & 0xFF),
                         (unsigned)((ip >> 16) & 0xFF), (unsigned)((ip >> 24) & 0xFF),
                         VGC_UNIFIED_LOG_PATH, g_netlog.host, (unsigned)g_netlog.port);
        if (n > 0) {
            sendto(g_netlog.udp_fd, hello, (size_t)n, 0,
                   (const struct sockaddr *)&g_netlog.dest_addr, sizeof(g_netlog.dest_addr));
        }
        vgcLog("[NETLOG] Transmision Wi-Fi en tiempo real activa hacia %s:%u (IP Switch=%u.%u.%u.%u).",
               g_netlog.host, (unsigned)g_netlog.port,
               (unsigned)(ip & 0xFF), (unsigned)((ip >> 8) & 0xFF),
               (unsigned)((ip >> 16) & 0xFF), (unsigned)((ip >> 24) & 0xFF));
    }

    return true;
}

/* Envia en tiempo real cualquier contenido nuevo de sdmc:/atmosphere/logs/vgc_debug.log al servidor Python en la PC */
static void vgcNetLogPoll(void) {
    /* Si netlog esta desactivado en sdmc:/stratosnx.ini (o sin archivo), retorno inmediato:
     * 0 sockets BSD, 0 llamadas a nifm, 0 stat() sobre la microSD. */
    if (!g_netlog.config_loaded) {
        vgcNetLogLoadConfig();
    }
    if (!g_netlog.enabled) {
        return;
    }

    /* Ejecutar cada 4 iteraciones del bucle de 25 ms (~100 ms) solo cuando netlog esta activo */
    g_netlog.poll_divider++;
    if ((g_netlog.poll_divider & 3U) != 0U) {
        return;
    }

    if (!vgcNetLogEnsureSocket()) {
        return;
    }

    /* Cada ~2 s emitir tambien telemetria SD en vivo desde RAM de fs.mitm (@SdMon:/snapshot.txt -> 0 E/S SD) */
    g_netlog.sdmon_divider++;
    if (g_netlog.sdmon_divider >= 8U) {
        g_netlog.sdmon_divider = 0;
        FsFileSystem mon_fs;
        memset(&mon_fs, 0, sizeof(mon_fs));
        if (R_SUCCEEDED(fsOpenFileSystemWithId(&mon_fs, 0, FsFileSystemType_ContentData,
                                               "@SdMon:/", FsContentAttributes_None))) {
            FsFile mf;
            memset(&mf, 0, sizeof(mf));
            if (R_SUCCEEDED(fsFsOpenFile(&mon_fs, "/snapshot.txt", FsOpenMode_Read, &mf))) {
                char sdbuf[1024];
                u64 rb = 0;
                if (R_SUCCEEDED(fsFileRead(&mf, 0, sdbuf, sizeof(sdbuf) - 1, FsReadOption_None, &rb)) && rb > 0) {
                    sendto(g_netlog.udp_fd, sdbuf, (size_t)rb, 0,
                           (const struct sockaddr *)&g_netlog.dest_addr, sizeof(g_netlog.dest_addr));
                }
                fsFileClose(&mf);
            }
            fsFsClose(&mon_fs);
        }
    }

    struct stat st;
    if (stat(VGC_UNIFIED_LOG_PATH, &st) != 0) {
        return;
    }

    uint64_t file_size = (uint64_t)st.st_size;
    if (file_size < g_netlog.sent_offset) {
        /* El archivo fue truncado o rotado: reiniciar desde el inicio */
        g_netlog.sent_offset = 0;
    }
    if (file_size == g_netlog.sent_offset) {
        return;
    }

    FILE *f = fopen(VGC_UNIFIED_LOG_PATH, "rb");
    if (!f) return;

    if (fseeko(f, (off_t)g_netlog.sent_offset, SEEK_SET) != 0) {
        fclose(f);
        return;
    }

    char buf[1024];
    /* Enviar hasta 4 KB por ciclo (~20 KB/s) sin bloquear el polling de comandos */
    for (int chunk_i = 0; chunk_i < 4 && g_netlog.sent_offset < file_size; chunk_i++) {
        size_t to_read = (file_size - g_netlog.sent_offset > sizeof(buf))
                         ? sizeof(buf)
                         : (size_t)(file_size - g_netlog.sent_offset);
        size_t rb = fread(buf, 1, to_read, f);
        if (rb == 0) break;

        ssize_t sent = sendto(g_netlog.udp_fd, buf, rb, 0,
                              (const struct sockaddr *)&g_netlog.dest_addr, sizeof(g_netlog.dest_addr));
        if (sent <= 0) {
            break;
        }
        g_netlog.sent_offset += (uint64_t)rb;
    }

    fclose(f);
}

static void vgcNetLogExit(void) {
    if (g_netlog.udp_fd >= 0) {
        close(g_netlog.udp_fd);
        g_netlog.udp_fd = -1;
    }
    if (g_netlog.socket_inited) {
        socketExit();
        g_netlog.socket_inited = false;
    }
    if (g_netlog.nifm_inited) {
        nifmExit();
        g_netlog.nifm_inited = false;
    }
}

#endif /* NET_LOGGER_H */
