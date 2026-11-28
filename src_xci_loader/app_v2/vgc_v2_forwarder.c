/*
 * vgc_v2_forwarder.c — Auto-instalador nativo del forwarder en Menu HOME (estilo Tinfoil).
 * Utiliza exclusivamente servicios oficiales de libnx (ncm, ns, avm) con los 3 NCAs
 * pre-empaquetados y validados embebidos en el propio NRO (sin requerir prod.keys ni .nsp externo).
 */
#include "vgc_v2_forwarder.h"
#include "vgc_v2_forwarder_blob.h"
#include "../common/vgc_debug.h"

#include <string.h>
#include <switch.h>

typedef struct {
    NcmContentMetaKey key;
    u8                storage_id;
    u8                padding[7];
} VgcFwdContentStorageRecord;

typedef struct {
    NcmContentMetaHeader             header;
    NcmApplicationMetaExtendedHeader extended;
    NcmContentInfo                   infos[3];
} VgcFwdContentMetaData;

_Static_assert(sizeof(NcmContentMetaKey) == 0x10, "NcmContentMetaKey size mismatch");
_Static_assert(sizeof(VgcFwdContentStorageRecord) == 0x18, "ContentStorageRecord size mismatch");
_Static_assert(sizeof(VgcFwdContentMetaData) == 0x60, "ContentMetaData size mismatch");

static Result fwdNsPushApplicationRecord(Service *ns_app_srv, u64 tid,
                                         const VgcFwdContentStorageRecord *records, u32 count) {
    const struct {
        u8  last_modified_event;
        u8  padding[7];
        u64 tid;
    } in = {
        0x03, /* ApplicationRecordType_Installed */
        { 0, 0, 0, 0, 0, 0, 0 },
        tid
    };

    return serviceDispatchIn(ns_app_srv, 16, in,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers = { { records, sizeof(*records) * count } });
}

static Result fwdNsInvalidateControlCache(Service *ns_app_srv, u64 tid) {
    return serviceDispatchIn(ns_app_srv, 404, tid);
}

static Result fwdWriteAndRegisterNca(NcmContentStorage *cs, const uint8_t id16[16],
                                     const uint8_t *data, size_t size, const char *label) {
    NcmContentId content_id;
    NcmPlaceHolderId ph_id;
    memset(&content_id, 0, sizeof(content_id));
    memset(&ph_id, 0, sizeof(ph_id));
    memcpy(content_id.c, id16, sizeof(content_id.c));

    Result rc = ncmContentStorageGeneratePlaceHolderId(cs, &ph_id);
    if (R_FAILED(rc)) {
        vgcLog("[XCI-APP-V2][FWD][ERR] GeneratePlaceHolderId(%s) fallo: 0x%X", label, rc);
        return rc;
    }

    ncmContentStorageDeletePlaceHolder(cs, &ph_id);

    rc = ncmContentStorageCreatePlaceHolder(cs, &content_id, &ph_id, (s64)size);
    if (R_FAILED(rc)) {
        vgcLog("[XCI-APP-V2][FWD][ERR] CreatePlaceHolder(%s, %zu B) fallo: 0x%X", label, size, rc);
        return rc;
    }

    const size_t kChunk = 0x10000; /* 64 KB */
    for (size_t off = 0; off < size; off += kChunk) {
        size_t chunk = (size - off < kChunk) ? (size - off) : kChunk;
        rc = ncmContentStorageWritePlaceHolder(cs, &ph_id, (u64)off, data + off, chunk);
        if (R_FAILED(rc)) {
            vgcLog("[XCI-APP-V2][FWD][ERR] WritePlaceHolder(%s, off=%zu) fallo: 0x%X", label, off, rc);
            ncmContentStorageDeletePlaceHolder(cs, &ph_id);
            return rc;
        }
    }

    bool already_exists = false;
    if (R_SUCCEEDED(ncmContentStorageHas(cs, &already_exists, &content_id)) && already_exists) {
        ncmContentStorageDelete(cs, &content_id);
    }

    rc = ncmContentStorageRegister(cs, &content_id, &ph_id);
    if (R_FAILED(rc)) {
        vgcLog("[XCI-APP-V2][FWD][ERR] Register(%s) fallo: 0x%X", label, rc);
        ncmContentStorageDeletePlaceHolder(cs, &ph_id);
        return rc;
    }

    return 0;
}

VgcFwdInstallStatus vgcV2EnsureHomeForwarderInstalled(VgcFwdStatusCb cb, void *userdata) {
#ifndef __SWITCH__
    (void)cb;
    (void)userdata;
    return VGC_FWD_ALREADY_INSTALLED;
#else
    /* 1. Si ya nos estamos ejecutando desde el propio forwarder, obviamente ya esta instalado */
    u64 cur_prog_id = 0;
    if (R_SUCCEEDED(svcGetInfo(&cur_prog_id, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0)) &&
        cur_prog_id == VGC_FWD_TITLE_ID) {
        vgcLog("[XCI-APP-V2][FWD] Ejecucion desde forwarder HOME (tid=0x%016llX); omitiendo instalacion.",
               (unsigned long long)VGC_FWD_TITLE_ID);
        return VGC_FWD_ALREADY_INSTALLED;
    }

    Result ns_rc = nsInitialize();
    if (R_FAILED(ns_rc)) {
        vgcLog("[XCI-APP-V2][FWD][ERR] nsInitialize fallo: 0x%X", ns_rc);
        return VGC_FWD_FAILED;
    }

    /* 2. Comprobar si el forwarder ya esta instalado en el Menu HOME (microSD o NAND) */
    bool entity_installed = false;
    Result chk_rc = nsIsAnyApplicationEntityInstalled(VGC_FWD_TITLE_ID, &entity_installed);
    if (R_SUCCEEDED(chk_rc) && entity_installed) {
        vgcLog("[XCI-APP-V2][FWD] Forwarder ya existe (nsIsAnyApplicationEntityInstalled=1, tid=0x%016llX).",
               (unsigned long long)VGC_FWD_TITLE_ID);
        nsExit();
        return VGC_FWD_ALREADY_INSTALLED;
    }

    s32 meta_count = 0;
    Result cnt_rc = nsCountApplicationContentMeta(VGC_FWD_TITLE_ID, &meta_count);
    if (R_SUCCEEDED(cnt_rc) && meta_count > 0) {
        vgcLog("[XCI-APP-V2][FWD] Forwarder ya registrado en NS (meta_count=%d, tid=0x%016llX).",
               (int)meta_count, (unsigned long long)VGC_FWD_TITLE_ID);
        nsExit();
        return VGC_FWD_ALREADY_INSTALLED;
    }

    /* 3. No existe: proceder a instalar el forwarder automaticamente (estilo Tinfoil) */
    vgcLog("[XCI-APP-V2][FWD] Forwarder no detectado (chk=0x%X/%d, cnt=0x%X/%d). Instalando tid=0x%016llX...",
           chk_rc, entity_installed ? 1 : 0, cnt_rc, (int)meta_count,
           (unsigned long long)VGC_FWD_TITLE_ID);

    if (cb) {
        cb("Instalando acceso directo en Menu HOME...", userdata);
    }

    Service ns_app_srv;
    bool ns_app_srv_owned = false;
    memset(&ns_app_srv, 0, sizeof(ns_app_srv));
    if (hosversionAtLeast(3, 0, 0)) {
        Result am_rc = nsGetApplicationManagerInterface(&ns_app_srv);
        if (R_FAILED(am_rc)) {
            vgcLog("[XCI-APP-V2][FWD][ERR] nsGetApplicationManagerInterface fallo: 0x%X", am_rc);
            nsExit();
            return VGC_FWD_FAILED;
        }
        ns_app_srv_owned = true;
    } else {
        ns_app_srv = *nsGetServiceSession_ApplicationManagerInterface();
    }

    Result ncm_rc = ncmInitialize();
    if (R_FAILED(ncm_rc)) {
        vgcLog("[XCI-APP-V2][FWD][ERR] ncmInitialize fallo: 0x%X", ncm_rc);
        if (ns_app_srv_owned) serviceClose(&ns_app_srv);
        nsExit();
        return VGC_FWD_FAILED;
    }

    NcmStorageId storage_id = NcmStorageId_SdCard;
    NcmContentStorage cs;
    memset(&cs, 0, sizeof(cs));
    Result rc = ncmOpenContentStorage(&cs, storage_id);
    if (R_FAILED(rc)) {
        vgcLog("[XCI-APP-V2][FWD][WARN] ncmOpenContentStorage(SdCard) fallo (0x%X); probando BuiltInUser.", rc);
        storage_id = NcmStorageId_BuiltInUser;
        rc = ncmOpenContentStorage(&cs, storage_id);
        if (R_FAILED(rc)) {
            vgcLog("[XCI-APP-V2][FWD][ERR] ncmOpenContentStorage(BuiltInUser) fallo: 0x%X", rc);
            ncmExit();
            if (ns_app_srv_owned) serviceClose(&ns_app_srv);
            nsExit();
            return VGC_FWD_FAILED;
        }
    }

    /* 3a. Escribir y registrar los 3 NCAs (Program, Control, Meta) */
    rc = fwdWriteAndRegisterNca(&cs, g_vgc_fwd_prog_id, g_vgc_fwd_prog_nca, g_vgc_fwd_prog_nca_size, "Program");
    if (R_SUCCEEDED(rc)) {
        rc = fwdWriteAndRegisterNca(&cs, g_vgc_fwd_ctrl_id, g_vgc_fwd_ctrl_nca, g_vgc_fwd_ctrl_nca_size, "Control");
    }
    if (R_SUCCEEDED(rc)) {
        rc = fwdWriteAndRegisterNca(&cs, g_vgc_fwd_meta_id, g_vgc_fwd_meta_nca, g_vgc_fwd_meta_nca_size, "Meta");
    }
    ncmContentStorageClose(&cs);

    if (R_FAILED(rc)) {
        ncmExit();
        if (ns_app_srv_owned) serviceClose(&ns_app_srv);
        nsExit();
        return VGC_FWD_FAILED;
    }

    /* 3b. Registrar ContentMeta en NCM ContentMetaDatabase */
    NcmContentMetaKey meta_key;
    memset(&meta_key, 0, sizeof(meta_key));
    meta_key.id           = VGC_FWD_TITLE_ID;
    meta_key.version      = VGC_FWD_VERSION;
    meta_key.type         = NcmContentMetaType_Application;
    meta_key.install_type = NcmContentInstallType_Full;

    VgcFwdContentMetaData meta_data;
    memset(&meta_data, 0, sizeof(meta_data));
    meta_data.header.extended_header_size = sizeof(NcmApplicationMetaExtendedHeader);
    meta_data.header.content_count        = 3;
    meta_data.header.content_meta_count   = 0;
    meta_data.header.attributes           = 0;
    meta_data.header.storage_id           = 0;

    meta_data.extended.patch_id                     = VGC_FWD_PATCH_ID;
    meta_data.extended.required_system_version      = 0;
    meta_data.extended.required_application_version = 0;

    /* Info 0: Meta NCA */
    memcpy(meta_data.infos[0].content_id.c, g_vgc_fwd_meta_id, 16);
    meta_data.infos[0].content_type = NcmContentType_Meta;
    ncmU64ToContentInfoSize((u64)g_vgc_fwd_meta_nca_size, &meta_data.infos[0]);

    /* Info 1: Program NCA */
    memcpy(meta_data.infos[1].content_id.c, g_vgc_fwd_prog_id, 16);
    meta_data.infos[1].content_type = NcmContentType_Program;
    ncmU64ToContentInfoSize((u64)g_vgc_fwd_prog_nca_size, &meta_data.infos[1]);

    /* Info 2: Control NCA */
    memcpy(meta_data.infos[2].content_id.c, g_vgc_fwd_ctrl_id, 16);
    meta_data.infos[2].content_type = NcmContentType_Control;
    ncmU64ToContentInfoSize((u64)g_vgc_fwd_ctrl_nca_size, &meta_data.infos[2]);

    NcmContentMetaDatabase db;
    memset(&db, 0, sizeof(db));
    rc = ncmOpenContentMetaDatabase(&db, storage_id);
    if (R_SUCCEEDED(rc)) {
        rc = ncmContentMetaDatabaseSet(&db, &meta_key, &meta_data, sizeof(meta_data));
        if (R_SUCCEEDED(rc)) {
            rc = ncmContentMetaDatabaseCommit(&db);
        }
        ncmContentMetaDatabaseClose(&db);
    }
    ncmExit();

    if (R_FAILED(rc)) {
        vgcLog("[XCI-APP-V2][FWD][ERR] Actualizacion NCM ContentMetaDatabase fallo: 0x%X", rc);
        if (ns_app_srv_owned) serviceClose(&ns_app_srv);
        nsExit();
        return VGC_FWD_FAILED;
    }

    /* 3c. Publicar ApplicationRecord en NS para que aparezca inmediatamente en el Menu HOME */
    VgcFwdContentStorageRecord storage_rec;
    memset(&storage_rec, 0, sizeof(storage_rec));
    storage_rec.key        = meta_key;
    storage_rec.storage_id = (u8)storage_id;

    nsDeleteApplicationEntity(VGC_FWD_TITLE_ID);

    rc = fwdNsPushApplicationRecord(&ns_app_srv, VGC_FWD_TITLE_ID, &storage_rec, 1);
    if (R_FAILED(rc)) {
        vgcLog("[XCI-APP-V2][FWD][ERR] nsPushApplicationRecord fallo: 0x%X", rc);
        if (ns_app_srv_owned) serviceClose(&ns_app_srv);
        nsExit();
        return VGC_FWD_FAILED;
    }

    /* 3d. Registrar launch version en AVM (HOS 6.0+) e invalidar cache de control en NS */
    if (hosversionAtLeast(6, 0, 0)) {
        if (R_SUCCEEDED(avmInitialize())) {
            avmPushLaunchVersion(VGC_FWD_TITLE_ID, VGC_FWD_VERSION);
            avmExit();
        }
    }

    fwdNsInvalidateControlCache(&ns_app_srv, VGC_FWD_TITLE_ID);

    if (ns_app_srv_owned) serviceClose(&ns_app_srv);
    nsExit();

    vgcLog("[XCI-APP-V2][FWD][OK] Forwarder instalado en Menu HOME (tid=0x%016llX, storage=%d).",
           (unsigned long long)VGC_FWD_TITLE_ID, (int)storage_id);
    return VGC_FWD_INSTALLED_NOW;
#endif
}
